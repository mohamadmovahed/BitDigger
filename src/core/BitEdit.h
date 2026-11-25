// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"
#include "core/Compare.h"

#include <cstdint>
#include <string>
#include <vector>

namespace bd {

/// A packed bit string, MSB-first.
struct Bits {
    std::vector<std::uint8_t> bytes;
    std::uint64_t size = 0;

    static Bits read(const BitSource& src, BitPos pos, std::uint64_t count);
    /// `count` copies of `bit`.
    static Bits filled(bool bit, std::uint64_t count);
    /// `pattern` repeated (and cut) to `count` bits.
    static Bits repeated(const Bits& pattern, std::uint64_t count);

    void append(std::uint64_t value, unsigned count);
    void appendBit(bool bit) { append(bit ? 1 : 0, 1); }
    bool at(std::uint64_t i) const { return (bytes[i >> 3] >> (7 - (i & 7))) & 1u; }
    std::uint64_t word(std::uint64_t pos, unsigned count) const { return readBits(bytes.data(), bytes.size(), pos, count); }
    Bits inverted() const;
    bool operator==(const Bits&) const;
};

/// One change: `removed` bits at `pos` are replaced with `inserted`. Same sizes overwrite; an empty `inserted`
/// deletes and an empty `removed` inserts.
struct BitEdit {
    BitPos pos = 0;
    std::uint64_t removeBits = 0; ///< filled in by EditableSource::apply
    Bits inserted;
    Bits removed;                 ///< filled in by EditableSource::apply (for undo)
};

/// Bit data held in memory that can be changed, with undo and redo. Made as a copy of another source, which is
/// never changed. Each apply() is one undo step made of one or more edits (applied in order).
class EditableSource final : public BitSource {
public:
    static constexpr std::uint64_t kMaxBytes = std::uint64_t{512} << 20;
    /// Undo history kept, in bytes of saved bits; older steps are dropped beyond it.
    static constexpr std::uint64_t kHistoryBytes = std::uint64_t{512} << 20;

    /// Copies `from` (with its byteMap applied). Check the size against kMaxBytes first.
    EditableSource(const BitSource& from, std::string name);

    std::uint64_t byteSize() const override { return m_bytes.size(); }
    std::uint64_t bitSize() const override { return m_bits; }
    const std::uint8_t* data() const override { return m_bytes.empty() ? nullptr : m_bytes.data(); }
    std::string displayName() const override { return m_name; }

    /// Applies the edits as one undo step. Positions are in the data as it is when that edit is applied, so
    /// delete several ranges from the last to the first. Edits reaching past the end are clipped.
    void apply(std::string label, std::vector<BitEdit> edits);

    bool canUndo() const { return !m_undo.empty(); }
    bool canRedo() const { return !m_redo.empty(); }
    const std::string& undoLabel() const;
    const std::string& redoLabel() const;
    /// Undo / redo one step; returns the position of its first edit (to show it).
    BitPos undo();
    BitPos redo();
    std::size_t undoSteps() const { return m_undo.size(); }

    /// Ranges changed or inserted since the copy was made (current positions), for highlighting.
    const std::vector<DiffRun>& editedRanges() const { return m_edited; }
    /// Positions where bits were deleted (current positions), for a marker.
    const std::vector<BitPos>& deletionPoints() const { return m_deleted; }
    /// Increases with every change (edit, undo, redo).
    std::uint64_t revision() const { return m_revision; }

    /// Applies a byte translation (bit order / inversion) to the data; drops the undo history.
    void applyByteMap(const std::uint8_t* map);

private:
    struct Step {
        std::string label;
        std::vector<BitEdit> edits;
        std::vector<DiffRun> editedBefore, editedAfter;
        std::vector<BitPos> deletedBefore, deletedAfter;
        std::uint64_t bytes = 0;
    };
    void replace(BitPos pos, std::uint64_t removeBits, const Bits& inserted);
    void track(BitPos pos, std::uint64_t removeBits, std::uint64_t insertBits);
    void trimHistory();

    std::vector<std::uint8_t> m_bytes;
    std::uint64_t m_bits = 0;
    std::string m_name;
    std::vector<Step> m_undo, m_redo;
    std::vector<DiffRun> m_edited;
    std::vector<BitPos> m_deleted;
    std::uint64_t m_revision = 0;
};

/// Merges selected ranges (any order, may overlap) into sorted, disjoint ranges.
std::vector<DiffRun> mergeRanges(std::vector<DiffRun> ranges);

/// Edits for common operations on sorted, disjoint ranges.
std::vector<BitEdit> invertEdits(const BitSource& src, const std::vector<DiffRun>& ranges);
std::vector<BitEdit> fillEdits(const std::vector<DiffRun>& ranges, bool bit);
std::vector<BitEdit> deleteEdits(const std::vector<DiffRun>& ranges); ///< last range first

/// Parses bits typed as binary ("0101 1100") or hex ("0x5C", "h5C" or with a hex digit). Spaces and '_' are
/// ignored. Returns false on anything else.
bool parseBits(const std::string& text, Bits& out, bool hex);

} // namespace bd
