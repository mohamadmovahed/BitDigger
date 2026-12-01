// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Finding compressed data: DEFLATE (raw, zlib, gzip, ZIP entries) is decompressed and its checksum checked, so a
// hit is a real stream; other formats (xz, zstd, bzip2, LZ4, 7z) are recognised by their headers only.

#include "core/Job.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace bd {

/// Decompresses raw DEFLATE (RFC 1951) from `data`. `consumed` receives the compressed size. Nothing when the data
/// is not valid DEFLATE or the output would exceed `maxOut`.
std::optional<std::vector<std::uint8_t>> inflateRaw(const std::uint8_t* data, std::size_t size, std::size_t* consumed,
                                                    std::size_t maxOut = std::size_t{256} << 20, std::string* error = nullptr);

std::uint32_t crc32(const std::uint8_t* data, std::size_t size);
std::uint32_t adler32(const std::uint8_t* data, std::size_t size);

struct CompressedStream {
    std::uint64_t byteOffset = 0;      ///< from the start of the searched bytes
    std::string format;                ///< "zlib", "gzip", "ZIP entry", "xz", ...
    std::uint64_t compressedBytes = 0; ///< 0 when unknown (header-only formats)
    bool verified = false;             ///< decompressed and the checksum matched
    std::string detail;                ///< e.g. a file name
    std::vector<std::uint8_t> data;    ///< the decompressed bytes (verified streams)
};

/// Scans byte positions of `bytes`. Streams are not reported inside an earlier verified stream.
std::vector<CompressedStream> findCompressed(const std::vector<std::uint8_t>& bytes, JobControl& control,
                                             std::size_t maxResults = 1000, bool keepData = true);

} // namespace bd
