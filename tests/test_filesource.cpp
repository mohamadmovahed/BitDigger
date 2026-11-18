// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/FileSource.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>

using namespace bd;
namespace fs = std::filesystem;

namespace {
struct TempFile {
    fs::path path;
    explicit TempFile(const char* name) : path(fs::temp_directory_path() / name) {}
    ~TempFile() {
        std::error_code ec;
        fs::remove(path, ec);
    }
};
} // namespace

TEST_CASE("FileSource maps file contents", "[file]") {
    TempFile tmp("bitdigger_test_small.bin");
    {
        std::ofstream out(tmp.path, std::ios::binary);
        const char data[] = {'\x12', '\x34', '\x56', '\x78'};
        out.write(data, sizeof data);
    }
    std::string error;
    auto src = FileSource::open(tmp.path, &error);
    REQUIRE(src);
    CHECK(error.empty());
    CHECK(src->byteSize() == 4);
    CHECK(src->bitSize() == 32);
    CHECK(readBits(*src, 0, 32) == 0x12345678);
    CHECK(src->displayName() == "bitdigger_test_small.bin");
}

TEST_CASE("FileSource handles empty files", "[file]") {
    TempFile tmp("bitdigger_test_empty.bin");
    { std::ofstream out(tmp.path, std::ios::binary); }
    auto src = FileSource::open(tmp.path);
    REQUIRE(src);
    CHECK(src->byteSize() == 0);
}

TEST_CASE("FileSource reports missing files", "[file]") {
    std::string error;
    auto src = FileSource::open(fs::temp_directory_path() / "bitdigger_does_not_exist.bin", &error);
    CHECK_FALSE(src);
    CHECK_FALSE(error.empty());
}

#ifndef _WIN32
// Sparse file larger than 4 GB: checks 64-bit offsets end to end without using real disk space.
TEST_CASE("FileSource reads beyond 4 GB", "[file][large]") {
    TempFile tmp("bitdigger_test_sparse.bin");
    const std::uint64_t size = 6ull << 30;
    const std::uint64_t marker = (5ull << 30) + 3;
    {
        std::ofstream out(tmp.path, std::ios::binary);
        out.seekp(static_cast<std::streamoff>(marker));
        out.put('\xA5');
    }
    fs::resize_file(tmp.path, size);
    auto src = FileSource::open(tmp.path);
    REQUIRE(src);
    CHECK(src->byteSize() == size);
    CHECK(readBits(*src, marker * 8, 8) == 0xA5);
    CHECK(readBits(*src, marker * 8 - 4, 8) == 0x0A);
    CHECK(readBits(*src, src->bitSize() - 8, 8) == 0);
}
#endif
