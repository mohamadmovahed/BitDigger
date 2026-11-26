// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Autocorrelation.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <complex>
#include <mutex>
#include <thread>

namespace bd {

PackedBits packBits(const BitSource& src, const std::vector<DiffRun>& ranges, std::uint64_t maxBits) {
    PackedBits out;
    std::uint64_t total = 0;
    for (const DiffRun& r : ranges) total += r.length;
    total = std::min(total, maxBits);
    out.words.assign((total + 63) / 64 + 1, 0); // one spare word: shifted reads never go past the end
    for (const DiffRun& r : ranges) {
        for (std::uint64_t done = 0; done < r.length && out.size < total;) {
            const auto n = static_cast<unsigned>(std::min<std::uint64_t>({64 - (out.size & 63), r.length - done, total - out.size}));
            const std::uint64_t v = readBits(src, r.start + done, n);
            out.words[out.size >> 6] |= v << (64 - (out.size & 63) - n);
            out.size += n;
            done += n;
        }
    }
    return out;
}

namespace {
/// Number of positions i in [0, n - k) where bit i differs from bit i + k.
std::uint64_t differences(const PackedBits& b, std::uint64_t k) {
    const std::uint64_t count = b.size - k; // pairs
    const std::uint64_t q = k >> 6;
    const unsigned r = static_cast<unsigned>(k & 63);
    const std::uint64_t* w = b.words.data();
    const std::uint64_t full = count >> 6;
    std::uint64_t diff = 0;
    auto shifted = [&](std::uint64_t j) { return r ? (w[j + q] << r) | (w[j + q + 1] >> (64 - r)) : w[j + q]; };
    for (std::uint64_t j = 0; j < full; ++j) diff += static_cast<std::uint64_t>(std::popcount(w[j] ^ shifted(j)));
    if (const unsigned tail = static_cast<unsigned>(count & 63)) {
        const std::uint64_t mask = ~std::uint64_t{0} << (64 - tail);
        diff += static_cast<std::uint64_t>(std::popcount((w[full] ^ shifted(full)) & mask));
    }
    return diff;
}
} // namespace

namespace {

using Complex = std::complex<double>;

/// In-place iterative radix-2 FFT (size a power of two). `inverse` leaves out the 1/n scaling.
class Fft {
public:
    explicit Fft(std::size_t n) : m_n(n), m_rev(n) {
        unsigned bits = 0;
        while ((std::size_t{1} << bits) < n) ++bits;
        for (std::size_t i = 0; i < n; ++i) {
            std::size_t r = 0;
            for (unsigned b = 0; b < bits; ++b) r |= ((i >> b) & 1u) << (bits - 1 - b);
            m_rev[i] = r;
        }
        // Twiddles of every stage stored one after the other (contiguous reads in the inner loop).
        m_tw.reserve(n);
        for (std::size_t len = 2; len <= n; len <<= 1) {
            for (std::size_t j = 0; j < len / 2; ++j) m_tw.push_back(std::polar(1.0, -2.0 * kPi * static_cast<double>(j) / static_cast<double>(len)));
        }
    }
    void run(std::vector<Complex>& a, bool inverse) const {
        if (inverse) for (auto& v : a) v = std::conj(v); // inverse = conj(FFT(conj(x)))
        for (std::size_t i = 0; i < m_n; ++i) {
            if (i < m_rev[i]) std::swap(a[i], a[m_rev[i]]);
        }
        Complex* d = a.data();
        const Complex* tw = m_tw.data();
        for (std::size_t len = 2; len <= m_n; len <<= 1) {
            const std::size_t half = len / 2;
            for (std::size_t i = 0; i < m_n; i += len) {
                Complex* x = d + i;
                Complex* y = d + i + half;
                for (std::size_t j = 0; j < half; ++j) {
                    const Complex w = tw[j];
                    const double vr = y[j].real() * w.real() - y[j].imag() * w.imag();
                    const double vi = y[j].real() * w.imag() + y[j].imag() * w.real();
                    const double ur = x[j].real(), ui = x[j].imag();
                    x[j] = Complex(ur + vr, ui + vi);
                    y[j] = Complex(ur - vr, ui - vi);
                }
            }
            tw += half;
        }
        if (inverse) for (auto& v : a) v = std::conj(v);
    }

private:
    static constexpr double kPi = 3.14159265358979323846;
    std::size_t m_n;
    std::vector<std::size_t> m_rev;
    std::vector<Complex> m_tw;
};

std::uint64_t nextPow2(std::uint64_t v) {
    std::uint64_t p = 1;
    while (p < v) p <<= 1;
    return p;
}

/// Block size P for the FFT method: about 4 × the largest lag, at least 2^12.
std::uint64_t fftSize(std::uint64_t maxLag) { return std::max<std::uint64_t>(4096, nextPow2(4 * (maxLag + 1))); }

/// Raw sums S(k) = sum x(i) x(i+k), x = ±1, by comparing 64 bits at a time: cost N × L / 64.
void sumsDirect(const PackedBits& bits, std::uint64_t maxLag, std::vector<std::int64_t>& sums, JobControl& control, unsigned threads) {
    std::atomic<std::uint64_t> next{0};
    auto work = [&] {
        constexpr std::uint64_t kChunk = 16;
        for (;;) {
            const std::uint64_t from = next.fetch_add(kChunk);
            if (from > maxLag || control.cancelled()) return;
            const std::uint64_t to = std::min(maxLag, from + kChunk - 1);
            for (std::uint64_t k = from; k <= to; ++k) {
                const std::uint64_t n = bits.size - k;
                sums[k] = static_cast<std::int64_t>(n) - 2 * static_cast<std::int64_t>(differences(bits, k)); // agree - disagree
            }
            control.advance((to - from + 1) * std::max<std::uint64_t>(1, bits.size / 4096));
        }
    };
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < threads; ++t) pool.emplace_back(work);
    work();
    for (auto& t : pool) t.join();
}

/// The same sums by FFT, block by block (overlap-save): block j holds x[jB, jB+B) and the block it is correlated
/// with x[jB, jB+B+L); P = B + L is a power of two. Both real blocks go through one complex FFT. Cost N log P.
void sumsFft(const PackedBits& bits, std::uint64_t maxLag, std::vector<std::int64_t>& sums, JobControl& control, unsigned threads) {
    const std::uint64_t P = fftSize(maxLag);
    const std::uint64_t B = P - maxLag - 1; // block length: lags up to L reach into the next L bits
    const std::uint64_t blocks = (bits.size + B - 1) / B;
    const Fft fft(P);
    std::atomic<std::uint64_t> next{0};
    std::mutex merge;
    auto work = [&] {
        std::vector<Complex> z(P), prod(P);
        std::vector<double> local(maxLag + 1, 0.0);
        for (;;) {
            const std::uint64_t j = next.fetch_add(1);
            if (j >= blocks || control.cancelled()) break;
            const std::uint64_t base = j * B;
            const std::uint64_t aEnd = std::min(bits.size, base + B);
            const std::uint64_t cEnd = std::min(bits.size, base + B + maxLag + 1);
            // z = a + i c: a = this block (zero padded), c = this block and the following L bits.
            std::fill(z.begin(), z.end(), Complex(0, 0));
            for (std::uint64_t pos = base; pos < cEnd;) { // 64 bits at a time
                const std::uint64_t w = bits.words[pos >> 6];
                const unsigned from = static_cast<unsigned>(pos & 63);
                const std::uint64_t n = std::min<std::uint64_t>(64 - from, cEnd - pos);
                for (unsigned k = 0; k < n; ++k) {
                    const double v = ((w >> (63 - from - k)) & 1u) ? 1.0 : -1.0;
                    const std::uint64_t at = pos + k;
                    z[at - base] = Complex(at < aEnd ? v : 0.0, v);
                }
                pos += n;
            }
            fft.run(z, false);
            // A(k) = (Z(k) + conj Z(-k)) / 2, C(k) = (Z(k) - conj Z(-k)) / 2i; correlation spectrum conj(A) C.
            for (std::uint64_t k = 0; k < P; ++k) {
                const Complex zk = z[k], zm = std::conj(z[(P - k) & (P - 1)]);
                const Complex A = (zk + zm) * 0.5;
                const Complex C = (zk - zm) * Complex(0, -0.5);
                prod[k] = std::conj(A) * C;
            }
            fft.run(prod, true);
            for (std::uint64_t k = 0; k <= maxLag; ++k) local[k] += prod[k].real() / static_cast<double>(P);
            control.advance(B);
        }
        const std::lock_guard<std::mutex> lock(merge);
        for (std::uint64_t k = 0; k <= maxLag; ++k) sums[k] += static_cast<std::int64_t>(std::llround(local[k]));
    };
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < threads; ++t) pool.emplace_back(work);
    work();
    for (auto& t : pool) t.join();
}

} // namespace

AutocorrMethod chooseAutocorrMethod(std::uint64_t bits, std::uint64_t maxLag) {
    // Direct: about N L / 64 word steps. FFT: per block of B bits, two FFTs of P points (5 P log2 P flops each)
    // plus filling, roughly 12 P log2 P / B per bit. Measured: the direct way is about 6x cheaper per unit.
    const double direct = static_cast<double>(maxLag) / 64.0;
    const double p = static_cast<double>(fftSize(maxLag));
    const double b = p - static_cast<double>(maxLag) - 1;
    const double fft = 12.0 * p * std::log2(p) / b / 6.0;
    (void)bits;
    return fft < direct ? AutocorrMethod::Fft : AutocorrMethod::Direct;
}

std::vector<double> autocorrelation(const PackedBits& bits, std::uint64_t maxLag, JobControl& control, unsigned threads, bool removeMean,
                                    AutocorrMethod method) {
    if (bits.size < 2) return {};
    maxLag = std::min(maxLag, bits.size - 1);
    if (threads == 0) threads = std::max(1u, std::thread::hardware_concurrency());
    if (method == AutocorrMethod::Auto) method = chooseAutocorrMethod(bits.size, maxLag);
    control.setTotal(method == AutocorrMethod::Fft ? bits.size : (maxLag + 1) * std::max<std::uint64_t>(1, bits.size / 4096));
    std::vector<std::int64_t> sums(maxLag + 1, 0);
    if (method == AutocorrMethod::Fft) sumsFft(bits, maxLag, sums, control, threads);
    else sumsDirect(bits, maxLag, sums, control, std::min<unsigned>(threads, static_cast<unsigned>(std::max<std::uint64_t>(1, maxLag / 16))));
    if (control.cancelled()) return {};

    // Ones before each word, for the sums of x over [0, N - k) and [k, N) when removing the mean.
    std::vector<std::uint64_t> before;
    auto ones = [&](std::uint64_t end) { // ones in [0, end)
        const std::uint64_t w = end >> 6;
        const unsigned rest = static_cast<unsigned>(end & 63);
        return before[w] + (rest ? static_cast<std::uint64_t>(std::popcount(bits.words[w] & (~std::uint64_t{0} << (64 - rest)))) : 0);
    };
    double mean = 0;
    if (removeMean) {
        before.assign(bits.words.size() + 1, 0);
        for (std::size_t i = 0; i < bits.words.size(); ++i) before[i + 1] = before[i] + static_cast<std::uint64_t>(std::popcount(bits.words[i]));
        mean = 2.0 * static_cast<double>(ones(bits.size)) / static_cast<double>(bits.size) - 1.0;
        if (1.0 - mean * mean < 1e-12) removeMean = false; // constant data: nothing to centre
    }
    std::vector<double> r(maxLag + 1, 0.0);
    for (std::uint64_t k = 0; k <= maxLag; ++k) {
        const auto n = static_cast<double>(bits.size - k);
        const auto sum = static_cast<double>(sums[k]);
        if (!removeMean) {
            r[k] = sum / n;
        } else {
            // sum (x_i - m)(x_{i+k} - m) = sum x_i x_{i+k} - m (S1 + S2) + n m^2
            const double s1 = 2.0 * static_cast<double>(ones(bits.size - k)) - n;
            const double s2 = 2.0 * static_cast<double>(ones(bits.size) - ones(k)) - n;
            r[k] = (sum - mean * (s1 + s2) + n * mean * mean) / (n * (1.0 - mean * mean));
        }
    }
    r[0] = 1.0;
    return r;
}

} // namespace bd
