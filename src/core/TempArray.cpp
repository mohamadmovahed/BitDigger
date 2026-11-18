// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/TempArray.h"

#include <stdexcept>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <cstdio>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace bd {

TempArray::TempArray(std::uint64_t count, std::uint64_t memoryLimitBytes) : m_count(count) {
    const std::uint64_t bytes = count * sizeof(std::uint64_t);
    if (bytes <= memoryLimitBytes || count == 0) {
        m_memory.resize(static_cast<std::size_t>(count));
        m_data = m_memory.data();
        return;
    }
#ifdef _WIN32
    wchar_t dir[MAX_PATH + 1];
    wchar_t path[MAX_PATH + 1];
    if (!GetTempPathW(MAX_PATH, dir) || !GetTempFileNameW(dir, L"bdg", 0, path)) {
        throw std::runtime_error("Cannot create a temporary file");
    }
    HANDLE file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        throw std::runtime_error("Cannot open a temporary file");
    }
    m_file = file;
    LARGE_INTEGER size;
    size.QuadPart = static_cast<LONGLONG>(bytes);
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READWRITE, size.HighPart, size.LowPart, nullptr);
    if (!mapping) {
        throw std::runtime_error("Cannot map a temporary file (disk full?)");
    }
    m_mapping = mapping;
    m_data = static_cast<std::uint64_t*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, 0));
    if (!m_data) {
        throw std::runtime_error("Cannot map a temporary file view");
    }
#else
    std::FILE* f = std::tmpfile();
    if (!f) {
        throw std::runtime_error("Cannot create a temporary file");
    }
    const int fd = fileno(f);
    if (ftruncate(fd, static_cast<off_t>(bytes)) != 0) {
        std::fclose(f);
        throw std::runtime_error("Cannot size a temporary file (disk full?)");
    }
    void* addr = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    std::fclose(f); // the mapping keeps the (already unlinked) file alive
    if (addr == MAP_FAILED) {
        throw std::runtime_error("Cannot map a temporary file");
    }
    m_data = static_cast<std::uint64_t*>(addr);
#endif
    m_mapped = true;
}

TempArray::~TempArray() {
    if (!m_mapped) {
        return;
    }
#ifdef _WIN32
    UnmapViewOfFile(m_data);
    CloseHandle(m_mapping);
    CloseHandle(m_file);
#else
    munmap(m_data, m_count * sizeof(std::uint64_t));
#endif
}

} // namespace bd
