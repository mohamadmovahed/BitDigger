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

} // namespace bd
