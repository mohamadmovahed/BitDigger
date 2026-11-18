// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"

#include <filesystem>
#include <memory>

namespace bd {

/// A file opened read-only and memory-mapped as a whole. On 64-bit systems the address space
/// easily holds 100+ GB files; the OS page cache loads only the pages that are touched.
class FileSource final : public BitSource {
public:
    /// Opens and maps the file. Returns nullptr and fills `error` on failure.
    static std::unique_ptr<FileSource> open(const std::filesystem::path& path, std::string* error = nullptr);

    ~FileSource() override;
    FileSource(const FileSource&) = delete;
    FileSource& operator=(const FileSource&) = delete;

    std::uint64_t byteSize() const override { return m_size; }
    const std::uint8_t* data() const override { return m_data; }
    std::string displayName() const override;

    const std::filesystem::path& path() const { return m_path; }

private:
    FileSource() = default;

    std::filesystem::path m_path;
    const std::uint8_t* m_data = nullptr;
    std::uint64_t m_size = 0;
#ifdef _WIN32
    void* m_file = nullptr;    // HANDLE
    void* m_mapping = nullptr; // HANDLE
#endif
};

} // namespace bd
