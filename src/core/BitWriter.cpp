// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/BitWriter.h"

#include <stdexcept>
#include <utility>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace bd {

namespace {

/// In-memory derived data with an exact bit length.
class BufferSource final : public BitSource {
public:
    BufferSource(std::vector<std::uint8_t> bytes, std::uint64_t bits, std::string name)
        : m_bytes(std::move(bytes)), m_bits(bits), m_name(std::move(name)) {}
    std::uint64_t byteSize() const override { return m_bytes.size(); }
    std::uint64_t bitSize() const override { return m_bits; }
    const std::uint8_t* data() const override { return m_bytes.data(); }
    std::string displayName() const override { return m_name; }

private:
    std::vector<std::uint8_t> m_bytes;
    std::uint64_t m_bits;
    std::string m_name;
};

/// Derived data in an anonymous temporary file, memory-mapped read-only. The file disappears when closed.
class TempFileSource final : public BitSource {
public:
    TempFileSource(std::FILE* file, std::uint64_t bytes, std::uint64_t bits, std::string name)
        : m_file(file), m_bytes(bytes), m_bits(bits), m_name(std::move(name)) {
        std::fflush(m_file);
#ifdef _WIN32
        auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(m_file)));
        m_mapping = CreateFileMappingW(handle, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (!m_mapping) {
            throw std::runtime_error("Cannot map tool output");
        }
        m_data = static_cast<const std::uint8_t*>(MapViewOfFile(m_mapping, FILE_MAP_READ, 0, 0, 0));
#else
        void* addr = mmap(nullptr, m_bytes, PROT_READ, MAP_SHARED, fileno(m_file), 0);
        m_data = addr == MAP_FAILED ? nullptr : static_cast<const std::uint8_t*>(addr);
#endif
        if (!m_data) {
            throw std::runtime_error("Cannot map tool output");
        }
    }
    ~TempFileSource() override {
#ifdef _WIN32
        UnmapViewOfFile(m_data);
        CloseHandle(m_mapping);
#else
        munmap(const_cast<std::uint8_t*>(m_data), m_bytes);
#endif
        std::fclose(m_file);
    }
    std::uint64_t byteSize() const override { return m_bytes; }
    std::uint64_t bitSize() const override { return m_bits; }
    const std::uint8_t* data() const override { return m_data; }
    std::string displayName() const override { return m_name; }

private:
    std::FILE* m_file;
    std::uint64_t m_bytes;
    std::uint64_t m_bits;
    std::string m_name;
    const std::uint8_t* m_data = nullptr;
#ifdef _WIN32
    HANDLE m_mapping = nullptr;
#endif
};

} // namespace

BitWriter::BitWriter(std::uint64_t memoryLimitBytes) : m_memoryLimit(std::max<std::uint64_t>(memoryLimitBytes, 1024)) {
    m_buffer.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(m_memoryLimit, 1u << 20)));
}

BitWriter::~BitWriter() {
    if (m_file) {
        std::fclose(m_file);
    }
}

void BitWriter::writeBits(std::uint64_t value, unsigned count) {
    for (unsigned i = count; i-- > 0;) {
        writeBit((value >> i) & 1u);
    }
}

void BitWriter::pushByte() {
    m_buffer.push_back(m_current);
    m_current = 0;
    m_used = 0;
    if (m_buffer.size() >= m_memoryLimit) {
        flushBuffer();
    }
}

void BitWriter::flushBuffer() {
    if (!m_file) {
        m_file = std::tmpfile();
        if (!m_file) {
            throw std::runtime_error("Cannot create a temporary file for tool output");
        }
    }
    if (std::fwrite(m_buffer.data(), 1, m_buffer.size(), m_file) != m_buffer.size()) {
        throw std::runtime_error("Cannot write tool output (disk full?)");
    }
    m_fileBytes += m_buffer.size();
    m_buffer.clear();
}

std::shared_ptr<const BitSource> BitWriter::finish(std::string name) {
    if (m_used > 0) {
        m_buffer.push_back(m_current); // pad the last byte with zeros; bitSize() excludes the padding
        m_current = 0;
        m_used = 0;
    }
    if (!m_file) {
        return std::make_shared<BufferSource>(std::move(m_buffer), m_bits, std::move(name));
    }
    flushBuffer();
    std::FILE* f = std::exchange(m_file, nullptr);
    return std::make_shared<TempFileSource>(f, m_fileBytes, m_bits, std::move(name));
}

} // namespace bd
