// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Compare.h"

#include "core/BitWriter.h"

#include <algorithm>
#include <bit>

namespace bd {

namespace {

/// Zero-copy view of a source from a byte on.
class ByteSliceSource final : public BitSource {
public:
    ByteSliceSource(std::shared_ptr<const BitSource> base, std::uint64_t firstByte)
        : m_base(std::move(base)), m_first(std::min(firstByte, m_base->byteSize())) {}

    std::uint64_t byteSize() const override { return m_base->byteSize() - m_first; }
    std::uint64_t bitSize() const override {
        const std::uint64_t skip = m_first * 8;
        return m_base->bitSize() > skip ? m_base->bitSize() - skip : 0;
    }
    const std::uint8_t* data() const override { return byteSize() ? m_base->data() + m_first : nullptr; }
    const std::uint8_t* byteMap() const override { return m_base->byteMap(); }
    std::string displayName() const override { return m_base->displayName(); }

private:
    std::shared_ptr<const BitSource> m_base;
    std::uint64_t m_first;
};

/// XOR of `n` (1..64) bits of a and b at pos, MSB = bit pos. Bits past either end count as different.
std::uint64_t diffWord(const BitSource& a, const BitSource& b, BitPos pos, unsigned n) {
    auto read = [](const BitSource& s, BitPos p, unsigned count, std::uint64_t& valid) {
        const BitPos size = s.bitSize();
        const unsigned have = p >= size ? 0 : static_cast<unsigned>(std::min<std::uint64_t>(count, size - p));
        valid = have == 0 ? 0 : (have == 64 ? ~std::uint64_t{0} : ((std::uint64_t{1} << have) - 1) << (64 - have));
        return have == 0 ? 0 : readBits(s, p, have) << (64 - have);
    };
    std::uint64_t va = 0, vb = 0;
    const std::uint64_t x = read(a, pos, n, va) ^ read(b, pos, n, vb);
    const std::uint64_t mask = n == 64 ? ~std::uint64_t{0} : ~(~std::uint64_t{0} >> n);
    return ((x & va & vb) | (va ^ vb)) & mask;
}

BitPos longest(const BitSource& a, const BitSource& b) { return std::max(a.bitSize(), b.bitSize()); }

} // namespace

std::shared_ptr<const BitSource> sliceSource(std::shared_ptr<const BitSource> base, BitPos start) {
    if (start == 0 || !base) {
        return base;
    }
    if (start % 8 == 0) {
        return std::make_shared<ByteSliceSource>(std::move(base), start / 8);
    }
    BitWriter writer;
    const BitPos size = base->bitSize();
    for (BitPos p = start; p < size;) {
        const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, size - p));
        writer.writeBits(readBits(*base, p, n), n);
        p += n;
    }
    return writer.finish(base->displayName());
}

void differenceRuns(const BitSource& a, const BitSource& b, BitPos from, BitPos to, std::vector<DiffRun>& out) {
    to = std::min(to, longest(a, b));
    bool inRun = false;
    BitPos runStart = 0;
    for (BitPos p = from; p < to;) {
        const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, to - p));
        const std::uint64_t x = diffWord(a, b, p, n);
        unsigned i = 0;
        while (i < n) {
            const std::uint64_t rest = (inRun ? ~x : x) << i;
            const unsigned k = rest ? static_cast<unsigned>(std::countl_zero(rest)) : 64;
            if (i + k >= n) {
                break;
            }
            if (inRun) {
                out.push_back({runStart, p + i + k - runStart});
            } else {
                runStart = p + i + k;
            }
            inRun = !inRun;
            i += k;
        }
        p += n;
    }
    if (inRun) {
        out.push_back({runStart, to - runStart});
    }
}

std::optional<BitPos> nextDifference(const BitSource& a, const BitSource& b, BitPos from) {
    const BitPos end = longest(a, b);
    for (BitPos p = from; p < end;) {
        const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, end - p));
        if (const std::uint64_t x = diffWord(a, b, p, n)) {
            return p + static_cast<unsigned>(std::countl_zero(x));
        }
        p += n;
    }
    return std::nullopt;
}

std::optional<BitPos> previousDifference(const BitSource& a, const BitSource& b, BitPos before) {
    before = std::min(before, longest(a, b));
    while (before > 0) {
        const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, before));
        const BitPos p = before - n;
        if (const std::uint64_t x = diffWord(a, b, p, n)) {
            // Last set bit among the first n (MSB-first) bits.
            return p + 63 - static_cast<unsigned>(std::countr_zero(x));
        }
        before = p;
    }
    return std::nullopt;
}

BitPos differenceRunStart(const BitSource& a, const BitSource& b, BitPos pos) {
    while (pos > 0) {
        const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, pos));
        const BitPos p = pos - n;
        const std::uint64_t same = ~diffWord(a, b, p, n) & (n == 64 ? ~std::uint64_t{0} : ~(~std::uint64_t{0} >> n));
        if (same) {
            return p + 64 - static_cast<unsigned>(std::countr_zero(same));
        }
        pos = p;
    }
    return 0;
}

BitPos differenceRunEnd(const BitSource& a, const BitSource& b, BitPos pos) {
    const BitPos end = longest(a, b);
    while (pos < end) {
        const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, end - pos));
        const std::uint64_t same = ~diffWord(a, b, pos, n) & (n == 64 ? ~std::uint64_t{0} : ~(~std::uint64_t{0} >> n));
        if (same) {
            return pos + static_cast<unsigned>(std::countl_zero(same));
        }
        pos += n;
    }
    return end;
}

std::uint64_t countDifferences(const BitSource& a, const BitSource& b) {
    const BitPos end = longest(a, b);
    std::uint64_t count = 0;
    for (BitPos p = 0; p < end;) {
        const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, end - p));
        count += static_cast<std::uint64_t>(std::popcount(diffWord(a, b, p, n)));
        p += n;
    }
    return count;
}

} // namespace bd
