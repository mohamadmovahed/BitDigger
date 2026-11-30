// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/ExtractRows.h"
#include "core/FrameSort.h"

#include <catch2/catch_test_macros.hpp>

#include <random>

using namespace bd;

TEST_CASE("formatField", "[field]") {
    MemorySource src({0xFF, 0xFE, 0x64, 0x0F, 'H', 'i'});
    CHECK(formatField(src, 0, 16, FieldType::Unsigned) == "65534");
    CHECK(formatField(src, 0, 16, FieldType::Signed) == "-2");
    CHECK(formatField(src, 0, 16, FieldType::UnsignedLE) == "65279");
    CHECK(formatField(src, 0, 16, FieldType::SignedLE) == "-257");
    CHECK(formatField(src, 0, 12, FieldType::Hex) == "FFF");
    CHECK(formatField(src, 0, 6, FieldType::Hex) == "FC"); // partial nibble left-aligned
    CHECK(formatField(src, 0, 5, FieldType::Binary) == "11111");
    CHECK(formatField(src, 32, 16, FieldType::Ascii) == "Hi");
    CHECK(formatField(src, 16, 16, FieldType::Bcd) == "640F");
    CHECK(formatField(src, 16, 16, FieldType::Tbcd) == "46F0");
}

TEST_CASE("fieldSortKey orders values naturally", "[field]") {
    MemorySource src({0x80, 0x7F, 0x01, 0x00, 0x00, 0x02, 0x21, 0x43});
    // Signed 8-bit: 0x80 = -128 < 0x7F = 127
    CHECK(fieldSortKey(src, 0, 8, FieldType::Signed) < fieldSortKey(src, 8, 8, FieldType::Signed));
    CHECK(fieldSortKey(src, 0, 8, FieldType::Unsigned) > fieldSortKey(src, 8, 8, FieldType::Unsigned));
    // LE 16-bit: 01 00 = 1 < 00 02 = 512
    CHECK(fieldSortKey(src, 16, 16, FieldType::UnsignedLE) < fieldSortKey(src, 32, 16, FieldType::UnsignedLE));
    // TBCD 21 43 = "1234"
    CHECK(fieldSortKey(src, 48, 16, FieldType::Tbcd) == 0x1234ull << 48);
}

namespace {
/// 16-bit frames: [id:8][value:8]
std::shared_ptr<MemorySource> frames(const std::vector<std::pair<int, int>>& f) {
    std::vector<std::uint8_t> d;
    for (auto [id, v] : f) {
        d.push_back(static_cast<std::uint8_t>(id));
        d.push_back(static_cast<std::uint8_t>(v));
    }
    return std::make_shared<MemorySource>(d);
}
} // namespace

TEST_CASE("sortFrames sorts by one or more keys, stably", "[sort]") {
    auto src = frames({{3, 1}, {1, 9}, {2, 5}, {1, 2}, {3, 0}});
    FrameSortOptions o;
    o.geometry = RowGeometry{src->bitSize(), 16, 0};
    o.keys = {SortKey{0, 8, FieldType::Unsigned, false}};
    std::shared_ptr<FrameOrder> order;
    JobControl c;
    auto r = sortFrames(*src, o, order, c);
    REQUIRE(order);
    CHECK_FALSE(r.cancelled);
    REQUIRE(order->rowCount() == 5);
    CHECK(order->frameAt(0) == 1); // id 1 (file order kept for equal keys)
    CHECK(order->frameAt(1) == 3);
    CHECK(order->frameAt(2) == 2);
    CHECK(order->frameAt(3) == 0);
    CHECK(order->frameAt(4) == 4);
    CHECK(order->rowOfFrame(3) == 1);
    CHECK(order->distinctKeys() == 3);

    o.keys = {SortKey{0, 8, FieldType::Unsigned, false}, SortKey{8, 8, FieldType::Unsigned, true}};
    JobControl c2;
    sortFrames(*src, o, order, c2);
    CHECK(order->frameAt(0) == 1); // id 1, value 9 first (descending)
    CHECK(order->frameAt(1) == 3);
    CHECK(order->frameAt(3) == 0); // id 3, value 1 before value 0
}

TEST_CASE("sortFrames unique keys keep the first frame of each key", "[sort]") {
    auto src = frames({{3, 1}, {1, 9}, {2, 5}, {1, 2}, {3, 0}});
    FrameSortOptions o;
    o.geometry = RowGeometry{src->bitSize(), 16, 0};
    o.keys = {SortKey{0, 8, FieldType::Unsigned, false}};
    o.uniqueKeys = true;
    std::shared_ptr<FrameOrder> order;
    JobControl c;
    sortFrames(*src, o, order, c);
    REQUIRE(order->rowCount() == 3);
    CHECK(order->frameAt(0) == 1);
    CHECK(order->frameAt(1) == 2);
    CHECK(order->frameAt(2) == 0);
    CHECK(order->rowOfFrame(3) == 0); // dropped duplicate maps to its key's row
    CHECK(order->rowOfFrame(4) == 2);
}

TEST_CASE("External merge sort gives the same order as in-memory sort", "[sort]") {
    std::mt19937 rng(5);
    std::vector<std::pair<int, int>> f;
    for (int i = 0; i < 20'000; ++i) {
        f.emplace_back(static_cast<int>(rng() % 50), static_cast<int>(rng() % 256));
    }
    auto src = frames(f);
    FrameSortOptions o;
    o.geometry = RowGeometry{src->bitSize(), 16, 0};
    o.keys = {SortKey{0, 8, FieldType::Unsigned, false}, SortKey{8, 8, FieldType::Signed, false}};

    std::shared_ptr<FrameOrder> memory;
    JobControl c1;
    sortFrames(*src, o, memory, c1);

    o.memoryBudget = 1024 * sizeof(std::uint64_t) * 4; // 1024 records per run -> 20 runs on disk
    std::shared_ptr<FrameOrder> external;
    JobControl c2;
    auto r = sortFrames(*src, o, external, c2);
    REQUIRE(r.error.empty());
    REQUIRE(external->rowCount() == memory->rowCount());
    for (std::uint64_t i = 0; i < memory->rowCount(); ++i) {
        REQUIRE(external->frameAt(i) == memory->frameAt(i));
    }
    CHECK(c2.done() == c2.total());
}

TEST_CASE("TempArray spills to a mapped file", "[sort]") {
    TempArray a(100'000, 1024); // force the file-backed path
    CHECK(a.onDisk());
    for (std::uint64_t i = 0; i < a.size(); ++i) {
        a[i] = i * 3;
    }
    CHECK(a[99'999] == 299'997);
}

#include "core/Selection.h"

TEST_CASE("Selection segments for linear, rows and columns", "[selection]") {
    const RowGeometry g{100, 10, 0}; // 10 rows of 10 bits
    std::vector<std::pair<BitPos, std::uint64_t>> segs;
    auto collect = [&](BitPos p, std::uint64_t b) {
        segs.emplace_back(p, b);
        return true;
    };

    BitSelection lin{SelectionMode::Linear, 13, 37};
    forEachSegment(lin, g, nullptr, collect);
    CHECK(segs == std::vector<std::pair<BitPos, std::uint64_t>>{{13, 24}});

    segs.clear();
    BitSelection rows;
    rows.mode = SelectionMode::Rows;
    rows.firstRow = 2;
    rows.lastRow = 4;
    forEachSegment(rows, g, nullptr, collect);
    CHECK(segs == std::vector<std::pair<BitPos, std::uint64_t>>{{20, 30}});
    CHECK(selectedBits(rows, g, nullptr) == 30);

    segs.clear();
    BitSelection cols;
    cols.mode = SelectionMode::Columns;
    cols.firstRow = 1;
    cols.lastRow = 3;
    cols.column = 4;
    cols.columnBits = 3;
    forEachSegment(cols, g, nullptr, collect);
    CHECK(segs == std::vector<std::pair<BitPos, std::uint64_t>>{{14, 3}, {24, 3}, {34, 3}});
    CHECK(selectedBits(cols, g, nullptr) == 9);

    segs.clear();
    const RowGeometry shortLast{95, 10, 0}; // last row has 5 bits
    BitSelection tail;
    tail.mode = SelectionMode::Columns;
    tail.firstRow = 9;
    tail.lastRow = 9;
    tail.column = 3;
    tail.columnBits = 4;
    forEachSegment(tail, shortLast, nullptr, collect);
    CHECK(segs == std::vector<std::pair<BitPos, std::uint64_t>>{{93, 2}}); // clipped to the short row
}

TEST_CASE("Filter rows by the bits at a column", "[frames][filter]") {
    // 6 rows of 16 bits; bits 4..7 hold the row's type (0xA or 0x5), shift of 3 bits before the first row.
    BitWriter w;
    w.writeBits(0b101, 3);
    const unsigned types[] = {0xA, 0x5, 0xA, 0xA, 0x5, 0x3};
    for (unsigned r = 0; r < 6; ++r) {
        w.writeBits(r, 4);
        w.writeBits(types[r], 4);
        w.writeBits(0xC0 | r, 8);
    }
    w.writeBits(0xA, 7); // incomplete last row is ignored
    const auto src = w.finish("rows");
    const RowGeometry g{src->bitSize(), 16, 3};
    JobControl c;
    auto rowsOf = [](const BitSource& s) {
        std::vector<unsigned> out;
        for (BitPos p = 0; p + 16 <= s.bitSize(); p += 16) out.push_back(static_cast<unsigned>(readBits(s, p, 16)));
        return out;
    };
    BitWriter eq;
    const auto [kept, checked] = filterRows(*src, g, 4, {1, 0, 1, 0}, {1, 1, 1, 1}, true, eq, c);
    CHECK(kept == 3);
    CHECK(checked == 6);
    CHECK(rowsOf(*eq.finish("eq")) == std::vector<unsigned>{0x0AC0, 0x2AC2, 0x3AC3});
    BitWriter ne;
    CHECK(filterRows(*src, g, 4, {1, 0, 1, 0}, {1, 1, 1, 1}, false, ne, c).first == 3);
    CHECK(rowsOf(*ne.finish("ne")) == std::vector<unsigned>{0x15C1, 0x45C4, 0x53C5});
    // Don't-care bits: xx1x matches 0xA (1010) and 0x3 (0011), not 0x5 (0101).
    BitWriter dc;
    CHECK(filterRows(*src, g, 4, {0, 0, 1, 0}, {0, 0, 1, 0}, true, dc, c).first == 4);
    // Allowed bit errors: 1011 is 1 bit from 1010 and 0011, 3 bits from 0101.
    BitWriter e0, e1, e3, n1;
    CHECK(filterRows(*src, g, 4, {1, 0, 1, 1}, {1, 1, 1, 1}, true, e0, c, 0).first == 0);
    CHECK(filterRows(*src, g, 4, {1, 0, 1, 1}, {1, 1, 1, 1}, true, e1, c, 1).first == 4);
    CHECK(rowsOf(*e1.finish("e1")) == std::vector<unsigned>{0x0AC0, 0x2AC2, 0x3AC3, 0x53C5});
    CHECK(filterRows(*src, g, 4, {1, 0, 1, 1}, {1, 1, 1, 1}, true, e3, c, 3).first == 6);
    CHECK(filterRows(*src, g, 4, {1, 0, 1, 1}, {1, 1, 1, 1}, false, n1, c, 1).first == 2); // the 0x5 rows
    // Don't-care bits do not count as errors.
    BitWriter dce;
    CHECK(filterRows(*src, g, 4, {0, 0, 0, 0}, {1, 0, 0, 1}, true, dce, c, 1).first == 6); // 0xx0: 1 error at most
    BitWriter dc0;
    CHECK(filterRows(*src, g, 4, {0, 0, 0, 0}, {1, 0, 0, 1}, true, dc0, c, 0).first == 0); // every type has a 1 at the ends
}

TEST_CASE("Delete a selection: bits, rows, columns", "[frames][delete]") {
    // 4 rows of 8 bits after a 2-bit shift, plus 3 extra bits.
    BitWriter w;
    w.writeBits(0b11, 2);
    for (unsigned v : {0x11u, 0x22u, 0x33u, 0x44u}) w.writeBits(v, 8);
    w.writeBits(0b101, 3);
    const auto src = w.finish("d");
    const RowGeometry g{src->bitSize(), 8, 2};
    JobControl c;
    auto bitsOf = [](const BitSource& s) {
        std::string out;
        for (BitPos i = 0; i < s.bitSize(); ++i) out += readBit(s, i) ? '1' : '0';
        return out;
    };
    const std::string all = bitsOf(*src);

    BitSelection lin;
    lin.start = 2;
    lin.end = 10; // the first row
    BitWriter a;
    writeWithoutSelection(*src, lin, g, nullptr, a, c);
    CHECK(bitsOf(*a.finish("a")) == all.substr(0, 2) + all.substr(10));

    BitSelection rows;
    rows.mode = SelectionMode::Rows;
    rows.firstRow = 1;
    rows.lastRow = 2; // 0x22, 0x33
    BitWriter b;
    writeWithoutSelection(*src, rows, g, nullptr, b, c);
    CHECK(bitsOf(*b.finish("b")) == "11" "00010001" "01000100" "101");

    BitSelection cols;
    cols.mode = SelectionMode::Columns;
    cols.firstRow = 0;
    cols.lastRow = 4; // every row, including the 3-bit last one
    cols.column = 0;
    cols.columnBits = 4; // the high nibble
    BitWriter d;
    writeWithoutSelection(*src, cols, g, nullptr, d, c);
    CHECK(bitsOf(*d.finish("d")) == "11" "0001" "0010" "0011" "0100" ""); // the 3-bit row loses all its bits
}

TEST_CASE("Delete several selections at once", "[frames][delete]") {
    BitWriter w;
    for (unsigned v : {0x11u, 0x22u, 0x33u, 0x44u}) w.writeBits(v, 8);
    const auto src = w.finish("d");
    const RowGeometry g{src->bitSize(), 8, 0};
    JobControl c;
    BitSelection row1;
    row1.mode = SelectionMode::Rows;
    row1.firstRow = row1.lastRow = 1;                        // 0x22
    BitSelection nibble;
    nibble.mode = SelectionMode::Columns;
    nibble.firstRow = 0;
    nibble.lastRow = 3;
    nibble.column = 4;
    nibble.columnBits = 4;                                    // low nibble of every row
    BitSelection bits;
    bits.start = 24;
    bits.end = 26;                                            // first two bits of 0x44 (01)
    BitWriter out;
    writeWithoutSelections(*src, {row1, nibble, bits}, g, nullptr, out, c);
    const auto r = out.finish("r");
    std::string s;
    for (BitPos i = 0; i < r->bitSize(); ++i) s += readBit(*r, i) ? '1' : '0';
    CHECK(s == "0001" "0011" "00"); // 1, 3, and the rest of 4's high nibble
}

TEST_CASE("Sort keys with the MSB on the right", "[frames][sort]") {
    // Rows of 4 bits: values written MSB-right: 0001 = 8, 1000 = 1, 0100 = 2, 1100 = 3.
    BitWriter w;
    for (unsigned v : {0b0001u, 0b1000u, 0b0100u, 0b1100u}) w.writeBits(v, 4);
    const auto src = w.finish("s");
    FrameSortOptions o;
    o.geometry = RowGeometry{src->bitSize(), 4, 0};
    SortKey k;
    k.offset = 0;
    k.bits = 4;
    k.msbRight = true;
    o.keys = {k};
    std::shared_ptr<FrameOrder> order;
    JobControl c;
    REQUIRE(sortFrames(*src, o, order, c).error.empty());
    std::vector<std::uint64_t> frames;
    for (std::uint64_t r = 0; r < order->rowCount(); ++r) frames.push_back(order->frameAt(r));
    CHECK(frames == std::vector<std::uint64_t>{1, 2, 3, 0}); // 1, 2, 3, 8
    o.keys[0].msbRight = false;                               // MSB left: 1, 8, 4, 12 -> rows 0, 2, 1, 3
    REQUIRE(sortFrames(*src, o, order, c).error.empty());
    frames.clear();
    for (std::uint64_t r = 0; r < order->rowCount(); ++r) frames.push_back(order->frameAt(r));
    CHECK(frames == std::vector<std::uint64_t>{0, 2, 1, 3});
}

TEST_CASE("Insert one data into another: rows, columns, interleaved, every N rows", "[frames][insert]") {
    // A: 2-bit shift "11", then rows 0xA1 0xA2 0xA3 0xA4 (8 bits). B: rows 0x1 0x2 0x3 (4 bits).
    BitWriter wa;
    wa.writeBits(0b11, 2);
    for (unsigned v : {0xA1u, 0xA2u, 0xA3u, 0xA4u}) wa.writeBits(v, 8);
    const auto a = wa.finish("a");
    BitWriter wb;
    for (unsigned v : {0x1u, 0x2u, 0x3u}) wb.writeBits(v, 4);
    const auto b = wb.finish("b");
    const RowGeometry ga{a->bitSize(), 8, 2}, gb{b->bitSize(), 4, 0};
    JobControl c;
    // The result as (shift bits, rows of `width`).
    auto run = [&](const InsertSpec& spec, std::uint64_t& width) {
        BitWriter out;
        width = insertData(*a, ga, *b, gb, spec, out, c);
        const auto r = out.finish("r");
        std::vector<unsigned> rows;
        CHECK(readBits(*r, 0, 2) == 0b11); // A's shift first
        for (BitPos p = 2; p + width <= r->bitSize(); p += width) rows.push_back(static_cast<unsigned>(readBits(*r, p, static_cast<unsigned>(width))));
        CHECK((r->bitSize() - 2) % width == 0);
        return rows;
    };
    std::uint64_t w = 0;
    // B as rows of 8 bits (12 bits -> 0x12, 0x30 padded) after row 2 (index 1).
    CHECK(run({InsertMode::RowsAt, true, 1, 1}, w) == std::vector<unsigned>{0xA1, 0xA2, 0x12, 0x30, 0xA3, 0xA4});
    CHECK(w == 8);
    CHECK(run({InsertMode::RowsAt, false, 0, 1}, w) == std::vector<unsigned>{0x12, 0x30, 0xA1, 0xA2, 0xA3, 0xA4});
    // Columns: B's 4 bits after column 4 (index 3) of each row; row 4 of B is missing -> zeros.
    CHECK(run({InsertMode::ColumnsAt, true, 3, 1}, w) == std::vector<unsigned>{0xA11, 0xA22, 0xA33, 0xA04});
    CHECK(w == 12);
    CHECK(run({InsertMode::ColumnsAt, false, 0, 1}, w) == std::vector<unsigned>{0x1A1, 0x2A2, 0x3A3, 0x0A4});
    // Interleaved, B padded to 8 bits on the right: 0x1 -> 0x10.
    CHECK(run({InsertMode::Interleave, true, 0, 1}, w) == std::vector<unsigned>{0xA1, 0x10, 0xA2, 0x20, 0xA3, 0x30, 0xA4, 0x00});
    CHECK(run({InsertMode::Interleave, false, 0, 1}, w) == std::vector<unsigned>{0x10, 0xA1, 0x20, 0xA2, 0x30, 0xA3, 0x00, 0xA4});
    // Every 3 rows: the next B row before each group.
    CHECK(run({InsertMode::EveryN, false, 0, 3}, w) == std::vector<unsigned>{0x10, 0xA1, 0xA2, 0xA3, 0x20, 0xA4});
    CHECK(run({InsertMode::EveryN, true, 0, 2}, w) == std::vector<unsigned>{0xA1, 0xA2, 0x10, 0xA3, 0xA4, 0x20});
    // B longer than A (interleave): A's missing rows are zeros.
    const RowGeometry gShort{2 + 16, 8, 2}; // only 2 rows of A
    BitWriter out;
    insertData(*a, gShort, *b, gb, {InsertMode::Interleave, true, 0, 1}, out, c);
    const auto r = out.finish("r");
    CHECK(r->bitSize() == 2 + 6 * 8);
    CHECK(readBits(*r, 2 + 4 * 8, 16) == 0x0030); // row 3 of A is zeros, then B's 0x3
}
