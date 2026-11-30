// SPDX-License-Identifier: GPL-3.0-or-later
#include "tools/BuiltinTools.h"

#include <catch2/catch_test_macros.hpp>

#include <map>

using namespace bd;

namespace {

struct Registry : ToolSink {
    std::map<std::string, std::unique_ptr<ITool>> tools;
    Registry() { registerBuiltinTools(*this); }
    void add(std::unique_ptr<ITool> t) override { tools[t->info().id] = std::move(t); }
    const ITool& operator[](const std::string& id) const { return *tools.at(id); }
};

const Registry& registry() {
    static const Registry r;
    return r;
}

std::shared_ptr<const BitSource> bitsSource(const std::string& bits) {
    BitWriter w;
    for (char c : bits) {
        if (c == '0' || c == '1') {
            w.writeBit(c == '1');
        }
    }
    return w.finish("input");
}

std::string toBits(const BitSource& src) {
    std::string s;
    for (BitPos i = 0; i < src.bitSize(); ++i) {
        s += readBit(src, i) ? '1' : '0';
    }
    return s;
}

/// Runs a tool on the whole source and returns the output bits ("" when none) and the report.
std::pair<std::string, std::string> run(const std::string& id, const BitSource& src, const ParamValues& params,
                                        RowGeometry frames = {}, std::vector<FieldRef> fields = {}) {
    const ITool& tool = registry()[id];
    if (frames.rowBits == 0 || frames.totalBits == 0) {
        frames = RowGeometry{src.bitSize(), 8, 0};
    }
    ToolInput in{src, 0, src.bitSize(), frames, std::move(fields)};
    REQUIRE(tool.validate(params, in).empty());
    BitWriter w;
    ToolOutput out{w, {}, {}, 0, {}};
    JobControl control;
    tool.run(in, params, out, control);
    const auto data = w.finish("out");
    return {toBits(*data), out.report};
}

ParamValues params(std::initializer_list<std::pair<const char*, std::int64_t>> values) {
    ParamValues p;
    for (auto [k, v] : values) {
        p.set(k, v);
    }
    return p;
}

} // namespace

TEST_CASE("BitWriter keeps exact bit length in memory and on disk", "[tools][writer]") {
    BitWriter small;
    small.writeBits(0b101, 3);
    auto s = small.finish("small");
    CHECK(s->bitSize() == 3);
    CHECK(s->byteSize() == 1);
    CHECK(toBits(*s) == "101");

    BitWriter big(1024); // spill to a temporary file after 1 KiB
    for (int i = 0; i < 100'000; ++i) {
        big.writeBits(static_cast<std::uint64_t>(i) & 0xFF, 8);
    }
    big.writeBit(true);
    auto b = big.finish("big");
    CHECK(b->bitSize() == 800'001);
    CHECK(readBits(*b, 8 * 300, 8) == 300 % 256);
    CHECK(readBit(*b, 800'000));
}

TEST_CASE("Differential / NRZ-I decode and encode are inverses", "[tools]") {
    auto src = bitsSource("0011010001");
    auto [decoded, r1] = run("line.differential", *src, params({{"mode", 0}, {"change", 0}, {"initial", 0}}));
    CHECK(decoded == "0010111001");
    auto dec = bitsSource(decoded);
    auto [encoded, r2] = run("line.differential", *dec, params({{"mode", 1}, {"change", 0}, {"initial", 0}}));
    CHECK(encoded == "0011010001");
    auto [usb, r3] = run("line.differential", *src, params({{"mode", 0}, {"change", 1}, {"initial", 0}}));
    CHECK(usb == "1101000110");
}

TEST_CASE("Manchester decode", "[tools]") {
    auto src = bitsSource("01 10 01 01 11 10");
    auto [ieee, report] = run("line.manchester", *src, params({{"convention", 0}, {"phase", 0}, {"invalid", 1}}));
    CHECK(ieee == "10110");
    CHECK(report.find("1 invalid") != std::string::npos);
    auto [thomas, r2] = run("line.manchester", *src, params({{"convention", 1}, {"phase", 0}, {"invalid", 0}}));
    CHECK(thomas == "010001");
    auto [stop, r3] = run("line.manchester", *src, params({{"convention", 0}, {"phase", 0}, {"invalid", 2}}));
    CHECK(stop == "1011");
    // Differential: first cell = 1; then a level change at the cell boundary = 0, no change = 1.
    // 01 | 01 (1->0 change) | 10 (1->1 none) | 10 (0->1 change) | 01 (0->0 none)
    auto diff = bitsSource("01 01 10 10 01");
    auto [d, r4] = run("line.manchester", *diff, params({{"convention", 2}, {"phase", 0}, {"invalid", 0}}));
    CHECK(d == "10101");
}

TEST_CASE("Extract field from frames", "[tools]") {
    // 8-bit frames, field = bits 2..4 (3 bits)
    auto src = bitsSource("00101000 11111111 00010000");
    const std::vector<FieldRef> fields{{"f", 2, 3}};
    auto [bits, report] = run("frames.extract", *src, params({{"field", 0}, {"padBytes", 0}}), RowGeometry{24, 8, 0},
                              fields);
    CHECK(bits == "101111010");
    CHECK(report.find("3 frames") != std::string::npos);
    auto [padded, r2] = run("frames.extract", *src, params({{"field", 0}, {"padBytes", 1}}), RowGeometry{24, 8, 0},
                            fields);
    CHECK(padded.size() == 24);
    CHECK(padded.substr(0, 8) == "10100000");

    const ITool& tool = registry()["frames.extract"];
    ToolInput noFields{*src, 0, 24, RowGeometry{24, 8, 0}, {}};
    CHECK_FALSE(tool.validate(params({{"field", 0}}), noFields).empty());
}

TEST_CASE("Keep every N-th unit", "[tools]") {
    auto src = bitsSource("10 01 11 00 10");
    auto [bits, r] = run("bits.decimate", *src, params({{"unit", 2}, {"every", 2}, {"first", 1}}));
    CHECK(bits == "0100");
    auto [odd, r2] = run("bits.decimate", *src, params({{"unit", 1}, {"every", 2}, {"first", 0}}));
    CHECK(odd == "10101"); // bits 0, 2, 4, 6, 8 of 1001110010
}

TEST_CASE("Block interleave and deinterleave are inverses", "[tools]") {
    auto src = bitsSource("110010 001101 1"); // 2 rows x 3 columns blocks + 1 leftover bit
    auto [inter, r1] = run("bits.block_interleave", *src, params({{"direction", 1}, {"rows", 2}, {"columns", 3}}));
    // block 110 / 010 read by columns -> 1 0, 1 1, 0 0
    CHECK(inter.substr(0, 6) == "101100");
    auto back = bitsSource(inter);
    auto [de, r2] = run("bits.block_interleave", *back, params({{"direction", 0}, {"rows", 2}, {"columns", 3}}));
    CHECK(de == "1100100011011");
}

TEST_CASE("Reverse bit order in groups", "[tools]") {
    auto src = bitsSource("1100 0001 101");
    auto [bits, r] = run("bits.reverse", *src, params({{"group", 4}}));
    CHECK(bits == "00111000101");
}

TEST_CASE("XOR with pattern", "[tools]") {
    auto src = bitsSource("0000 1111 0000 1111");
    ParamValues p = params({{"format", 1}, {"perFrame", 0}});
    p.setText("key", "01");
    auto [bits, r] = run("bits.xor", *src, p);
    CHECK(bits == "0101101001011010");

    // A 3-bit key over zeros: without restarting it runs on across frames, with restarting it begins
    // again at each 8-bit frame.
    auto zeros = bitsSource("0000000000000000");
    ParamValues cont = params({{"format", 1}, {"perFrame", 0}});
    cont.setText("key", "110");
    auto [continuous, r2] = run("bits.xor", *zeros, cont, RowGeometry{16, 8, 0});
    CHECK(continuous == "1101101101101101");
    ParamValues restart = params({{"format", 1}, {"perFrame", 1}});
    restart.setText("key", "110");
    auto [perFrame, r3] = run("bits.xor", *zeros, restart, RowGeometry{16, 8, 0});
    CHECK(perFrame == "1101101111011011");
    ParamValues bad;
    bad.setText("key", "xyz!");
    ToolInput in{*src, 0, 16, RowGeometry{16, 8, 0}, {}};
    CHECK_FALSE(registry()["bits.xor"].validate(bad, in).empty());
}

TEST_CASE("Flip every N-th bit, over the whole data or per row", "[tools][flip]") {
    // 3 rows of 5 zero bits; flip every 3rd bit starting with the first.
    const auto src = bitsSource("00000 00000 00000");
    const RowGeometry rows{15, 5, 0};
    // Whole data: positions 0, 3, 6, 9, 12 -> the flipped column moves from row to row.
    CHECK(run("bits.flip", *src, params({{"n", 3}, {"first", 1}, {"count", 1}, {"scope", 0}}), rows).first ==
          "10010" "01001" "00100");
    // Per row: positions 0 and 3 of every row.
    CHECK(run("bits.flip", *src, params({{"n", 3}, {"first", 1}, {"count", 1}, {"scope", 1}}), rows).first ==
          "10010" "10010" "10010");
    // Every 2nd bit, flipping the second of each pair (invert the odd positions).
    CHECK(run("bits.flip", *bitsSource("11111111"), params({{"n", 2}, {"first", 2}, {"count", 1}, {"scope", 0}})).first ==
          "10101010");
    // Two bits of every 4.
    CHECK(run("bits.flip", *bitsSource("00000000"), params({{"n", 4}, {"first", 2}, {"count", 2}, {"scope", 0}})).first ==
          "01100110");
    // Per row with a shift: bits before the first row are unchanged.
    CHECK(run("bits.flip", *bitsSource("11" "0000" "0000"), params({{"n", 4}, {"first", 1}, {"count", 1}, {"scope", 1}}),
              RowGeometry{10, 4, 2})
              .first == "11" "1000" "1000");
    // Settings that do not fit the group are refused.
    const ITool& flip = registry()["bits.flip"];
    const ToolInput in{*src, 0, 15, rows, {}};
    CHECK_FALSE(flip.validate(params({{"n", 3}, {"first", 3}, {"count", 2}, {"scope", 0}}), in).empty());
}
