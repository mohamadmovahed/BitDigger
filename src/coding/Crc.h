// SPDX-License-Identifier: GPL-3.0-or-later
// CRCs in the Rocksoft model (width, poly, init, refin, refout, xorout) over bit strings of any length,
// the standard presets, and a finder that recovers the parameters from frames with known CRCs.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace bd::coding {

struct CrcParams {
    std::string name;
    unsigned width = 16;      ///< 1..64
    std::uint64_t poly = 0x1021;
    std::uint64_t init = 0;
    bool refIn = false;       ///< bits of each input byte are processed least significant first
    bool refOut = false;      ///< the register is reflected before the final XOR
    std::uint64_t xorOut = 0;
    std::uint64_t check = 0;  ///< CRC of "123456789" (presets)
};

const std::vector<CrcParams>& crcPresets();

std::uint64_t reflect(std::uint64_t v, unsigned bits);

/// CRC of `bits` (one 0/1 entry per bit, in transmission order). With refIn the bits of every group of 8 are
/// processed in reverse order (a final partial group too).
std::uint64_t crcBits(const CrcParams& p, const std::uint8_t* bits, std::size_t count);
std::uint64_t crcBytes(const CrcParams& p, const std::uint8_t* bytes, std::size_t count);

/// How the CRC is stored in the frame, relative to the CRC value read most significant bit first.
enum class CrcFieldOrder { Normal, ByteSwapped, BitReversed, BitReversedByteSwapped };
const char* crcFieldOrderName(CrcFieldOrder order);
std::uint64_t applyFieldOrder(std::uint64_t value, unsigned width, CrcFieldOrder order);

struct CrcSample {
    std::vector<std::uint8_t> data; ///< data bits
    std::uint64_t crc = 0;          ///< CRC field read MSB first
};

struct CrcCandidate {
    CrcParams params;               ///< init / xorOut: one possible pair (see `constant`)
    CrcFieldOrder order = CrcFieldOrder::Normal;
    std::uint64_t matches = 0;      ///< samples whose CRC matches
    std::string preset;             ///< name of the matching preset, if any
};

/// Finds CRC parameters matching the samples (all data the same length). Widths up to 16 bits are searched
/// exhaustively (all polynomials); wider CRCs are tested against the polynomials of known standards.
/// `progress(done, total)` may return false to cancel.
std::vector<CrcCandidate> findCrc(const std::vector<CrcSample>& samples, unsigned width,
                                  const std::function<bool(std::uint64_t, std::uint64_t)>& progress = {});

} // namespace bd::coding
