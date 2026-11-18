// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Bcd.h"
#include "core/Job.h"

#include <optional>
#include <string>
#include <string_view>

namespace bd {

/// Where a match may start.
enum class Alignment {
    Byte,   ///< at byte boundaries only (fast)
    Nibble, ///< at 4-bit boundaries
    AnyBit  ///< at every bit position
};

/// Range of bits to search. `end` is clipped to the source size.
struct BitRange {
    BitPos begin = 0;
    BitPos end = ~BitPos{0};
};

// ---- string finder -------------------------------------------------------------------------------

enum class TextEncoding { Ascii8, Utf16LE, Utf16BE };

/// Finds runs of readable ASCII and/or valid BCD, like the Unix `strings` tool but at bit level.
struct StringFinderOptions {
    bool findAscii = true;
    bool findBcd = false;
    unsigned minAscii = 4; ///< minimum characters
    unsigned minBcd = 6;   ///< minimum digits

    TextEncoding encoding = TextEncoding::Ascii8;
    bool lsbFirst = false;        ///< ASCII: bits of each character are least-significant first
    bool allowWhitespace = false; ///< ASCII: also accept TAB, CR, LF

    BcdOptions bcd;               ///< code, TBCD nibble order
    bool allowBcdTerminator = true; ///< a filler (F) or sign (C/D) nibble may end a BCD run (needs bcd.fillerF/signCD)

    Alignment alignment = Alignment::Byte;
    BitRange range;
    std::uint64_t maxHits = 10'000'000;
    std::uint64_t chunkBits = std::uint64_t{1} << 29; ///< work unit per thread (64 MiB)
};

JobResult findStrings(const BitSource& src, const StringFinderOptions& options, ResultStore& store,
                      JobControl& control);

/// Decoded text of a string-finder hit (at most `maxChars` characters).
std::string stringHitText(const BitSource& src, const Hit& hit, const StringFinderOptions& options,
                          std::size_t maxChars = 256);

// ---- pattern search ------------------------------------------------------------------------------

/// A bit pattern with don't-care bits. Bits are MSB-first: bit i of the pattern is value[i].
struct BitPattern {
    std::vector<std::uint8_t> value; ///< 0/1 per bit
    std::vector<std::uint8_t> care;  ///< 1 = must match, 0 = don't care

    std::size_t size() const { return value.size(); }
};

/// "0111 1110 xx01": 0/1, x or ? for don't care; spaces, '_' and '.' ignored.
std::optional<BitPattern> parseBinaryPattern(std::string_view text, std::string* error = nullptr);
/// "1A CF ?? 1D": hex digits, ? for a don't-care nibble; spaces ignored; optional 0x prefix.
std::optional<BitPattern> parseHexPattern(std::string_view text, std::string* error = nullptr);
/// Text as 8-bit ASCII or UTF-16. Case-insensitive ignores the case bit (0x20) of letters.
std::optional<BitPattern> textPattern(std::string_view text, TextEncoding encoding, bool caseInsensitive,
                                      bool lsbFirst, std::string* error = nullptr);
/// Digit string encoded with `bcd` (code and TBCD order). '?' is a don't-care digit; F/C/D allowed when the
/// code leaves them free. With TBCD and an odd number of digits the final high nibble is don't care.
std::optional<BitPattern> bcdPattern(std::string_view digits, const BcdOptions& bcd, std::string* error = nullptr);

struct PatternSearchOptions {
    BitPattern pattern;
    Alignment alignment = Alignment::AnyBit;
    unsigned maxErrors = 0;     ///< allowed mismatching bits (Hamming distance)
    bool alsoInverted = false;  ///< also report matches of the inverted pattern
    BitRange range;
    std::uint64_t maxHits = 10'000'000;
    std::uint64_t chunkBits = std::uint64_t{1} << 29;
};

JobResult searchPattern(const BitSource& src, const PatternSearchOptions& options, ResultStore& store,
                        JobControl& control);

/// The bits of a hit as text: hex when the length is a multiple of 4 (and starts aligned), else binary.
std::string bitsText(const BitSource& src, BitPos pos, std::uint64_t bits, std::size_t maxChars = 128);

} // namespace bd
