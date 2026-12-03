// SPDX-License-Identifier: GPL-3.0-or-later
#include "agent/Benchmark.h"

#include "agent/AgentTools.h"
#include "coding/Lfsr.h"
#include "core/BitWriter.h"
#include "core/ColumnStats.h"
#include "core/FrameFinder.h"
#include "core/Positions.h"
#include "core/Randomness.h"
#include "core/Signatures.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

#include <random>

namespace bd::agent {

namespace {

std::shared_ptr<const BitSource> fromBytes(const std::vector<std::uint8_t>& bytes, const char* name) {
    return std::make_shared<MemorySource>(bytes, name);
}

std::vector<std::uint8_t> tsPackets(std::mt19937& rng, int packets, int junk) {
    std::vector<std::uint8_t> v;
    for (int i = 0; i < junk; ++i) v.push_back(static_cast<std::uint8_t>(rng()));
    for (int p = 0; p < packets; ++p) {
        v.push_back(0x47);
        v.push_back(0x01);
        v.push_back(0x00);
        v.push_back(static_cast<std::uint8_t>(0x10 | (p & 15)));
        for (int i = 4; i < 188; ++i) v.push_back(static_cast<std::uint8_t>(rng()));
    }
    return v;
}

QString hex(const std::string& bits) {
    QString s = QStringLiteral("0x");
    for (std::size_t i = 0; i + 4 <= bits.size(); i += 4) {
        int v = 0;
        for (int k = 0; k < 4; ++k) v = v * 2 + (bits[i + static_cast<std::size_t>(k)] == '1');
        s += QString::number(v, 16).toUpper();
    }
    return s;
}

/// A workspace with one tab: the case's data, so agent tools (scan_transforms) run on it.
class OneTab : public Workspace {
public:
    OneTab(std::shared_ptr<const BitSource> src, std::vector<const ITool*> tools) : m_tools(std::move(tools)) {
        m_tab.id = 1;
        m_tab.title = QStringLiteral("benchmark");
        m_tab.source = std::move(src);
        m_tab.geometry = RowGeometry{m_tab.source->bitSize(), 8, 0};
        m_tab.current = true;
        m_tab.indexBase = 0;
    }
    std::vector<TabSnapshot> tabs() const override { return {m_tab}; }
    std::vector<const ITool*> analysisTools() const override { return m_tools; }
    DataPolicy policy() const override { return DataPolicy{DataPolicy::Level::Full}; }

private:
    TabSnapshot m_tab;
    std::vector<const ITool*> m_tools;
};

/// The first line of scan_transforms' ranking.
QString bestTransform(const BenchmarkCase& c, const std::vector<const ITool*>& tools, const QString& pattern = {}) {
    OneTab ws(c.data, tools);
    QJsonObject args{{"sample_bits", 1 << 19}};
    if (!pattern.isEmpty()) args["pattern"] = pattern;
    auto p = prepareCall(QStringLiteral("scan_transforms"), args, ws);
    if (!std::holds_alternative<CallJob>(p)) return {};
    JobControl control;
    const CallResult r = std::get<CallJob>(p)(control);
    return r.text.section(QLatin1Char('\n'), 1, 1).trimmed();
}

} // namespace

std::vector<BenchmarkCase> benchmarkCases() {
    std::vector<BenchmarkCase> cases;
    std::mt19937 rng(20261203);
    auto add = [&](QString name, QString description, std::shared_ptr<const BitSource> data, QJsonObject answer) {
        cases.push_back({std::move(name), std::move(description), std::move(data), std::move(answer)});
    };

    add("ts_plain", "MPEG transport stream, 13 bytes of junk before the first packet", fromBytes(tsPackets(rng, 400, 13), "ts_plain"),
        {{"format", "MPEG transport stream"}, {"period", 1504}, {"shift", 104}, {"sync", "0x47"},
         {"fields", QJsonArray{"sync 0-7", "PID 11-23", "continuity counter 28-31"}}});

    {
        auto v = tsPackets(rng, 400, 0);
        for (auto& b : v) {
            std::uint8_t r = 0;
            for (int k = 0; k < 8; ++k) r = static_cast<std::uint8_t>((r << 1) | ((b >> k) & 1));
            b = r;
        }
        add("ts_lsb_first", "MPEG transport stream written least significant bit first", fromBytes(v, "ts_lsb"),
            {{"format", "MPEG transport stream"}, {"period", 1504}, {"transform", "bit order reversed in each byte"}, {"sync", "0x47 (0xE2 as stored)"}});
    }
    {
        const auto v = tsPackets(rng, 400, 0);
        BitWriter w;
        bool level = false;
        for (std::uint8_t b : v)
            for (int k = 7; k >= 0; --k) {
                if ((b >> k) & 1) level = !level;
                w.writeBit(level);
            }
        add("ts_nrzi", "MPEG transport stream, NRZ-I encoded (a 1 is a change)", w.finish("ts_nrzi"),
            {{"format", "MPEG transport stream"}, {"period", 1504}, {"transform", "NRZ-I decode (a change = 1)"}});
    }
    {
        // CCSDS-like: ASM + 1111 bytes, scrambled with the CCSDS randomizer restarted at every frame.
        std::vector<std::uint8_t> v;
        const auto poly = *coding::parsePolynomial("x^8 + x^7 + x^5 + x^3 + 1");
        for (int f = 0; f < 80; ++f) {
            for (std::uint8_t b : {0x1A, 0xCF, 0xFC, 0x1D}) v.push_back(b);
            coding::Scrambler s(poly, coding::Scrambler::Type::Additive, false, std::vector<std::uint8_t>(8, 1));
            for (int i = 0; i < 1111; ++i) {
                std::uint8_t plain = i < 6 ? static_cast<std::uint8_t>(0x40 + i) : static_cast<std::uint8_t>(i % 7 == 0 ? f : 0x55), out = 0;
                for (int k = 7; k >= 0; --k) out = static_cast<std::uint8_t>((out << 1) | (s.process((plain >> k) & 1) ? 1 : 0));
                v.push_back(out);
            }
        }
        add("ccsds_scrambled", "CCSDS frames: ASM 0x1ACFFC1D and 1111 bytes scrambled with the CCSDS randomizer", fromBytes(v, "ccsds"),
            {{"format", "CCSDS frames (ASM 0x1ACFFC1D)"}, {"period", 32 + 1111 * 8}, {"sync", "0x1ACFFC1D"},
             {"transform", "CCSDS randomizer x^8+x^7+x^5+x^3+1, all ones seed, restarted after every ASM"}});
    }
    {
        std::vector<std::uint8_t> v;
        for (int i = 0; i < 51; ++i) v.push_back(static_cast<std::uint8_t>(rng()));
        for (int f = 0; f < 300; ++f) {
            v.push_back(0xC3);
            v.push_back(0x5A);
            v.push_back(static_cast<std::uint8_t>(f));
            for (int i = 3; i < 128; ++i) v.push_back(static_cast<std::uint8_t>(rng()));
        }
        add("custom_telemetry", "A made-up telemetry format: 16-bit sync 0xC35A, an 8-bit frame counter, 125 random bytes; 51 junk "
                                "bytes first",
            fromBytes(v, "custom"),
            {{"period", 1024}, {"shift", 408}, {"sync", "0xC35A"}, {"fields", QJsonArray{"sync 0-15", "frame counter 16-23 (counts up, wraps)"}}});
    }
    {
        BitWriter w;
        for (int s = 0; s < 400; ++s) {
            w.writeBits(0x8B, 8);
            for (int k = 8; k < 300; ++k) w.writeBit(rng() & 1);
        }
        add("gps_lnav", "GPS L1 C/A navigation subframes (TLM preamble 10001011 every 300 bits)", w.finish("gps"),
            {{"format", "GPS L1 C/A navigation message"}, {"period", 300}, {"sync", "0x8B"}});
    }
    {
        // HDLC: idle flags, bit-stuffed frames of random bytes.
        BitWriter w;
        for (int f = 0; f < 300; ++f) {
            for (int k = 0; k < 3; ++k) w.writeBits(0x7E, 8);
            int ones = 0;
            const int len = 20 + static_cast<int>(rng() % 60);
            for (int i = 0; i < len; ++i) {
                const std::uint8_t b = static_cast<std::uint8_t>(rng());
                for (int k = 7; k >= 0; --k) {
                    const bool bit = (b >> k) & 1;
                    w.writeBit(bit);
                    ones = bit ? ones + 1 : 0;
                    if (ones == 5) {
                        w.writeBit(false);
                        ones = 0;
                    }
                }
            }
        }
        add("hdlc", "Synchronous HDLC: 0x7E flags and bit-stuffed frames of different lengths", w.finish("hdlc"),
            {{"format", "HDLC / PPP flags (0x7E)"}, {"sync", "0x7E"}, {"period", "none (frames of varying length)"}});
    }
    {
        std::string text;
        for (int i = 0; i < 40; ++i) {
            char body[96];
            std::snprintf(body, sizeof body, "GPGGA,1200%02d,4807.%03d,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,", i, 38 + i);
            unsigned sum = 0;
            for (const char* c = body; *c; ++c) sum ^= static_cast<unsigned char>(*c);
            char line[128];
            std::snprintf(line, sizeof line, "$%s*%02X\r\n", body, sum);
            text += line;
        }
        add("nmea", "NMEA 0183 GGA sentences (a GPS receiver's text output)", fromBytes(std::vector<std::uint8_t>(text.begin(), text.end()), "nmea"),
            {{"format", "NMEA 0183"}, {"positions", 40}, {"first", "48.1173 N, 11.5167 E, 545.4 m"}});
    }
    {
        std::vector<std::uint8_t> v(400000);
        for (auto& b : v) b = static_cast<std::uint8_t>(rng());
        add("random", "Random bytes (as encrypted or well-compressed data look)", fromBytes(v, "random"),
            {{"format", "none: no structure"}, {"randomness", "passes"}});
    }
    return cases;
}

std::vector<BenchmarkCheck> runBenchmark(const std::vector<const ITool*>& tools) {
    std::vector<BenchmarkCheck> out;
    const bool haveScrambler = std::any_of(tools.begin(), tools.end(), [](const ITool* t) { return t->info().id == "coding.scrambler"; });
    (void)haveScrambler;
    for (const BenchmarkCase& c : benchmarkCases()) {
        const BitSource& src = *c.data;
        JobControl control;
        auto check = [&](const QString& what, bool ok, const QString& got) { out.push_back({c.name, what, ok, got}); };
        const auto frames = findFrameStructure(src, FrameFinderOptions{}, control);
        const auto matches = matchSignatures(src, 0, src.bitSize(), builtinSignatures(), control);
        const QString topFormat = matches.empty() ? QStringLiteral("none") : QString::fromStdString(builtinSignatures()[matches.front().index].name);
        const QString frameText = frames.empty() ? QStringLiteral("none")
                                                 : QStringLiteral("period %1, shift %2, sync %3")
                                                       .arg(frames.front().period)
                                                       .arg(frames.front().shift)
                                                       .arg(frames.front().sync.empty() ? QStringLiteral("-") : hex(frames.front().sync.substr(0, 32)));
        const QJsonObject& a = c.answer;
        if (a.value("period").isDouble() && c.name != QLatin1String("ts_nrzi"))
            check(QStringLiteral("frame length %1").arg(a.value("period").toInt()), !frames.empty() && frames.front().period == static_cast<std::uint64_t>(a.value("period").toInt()),
                  frameText);
        if (a.value("shift").isDouble())
            check(QStringLiteral("frames start at bit %1").arg(a.value("shift").toInt()), !frames.empty() && frames.front().shift == static_cast<std::uint64_t>(a.value("shift").toInt()),
                  frameText);
        if (c.name == QLatin1String("ts_plain") || c.name == QLatin1String("ccsds_scrambled") || c.name == QLatin1String("gps_lnav") ||
            c.name == QLatin1String("hdlc"))
            check(QStringLiteral("recognised as %1").arg(a.value("format").toString()), topFormat == a.value("format").toString(), topFormat);
        if (c.name == QLatin1String("custom_telemetry")) {
            check(QStringLiteral("sync 0xC35A"), !frames.empty() && frames.front().sync.substr(0, 16) == "1100001101011010", frameText);
            bool counter = false;
            if (!frames.empty()) {
                const ColumnStats st = computeColumnStats(src, RowGeometry{src.bitSize(), frames.front().period, frames.front().shift}, 0, 4000, control);
                for (const auto& seg : columnSegments(st))
                    counter = counter || (seg.kind == ColumnKind::Counter && seg.offset <= 23 && seg.offset + seg.length >= 20);
            }
            check(QStringLiteral("frame counter in bits 16-23"), counter, counter ? QStringLiteral("counter found") : QStringLiteral("not found"));
        }
        if (c.name == QLatin1String("ts_lsb_first")) {
            const QString t = bestTransform(c, tools, QStringLiteral("0x47"));
            check(QStringLiteral("transform: bit order"), t.contains(QLatin1String("bit order reversed")), t.section(QLatin1Char(':'), 0, 0));
        }
        if (c.name == QLatin1String("ts_nrzi")) {
            // The frames only show after decoding: a 1 is a change of level.
            BitWriter w;
            for (BitPos i = 0; i < src.bitSize(); ++i) w.writeBit(readBit(src, i) != (i ? readBit(src, i - 1) : false));
            const auto decoded = w.finish("ts_nrzi decoded");
            const auto df = findFrameStructure(*decoded, FrameFinderOptions{}, control);
            check(QStringLiteral("frame length 1504 after NRZ-I decode"), !df.empty() && df.front().period == 1504,
                  df.empty() ? QStringLiteral("none") : QStringLiteral("period %1").arg(df.front().period));
            const QString t = bestTransform(c, tools);
            check(QStringLiteral("transform: NRZ-I"), t.contains(QLatin1String("NRZ-I decode (a change = 1)")), t.section(QLatin1Char(':'), 0, 0));
        }
        if (c.name == QLatin1String("random")) {
            check(QStringLiteral("no frame structure"), frames.empty(), frameText);
            check(QStringLiteral("no known format"), matches.empty(), topFormat);
            const auto rep = randomnessTests(src, 0, src.bitSize(), control);
            check(QStringLiteral("randomness tests pass"), rep.failed() <= 1, QString::fromStdString(rep.verdict()));
        }
        if (c.name == QLatin1String("nmea")) {
            std::vector<std::uint8_t> bytes(src.data(), src.data() + src.byteSize());
            const auto pos = findPositionReports(bytes, control);
            check(QStringLiteral("40 positions"), pos.size() == 40, QString::number(pos.size()));
        }
    }
    return out;
}

QString benchmarkReport(const std::vector<BenchmarkCheck>& checks) {
    QString s;
    int passed = 0;
    for (const auto& c : checks) {
        s += QStringLiteral("%1 %2 %3  (%4)\n").arg(c.caseName, -18).arg(c.what, -42).arg(c.passed ? QStringLiteral("ok  ") : QStringLiteral("FAIL"), c.got);
        passed += c.passed;
    }
    s += QStringLiteral("Score: %1 of %2 checks passed.\n").arg(passed).arg(checks.size());
    return s;
}

bool writeBenchmark(const QString& folder, QString* error) {
    QDir().mkpath(folder);
    QJsonArray answers;
    for (const BenchmarkCase& c : benchmarkCases()) {
        QFile f(QDir(folder).filePath(c.name + QStringLiteral(".bin")));
        if (!f.open(QIODevice::WriteOnly)) {
            if (error) *error = f.errorString();
            return false;
        }
        f.write(reinterpret_cast<const char*>(c.data->data()), static_cast<qint64>(c.data->byteSize()));
        QJsonObject a = c.answer;
        a["file"] = c.name + QStringLiteral(".bin");
        a["description"] = c.description;
        a["bits"] = static_cast<qint64>(c.data->bitSize());
        answers.append(a);
    }
    QFile json(QDir(folder).filePath(QStringLiteral("answers.json")));
    if (!json.open(QIODevice::WriteOnly)) {
        if (error) *error = json.errorString();
        return false;
    }
    json.write(QJsonDocument(QJsonObject{{"benchmark", "BitDigger known captures"}, {"cases", answers}}).toJson());
    QFile readme(QDir(folder).filePath(QStringLiteral("README.md")));
    if (readme.open(QIODevice::WriteOnly)) {
        readme.write(
            "# BitDigger benchmark: captures with known answers\n\n"
            "Each `*.bin` is a capture; `answers.json` holds what is in it (format, frame length in bits, where frames\n"
            "start, sync word, transforms that must be undone, fields). To score an AI agent:\n\n"
            "1. Open one file at a time (in BitDigger with AI agent access on, or `bitdigger-mcp --headless --root <this folder>`).\n"
            "2. Ask the agent the same question every time, e.g. \"What is in this file? Find the frame structure and anything that\n"
            "   must be undone first.\" Do not hint at the answer.\n"
            "3. Compare its final answer with `answers.json`: one point per fact it got right (format, frame length, frame start,\n"
            "   sync word, transform, each field). Note the number of tool calls and the cost.\n"
            "4. Compare agents (or the same agent with and without BitDigger) on the total.\n\n"
            "`bitdigger-mcp --benchmark` scores BitDigger's own analysis on the same cases.\n");
    }
    return true;
}

} // namespace bd::agent
