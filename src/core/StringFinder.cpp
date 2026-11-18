// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Search.h"

#include "core/DisplayFormat.h"

#include <algorithm>
#include <array>

namespace bd {

namespace {

std::uint8_t reverse8(std::uint8_t b) {
    b = static_cast<std::uint8_t>((b & 0xF0) >> 4 | (b & 0x0F) << 4);
    b = static_cast<std::uint8_t>((b & 0xCC) >> 2 | (b & 0x33) << 2);
    b = static_cast<std::uint8_t>((b & 0xAA) >> 1 | (b & 0x55) << 1);
    return b;
}

/// Reads up to 16 bits quickly (at most 3 bytes), applying the source's byte map.
class FastReader {
public:
    explicit FastReader(const BitSource& src) : m_data(src.data()), m_map(src.byteMap()), m_size(src.byteSize()) {}

    std::uint32_t read(BitPos pos, unsigned bits) const {
        const std::uint64_t byte = pos >> 3;
        const unsigned shift = static_cast<unsigned>(pos & 7);
        std::uint32_t w = static_cast<std::uint32_t>(at(byte)) << 16;
        if (shift + bits > 8) {
            w |= static_cast<std::uint32_t>(at(byte + 1)) << 8;
            if (shift + bits > 16) {
                w |= at(byte + 2);
            }
        }
        return (w << shift >> (24 - bits)) & ((1u << bits) - 1u);
    }

private:
    std::uint8_t at(std::uint64_t i) const {
        if (i >= m_size) {
            return 0;
        }
        return m_map ? m_map[m_data[i]] : m_data[i];
    }

    const std::uint8_t* m_data;
    const std::uint8_t* m_map;
    std::uint64_t m_size;
};

enum class UnitClass : std::uint8_t { Invalid, Valid, Terminal };

/// Classification of one unit: whether it continues a run, and how many characters/digits it adds.
struct Unit {
    UnitClass cls = UnitClass::Invalid;
    std::uint8_t count = 0;
};

/// One kind of string: unit size and a lookup table from unit value to classification.
struct Scanner {
    std::uint8_t kind = HitAscii;
    unsigned unitBits = 8;
    unsigned minCount = 4;
    bool trimToByte = false; ///< packed BCD with byte alignment: runs must start on a byte boundary
    std::vector<Unit> table; ///< indexed by unit value (2^unitBits entries)
    std::vector<unsigned> phases;
};

std::array<bool, 128> asciiTable(bool whitespace) {
    std::array<bool, 128> t{};
    for (int c = 0x20; c <= 0x7E; ++c) {
        t[static_cast<std::size_t>(c)] = true;
    }
    if (whitespace) {
        t['\t'] = t['\r'] = t['\n'] = true;
    }
    return t;
}

std::vector<unsigned> phasesFor(unsigned step, Alignment alignment) {
    std::vector<unsigned> phases;
    const unsigned grid = alignment == Alignment::Byte ? 8 : alignment == Alignment::Nibble ? 4 : 1;
    for (unsigned p = 0; p < step; p += std::min(grid, step)) {
        phases.push_back(p);
    }
    return phases;
}

Scanner asciiScanner(const StringFinderOptions& o) {
    Scanner s;
    s.kind = HitAscii;
    s.minCount = std::max(1u, o.minAscii);
    const auto printable = asciiTable(o.allowWhitespace);
    if (o.encoding == TextEncoding::Ascii8) {
        s.unitBits = 8;
        s.table.resize(256);
        for (unsigned v = 0; v < 256; ++v) {
            const std::uint8_t c = o.lsbFirst ? reverse8(static_cast<std::uint8_t>(v)) : static_cast<std::uint8_t>(v);
            if (c < 128 && printable[c]) {
                s.table[v] = {UnitClass::Valid, 1};
            }
        }
    } else {
        s.unitBits = 16;
        s.table.resize(65536);
        for (unsigned v = 0; v < 65536; ++v) {
            std::uint8_t b0 = static_cast<std::uint8_t>(v >> 8);
            std::uint8_t b1 = static_cast<std::uint8_t>(v & 0xFF);
            if (o.lsbFirst) {
                b0 = reverse8(b0);
                b1 = reverse8(b1);
            }
            const unsigned code = o.encoding == TextEncoding::Utf16BE ? (b0 << 8 | b1) : (b1 << 8 | b0);
            if (code < 128 && printable[code]) {
                s.table[v] = {UnitClass::Valid, 1};
            }
        }
    }
    s.phases = phasesFor(s.unitBits, o.alignment);
    return s;
}

Scanner bcdScanner(const StringFinderOptions& o) {
    Scanner s;
    s.kind = HitBcd;
    s.minCount = std::max(1u, o.minBcd);
    const BcdTable t = makeBcdTable(o.bcd);
    auto isDigit = [&](unsigned n) { return t.flags[n] == UnitNormal; };
    auto isTerm = [&](unsigned n) { return o.allowBcdTerminator && t.flags[n] == UnitSpecial; };
    if (o.bcd.swapNibbles) {
        // TBCD: one unit is a byte; the second nibble in bit order is shown first.
        s.unitBits = 8;
        s.table.resize(256);
        for (unsigned v = 0; v < 256; ++v) {
            const unsigned first = v >> 4;  // shown second
            const unsigned second = v & 15; // shown first
            if (isDigit(first) && isDigit(second)) {
                s.table[v] = {UnitClass::Valid, 2};
            } else if (isDigit(second) && isTerm(first)) {
                s.table[v] = {UnitClass::Terminal, 1}; // odd digit count padded with F
            }
        }
    } else {
        s.unitBits = 4;
        s.table.resize(16);
        for (unsigned v = 0; v < 16; ++v) {
            if (isDigit(v)) {
                s.table[v] = {UnitClass::Valid, 1};
            } else if (isTerm(v)) {
                s.table[v] = {UnitClass::Terminal, 0};
            }
        }
        s.trimToByte = o.alignment == Alignment::Byte;
    }
    s.phases = phasesFor(s.unitBits, s.trimToByte ? Alignment::Nibble : o.alignment);
    return s;
}

/// Scans one phase of one scanner for runs that start in [a, b), within [rangeBegin, rangeEnd).
void scanPhase(const FastReader& r, const Scanner& s, unsigned phase, BitPos a, BitPos b, BitPos rangeBegin,
               BitPos rangeEnd, std::vector<Hit>& out) {
    const unsigned step = s.unitBits;
    auto classify = [&](BitPos pos) { return s.table[r.read(pos, step)]; };
    auto alignUp = [&](BitPos pos) {
        // smallest p >= pos with p % step == phase
        const BitPos base = pos - pos % step + phase;
        return base >= pos ? base : base + step;
    };

    BitPos pos = alignUp(std::max(a, rangeBegin));
    // Inside a run that started in an earlier chunk? Skip it: that chunk reports it.
    // pos - step lies before this chunk (pos is the first aligned position >= a).
    if (pos >= rangeBegin + step && pos <= rangeEnd) {
        if (classify(pos - step).cls == UnitClass::Valid) {
            while (pos + step <= rangeEnd) {
                const Unit u = classify(pos);
                pos += step;
                if (u.cls != UnitClass::Valid) {
                    if (u.cls == UnitClass::Invalid) {
                        pos -= step; // re-examine as a possible start
                    }
                    break;
                }
            }
        }
    }

    while (pos < b && pos + step <= rangeEnd) {
        Unit u = classify(pos);
        if (u.cls != UnitClass::Valid && !(u.cls == UnitClass::Terminal && u.count > 0)) {
            pos += step;
            continue;
        }
        const BitPos start = pos;
        std::uint64_t count = 0;
        while (pos + step <= rangeEnd) {
            u = classify(pos);
            if (u.cls == UnitClass::Invalid) {
                break;
            }
            count += u.count;
            pos += step;
            if (u.cls == UnitClass::Terminal) {
                break;
            }
        }
        BitPos hitStart = start;
        if (s.trimToByte && hitStart % 8 != 0) {
            hitStart += 4; // drop the first digit so the run starts on a byte
            count = count > 0 ? count - 1 : 0;
        }
        if (count >= s.minCount && pos > hitStart) {
            Hit h;
            h.pos = hitStart;
            h.bits = static_cast<std::uint32_t>(std::min<BitPos>(pos - hitStart, 0xFFFFFFFFu));
            h.count = static_cast<std::uint16_t>(std::min<std::uint64_t>(count, 0xFFFF));
            h.kind = s.kind;
            out.push_back(h);
        }
    }
}

} // namespace

JobResult findStrings(const BitSource& src, const StringFinderOptions& options, ResultStore& store,
                      JobControl& control) {
    std::vector<Scanner> scanners;
    if (options.findAscii) {
        scanners.push_back(asciiScanner(options));
    }
    if (options.findBcd) {
        scanners.push_back(bcdScanner(options));
    }
    const BitPos rangeBegin = std::min(options.range.begin, src.bitSize());
    const BitPos rangeEnd = std::min(options.range.end, src.bitSize());
    if (scanners.empty()) {
        return {};
    }
    const FastReader reader(src);

    ChunkWork work = [&](std::uint64_t a, std::uint64_t b, std::vector<Hit>& out) {
        for (const Scanner& s : scanners) {
            for (unsigned phase : s.phases) {
                if (control.cancelled()) {
                    return;
                }
                scanPhase(reader, s, phase, a, b, rangeBegin, rangeEnd, out);
            }
        }
        std::stable_sort(out.begin(), out.end(), [](const Hit& x, const Hit& y) { return x.pos < y.pos; });
    };
    return runChunked(rangeBegin, rangeEnd, options.chunkBits, work, store, options.maxHits, control);
}

std::string stringHitText(const BitSource& src, const Hit& hit, const StringFinderOptions& options,
                          std::size_t maxChars) {
    const FastReader r(src);
    std::string text;
    if (hit.kind == HitBcd) {
        const BcdTable t = makeBcdTable(options.bcd);
        const std::uint64_t nibbles = hit.bits / 4;
        for (std::uint64_t i = 0; i < nibbles && text.size() < maxChars; ++i) {
            text += t.chars[r.read(hit.pos + i * 4, 4)];
        }
        if (options.bcd.swapNibbles) {
            swapUnitPairs(text);
        }
        return text;
    }
    const unsigned unit = options.encoding == TextEncoding::Ascii8 ? 8 : 16;
    for (std::uint64_t i = 0; i < hit.bits / unit && text.size() < maxChars; ++i) {
        const BitPos p = hit.pos + i * unit;
        std::uint8_t b0 = static_cast<std::uint8_t>(r.read(p, 8));
        if (options.lsbFirst) {
            b0 = reverse8(b0);
        }
        unsigned code = b0;
        if (unit == 16) {
            std::uint8_t b1 = static_cast<std::uint8_t>(r.read(p + 8, 8));
            if (options.lsbFirst) {
                b1 = reverse8(b1);
            }
            code = options.encoding == TextEncoding::Utf16BE ? (b0 << 8 | b1) : (b1 << 8 | b0);
        }
        switch (code) {
        case '\t':
            text += "\\t";
            break;
        case '\r':
            text += "\\r";
            break;
        case '\n':
            text += "\\n";
            break;
        default:
            text += (code >= 0x20 && code < 0x7F) ? static_cast<char>(code) : '.';
        }
    }
    return text;
}

} // namespace bd
