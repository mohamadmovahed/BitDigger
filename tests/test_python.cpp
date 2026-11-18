// SPDX-License-Identifier: GPL-3.0-or-later
#include "python/PythonEngine.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <thread>

using namespace bd;

namespace {

PythonEngine& engine() {
    auto& e = pythonEngineImpl();
    std::string error;
    static const bool ok = e.initialize(&error);
    INFO(error);
    REQUIRE(ok);
    return e;
}

struct Sink : ToolSink {
    std::map<std::string, std::unique_ptr<ITool>> tools;
    void add(std::unique_ptr<ITool> t) override { tools[t->info().id] = std::move(t); }
};

std::string bitsOf(const BitSource& s) {
    std::string out;
    for (BitPos i = 0; i < s.bitSize(); ++i) {
        out += readBit(s, i) ? '1' : '0';
    }
    return out;
}

std::pair<std::string, std::string> runTool(const ITool& tool, const BitSource& src, const ParamValues& p,
                                            RowGeometry frames = {}) {
    if (frames.rowBits == 0 || frames.totalBits == 0) {
        frames = RowGeometry{src.bitSize(), 8, 0};
    }
    BitWriter w;
    ToolOutput out{w, {}, {}};
    JobControl control;
    tool.run(ToolInput{src, 0, src.bitSize(), frames, {}}, p, out, control);
    return {bitsOf(*w.finish("out")), out.report};
}

} // namespace

TEST_CASE("Python console evaluates expressions and statements", "[python]") {
    auto& e = engine();
    CHECK_FALSE(e.version().empty());
    CHECK(e.execute("1 + 2") == "3\n");
    CHECK(e.execute("x = 21") == "");
    CHECK(e.execute("x * 2") == "42\n");
    CHECK(e.execute("print('a'); print('b')") == "a\nb\n");
    CHECK(e.execute("for i in range(3): print(i)") == "0\n1\n2\n");
    CHECK(e.execute("1/0").find("ZeroDivisionError") != std::string::npos);
    CHECK(e.execute("np.arange(3).sum()").find("3") != std::string::npos);
    CHECK(e.execute("import bitdigger; bitdigger.parse_pattern('0x1?')") ==
          "([0, 0, 0, 1, 0, 0, 0, 0], [1, 1, 1, 1, 0, 0, 0, 0])\n");
    CHECK(e.execute("bitdigger.parse_pattern('01x')") == "([0, 1, 0], [1, 1, 0])\n");
    CHECK(e.execute("bitdigger.parse_pattern('zz') is None") == "True\n");
    CHECK(e.execute("bitdigger.Pattern('p')['type'], bitdigger.SaveFile('f')['type']") == "('pattern', 'savefile')\n");
}

TEST_CASE("Python sees the current data and can open new documents", "[python]") {
    auto& e = engine();
    auto src = std::make_shared<MemorySource>(std::vector<std::uint8_t>{0xA5, 0x0F});
    std::shared_ptr<const BitSource> opened;
    std::string openedName;
    std::pair<BitPos, std::uint64_t> selected{0, 0};
    PythonEngine::Host host;
    host.currentData = [&] { return std::shared_ptr<const BitSource>(src); };
    host.selection = [] { return std::pair<BitPos, BitPos>{4, 12}; };
    host.cursor = [] { return BitPos{4}; };
    host.frames = [] { return RowGeometry{16, 8, 0}; };
    host.fields = [] { return std::vector<FieldRef>{{"id", 0, 4}}; };
    host.openData = [&](std::shared_ptr<const BitSource> s, const std::string& name) {
        opened = std::move(s);
        openedName = name;
    };
    host.select = [&](BitPos s, std::uint64_t l) { selected = {s, l}; };
    e.setHost(host);

    CHECK(e.execute("d = bd.data(); len(d)") == "16\n");
    CHECK(e.execute("hex(d.read(0, 8))") == "'0xa5'\n");
    CHECK(e.execute("d.bits(0, 8).tolist()") == "[1, 0, 1, 0, 0, 1, 0, 1]\n");
    CHECK(e.execute("d.packed(4, 1).tolist()") == "[80]\n"); // bits 4..11 = 0101 0000
    CHECK(e.execute("bd.selection()") == "(4, 12)\n");
    CHECK(e.execute("bd.frame_bits(), bd.fields()[0]['name']") == "(8, 'id')\n");

    e.execute("bd.open_bits(1 - d.bits(), 'inverted')");
    REQUIRE(opened);
    CHECK(openedName == "inverted");
    CHECK(bitsOf(*opened) == "0101101011110000");
    e.execute("bd.open_bits(bytes([0xF0]), 'packed', packed=True, bit_count=6)");
    CHECK(bitsOf(*opened) == "111100");
    e.execute("bd.select(3, 5)");
    CHECK(selected == std::pair<BitPos, std::uint64_t>{3, 5});
}

TEST_CASE("Example Python tools load and run", "[python][tools]") {
    auto& e = engine();
    Sink sink;
    const auto messages = e.loadToolScripts({BITDIGGER_SCRIPTS_DIR}, sink);
    REQUIRE(messages.size() == 1);
    INFO(messages.front());
    REQUIRE(sink.tools.count("py.invert") == 1);
    REQUIRE(sink.tools.count("py.column_stats") == 1);
    REQUIRE(sink.tools.count("py.parity") == 1);

    MemorySource src({0b1010'0000, 0xFF});
    auto [inv, r1] = runTool(*sink.tools["py.invert"], src, ParamValues{});
    CHECK(inv == "0101111100000000");

    ParamValues word;
    word.set("word", 4);
    auto [parity, r2] = runTool(*sink.tools["py.parity"], src, word);
    CHECK(parity == "10100" "00000" "11110" "11110");

    // Four 8-bit frames whose first nibble is constant 1010.
    MemorySource frames({0xA1, 0xA7, 0xA2, 0xAC});
    ParamValues min;
    min.set("min_frames", 2);
    auto [none, report] = runTool(*sink.tools["py.column_stats"], frames, min, RowGeometry{32, 8, 0});
    CHECK(none.empty());
    CHECK(report.find("4 frames of 8 bits") != std::string::npos);
    CHECK(report.find("never change: 0-3") != std::string::npos);

    // Settings are declared from Python.
    const auto params = sink.tools["py.parity"]->params();
    REQUIRE(params.size() == 1);
    CHECK(params[0].type == ParamDef::Type::Integer);
    CHECK(params[0].defaultValue == 7);
}

TEST_CASE("Python tools run on a worker thread and cannot call console functions", "[python][tools]") {
    auto& e = engine();
    const auto dir = std::filesystem::temp_directory_path() / "bitdigger_py_test";
    std::filesystem::create_directories(dir);
    {
        std::ofstream f(dir / "t.py");
        f << "import bitdigger as bd\n"
             "@bd.tool('t.count', 'Count', params=[bd.Choice('what', 'What', ['ones', 'zeros'], 1)])\n"
             "def count(bits, params, ctx):\n"
             "    n = int((bits == (0 if params['what'] else 1)).sum())\n"
             "    return f'{n} of {ctx.end - ctx.start}'\n"
             "@bd.tool('t.bad', 'Bad')\n"
             "def bad(bits, params, ctx):\n"
             "    return bd.data()\n";
    }
    Sink sink;
    e.loadToolScripts({dir.string()}, sink);
    REQUIRE(sink.tools.size() == 2);

    MemorySource src({0x0F});
    ParamValues zeros;
    zeros.set("what", 1);
    std::string report;
    std::thread worker([&] { report = runTool(*sink.tools["t.count"], src, zeros).second; });
    worker.join();
    CHECK(report == "4 of 8");

    std::string error;
    try {
        runTool(*sink.tools["t.bad"], src, ParamValues{});
    } catch (const std::exception& ex) {
        error = ex.what();
    }
    CHECK(error.find("only available in the console") != std::string::npos);
    sink.tools.clear();
    std::filesystem::remove_all(dir);
}
