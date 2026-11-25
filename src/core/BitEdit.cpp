// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/BitEdit.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace bd {

namespace {

/// Writes the low `count` bits of `value` (1..64) at bit `pos` of `bytes`, MSB first.
void putBits(std::uint8_t* bytes, BitPos pos, std::uint64_t value, unsigned count) {
    while (count > 0) {
        const unsigned offset = static_cast<unsigned>(pos & 7);
        const unsigned n = std::min(count, 8 - offset);
        const unsigned shift = 8 - offset - n;
        const auto mask = static_cast<std::uint8_t>(((1u << n) - 1) << shift);
        const auto bitsHere = static_cast<std::uint8_t>(((value >> (count - n)) & ((1u << n) - 1)) << shift);
        std::uint8_t& b = bytes[pos >> 3];
        b = static_cast<std::uint8_t>((b & ~mask) | bitsHere);
        pos += n;
        count -= n;
    }
}

/// Copies `count` bits from `src` (at srcPos) to `dst` (at dstPos).
void copyBits(std::uint8_t* dst, BitPos dstPos, const std::uint8_t* src, std::uint64_t srcBytes, BitPos srcPos,
              std::uint64_t count) {
    if (count == 0) return;
    if ((dstPos & 7) == 0 && (srcPos & 7) == 0) {
        const std::uint64_t whole = count / 8;
        std::memmove(dst + dstPos / 8, src + srcPos / 8, whole);
        dstPos += whole * 8;
        srcPos += whole * 8;
        count -= whole * 8;
    }
    while (count > 0) {
        const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, count));
        putBits(dst, dstPos, readBits(src, srcBytes, srcPos, n), n);
        dstPos += n;
        srcPos += n;
        count -= n;
    }
}

} // namespace

// ---- Bits ----------------------------------------------------------------------------------------------

Bits Bits::read(const BitSource& src, BitPos pos, std::uint64_t count) {
    Bits b;
    count = pos < src.bitSize() ? std::min(count, src.bitSize() - pos) : 0;
    b.bytes.reserve((count + 7) / 8);
    for (std::uint64_t done = 0; done < count;) {
        const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, count - done));
        b.append(readBits(src, pos + done, n), n);
        done += n;
    }
    return b;
}

Bits Bits::filled(bool bit, std::uint64_t count) {
    Bits b;
    b.bytes.assign((count + 7) / 8, bit ? 0xFF : 0x00);
    b.size = count;
    if (bit && count % 8) b.bytes.back() = static_cast<std::uint8_t>(0xFF << (8 - count % 8));
    return b;
}

Bits Bits::repeated(const Bits& pattern, std::uint64_t count) {
    Bits b;
    if (pattern.size == 0) return b;
    b.bytes.reserve((count + 7) / 8);
    while (b.size < count) {
        const std::uint64_t take = std::min(pattern.size, count - b.size);
        for (std::uint64_t done = 0; done < take;) {
            const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, take - done));
            b.append(pattern.word(done, n), n);
            done += n;
        }
    }
    return b;
}

void Bits::append(std::uint64_t value, unsigned count) {
    if (count == 0) return;
    bytes.resize((size + count + 7) / 8, 0);
    putBits(bytes.data(), size, count == 64 ? value : value & ((std::uint64_t{1} << count) - 1), count);
    size += count;
}

Bits Bits::inverted() const {
    Bits b = *this;
    for (auto& x : b.bytes) x = static_cast<std::uint8_t>(~x);
    if (size % 8) b.bytes.back() = static_cast<std::uint8_t>(b.bytes.back() & (0xFF << (8 - size % 8)));
    return b;
}

bool Bits::operator==(const Bits& o) const {
    if (size != o.size) return false;
    for (std::uint64_t i = 0; i < size; i += 64) {
        const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, size - i));
        if (word(i, n) != o.word(i, n)) return false;
    }
    return true;
}

// ---- EditableSource ------------------------------------------------------------------------------------

EditableSource::EditableSource(const BitSource& from, std::string name) : m_name(std::move(name)) {
    m_bits = from.bitSize();
    m_bytes.resize((m_bits + 7) / 8);
    if (!m_bytes.empty()) {
        std::memcpy(m_bytes.data(), from.data(), m_bytes.size());
        if (const std::uint8_t* map = from.byteMap()) {
            for (auto& b : m_bytes) b = map[b];
        }
        if (m_bits % 8) m_bytes.back() = static_cast<std::uint8_t>(m_bytes.back() & (0xFF << (8 - m_bits % 8)));
    }
}

void EditableSource::replace(BitPos pos, std::uint64_t removeBits, const Bits& inserted) {
    if (removeBits == inserted.size) {
        copyBits(m_bytes.data(), pos, inserted.bytes.data(), inserted.bytes.size(), 0, inserted.size);
        return;
    }
    const std::uint64_t tail = m_bits - pos - removeBits;
    const std::uint64_t newBits = m_bits - removeBits + inserted.size;
    std::vector<std::uint8_t> out((newBits + 7) / 8, 0);
    copyBits(out.data(), 0, m_bytes.data(), m_bytes.size(), 0, pos);
    copyBits(out.data(), pos, inserted.bytes.data(), inserted.bytes.size(), 0, inserted.size);
    copyBits(out.data(), pos + inserted.size, m_bytes.data(), m_bytes.size(), pos + removeBits, tail);
    m_bytes = std::move(out);
    m_bits = newBits;
}

void EditableSource::track(BitPos pos, std::uint64_t removeBits, std::uint64_t insertBits) {
    const BitPos end = pos + removeBits;
    const auto delta = static_cast<long long>(insertBits) - static_cast<long long>(removeBits);
    std::vector<DiffRun> next;
    for (const DiffRun& r : m_edited) {
        const BitPos rEnd = r.start + r.length;
        if (rEnd <= pos) {
            next.push_back(r);
        } else if (r.start >= end) {
            next.push_back({static_cast<BitPos>(static_cast<long long>(r.start) + delta), r.length});
        } else { // overlaps the replaced bits: keep the parts outside them
            if (r.start < pos) next.push_back({r.start, pos - r.start});
            if (rEnd > end) next.push_back({static_cast<BitPos>(static_cast<long long>(end) + delta), rEnd - end});
        }
    }
    if (insertBits > 0) next.push_back({pos, insertBits});
    m_edited = mergeRanges(std::move(next));
    std::vector<BitPos> points;
    for (BitPos p : m_deleted) {
        if (p < pos) points.push_back(p);
        else if (p > end) points.push_back(static_cast<BitPos>(static_cast<long long>(p) + delta));
        else if (insertBits == 0) points.push_back(pos);
    }
    if (insertBits == 0 && removeBits > 0) points.push_back(pos);
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    m_deleted = std::move(points);
}

void EditableSource::apply(std::string label, std::vector<BitEdit> edits) {
    Step step;
    step.label = std::move(label);
    step.editedBefore = m_edited;
    step.deletedBefore = m_deleted;
    for (BitEdit& e : edits) {
        e.pos = std::min(e.pos, m_bits);
        e.removeBits = std::min(e.removeBits, m_bits - e.pos);
        if (e.removeBits == 0 && e.inserted.size == 0) continue;
        e.removed = Bits::read(*this, e.pos, e.removeBits);
        replace(e.pos, e.removeBits, e.inserted);
        track(e.pos, e.removeBits, e.inserted.size);
        step.bytes += e.removed.bytes.size() + e.inserted.bytes.size();
        step.edits.push_back(std::move(e));
    }
    if (step.edits.empty()) return;
    step.editedAfter = m_edited;
    step.deletedAfter = m_deleted;
    m_undo.push_back(std::move(step));
    m_redo.clear();
    ++m_revision;
    trimHistory();
}

void EditableSource::trimHistory() {
    std::uint64_t total = 0;
    for (const Step& s : m_undo) total += s.bytes;
    std::size_t drop = 0;
    while (total > kHistoryBytes && drop + 1 < m_undo.size()) total -= m_undo[drop++].bytes;
    m_undo.erase(m_undo.begin(), m_undo.begin() + static_cast<std::ptrdiff_t>(drop));
}

const std::string& EditableSource::undoLabel() const {
    static const std::string none;
    return m_undo.empty() ? none : m_undo.back().label;
}

const std::string& EditableSource::redoLabel() const {
    static const std::string none;
    return m_redo.empty() ? none : m_redo.back().label;
}

BitPos EditableSource::undo() {
    if (m_undo.empty()) return 0;
    Step step = std::move(m_undo.back());
    m_undo.pop_back();
    for (auto it = step.edits.rbegin(); it != step.edits.rend(); ++it) {
        replace(it->pos, it->inserted.size, it->removed);
    }
    m_edited = step.editedBefore;
    m_deleted = step.deletedBefore;
    const BitPos first = step.edits.front().pos;
    m_redo.push_back(std::move(step));
    ++m_revision;
    return first;
}

BitPos EditableSource::redo() {
    if (m_redo.empty()) return 0;
    Step step = std::move(m_redo.back());
    m_redo.pop_back();
    for (const BitEdit& e : step.edits) {
        replace(e.pos, e.removeBits, e.inserted);
    }
    m_edited = step.editedAfter;
    m_deleted = step.deletedAfter;
    const BitPos first = step.edits.front().pos;
    m_undo.push_back(std::move(step));
    ++m_revision;
    return first;
}

void EditableSource::applyByteMap(const std::uint8_t* map) {
    if (!map) return;
    for (auto& b : m_bytes) b = map[b];
    if (m_bits % 8 && !m_bytes.empty()) m_bytes.back() = static_cast<std::uint8_t>(m_bytes.back() & (0xFF << (8 - m_bits % 8)));
    m_undo.clear();
    m_redo.clear();
    ++m_revision;
}

// ---- helpers -------------------------------------------------------------------------------------------

std::vector<DiffRun> mergeRanges(std::vector<DiffRun> ranges) {
    std::sort(ranges.begin(), ranges.end(), [](const DiffRun& a, const DiffRun& b) { return a.start < b.start; });
    std::vector<DiffRun> out;
    for (const DiffRun& r : ranges) {
        if (r.length == 0) continue;
        if (!out.empty() && r.start <= out.back().start + out.back().length) {
            out.back().length = std::max(out.back().start + out.back().length, r.start + r.length) - out.back().start;
        } else {
            out.push_back(r);
        }
    }
    return out;
}

std::vector<BitEdit> invertEdits(const BitSource& src, const std::vector<DiffRun>& ranges) {
    std::vector<BitEdit> edits;
    for (const DiffRun& r : ranges) {
        edits.push_back({r.start, r.length, Bits::read(src, r.start, r.length).inverted(), {}});
    }
    return edits;
}

std::vector<BitEdit> fillEdits(const std::vector<DiffRun>& ranges, bool bit) {
    std::vector<BitEdit> edits;
    for (const DiffRun& r : ranges) {
        edits.push_back({r.start, r.length, Bits::filled(bit, r.length), {}});
    }
    return edits;
}

std::vector<BitEdit> deleteEdits(const std::vector<DiffRun>& ranges) {
    std::vector<BitEdit> edits;
    for (auto it = ranges.rbegin(); it != ranges.rend(); ++it) {
        edits.push_back({it->start, it->length, {}, {}});
    }
    return edits;
}

bool parseBits(const std::string& textIn, Bits& out, bool hex) {
    out = {};
    std::string text;
    for (char c : textIn) {
        if (c != ' ' && c != '_' && c != '\t' && c != '\n') text += c;
    }
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        hex = true;
        text = text.substr(2);
    } else if (text.size() > 2 && text[0] == '0' && (text[1] == 'b' || text[1] == 'B')) {
        hex = false;
        text = text.substr(2);
    }
    if (text.empty()) return false;
    for (char c : text) {
        if (hex) {
            if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
            const int v = std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : std::tolower(static_cast<unsigned char>(c)) - 'a' + 10;
            out.append(static_cast<std::uint64_t>(v), 4);
        } else {
            if (c != '0' && c != '1') return false;
            out.appendBit(c == '1');
        }
    }
    return true;
}

} // namespace bd
