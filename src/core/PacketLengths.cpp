// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/PacketLengths.h"

#include <algorithm>

namespace bd {

std::shared_ptr<const PacketLengths> PacketLengths::select(const std::vector<std::uint64_t>& rows, std::uint64_t newRowBits) const {
    auto out = std::make_shared<PacketLengths>();
    out->rowBits = newRowBits ? newRowBits : rowBits;
    out->bits.reserve(rows.size());
    for (std::uint64_t r : rows) out->bits.push_back(std::min(at(r), out->rowBits));
    return out;
}

std::shared_ptr<const PacketLengths> makePacketLengths(std::uint64_t rowBits, std::vector<std::uint64_t> bits, std::uint64_t shift) {
    if (bits.empty() || rowBits == 0) return nullptr;
    auto out = std::make_shared<PacketLengths>();
    out->rowBits = rowBits;
    out->shift = shift;
    for (auto& b : bits) b = std::min(b, rowBits);
    out->bits = std::move(bits);
    return out;
}

std::uint64_t packetLengthFromField(const BitSource& src, const RowGeometry& rows, std::uint64_t row, std::uint64_t offset,
                                    std::uint64_t length, std::uint64_t unitBits, bool littleEndian, LengthBase base,
                                    long long addBytes) {
    const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, length));
    std::uint64_t v = readBits(src, rows.rowStart(row) + offset, n);
    if (littleEndian && n % 8 == 0 && n > 8) {
        std::uint64_t swapped = 0;
        for (unsigned i = 0; i < n / 8; ++i) swapped = (swapped << 8) | ((v >> (8 * i)) & 0xFF);
        v = swapped;
    }
    const std::uint64_t from = base == LengthBase::RowStart ? 0 : base == LengthBase::FieldStart ? offset : offset + length;
    const long long bits = static_cast<long long>(from) + static_cast<long long>(v * unitBits) + addBytes * 8LL;
    return static_cast<std::uint64_t>(std::clamp<long long>(bits, 0, static_cast<long long>(rows.rowBits)));
}

std::shared_ptr<const PacketLengths> lengthsFromField(const BitSource& src, const RowGeometry& rows, std::uint64_t offset,
                                                      std::uint64_t length, std::uint64_t unitBits, bool littleEndian,
                                                      LengthBase base, long long addBytes) {
    auto l = std::make_shared<PacketLengths>();
    l->rowBits = rows.rowBits;
    l->shift = rows.shift;
    l->bits.reserve(rows.rowCount());
    for (std::uint64_t r = 0; r < rows.rowCount(); ++r)
        l->bits.push_back(std::min(packetLengthFromField(src, rows, r, offset, length, unitBits, littleEndian, base, addBytes),
                                   rows.bitsInRow(r)));
    return l;
}

} // namespace bd
