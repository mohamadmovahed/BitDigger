// SPDX-License-Identifier: GPL-3.0-or-later
// Structure templates: a small language that describes the layout of a frame (row) and decodes every row
// into named fields.
//
//   # CCSDS TM transfer frame primary header
//   u2      version == 0          # unsigned, 2 bits; "== value" flags rows where it differs
//   u10     scid
//   u3      vcid { 0: "real time", 7: idle }
//   bool    ocf
//   u8      mc_count
//   hex(16) status
//   if (ocf) { bytes(remaining / 8 - 4) data  hex(32) clcw } else { bytes(remaining / 8) data }
//
// Types: uN / sN (N = 1..64 bits, big endian, signed two's complement), le16 / le32 / le64 and sle16 /
// sle32 / sle64 (little-endian bytes), bool, bits(N) (binary), hex(N) (N bits shown in hex), bytes(N),
// ascii(N) (N bytes), bcd(N) / tbcd(N) (N digits), skip(N) (N bits), align(N) (to a multiple of N bits from
// the row start). Sizes are expressions: numbers (12, 0x1F), earlier field names, `remaining` (bits left in
// the row), `pos` (bits used so far), + - * / % & | ^ << >> == != < <= > >= && || ! ( ).
// Blocks: if (expr) { ... } else { ... }, repeat (expr) { ... } (fields get [i] suffixes).
// Comments start with #. Statements are separated by new lines or spaces.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace bd {

struct TemplateField {
    std::string name;
    std::uint64_t offset = 0; ///< bits from the row start
    std::uint64_t length = 0;
    std::string value;        ///< text shown for the field
    bool problem = false;     ///< expected value differs, or the field runs past the row
};

class StructureTemplate {
public:
    /// Parses the template. Returns false with a message "line N: ..." on error.
    bool parse(const std::string& text, std::string* error);

    /// Decodes one row. `readBits(offset, count)` returns `count` (<= 64) bits from the row start, MSB first.
    std::vector<TemplateField> decode(std::uint64_t rowBits,
                                      const std::function<std::uint64_t(std::uint64_t, unsigned)>& readBits) const;

    bool empty() const { return m_statements.empty(); }

    struct Expr;
    struct Statement;

private:
    std::vector<std::shared_ptr<Statement>> m_statements;
};

} // namespace bd
