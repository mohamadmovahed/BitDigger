// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Search.h"

#include "core/DisplayFormat.h"

#include <algorithm>
#include <bit>
#include <cctype>

namespace bd {

namespace {

void setError(std::string* error, std::string message) {
    if (error) {
        *error = std::move(message);
    }
}

void appendBits(BitPattern& p, unsigned value, unsigned careMask, unsigned bits) {
    for (unsigned i = 0; i < bits; ++i) {
        const unsigned shift = bits - 1 - i;
        p.value.push_back(static_cast<std::uint8_t>((value >> shift) & 1u));
        p.care.push_back(static_cast<std::uint8_t>((careMask >> shift) & 1u));
    }
}

std::uint8_t reverse8(std::uint8_t b) {
    b = static_cast<std::uint8_t>((b & 0xF0) >> 4 | (b & 0x0F) << 4);
    b = static_cast<std::uint8_t>((b & 0xCC) >> 2 | (b & 0x33) << 2);
    b = static_cast<std::uint8_t>((b & 0xAA) >> 1 | (b & 0x55) << 1);
    return b;
}

constexpr std::size_t kMaxPatternBits = 1u << 16;

} // namespace

std::optional<BitPattern> parseBinaryPattern(std::string_view text, std::string* error) {
    BitPattern p;
    for (char c : text) {
        switch (c) {
        case '0':
        case '1':
            appendBits(p, static_cast<unsigned>(c - '0'), 1, 1);
            break;
        case 'x':
        case 'X':
        case '?':
            appendBits(p, 0, 0, 1);
            break;
        case ' ':
        case '_':
        case '.':
        case '\t':
            break;
        default:
            setError(error, std::string("Unexpected character '") + c + "' (use 0, 1 and x for don't care)");
            return std::nullopt;
        }
    }
    if (p.size() == 0) {
        setError(error, "Enter at least one bit");
        return std::nullopt;
    }
    return p;
}

std::optional<BitPattern> parseHexPattern(std::string_view text, std::string* error) {
    if (text.size() >= 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        text.remove_prefix(2);
    }
    BitPattern p;
    for (char c : text) {
        if (std::isxdigit(static_cast<unsigned char>(c))) {
            const unsigned v = static_cast<unsigned>(std::isdigit(static_cast<unsigned char>(c))
                                                         ? c - '0'
                                                         : std::toupper(static_cast<unsigned char>(c)) - 'A' + 10);
            appendBits(p, v, 0xF, 4);
        } else if (c == '?' || c == 'x' || c == 'X') {
            appendBits(p, 0, 0, 4);
        } else if (c != ' ' && c != '_' && c != ':' && c != '\t') {
            setError(error, std::string("Unexpected character '") + c + "' (use hex digits and ? for don't care)");
            return std::nullopt;
        }
    }
    if (p.size() == 0) {
        setError(error, "Enter at least one hex digit");
        return std::nullopt;
    }
    return p;
}

std::optional<BitPattern> textPattern(std::string_view text, TextEncoding encoding, bool caseInsensitive,
                                      bool lsbFirst, std::string* error) {
    BitPattern p;
    auto addByte = [&](unsigned value, unsigned care) {
        if (lsbFirst) {
            value = reverse8(static_cast<std::uint8_t>(value));
            care = reverse8(static_cast<std::uint8_t>(care));
        }
        appendBits(p, value, care, 8);
    };
    for (char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        if (c >= 0x80) {
            setError(error, "Only ASCII characters are supported");
            return std::nullopt;
        }
        unsigned care = 0xFF;
        if (caseInsensitive && std::isalpha(c)) {
            care &= ~0x20u; // upper and lower case differ only in bit 5
        }
        switch (encoding) {
        case TextEncoding::Ascii8:
            addByte(c, care);
            break;
        case TextEncoding::Utf16LE:
            addByte(c, care);
            addByte(0, 0xFF);
            break;
        case TextEncoding::Utf16BE:
            addByte(0, 0xFF);
            addByte(c, care);
            break;
        }
    }
    if (p.size() == 0) {
        setError(error, "Enter some text");
        return std::nullopt;
    }
    return p;
}

std::optional<BitPattern> bcdPattern(std::string_view digits, const BcdOptions& bcd, std::string* error) {
    const BcdTable table = makeBcdTable(bcd);
    // nibble value for each digit character; -1 = don't care
    std::vector<int> nibbles;
    for (char c : digits) {
        if (c == ' ' || c == '_' || c == '-') {
            continue;
        }
        if (c == '?') {
            nibbles.push_back(-1);
            continue;
        }
        const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        int found = -1;
        for (int n = 0; n < 16; ++n) {
            if (table.flags[static_cast<std::size_t>(n)] != UnitInvalid && table.chars[static_cast<std::size_t>(n)] == up) {
                found = n;
                break;
            }
        }
        if (found < 0) {
            setError(error, std::string("'") + c + "' is not a digit in this BCD code");
            return std::nullopt;
        }
        nibbles.push_back(found);
    }
    if (nibbles.empty()) {
        setError(error, "Enter some digits");
        return std::nullopt;
    }
    BitPattern p;
    auto addNibble = [&](int n) { appendBits(p, n < 0 ? 0u : static_cast<unsigned>(n), n < 0 ? 0u : 0xFu, 4); };
    if (!bcd.swapNibbles) {
        for (int n : nibbles) {
            addNibble(n);
        }
    } else {
        for (std::size_t i = 0; i < nibbles.size(); i += 2) {
            const int shownFirst = nibbles[i];
            const int shownSecond = i + 1 < nibbles.size() ? nibbles[i + 1] : -1;
            addNibble(shownSecond); // stored first in bit order
            addNibble(shownFirst);
        }
    }
    return p;
}

std::string bitsText(const BitSource& src, BitPos pos, std::uint64_t bits, std::size_t maxChars) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string s;
    if (pos >= src.bitSize()) {
        return s;
    }
    bits = std::min(bits, src.bitSize() - pos);
    if (bits % 4 == 0) {
        for (std::uint64_t i = 0; i < bits / 4 && s.size() < maxChars; ++i) {
            s += kHex[readBits(src, pos + i * 4, 4)];
        }
    } else {
        for (std::uint64_t i = 0; i < bits && s.size() < maxChars; ++i) {
            s += readBit(src, pos + i) ? '1' : '0';
        }
    }
    if (s.size() >= maxChars) {
        s += "…";
    }
    return s;
}

JobResult searchPattern(const BitSource& src, const PatternSearchOptions& options, ResultStore& store,
                        JobControl& control) {
    const BitPattern& pat = options.pattern;
    const std::uint64_t L = pat.size();
    JobResult result;
    if (L == 0 || L > kMaxPatternBits) {
        result.error = L == 0 ? "Empty pattern" : "Pattern too long";
        return result;
    }
    const std::uint64_t total = src.bitSize();
    const BitPos rangeBegin = std::min(options.range.begin, total);
    const BitPos rangeEnd = std::min(options.range.end, total);
    if (rangeEnd < rangeBegin + L) {
        control.setTotal(0);
        return result;
    }
    const BitPos lastStart = rangeEnd - L; // inclusive

    // Pattern as 64-bit pieces: the first (prefix) filters, the rest verify.
    struct Piece {
        unsigned offset;
        unsigned bits;
        std::uint64_t value;
        std::uint64_t care;
    };
    std::vector<Piece> pieces;
    for (std::uint64_t off = 0; off < L; off += 64) {
        Piece pc{static_cast<unsigned>(off), static_cast<unsigned>(std::min<std::uint64_t>(64, L - off)), 0, 0};
        for (unsigned i = 0; i < pc.bits; ++i) {
            pc.value = (pc.value << 1) | pat.value[off + i];
            pc.care = (pc.care << 1) | pat.care[off + i];
        }
        pc.value &= pc.care;
        pieces.push_back(pc);
    }
    const Piece first = pieces.front();
    const unsigned maxErrors = options.maxErrors;
    const unsigned step = options.alignment == Alignment::AnyBit ? 1 : options.alignment == Alignment::Nibble ? 4 : 8;

    const std::uint8_t* data = src.data();
    const std::uint8_t* map = src.byteMap();
    const std::uint64_t bytes = src.byteSize();
    auto window = [&](BitPos p) -> std::uint64_t { // 64 bits from p, zero padded at the end
        const std::uint64_t avail = total - p;
        if (avail >= 64) {
            return readBits(data, bytes, p, 64, map);
        }
        return readBits(data, bytes, p, static_cast<unsigned>(avail), map) << (64 - avail);
    };
    // Errors of the full pattern at p, comparing with the pattern or its inverse; stops early above maxErrors.
    auto errorsAt = [&](BitPos p, std::uint64_t prefix, bool inverted) -> unsigned {
        const std::uint64_t firstBits = inverted ? ~prefix : prefix;
        unsigned e = static_cast<unsigned>(std::popcount((firstBits & first.care) ^ first.value));
        for (std::size_t i = 1; i < pieces.size() && e <= maxErrors; ++i) {
            const Piece& pc = pieces[i];
            std::uint64_t v = readBits(data, bytes, p + pc.offset, pc.bits, map);
            if (inverted) {
                v = ~v;
            }
            e += static_cast<unsigned>(std::popcount((v & pc.care) ^ pc.value));
        }
        return e;
    };

    auto byteAt = [&](std::uint64_t i) -> std::uint64_t {
        if (i >= bytes) {
            return 0;
        }
        return map ? map[data[i]] : data[i];
    };
    const unsigned prefixShift = 64 - first.bits;
    const bool singlePiece = pieces.size() == 1;

    // Test one position given the 64 bits starting there.
    const bool exact = maxErrors == 0;
    auto test = [&](BitPos pos, std::uint64_t win, std::vector<Hit>& out) {
        const std::uint64_t prefix = win >> prefixShift;
        // Exact search (the common case): a masked compare instead of a bit count.
        if (exact && singlePiece) {
            const bool normal = (prefix & first.care) == first.value;
            const bool inv = !normal && options.alsoInverted && (~prefix & first.care) == first.value;
            if (normal || inv) {
                out.push_back(Hit{pos, static_cast<std::uint32_t>(L), 0, HitPattern,
                                  static_cast<std::uint8_t>(inv ? HitInverted : 0)});
            }
            return;
        }
        if (exact && (prefix & first.care) != first.value &&
            !(options.alsoInverted && (~prefix & first.care) == first.value)) {
            return; // the prefix already rules this position out
        }
        unsigned e = static_cast<unsigned>(std::popcount((prefix & first.care) ^ first.value));
        bool inverted = false;
        if (e > maxErrors || !singlePiece) {
            e = e > maxErrors ? maxErrors + 1 : errorsAt(pos, prefix, false);
            if (e > maxErrors && options.alsoInverted) {
                const unsigned ei = errorsAt(pos, prefix, true);
                if (ei <= maxErrors) {
                    e = ei;
                    inverted = true;
                }
            }
            if (e > maxErrors) {
                return;
            }
        }
        Hit h;
        h.pos = pos;
        h.bits = static_cast<std::uint32_t>(L);
        h.count = static_cast<std::uint16_t>(e);
        h.kind = HitPattern;
        h.flags = inverted ? HitInverted : 0;
        out.push_back(h);
    };

    ChunkWork work = [&](std::uint64_t a, std::uint64_t b, std::vector<Hit>& out) {
        const BitPos stop = std::min<BitPos>(b, lastStart + 1);
        if (step == 1 && exact && singlePiece) {
            // Hot loop for the common case: exact match of up to 64 bits at every bit position.
            const std::uint64_t care = first.care;
            const std::uint64_t value = first.value;
            const bool inv = options.alsoInverted;
            const unsigned ps = prefixShift;
            const auto bits = static_cast<std::uint32_t>(L);
            std::uint64_t i = a >> 3;
            std::uint64_t hi = window(i * 8);
            const std::uint64_t lastByte = (stop - 1) >> 3;
            for (; i <= lastByte; ++i) {
                const std::uint64_t next = byteAt(i + 8);
                std::uint32_t found = 0; // bit s set: match at shift s; bit s+8: inverted match
                for (unsigned sft = 0; sft < 8; ++sft) {
                    const std::uint64_t win = sft ? (hi << sft) | (next >> (8 - sft)) : hi;
                    const std::uint64_t prefix = win >> ps;
                    found |= static_cast<std::uint32_t>((prefix & care) == value) << sft;
                    found |= static_cast<std::uint32_t>(inv && (~prefix & care) == value) << (sft + 8);
                }
                if (found) [[unlikely]] {
                    for (unsigned sft = 0; sft < 8; ++sft) {
                        const BitPos pos = i * 8 + sft;
                        const bool normal = found >> sft & 1u;
                        const bool inverted = !normal && (found >> (sft + 8) & 1u);
                        if ((normal || inverted) && pos >= a && pos < stop) {
                            out.push_back(Hit{pos, bits, 0, HitPattern,
                                              static_cast<std::uint8_t>(inverted ? HitInverted : 0)});
                        }
                    }
                }
                hi = (hi << 8) | next;
                if ((i & 0xFFFFF) == 0 && control.cancelled()) {
                    return;
                }
            }
            return;
        }
        if (step == 1) {
            // Every bit position: walk byte by byte, testing the 8 shifts of a 64-bit window.
            std::uint64_t i = a >> 3;
            std::uint64_t hi = window(i * 8);
            std::uint64_t next = byteAt(i + 8);
            for (; i * 8 < stop; ++i) {
                for (unsigned sft = 0; sft < 8; ++sft) {
                    const BitPos pos = i * 8 + sft;
                    if (pos < a) {
                        continue;
                    }
                    if (pos >= stop) {
                        break;
                    }
                    test(pos, sft ? (hi << sft) | (next >> (8 - sft)) : hi, out);
                }
                hi = (hi << 8) | next;
                next = byteAt(i + 9);
                if ((i & 0xFFFFF) == 0 && control.cancelled()) {
                    return;
                }
            }
            return;
        }
        std::uint64_t n = 0;
        for (BitPos pos = (a + step - 1) / step * step; pos < stop; pos += step) {
            test(pos, window(pos), out);
            if ((++n & 0xFFFFF) == 0 && control.cancelled()) {
                return;
            }
        }
    };
    return runChunked(rangeBegin, lastStart + 1, options.chunkBits, work, store, options.maxHits, control);
}

} // namespace bd
