// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Audio.h"

#include <algorithm>
#include <cmath>

namespace bd {

// ---- G.711 ---------------------------------------------------------------------------------------------

std::int16_t alawToLinear(std::uint8_t a) {
    a ^= 0x55;
    const int exponent = (a >> 4) & 0x07;
    int magnitude = (a & 0x0F) << 4;
    magnitude += exponent == 0 ? 8 : 0x108;
    if (exponent > 1) magnitude <<= exponent - 1;
    return static_cast<std::int16_t>((a & 0x80) ? magnitude : -magnitude);
}

std::int16_t mulawToLinear(std::uint8_t u) {
    u = static_cast<std::uint8_t>(~u);
    const int exponent = (u >> 4) & 0x07;
    const int magnitude = (((u & 0x0F) << 3) + 0x84) << exponent;
    return static_cast<std::int16_t>((u & 0x80) ? 0x84 - magnitude : magnitude - 0x84);
}

namespace {
int segment(int value, const int* ends) {
    for (int i = 0; i < 8; ++i) {
        if (value <= ends[i]) return i;
    }
    return 8;
}
} // namespace

// Encoders as in the reference implementation of G.711 (Sun Microsystems g711.c).
std::uint8_t linearToAlaw(std::int16_t sample) {
    static const int ends[8] = {0x1F, 0x3F, 0x7F, 0xFF, 0x1FF, 0x3FF, 0x7FF, 0xFFF};
    int pcm = sample >> 3;
    int mask = 0xD5;
    if (pcm < 0) {
        mask = 0x55;
        pcm = -pcm - 1;
    }
    const int seg = segment(pcm, ends);
    if (seg >= 8) return static_cast<std::uint8_t>(0x7F ^ mask);
    int aval = seg << 4;
    aval |= seg < 2 ? (pcm >> 1) & 0x0F : (pcm >> seg) & 0x0F;
    return static_cast<std::uint8_t>(aval ^ mask);
}

std::uint8_t linearToMulaw(std::int16_t sample) {
    static const int ends[8] = {0x3F, 0x7F, 0xFF, 0x1FF, 0x3FF, 0x7FF, 0xFFF, 0x1FFF};
    int pcm = sample >> 2;
    int mask = 0xFF;
    if (pcm < 0) {
        pcm = -pcm;
        mask = 0x7F;
    }
    pcm = std::min(pcm, 8159) + (0x84 >> 2);
    const int seg = segment(pcm, ends);
    if (seg >= 8) return static_cast<std::uint8_t>(0x7F ^ mask);
    const int uval = (seg << 4) | ((pcm >> (seg + 1)) & 0x0F);
    return static_cast<std::uint8_t>(uval ^ mask);
}

// ---- samples -------------------------------------------------------------------------------------------

std::string AudioFormat::check() const {
    const bool g711 = encoding == AudioEncoding::ALaw || encoding == AudioEncoding::MuLaw;
    if (g711 && bitsPerSample != 8) return "A-law and µ-law samples have 8 bits";
    if (bitsPerSample < 1 || bitsPerSample > 32) return "Bits per sample must be 1 to 32";
    if (slotBits != 0 && slotBits < bitsPerSample) return "The sample slot is smaller than the sample";
    if (slot() > 64) return "Sample slots are at most 64 bits";
    if (channels < 1 || channels > 8) return "Channels must be 1 to 8";
    if (sampleRate < 1 || sampleRate > 384000) return "The sample rate must be 1 to 384000 Hz";
    return {};
}

namespace {
std::uint64_t reverse(std::uint64_t v, unsigned n) {
    std::uint64_t r = 0;
    for (unsigned i = 0; i < n; ++i) r = (r << 1) | ((v >> i) & 1u);
    return r;
}

std::uint64_t swapBytes(std::uint64_t v, unsigned n) { // n = 16, 24 or 32
    std::uint64_t r = 0;
    for (unsigned i = 0; i < n / 8; ++i) r = (r << 8) | ((v >> (8 * i)) & 0xFF);
    return r;
}

bool swappable(const AudioFormat& f) { return f.littleEndian && f.bitsPerSample > 8 && f.bitsPerSample % 8 == 0; }
} // namespace

std::int16_t decodeSample(std::uint64_t bits, const AudioFormat& f) {
    const unsigned n = f.bitsPerSample;
    if (f.reverseBits) bits = reverse(bits, n);
    if (swappable(f)) bits = swapBytes(bits, n);
    switch (f.encoding) {
    case AudioEncoding::ALaw: return alawToLinear(static_cast<std::uint8_t>(bits));
    case AudioEncoding::MuLaw: return mulawToLinear(static_cast<std::uint8_t>(bits));
    case AudioEncoding::UnsignedPcm: bits ^= std::uint64_t{1} << (n - 1); [[fallthrough]];
    case AudioEncoding::SignedPcm: break;
    }
    if (n == 1) return static_cast<std::int16_t>(bits ? 16383 : -16384);
    // Sign-extend, then scale to 16 bits.
    std::int64_t v = static_cast<std::int64_t>(bits << (64 - n)) >> (64 - n);
    if (n >= 16) return static_cast<std::int16_t>(v >> (n - 16));
    return static_cast<std::int16_t>(v * (1 << (16 - n)));
}

std::uint64_t encodeSample(std::int16_t sample, const AudioFormat& f) {
    const unsigned n = f.bitsPerSample;
    std::uint64_t bits;
    switch (f.encoding) {
    case AudioEncoding::ALaw: bits = linearToAlaw(sample); break;
    case AudioEncoding::MuLaw: bits = linearToMulaw(sample); break;
    default: {
        const std::int64_t v = n >= 16 ? static_cast<std::int64_t>(sample) * (std::int64_t{1} << (n - 16)) : sample >> (16 - n);
        bits = static_cast<std::uint64_t>(v) & (n == 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << n) - 1);
        if (n == 1) bits = sample >= 0 ? 1 : 0;
        if (f.encoding == AudioEncoding::UnsignedPcm) bits ^= std::uint64_t{1} << (n - 1);
    }
    }
    if (swappable(f)) bits = swapBytes(bits, n);
    if (f.reverseBits) bits = reverse(bits, n);
    return bits;
}

AudioData decodeAudio(const BitSource& src, const std::vector<DiffRun>& ranges, const AudioFormat& f,
                      std::uint64_t maxFrames) {
    AudioData out;
    out.channels = f.channels;
    out.sampleRate = f.sampleRate;
    if (!f.check().empty()) return out;
    std::uint64_t total = 0;
    for (const DiffRun& r : ranges) total += r.length;
    std::uint64_t frames = total / f.frameBits();
    if (frames > maxFrames) {
        frames = maxFrames;
        out.truncated = true;
    }
    out.samples.reserve(frames * f.channels);
    const unsigned slot = f.slot();
    const std::uint64_t need = frames * f.frameBits();
    // Walk the ranges, collecting `slot` bits per sample (a slot may span two ranges).
    std::uint64_t acc = 0;
    unsigned have = 0;
    std::uint64_t used = 0;
    for (const DiffRun& r : ranges) {
        BitPos p = r.start;
        BitPos end = std::min(r.start + r.length, src.bitSize());
        while (p < end && used < need) {
            const auto n = static_cast<unsigned>(std::min<std::uint64_t>({slot - have, end - p, need - used}));
            acc = n == 64 ? readBits(src, p, n) : (acc << n) | readBits(src, p, n);
            have += n;
            p += n;
            used += n;
            if (have == slot) {
                out.samples.push_back(decodeSample(acc >> (slot - f.bitsPerSample), f));
                acc = 0;
                have = 0;
            }
        }
        if (used >= need) break;
    }
    return out;
}

BitPos streamToDataBit(const std::vector<DiffRun>& ranges, std::uint64_t streamBit) {
    for (const DiffRun& r : ranges) {
        if (streamBit < r.length) return r.start + streamBit;
        streamBit -= r.length;
    }
    return ranges.empty() ? 0 : ranges.back().start + ranges.back().length - 1;
}

std::vector<std::uint8_t> wavFile(const AudioData& a) {
    std::vector<std::uint8_t> w;
    auto u32 = [&](std::uint32_t v) { for (int i = 0; i < 4; ++i) w.push_back(static_cast<std::uint8_t>(v >> (8 * i))); };
    auto u16 = [&](std::uint16_t v) { w.push_back(static_cast<std::uint8_t>(v)); w.push_back(static_cast<std::uint8_t>(v >> 8)); };
    auto tag = [&](const char* t) { w.insert(w.end(), t, t + 4); };
    const auto dataBytes = static_cast<std::uint32_t>(std::min<std::uint64_t>(a.samples.size() * 2, 0xFFFFFFF0u - 36));
    w.reserve(44 + dataBytes);
    tag("RIFF"); u32(36 + dataBytes); tag("WAVE");
    tag("fmt "); u32(16); u16(1); u16(static_cast<std::uint16_t>(a.channels)); u32(a.sampleRate);
    u32(a.sampleRate * a.channels * 2); u16(static_cast<std::uint16_t>(a.channels * 2)); u16(16);
    tag("data"); u32(dataBytes);
    for (std::uint64_t i = 0; i < dataBytes / 2; ++i) u16(static_cast<std::uint16_t>(a.samples[i]));
    return w;
}

AudioData resample(const AudioData& a, unsigned rate) {
    AudioData out;
    out.channels = a.channels;
    out.sampleRate = rate;
    out.truncated = a.truncated;
    const std::uint64_t inFrames = a.frames();
    if (inFrames == 0 || rate == 0 || a.sampleRate == 0) return out;
    if (rate == a.sampleRate) return a;
    const auto outFrames = static_cast<std::uint64_t>(static_cast<double>(inFrames) * rate / a.sampleRate);
    out.samples.resize(outFrames * a.channels);
    const double step = static_cast<double>(a.sampleRate) / rate;
    for (std::uint64_t i = 0; i < outFrames; ++i) {
        const double x = static_cast<double>(i) * step;
        const auto i0 = static_cast<std::uint64_t>(x);
        const std::uint64_t i1 = std::min(i0 + 1, inFrames - 1);
        const double t = x - static_cast<double>(i0);
        for (unsigned c = 0; c < a.channels; ++c) {
            const double v = a.samples[i0 * a.channels + c] * (1 - t) + a.samples[i1 * a.channels + c] * t;
            out.samples[i * a.channels + c] = static_cast<std::int16_t>(std::lround(v));
        }
    }
    return out;
}

} // namespace bd
