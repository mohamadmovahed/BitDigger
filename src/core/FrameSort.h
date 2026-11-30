// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Field.h"
#include "core/Job.h"
#include "core/RowLayout.h"
#include "core/TempArray.h"

#include <memory>
#include <vector>

namespace bd {

/// One sort key: a field inside each frame.
struct SortKey {
    std::uint64_t offset = 0; ///< bit offset inside the frame
    std::uint64_t bits = 8;   ///< field length (the first 64 bits take part in the comparison)
    FieldType type = FieldType::Unsigned;
    bool descending = false;
    /// The most significant bit is the last (rightmost) one: the key compares bit-reversed. Unsigned only;
    /// for keys over 64 bits the last 64 bits take part.
    bool msbRight = false;
    /// When set, the key of frame f is values[f] (e.g. packet lengths) instead of bits of the frame; frames past
    /// the end of the list use their row length.
    std::shared_ptr<const std::vector<std::uint64_t>> values = nullptr;
};

struct FrameSortOptions {
    RowGeometry geometry;         ///< frames = rows of this geometry
    std::vector<SortKey> keys;    ///< 1..4 keys, most significant first
    bool uniqueKeys = false;      ///< keep only the first frame of each distinct key
    std::uint64_t memoryBudget = std::uint64_t{512} << 20; ///< bytes for in-memory runs before spilling to disk
};

/// Display order of frames: row -> frame and frame -> row. Disk-backed for very large frame counts.
class FrameOrder {
public:
    FrameOrder(std::uint64_t frames, std::uint64_t rows);

    std::uint64_t rowCount() const { return m_rows; }
    std::uint64_t frameCount() const { return m_inverse.size(); }
    std::uint64_t frameAt(std::uint64_t row) const { return m_order[row]; }
    /// Row showing `frame`. With unique keys, a dropped frame maps to the row of its key's first frame.
    std::uint64_t rowOfFrame(std::uint64_t frame) const { return m_inverse[frame]; }
    std::uint64_t distinctKeys() const { return m_distinct; }

private:
    friend JobResult sortFrames(const BitSource&, const FrameSortOptions&, std::shared_ptr<FrameOrder>&,
                                JobControl&);
    std::uint64_t m_rows;
    TempArray m_order;   ///< row -> frame (only the first m_rows entries are used)
    TempArray m_inverse; ///< frame -> row
    std::uint64_t m_distinct = 0;
};

/// Sorts the frames of `options.geometry` by the keys (stable: equal keys keep file order).
/// Uses all cores; when the keys do not fit in the memory budget, sorted runs go to temporary files and are
/// merged (external merge sort). Progress counts each frame twice (extract + merge).
JobResult sortFrames(const BitSource& src, const FrameSortOptions& options, std::shared_ptr<FrameOrder>& out,
                     JobControl& control);

} // namespace bd
