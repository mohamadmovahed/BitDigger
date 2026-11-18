// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/FileSource.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace bd {

namespace {
void setError(std::string* error, std::string message) {
    if (error) {
        *error = std::move(message);
    }
}

#ifdef _WIN32
std::string lastErrorText() {
    const DWORD code = GetLastError();
    char* buffer = nullptr;
    FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, code, 0, reinterpret_cast<LPSTR>(&buffer), 0, nullptr);
    std::string text = buffer ? buffer : "unknown error";
    LocalFree(buffer);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
        text.pop_back();
    }
    return text;
}
#endif
} // namespace

std::string FileSource::displayName() const {
    return m_path.filename().string();
}

#ifdef _WIN32

std::unique_ptr<FileSource> FileSource::open(const std::filesystem::path& path, std::string* error) {
    std::unique_ptr<FileSource> src(new FileSource);
    src->m_path = path;

    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        setError(error, "Cannot open file: " + lastErrorText());
        return nullptr;
    }
    src->m_file = file;

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size)) {
        setError(error, "Cannot read file size: " + lastErrorText());
        return nullptr;
    }
    src->m_size = static_cast<std::uint64_t>(size.QuadPart);
    if (src->m_size == 0) {
        return src; // Nothing to map.
    }

    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!mapping) {
        setError(error, "Cannot map file: " + lastErrorText());
        return nullptr;
    }
    src->m_mapping = mapping;

    const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (!view) {
        setError(error, "Cannot map file view: " + lastErrorText());
        return nullptr;
    }
    src->m_data = static_cast<const std::uint8_t*>(view);
    return src;
}

FileSource::~FileSource() {
    if (m_data) {
        UnmapViewOfFile(m_data);
    }
    if (m_mapping) {
        CloseHandle(m_mapping);
    }
    if (m_file) {
        CloseHandle(m_file);
    }
}

#else // POSIX

std::unique_ptr<FileSource> FileSource::open(const std::filesystem::path& path, std::string* error) {
    std::unique_ptr<FileSource> src(new FileSource);
    src->m_path = path;

    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        setError(error, std::string("Cannot open file: ") + std::strerror(errno));
        return nullptr;
    }

    struct stat st {};
    if (::fstat(fd, &st) != 0) {
        setError(error, std::string("Cannot read file size: ") + std::strerror(errno));
        ::close(fd);
        return nullptr;
    }
    if (!S_ISREG(st.st_mode)) {
        setError(error, "Not a regular file");
        ::close(fd);
        return nullptr;
    }
    src->m_size = static_cast<std::uint64_t>(st.st_size);
    if (src->m_size == 0) {
        ::close(fd);
        return src;
    }

    void* addr = ::mmap(nullptr, src->m_size, PROT_READ, MAP_SHARED, fd, 0);
    const int mapErrno = errno;
    ::close(fd); // The mapping stays valid after closing the descriptor.
    if (addr == MAP_FAILED) {
        setError(error, std::string("Cannot map file: ") + std::strerror(mapErrno));
        return nullptr;
    }
    ::madvise(addr, src->m_size, MADV_RANDOM);
    src->m_data = static_cast<const std::uint8_t*>(addr);
    return src;
}

FileSource::~FileSource() {
    if (m_data) {
        ::munmap(const_cast<std::uint8_t*>(m_data), m_size);
    }
}

#endif

} // namespace bd
