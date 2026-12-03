// SPDX-License-Identifier: GPL-3.0-or-later
// AI agent access: the agent tools, the MCP protocol and the bitdigger-mcp bridge talking to a running server.

#include "agent/AgentServer.h"
#include "agent/AgentTools.h"
#include "agent/ChatAgent.h"
#include "agent/Knowledge.h"
#include "agent/McpHttpServer.h"
#include "agent/McpServer.h"
#include "core/BitSource.h"
#include "core/BitWriter.h"
#include "tools/BuiltinTools.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUuid>

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <random>

using namespace bd;
using namespace bd::agent;

namespace {

/// Transport-stream-like data: 188-byte packets starting with 0x47, a 4-bit counter in byte 3, random payload.
std::shared_ptr<const BitSource> tsData(int packets, unsigned seed = 5) {
    std::mt19937 rng(seed);
    std::vector<std::uint8_t> bytes;
    for (int p = 0; p < packets; ++p) {
        bytes.push_back(0x47);
        bytes.push_back(0x01);
        bytes.push_back(0x00);
        bytes.push_back(static_cast<std::uint8_t>(0x10 | (p & 0x0F)));
        for (int i = 4; i < 188; ++i) bytes.push_back(static_cast<std::uint8_t>(rng()));
    }
    return std::make_shared<MemorySource>(std::move(bytes), "ts");
}

class ToolList : public ToolSink {
public:
    void add(std::unique_ptr<ITool> t) override { tools.push_back(std::move(t)); }
    std::vector<std::unique_ptr<ITool>> tools;
};

class FakeWorkspace : public Workspace {
public:
    FakeWorkspace() { registerBuiltinTools(m_tools); }
    std::vector<TabSnapshot> tabs() const override { return m_tabs; }
    std::vector<const ITool*> analysisTools() const override {
        std::vector<const ITool*> out;
        for (const auto& t : m_tools.tools) out.push_back(t.get());
        return out;
    }
    DataPolicy policy() const override { return m_policy; }

    std::vector<TabSnapshot> m_tabs;
    DataPolicy m_policy;
    ToolList m_tools;
};

TabSnapshot tab(int id, std::shared_ptr<const BitSource> src, std::uint64_t rowBits, bool current) {
    TabSnapshot t;
    t.id = id;
    t.title = QStringLiteral("tab%1").arg(id);
    t.source = std::move(src);
    t.geometry = RowGeometry{t.source->bitSize(), rowBits, 0};
    t.current = current;
    return t;
}

CallResult call(const QString& name, const QJsonObject& args, Workspace& ws) {
    auto p = prepareCall(name, args, ws);
    if (auto* r = std::get_if<CallResult>(&p)) return *r;
    if (std::holds_alternative<ActionRequest>(p)) return {QStringLiteral("action"), true, {}};
    JobControl control;
    return std::get<CallJob>(p)(control);
}

bool has(const CallResult& r, const char* text) {
    return r.text.contains(QLatin1String(text));
}

} // namespace

TEST_CASE("Agent tools read tabs, respect the data policy and find structure", "[agent]") {
    FakeWorkspace ws;
    ws.m_tabs.push_back(tab(1, tsData(400), 1504, true));
    ws.m_tabs.push_back(tab(2, tsData(10, 9), 8, false));

    SECTION("list and summary") {
        const auto r = call("list_tabs", {}, ws);
        INFO(r.text.toStdString());
        CHECK_FALSE(r.isError);
        CHECK(has(r, "tab 1 (current) \"tab1\": 601600 bits"));
        CHECK(has(r, "columns 1504"));
        CHECK(has(r, "tab 2 \"tab2\""));
        const auto s = call("tab_summary", {{"tab", 2}}, ws);
        INFO(s.text.toStdString());
        CHECK(has(s, "Size: 15040 bits (1880 bytes)"));
        CHECK(has(s, "Byte entropy"));
        CHECK(has(s, "count from 0"));
        CHECK(call("tab_summary", {{"tab", 7}}, ws).isError);
    }

    SECTION("raw bits follow the policy") {
        const auto r = call("read_bits", {{"start", 0}, {"length", 64}}, ws);
        INFO(r.text.toStdString());
        CHECK_FALSE(r.isError);
        CHECK(has(r, "0: 47 01 00 10"));
        CHECK(has(call("read_bits", {{"start", 1}, {"length", 7}, {"format", "binary"}}, ws), "1: 1000111"));

        ws.m_policy.maxBitsPerCall = 32;
        const auto big = call("read_bits", {{"start", 0}, {"length", 64}}, ws);
        CHECK(big.isError);
        CHECK(big.text.contains(QLatin1String("at most 32 raw bits")));

        ws.m_policy.maxBitsPerCall = 8192;
        ws.m_policy.selectionOnly = true;
        CHECK(call("read_bits", {{"start", 0}, {"length", 8}}, ws).isError); // nothing selected
        ws.m_tabs[0].hasSelection = true;
        ws.m_tabs[0].selectionStart = 0;
        ws.m_tabs[0].selectionEnd = 1504;
        CHECK_FALSE(call("read_bits", {{"start", 0}, {"length", 8}}, ws).isError);
        CHECK(call("read_bits", {{"start", 1500}, {"length", 8}}, ws).isError);
        CHECK_FALSE(call("read_bits", {{"selection", true}}, ws).isError);

        ws.m_policy.level = DataPolicy::Level::StatisticsOnly;
        const auto stats = call("read_rows", {{"rows", 2}}, ws);
        CHECK(stats.isError);
        CHECK(stats.text.contains(QLatin1String("statistics only")));
        const auto cols = call("column_statistics", {}, ws);
        CHECK_FALSE(cols.isError);
        CHECK(cols.text.contains(QLatin1String("value hidden")));
    }

    SECTION("rows, with packet lengths") {
        auto& t = ws.m_tabs[0];
        std::vector<std::uint64_t> lengths(400, 1504);
        lengths[1] = 16;
        t.lengths = makePacketLengths(1504, lengths);
        const auto r = call("read_rows", {{"first_row", 0}, {"rows", 3}, {"columns", 32}}, ws);
        INFO(r.text.toStdString());
        CHECK_FALSE(r.isError);
        CHECK(has(r, "row 0 @0 [1504 bits]: 47 01 00 10"));
        CHECK(has(r, "row 1 @1504 [16 bits]: 47 01\n"));
        CHECK(has(r, "row 2 @3008 [1504 bits]: 47 01 00 12"));
        const auto s = call("tab_summary", {}, ws);
        CHECK(has(s, "400 packets of 2 bytes to 188 bytes, most common 188 bytes (399 packets)"));
        // Another width for one call; packet lengths no longer apply.
        const auto w = call("read_rows", {{"row_bits", 8}, {"rows", 2}}, ws);
        CHECK(has(w, "row 1 @8: 01"));
    }

    SECTION("statistics, columns, autocorrelation, search") {
        const auto b = call("bit_statistics", {{"start", 32}, {"length", 1472}}, ws);
        INFO(b.text.toStdString());
        CHECK(has(b, "Ones: "));
        CHECK(has(b, "Longest run of 0s"));

        const auto c = call("column_statistics", {}, ws);
        INFO(c.text.toStdString());
        CHECK(has(c, "400 complete rows"));
        CHECK(has(c, "0-27 (28 bits): constant = 0x4701001"));
        CHECK(has(c, "28-31 (4 bits): counter, MSB first"));
        CHECK(has(c, "32-1503 (1472 bits): random"));

        const auto a = call("autocorrelation", {{"max_lag", 4000}}, ws);
        INFO(a.text.toStdString());
        CHECK(has(a, "Likely period: 1504 bits"));

        const auto s = call("search_pattern", {{"pattern", "0x470100"}}, ws);
        INFO(s.text.toStdString());
        CHECK(has(s, ": 400 hits"));
        CHECK(has(s, "1504 (188 bytes): 399"));
        CHECK(has(s, "Column inside the tab's rows of 1504 bits (shift 0): 0: 100.0 %"));
        CHECK(call("search_pattern", {{"pattern", "zz"}}, ws).isError);
    }

    SECTION("analysis tools") {
        const auto l = call("list_analysis_tools", {{"query", "xor"}}, ws);
        INFO(l.text.toStdString());
        CHECK(has(l, "bits.xor"));
        const auto d = call("list_analysis_tools", {{"tool", "bits.xor"}}, ws);
        CHECK(has(d, "format (choice)"));
        const auto r = call("run_analysis_tool",
                            {{"tool", "bits.xor"}, {"params", QJsonObject{{"key", "FF"}, {"format", "hex"}}}, {"start", 0}, {"length", 64}}, ws);
        INFO(r.text.toStdString());
        CHECK_FALSE(r.isError);
        CHECK(has(r, "Output: 64 bits"));
        CHECK(has(r, "preview (first 64 bits, hex): B8 FE FF EF"));

        // Runs are counted; tools an agent wrote say so (and how much they are used) in the list.
        const auto usage = loadToolUsage();
        REQUIRE(usage.count("bits.xor"));
        CHECK(usage.at("bits.xor").agentRuns >= 1);
        CHECK_FALSE(has(l, "written by an AI agent"));
        updateToolUsage("bits.xor", [](ToolUsage& u) {
            u.agentWritten = true;
            u.written = "2026-12-01T10:00:00";
        });
        const auto l2 = call("list_analysis_tools", {{"query", "xor"}}, ws);
        INFO(l2.text.toStdString());
        CHECK(has(l2, "[written by an AI agent on 2026-12-01; used "));
        CHECK(has(l2, " by agents on 1 file"));
        const auto bad = call("run_analysis_tool", {{"tool", "bits.xor"}, {"params", QJsonObject{{"nope", 1}}}}, ws);
        CHECK(bad.isError);
        CHECK(bad.text.contains(QLatin1String("Unknown parameter \"nope\"")));
        const auto badChoice = call("run_analysis_tool", {{"tool", "bits.xor"}, {"params", QJsonObject{{"format", "octal"}}}}, ws);
        CHECK(badChoice.isError);
        ws.m_policy.level = DataPolicy::Level::StatisticsOnly;
        const auto noPreview = call("run_analysis_tool", {{"tool", "bits.xor"}, {"length", 64}}, ws);
        CHECK_FALSE(noPreview.text.contains(QLatin1String("preview")));
        CHECK(call("run_analysis_tool", {{"tool", "no.such"}}, ws).isError);
    }
}

TEST_CASE("Composite agent tools: frame structure, field statistics, transforms", "[agent][composite]") {
    FakeWorkspace ws;
    // Tab 1: TS packets with a length field (byte 1 = 20..22) and packet lengths from it (bytes + 0).
    std::vector<std::uint8_t> bytes;
    std::mt19937 rng(3);
    std::vector<std::uint64_t> lengths;
    for (int p = 0; p < 300; ++p) {
        bytes.push_back(0x47);
        bytes.push_back(static_cast<std::uint8_t>(20 + p % 3));
        bytes.push_back(static_cast<std::uint8_t>(p & 0xFF)); // counter
        for (int i = 3; i < 188; ++i) bytes.push_back(static_cast<std::uint8_t>(rng()));
        lengths.push_back((20 + p % 3) * 8 + 16);
    }
    auto t1 = tab(1, std::make_shared<MemorySource>(bytes, "a"), 1504, true);
    t1.fields = {{"sync", 0, 8}, {"len", 8, 8}, {"count", 16, 8}};
    t1.lengths = makePacketLengths(1504, lengths);
    ws.m_tabs.push_back(t1);
    // Tab 2: the same TS bytes, NRZ-I encoded (a 1 = a change).
    std::vector<std::uint8_t> nrzi;
    {
        BitWriter w;
        bool level = false;
        for (std::uint8_t b : bytes)
            for (int k = 7; k >= 0; --k) {
                if ((b >> k) & 1) level = !level;
                w.writeBit(level);
            }
        auto src = w.finish("n");
        ws.m_tabs.push_back(tab(2, src, 8, false));
    }

    auto r = call("find_frame_structure", {{"tab", 1}}, ws);
    INFO(r.text.toStdString());
    CHECK(r.text.contains("1. period 1504 bits (188 bytes)"));
    CHECK(r.text.contains("frames start at shift 0"));
    CHECK(r.text.contains("set_view {columns: 1504, shift: 0}"));

    r = call("field_statistics", {{"tab", 1}}, ws);
    INFO(r.text.toStdString());
    CHECK(r.text.contains("sync (bits 0-7, 8 bits): 300 rows, 1 distinct values, 71..71"));
    CHECK(r.text.contains("constant: 71 (0x47)"));
    CHECK(r.text.contains("counts up by 1 per row in 100.0 %"));
    CHECK(r.text.contains("length = value x 8 bits + 16 bits (a length field)"));
    CHECK(call("field_statistics", {{"tab", 1}, {"field", "nope"}}, ws).isError);
    r = call("field_statistics", {{"tab", 1}, {"offset", 16}, {"length", 8}}, ws);
    CHECK(r.text.contains("counts up"));

    r = call("scan_transforms", {{"tab", 2}}, ws);
    INFO(r.text.toStdString());
    const QString firstLine = r.text.section('\n', 1, 1);
    CHECK(firstLine.contains("NRZ-I decode (a change = 1)"));
    CHECK(firstLine.contains("at lag 1504"));
    CHECK(r.text.contains("not Manchester"));
    r = call("scan_transforms", {{"tab", 1}, {"pattern", "0xB8"}}, ws); // the inverted sync byte
    INFO(r.text.toStdString());
    CHECK(r.text.section('\n', 1, 1).contains("inverted"));

    // A picture of the rows: one pixel per bit (scaled down: 1504 bits -> 2 bits per pixel), field bars on top.
    r = call("render_view", {{"tab", 1}, {"rows", 100}}, ws);
    INFO(r.text.toStdString());
    REQUIRE_FALSE(r.isError);
    QImage img = QImage::fromData(r.png, "PNG");
    REQUIRE_FALSE(img.isNull());
    CHECK(img.width() == 752);
    CHECK(img.height() == 106);
    CHECK(r.text.contains("each pixel is 2 bits"));
    CHECK(r.text.contains("blue = sync"));
    CHECK(r.text.contains("Blue = padding"));
    r = call("render_view", {{"tab", 1}, {"rows", 16}, {"columns", 32}}, ws);
    img = QImage::fromData(r.png, "PNG");
    CHECK(img.width() == 32 * 8);                         // small pictures are enlarged (at most 8x)
    CHECK(img.pixelColor(0, 6) == QColor(Qt::white));      // row 0 starts with 0x47 = 0100 0111: bit 0 is 0
    CHECK(img.pixelColor(8, 6) == QColor(Qt::black));      // bit 1 is 1
    CHECK(img.pixelColor(8, 0) == QColor(52, 152, 219));   // the sync field's bar
    ws.m_policy.maxImageBits = 10000;
    r = call("render_view", {{"tab", 1}}, ws);
    CHECK(r.text.contains("rows 0-5 "));       // capped at 10000 bits: 6 rows of 1504
    ws.m_policy.allowImages = false;
    CHECK(call("render_view", {{"tab", 1}}, ws).isError);
    ws.m_policy.allowImages = true;

    ws.m_policy.level = DataPolicy::Level::StatisticsOnly;
    CHECK(call("render_view", {{"tab", 1}}, ws).isError);
    r = call("field_statistics", {{"tab", 1}, {"field", "sync"}}, ws);
    CHECK_FALSE(r.text.contains("71"));
    r = call("find_frame_structure", {{"tab", 1}}, ws);
    CHECK(r.text.contains("value hidden"));
}

TEST_CASE("MCP protocol: initialize, list, call, errors", "[agent][mcp]") {
    std::vector<QJsonObject> sent;
    std::vector<QJsonObject> calls;
    QJsonValue cancelled;
    McpServer mcp(QStringLiteral("bitdigger"), [&](const QJsonObject& m) { sent.push_back(m); },
                  [&](const QJsonObject& r) { calls.push_back(r); }, [&](const QJsonValue& id) { cancelled = id; });
    mcp.handleLine(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}})");
    REQUIRE(sent.size() == 1);
    CHECK(sent[0]["result"].toObject()["protocolVersion"].toString() == "2025-06-18");
    CHECK(sent[0]["result"].toObject()["capabilities"].toObject().contains("tools"));
    mcp.handleLine(R"({"jsonrpc":"2.0","id":2,"method":"initialize","params":{"protocolVersion":"1999-01-01"}})");
    CHECK(sent[1]["result"].toObject()["protocolVersion"].toString() == McpServer::protocolVersions().front());
    mcp.handleLine(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
    CHECK(sent.size() == 2);
    mcp.handleLine(R"({"jsonrpc":"2.0","id":"a","method":"tools/list"})");
    const QJsonArray tools = sent[2]["result"].toObject()["tools"].toArray();
    CHECK(tools.size() == 28);
    int actions = 0;
    for (const QJsonValue& t : tools) actions += t["annotations"].toObject()["readOnlyHint"].toBool() ? 0 : 1;
    CHECK(actions == 11);
    for (const QJsonValue& t : tools) {
        CHECK(t["inputSchema"].toObject()["type"].toString() == "object");
        CHECK_FALSE(t["description"].toString().isEmpty());
    }
    mcp.handleLine(R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"list_tabs","arguments":{}}})");
    CHECK(calls.size() == 1);
    mcp.handleLine(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":3}})");
    CHECK(cancelled.toInt() == 3);
    mcp.handleLine(R"({"jsonrpc":"2.0","id":4,"method":"bogus"})");
    CHECK(sent.back()["error"].toObject()["code"].toInt() == -32601);
    mcp.handleLine("not json");
    CHECK(sent.back()["error"].toObject()["code"].toInt() == -32700);
    mcp.handleLine(R"({"jsonrpc":"2.0","id":5,"method":"ping"})");
    CHECK(sent.back()["result"].isObject());
}

namespace {
/// Drives bitdigger-mcp over stdin/stdout like an AI client.
struct BridgeClient {
    QProcess process;
    QByteArray buffer;
    explicit BridgeClient(const QString& socket, const QStringList& args = {}) {
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("BITDIGGER_MCP_SOCKET", socket);
        process.setProcessEnvironment(env);
        process.start(QStringLiteral(BITDIGGER_MCP_BRIDGE), args);
        REQUIRE(process.waitForStarted(5000));
    }
    ~BridgeClient() {
        process.closeWriteChannel();
        if (!process.waitForFinished(3000)) process.kill();
    }
    void send(const QJsonObject& m) { process.write(QJsonDocument(m).toJson(QJsonDocument::Compact) + '\n'); }
    /// The response to request `id` (skips notifications).
    QJsonObject response(int id, int timeoutMs = 10000) {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < timeoutMs) {
            qsizetype nl;
            while ((nl = buffer.indexOf('\n')) >= 0) {
                const QJsonObject m = QJsonDocument::fromJson(buffer.left(nl)).object();
                buffer.remove(0, nl + 1);
                if (m.value("id").toInt(-1) == id) return m;
            }
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            process.waitForReadyRead(20);
            buffer += process.readAllStandardOutput();
        }
        return {};
    }
    QString callText(int id, const QString& name, const QJsonObject& args, bool* isError = nullptr) {
        send({{"jsonrpc", "2.0"}, {"id", id}, {"method", "tools/call"}, {"params", QJsonObject{{"name", name}, {"arguments", args}}}});
        const QJsonObject r = response(id).value("result").toObject();
        if (isError) *isError = r.value("isError").toBool();
        return r.value("content").toArray().at(0).toObject().value("text").toString();
    }
};
} // namespace

TEST_CASE("bitdigger-mcp bridge forwards tool calls to the running application", "[agent][bridge]") {
    const QString socket = QStringLiteral("bitdigger-test-") + QUuid::createUuid().toString(QUuid::Id128).left(12);
    qputenv("BITDIGGER_MCP_SOCKET", socket.toUtf8());
    FakeWorkspace ws;
    ws.m_tabs.push_back(tab(1, tsData(50), 1504, true));
    AgentServer server(ws);
    int started = 0, finished = 0;
    QObject::connect(&server, &AgentServer::callStarted, [&] { ++started; });
    QObject::connect(&server, &AgentServer::callFinished, [&] { ++finished; });

    BridgeClient client(socket);
    client.send({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"},
                 {"params", QJsonObject{{"protocolVersion", "2025-06-18"}, {"capabilities", QJsonObject{}}}}});
    CHECK(client.response(1)["result"].toObject()["serverInfo"].toObject()["name"].toString() == "bitdigger");
    client.send({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}});

    // Not serving yet: a clear error, not a hang.
    bool isError = false;
    QString text = client.callText(2, "list_tabs", {}, &isError);
    CHECK(isError);
    CHECK(text.contains(QLatin1String("not running")));

    QString error;
    REQUIRE(server.start(&error));
    text = client.callText(3, "list_tabs", {}, &isError);
    INFO(text.toStdString());
    CHECK_FALSE(isError);
    CHECK(text.contains(QLatin1String("tab 1 (current)")));
    text = client.callText(4, "search_pattern", {{"pattern", "0x47"}, {"byte_aligned", true}}, &isError);
    CHECK_FALSE(isError);
    CHECK(text.contains(QLatin1String("1504 (188 bytes)")));
    CHECK(server.clientCount() == 1);
    CHECK(started == 2);
    CHECK(finished == 2);

    // A second application cannot take the socket over.
    AgentServer other(ws);
    CHECK_FALSE(other.start(&error));
    CHECK_FALSE(error.isEmpty());

    server.stop();
    text = client.callText(5, "list_tabs", {}, &isError);
    CHECK(isError);
}

namespace {
/// A workspace with one action ("set_view") that computes on a worker thread and waits for approval.
class ActionWorkspace : public FakeWorkspace {
public:
    std::variant<CallResult, ActionRequest> prepareAction(const QString& name, const QJsonObject& args) override {
        if (name != QLatin1String("set_view")) return CallResult{QStringLiteral("no"), true, {}};
        ActionRequest r;
        r.kind = ActionKind::View;
        r.title = QStringLiteral("Set columns to %1").arg(args.value("columns").toInt());
        const int columns = args.value("columns").toInt();
        r.compute = [columns](JobControl&) -> std::any { return columns * 2; };
        r.apply = [this](std::any& v) {
            applied = std::any_cast<int>(v);
            return CallResult{QStringLiteral("columns doubled: %1").arg(applied), false, QStringLiteral("ok")};
        };
        return r;
    }
    void requestApproval(int callId, const ActionRequest& request, std::function<void(bool, QString)> answer) override {
        titles.push_back(request.title);
        pending[callId] = std::move(answer);
    }
    void withdrawApproval(int callId) override {
        pending.erase(callId);
        ++withdrawn;
    }
    void answer(bool yes) {
        auto it = pending.begin();
        auto a = std::move(it->second);
        pending.erase(it);
        a(yes, yes ? QString() : QStringLiteral("not now"));
    }
    std::map<int, std::function<void(bool, QString)>> pending;
    QStringList titles;
    int applied = 0;
    int withdrawn = 0;
};
} // namespace

TEST_CASE("Agent actions wait for the user's approval", "[agent][bridge][actions]") {
    const QString socket = QStringLiteral("bitdigger-test-") + QUuid::createUuid().toString(QUuid::Id128).left(12);
    qputenv("BITDIGGER_MCP_SOCKET", socket.toUtf8());
    ActionWorkspace ws;
    ws.m_tabs.push_back(tab(1, tsData(5), 1504, true));
    AgentServer server(ws);
    REQUIRE(server.start());
    BridgeClient client(socket);
    client.send({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"}, {"params", QJsonObject{}}});
    client.response(1);

    // Approved: computed on a worker thread, then applied.
    client.send({{"jsonrpc", "2.0"}, {"id", 2}, {"method", "tools/call"},
                 {"params", QJsonObject{{"name", "set_view"}, {"arguments", QJsonObject{{"columns", 21}}}}}});
    QElapsedTimer t;
    t.start();
    while (ws.pending.empty() && t.elapsed() < 5000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    REQUIRE(ws.pending.size() == 1);
    CHECK(ws.titles.front() == "Set columns to 21");
    ws.answer(true);
    QJsonObject r = client.response(2).value("result").toObject();
    CHECK_FALSE(r.value("isError").toBool());
    CHECK(r.value("content").toArray().at(0).toObject().value("text").toString() == "columns doubled: 42");
    CHECK(ws.applied == 42);

    // Declined.
    bool isError = false;
    client.send({{"jsonrpc", "2.0"}, {"id", 3}, {"method", "tools/call"},
                 {"params", QJsonObject{{"name", "set_view"}, {"arguments", QJsonObject{{"columns", 5}}}}}});
    t.restart();
    while (ws.pending.empty() && t.elapsed() < 5000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    ws.answer(false);
    r = client.response(3).value("result").toObject();
    CHECK(r.value("isError").toBool());
    CHECK(r.value("content").toArray().at(0).toObject().value("text").toString().contains("not now"));
    CHECK(ws.applied == 42);

    // Cancelled by the client while waiting: the request is withdrawn.
    client.send({{"jsonrpc", "2.0"}, {"id", 4}, {"method", "tools/call"},
                 {"params", QJsonObject{{"name", "set_view"}, {"arguments", QJsonObject{{"columns", 7}}}}}});
    t.restart();
    while (ws.pending.empty() && t.elapsed() < 5000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    client.send({{"jsonrpc", "2.0"}, {"method", "notifications/cancelled"}, {"params", QJsonObject{{"requestId", 4}}}});
    r = client.response(4).value("result").toObject();
    CHECK(r.value("isError").toBool());
    CHECK(ws.withdrawn == 1);
    CHECK(ws.pending.empty());

    // A workspace without actions refuses them.
    FakeWorkspace plain;
    plain.m_tabs = ws.m_tabs;
    auto p = prepareCall("set_view", {{"columns", 8}}, plain);
    REQUIRE(std::holds_alternative<CallResult>(p));
    CHECK(std::get<CallResult>(p).isError);
    (void)isError;
}

namespace {
struct HttpReply {
    int status = 0;
    QJsonObject json;
    QByteArray session;
};
HttpReply post(QNetworkAccessManager& net, const QString& url, const QJsonObject& body, const QByteArray& token,
               const QByteArray& session = {}, const QByteArray& origin = {}, const QByteArray& verb = "POST") {
    QNetworkRequest req{QUrl(url)};
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("Accept", "application/json, text/event-stream");
    if (!token.isEmpty()) req.setRawHeader("Authorization", "Bearer " + token);
    if (!session.isEmpty()) req.setRawHeader("Mcp-Session-Id", session);
    if (!origin.isEmpty()) req.setRawHeader("Origin", origin);
    QNetworkReply* r = verb == "POST" ? net.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact))
                                      : net.sendCustomRequest(req, verb);
    QElapsedTimer t;
    t.start();
    while (!r->isFinished() && t.elapsed() < 10000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    HttpReply out;
    out.status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    out.json = QJsonDocument::fromJson(r->readAll()).object();
    out.session = r->rawHeader("Mcp-Session-Id");
    r->deleteLater();
    return out;
}
} // namespace

TEST_CASE("MCP over HTTP: token, origin, sessions, tool calls", "[agent][http]") {
    FakeWorkspace ws;
    ws.m_tabs.push_back(tab(1, tsData(300), 1504, true));
    AgentServer server(ws);
    const QString token = McpHttpServer::newToken();
    QString error;
    REQUIRE(server.http()->start(0, false, token, &error));
    const QString url = QStringLiteral("http://127.0.0.1:%1/mcp").arg(server.http()->port());
    QNetworkAccessManager net;
    const QByteArray tk = token.toLatin1();
    const QJsonObject init{{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", "2025-06-18"}}}};

    CHECK(post(net, url, init, {}).status == 401);
    CHECK(post(net, url, init, "wrong-token-wrong-token").status == 401);
    CHECK(post(net, url, init, tk, {}, "http://evil.example.com").status == 403);
    CHECK(post(net, QStringLiteral("http://127.0.0.1:%1/other").arg(server.http()->port()), init, tk).status == 404);

    const HttpReply r = post(net, url, init, tk, {}, "http://localhost:3000");
    REQUIRE(r.status == 200);
    CHECK(r.json["result"].toObject()["serverInfo"].toObject()["name"].toString() == "bitdigger");
    REQUIRE_FALSE(r.session.isEmpty());
    CHECK(server.clientCount() == 1);

    CHECK(post(net, url, {{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}, tk, r.session).status == 202);
    const HttpReply list = post(net, url, {{"jsonrpc", "2.0"}, {"id", 2}, {"method", "tools/list"}}, tk, r.session);
    CHECK(list.json["result"].toObject()["tools"].toArray().size() == 28);
    const HttpReply call = post(net, url,
                                {{"jsonrpc", "2.0"}, {"id", 3}, {"method", "tools/call"},
                                 {"params", QJsonObject{{"name", "autocorrelation"}, {"arguments", QJsonObject{{"max_lag", 3200}}}}}},
                                tk, r.session);
    REQUIRE(call.status == 200);
    INFO(QJsonDocument(call.json).toJson().toStdString());
    CHECK(call.json["result"].toObject()["content"].toArray().at(0).toObject()["text"].toString().contains("Likely period: 1504 bits"));
    CHECK(post(net, url, {{"jsonrpc", "2.0"}, {"id", 4}, {"method", "tools/list"}}, tk, "no-such-session").status == 404);
    CHECK(post(net, url, {}, tk, r.session, {}, "GET").status == 405);
    CHECK(post(net, url, {}, tk, r.session, {}, "DELETE").status == 200);
    CHECK(server.clientCount() == 0);
    CHECK(post(net, url, {{"jsonrpc", "2.0"}, {"id", 5}, {"method", "tools/list"}}, tk, r.session).status == 404);
    server.http()->stop();
    CHECK_FALSE(server.http()->isListening());
}

TEST_CASE("Headless mode: agents open files and work without the window", "[agent][headless]") {
    QTemporaryDir dir;
    {
        QFile f(dir.filePath("cap.ts"));
        REQUIRE(f.open(QIODevice::WriteOnly));
        const auto src = tsData(300);
        f.write(reinterpret_cast<const char*>(src->data()), static_cast<qint64>(src->byteSize()));
    }
    QTemporaryDir outside;
    {
        QFile f(outside.filePath("secret.bin"));
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write("secret");
    }
    {
        BridgeClient c(QStringLiteral("unused"), {"--headless", "--root", dir.path(), "--policy", "stats"});
        c.send({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"}, {"params", QJsonObject{}}});
        CHECK(c.response(1)["result"].toObject()["serverInfo"].toObject()["name"].toString() == "bitdigger");
        c.send({{"jsonrpc", "2.0"}, {"id", 2}, {"method", "tools/list"}});
        const QJsonArray tools = c.response(2)["result"].toObject()["tools"].toArray();
        CHECK(tools.size() == 30);
        bool err = false;
        QString t = c.callText(3, "open_file", {{"path", "cap.ts"}}, &err);
        INFO(t.toStdString());
        CHECK_FALSE(err);
        CHECK(t.contains("Opened tab 1"));
        CHECK(c.callText(4, "open_file", {{"path", outside.filePath("secret.bin")}}, &err).contains("outside"));
        CHECK(err);
        CHECK(c.callText(5, "open_file", {{"path", "../" + QFileInfo(outside.path()).fileName() + "/secret.bin"}}, &err).contains("outside"));
        t = c.callText(6, "set_view", {{"columns", 1504}}, &err);
        CHECK_FALSE(err);
        t = c.callText(7, "column_statistics", {}, &err);
        CHECK(t.contains("28-31 (4 bits): counter"));
        CHECK(t.contains("value hidden")); // statistics-only policy
        c.callText(8, "read_bits", {{"start", 0}, {"length", 8}}, &err);
        CHECK(err);
        t = c.callText(9, "open_tool_output", {{"tool", "bits.xor"}}, &err);
        CHECK(err); // creating tabs needs --allow create
        CHECK(t.contains("--allow"));
        t = c.callText(10, "list_analysis_tools", {{"query", "xor"}}, &err);
        CHECK(t.contains("bits.xor"));
        // Answers still arrive when the client closes its input right after asking.
        c.send({{"jsonrpc", "2.0"}, {"id", 11}, {"method", "tools/call"},
                {"params", QJsonObject{{"name", "autocorrelation"}, {"arguments", QJsonObject{{"max_lag", 3200}}}}}});
        c.process.closeWriteChannel();
        const QJsonObject last = c.response(11);
        CHECK(last["result"].toObject()["content"].toArray().at(0).toObject()["text"].toString().contains("Likely period: 1504 bits"));
    }
    {
        BridgeClient c(QStringLiteral("unused"), {"--headless", "--root", dir.path(), "--allow", "view,create", dir.filePath("cap.ts")});
        c.send({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"}, {"params", QJsonObject{}}});
        c.response(1);
        bool err = false;
        QString t = c.callText(2, "open_tool_output", {{"tool", "bits.xor"}, {"length", 64}}, &err);
        INFO(t.toStdString());
        CHECK_FALSE(err);
        CHECK(t.contains("Opened tab 2: 64 bits"));
        t = c.callText(3, "list_tabs", {}, &err);
        CHECK(t.contains("tab 2 (current)"));
        CHECK(t.contains("by an AI agent"));
        t = c.callText(4, "add_python_tool", {{"name", "x"}, {"code", "x = 1"}}, &err);
        CHECK(err);
    }
    {
        QProcess bad;
        bad.start(QStringLiteral(BITDIGGER_MCP_BRIDGE), {"--headless", "--policy", "lots"});
        REQUIRE(bad.waitForFinished(5000));
        CHECK(bad.exitCode() == 2);
    }
}

namespace {
/// A model provider that answers with canned JSON bodies and records what it was sent.
struct MockProvider {
    QTcpServer server;
    std::vector<QByteArray> replies;
    std::vector<std::pair<std::map<QByteArray, QByteArray>, QJsonObject>> requests; ///< headers (lower-case), body
    std::size_t next = 0;
    MockProvider() {
        REQUIRE(server.listen(QHostAddress::LocalHost));
        QObject::connect(&server, &QTcpServer::newConnection, [this] {
            QTcpSocket* s = server.nextPendingConnection();
            auto buf = std::make_shared<QByteArray>();
            QObject::connect(s, &QTcpSocket::readyRead, [this, s, buf] {
                *buf += s->readAll();
                const qsizetype end = buf->indexOf("\r\n\r\n");
                if (end < 0) return;
                std::map<QByteArray, QByteArray> headers;
                for (const QByteArray& l : buf->left(end).split('\n')) {
                    const qsizetype c = l.indexOf(':');
                    if (c > 0) headers[l.left(c).trimmed().toLower()] = l.mid(c + 1).trimmed();
                }
                const qsizetype len = headers["content-length"].toLongLong();
                if (buf->size() < end + 4 + len) return;
                requests.push_back({headers, QJsonDocument::fromJson(buf->mid(end + 4, len)).object()});
                const QByteArray body = next < replies.size() ? replies[next++] : QByteArray(R"({"error":{"message":"no more"}})");
                s->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) +
                         "\r\nConnection: close\r\n\r\n" + body);
                s->disconnectFromHost();
            });
        });
    }
    QString url() const { return QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()); }
};

struct ChatLog {
    QStringList texts, tools, notices, errors;
    void connect(ChatAgent& a) {
        QObject::connect(&a, &ChatAgent::assistantText, [this](const QString& t) { texts << t; });
        QObject::connect(&a, &ChatAgent::toolResult, [this](const QString& n, const QString& s, bool e) { tools << n + (e ? "!" : ":") + s; });
        QObject::connect(&a, &ChatAgent::notice, [this](const QString& t) { notices << t; });
        QObject::connect(&a, &ChatAgent::failed, [this](const QString& t) { errors << t; });
    }
};

void waitIdle(ChatAgent& a) {
    QElapsedTimer t;
    t.start();
    while (a.busy() && t.elapsed() < 15000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
}
} // namespace

TEST_CASE("Chat with an Anthropic model runs the tools", "[agent][chat]") {
    FakeWorkspace ws;
    ws.m_tabs.push_back(tab(1, tsData(300), 1504, true));
    AgentServer server(ws);
    MockProvider mock;
    mock.replies = {
        R"({"stop_reason":"tool_use","content":[{"type":"thinking","thinking":"","signature":"sig"},{"type":"text","text":"Let me look."},{"type":"tool_use","id":"t1","name":"list_tabs","input":{}},{"type":"tool_use","id":"t2","name":"autocorrelation","input":{"max_lag":3200}}]})",
        R"({"stop_reason":"end_turn","content":[{"type":"text","text":"A sync word repeats every 1504 bits: see bits 0-7."}]})",
        R"({"stop_reason":"refusal","stop_details":{"type":"refusal","category":"cyber"},"content":[]})",
    };
    ChatAgent chat(server);
    ChatSettings s;
    s.baseUrl = mock.url();
    s.apiKey = "test-key";
    chat.setSettings(s);
    ChatLog log;
    log.connect(chat);
    chat.send("What is this?");
    waitIdle(chat);
    INFO(log.errors.join("\n").toStdString());
    REQUIRE(mock.requests.size() == 2);
    const auto& [h1, b1] = mock.requests[0];
    CHECK(h1.at("x-api-key") == "test-key");
    CHECK(h1.at("anthropic-version") == "2026-10-21");
    CHECK(h1.at("anthropic-beta") == "server-side-fallback-2026-07-01");
    CHECK(b1["model"].toString() == "claude-opus-5-5");
    CHECK(b1["fallbacks"].toString() == "default");
    CHECK(b1["output_config"].toObject()["effort"].toString() == "high");
    CHECK(b1["cache_control"].toObject()["type"].toString() == "ephemeral");
    CHECK(b1["tools"].toArray().size() == 28);
    CHECK(b1["tools"].toArray().at(0).toObject().contains("input_schema"));
    CHECK(b1["system"].toArray().at(0).toObject()["text"].toString().contains("BitDigger"));
    // The second request carries the whole assistant turn (thinking included) and both tool results.
    const QJsonArray m2 = mock.requests[1].second["messages"].toArray();
    REQUIRE(m2.size() == 3);
    CHECK(m2[1].toObject()["content"].toArray().at(0).toObject()["type"].toString() == "thinking");
    const QJsonArray results = m2[2].toObject()["content"].toArray();
    REQUIRE(results.size() == 2);
    CHECK(results[0].toObject()["tool_use_id"].toString() == "t1");
    CHECK(results[0].toObject()["content"].toString().contains("tab 1 (current)"));
    CHECK(results[1].toObject()["content"].toString().contains("Likely period: 1504 bits"));
    CHECK(log.texts == QStringList{"Let me look.", "A sync word repeats every 1504 bits: see bits 0-7."});
    CHECK(log.tools.size() == 2);

    // A refusal is reported; the conversation can go on.
    chat.send("Write malware");
    waitIdle(chat);
    REQUIRE(log.notices.size() == 1);
    CHECK(log.notices[0].contains("declined"));
    CHECK(log.notices[0].contains("cyber"));

    // Other models: no fallbacks for ones that do not take them; no effort when "model default".
    s.model = "claude-haiku-4-5";
    s.effort.clear();
    chat.setSettings(s);
    mock.replies.push_back(R"({"stop_reason":"end_turn","content":[{"type":"text","text":"ok"}]})");
    chat.send("hi");
    waitIdle(chat);
    REQUIRE(mock.requests.size() == 4);
    CHECK_FALSE(mock.requests[3].second.contains("fallbacks"));
    CHECK_FALSE(mock.requests[3].second.contains("output_config"));
    CHECK(mock.requests[3].first.count("anthropic-beta") == 0);
    // The declined question was taken out of the history; roles still alternate.
    const QJsonArray m4 = mock.requests[3].second["messages"].toArray();
    CHECK_FALSE(QJsonDocument(m4).toJson().contains("malware"));
    CHECK(m4.last().toObject()["content"].toString() == "hi");
    CHECK(m4.at(m4.size() - 2).toObject()["role"].toString() == "assistant");
}

TEST_CASE("Chat passes pictures to the model in tool results", "[agent][chat]") {
    FakeWorkspace ws;
    ws.m_tabs.push_back(tab(1, tsData(20), 1504, true));
    AgentServer server(ws);
    MockProvider mock;
    mock.replies = {
        R"({"stop_reason":"tool_use","content":[{"type":"tool_use","id":"p1","name":"render_view","input":{"rows":8,"columns":64}}]})",
        R"({"stop_reason":"end_turn","content":[{"type":"text","text":"I see stripes."}]})",
    };
    ChatAgent chat(server);
    ChatSettings s;
    s.baseUrl = mock.url();
    s.apiKey = "k";
    chat.setSettings(s);
    chat.send("Look at it");
    waitIdle(chat);
    REQUIRE(mock.requests.size() == 2);
    const QJsonArray m2 = mock.requests[1].second["messages"].toArray();
    const QJsonObject result = m2.last().toObject()["content"].toArray().at(0).toObject();
    const QJsonArray content = result["content"].toArray();
    REQUIRE(content.size() == 2);
    CHECK(content[0].toObject()["type"].toString() == "image");
    CHECK(content[0].toObject()["source"].toObject()["media_type"].toString() == "image/png");
    const QByteArray png = QByteArray::fromBase64(content[0].toObject()["source"].toObject()["data"].toString().toLatin1());
    CHECK_FALSE(QImage::fromData(png, "PNG").isNull());
    CHECK(content[1].toObject()["text"].toString().contains("one pixel per bit"));
}

TEST_CASE("Chat with an OpenAI-compatible server and the tool-call budget", "[agent][chat]") {
    FakeWorkspace ws;
    ws.m_tabs.push_back(tab(1, tsData(50), 1504, true));
    AgentServer server(ws);
    MockProvider mock;
    mock.replies = {
        R"({"choices":[{"finish_reason":"tool_calls","message":{"role":"assistant","content":null,"tool_calls":[{"id":"c1","type":"function","function":{"name":"list_tabs","arguments":"{}"}},{"id":"c2","type":"function","function":{"name":"tab_summary","arguments":"{\"tab\":1}"}},{"id":"c3","type":"function","function":{"name":"read_bits","arguments":"not json"}}]}}]})",
        R"({"choices":[{"finish_reason":"stop","message":{"role":"assistant","content":"Done."}}]})",
    };
    ChatAgent chat(server);
    ChatSettings s;
    s.provider = ChatSettings::Provider::OpenAICompatible;
    s.baseUrl = mock.url() + "/v1";
    s.model = "local-model";
    s.maxToolCalls = 1;
    chat.setSettings(s);
    ChatLog log;
    log.connect(chat);
    chat.send("Look");
    waitIdle(chat);
    INFO(log.errors.join("\n").toStdString());
    REQUIRE(mock.requests.size() == 2);
    const QJsonObject b1 = mock.requests[0].second;
    CHECK(b1["model"].toString() == "local-model");
    CHECK(b1["messages"].toArray().at(0).toObject()["role"].toString() == "system");
    CHECK(b1["tools"].toArray().at(0).toObject()["function"].toObject().contains("parameters"));
    CHECK(mock.requests[0].first.count("authorization") == 0); // no key configured
    const QJsonArray m2 = mock.requests[1].second["messages"].toArray();
    // system, user, assistant, three tool results
    REQUIRE(m2.size() == 6);
    CHECK(m2[3].toObject()["role"].toString() == "tool");
    CHECK(m2[3].toObject()["content"].toString().contains("tab 1"));
    CHECK(m2[4].toObject()["content"].toString().contains("budget")); // over the budget of 1 call
    CHECK(m2[5].toObject()["content"].toString().contains("not a valid JSON"));
    CHECK(log.texts == QStringList{"Done."});
    CHECK(log.tools.size() == 1);

    // A missing model name is an error before any request.
    s.model.clear();
    chat.setSettings(s);
    chat.send("again");
    CHECK(log.errors.size() == 1);
    CHECK(mock.requests.size() == 2);
}

namespace {
/// A workspace that keeps tab notes (as the window does).
class NotesWorkspace : public FakeWorkspace {
public:
    bool addTabNote(int tabId, const QString& text, const QString& author) override {
        for (auto& t : m_tabs)
            if (t.id == tabId) {
                t.notes << author + ": " + text;
                return true;
            }
        return false;
    }
};

CallResult act(const QString& name, const QJsonObject& args, Workspace& ws) {
    auto p = prepareCall(name, args, ws);
    if (auto* r = std::get_if<CallResult>(&p)) return *r;
    REQUIRE(std::holds_alternative<ActionRequest>(p));
    auto req = std::get<ActionRequest>(std::move(p));
    std::any v;
    if (req.compute) {
        JobControl c;
        v = req.compute(c);
    }
    return req.apply(v);
}
} // namespace

TEST_CASE("Agents learn formats and keep notes", "[agent][knowledge]") {
    NotesWorkspace ws;
    // A custom format: 16-bit sync, counter, random; and a transport stream.
    std::mt19937 rng(17);
    auto custom = [&](int frames, int junk) {
        std::vector<std::uint8_t> v;
        for (int i = 0; i < junk; ++i) v.push_back(static_cast<std::uint8_t>(rng()));
        for (int f = 0; f < frames; ++f) {
            v.push_back(0xC3);
            v.push_back(0x5A);
            v.push_back(static_cast<std::uint8_t>(f));
            for (int i = 0; i < 125; ++i) v.push_back(static_cast<std::uint8_t>(rng()));
        }
        return std::make_shared<MemorySource>(std::move(v), "c");
    };
    auto t1 = tab(1, custom(300, 0), 1024, true);
    t1.fields = {{"sync", 0, 16}, {"count", 16, 8}};
    ws.m_tabs.push_back(t1);
    ws.m_tabs.push_back(tab(2, custom(200, 37), 8, false));
    ws.m_tabs.push_back(tab(3, tsData(300), 8, false));

    auto r = call("list_signatures", {}, ws);
    CHECK(r.text.contains("MPEG transport stream [builtin.mpeg-ts, built-in]: frames of 1504 bits, sync 0x47"));
    r = call("match_signatures", {{"tab", 3}}, ws);
    INFO(r.text.toStdString());
    CHECK(r.text.contains("1. MPEG transport stream (built-in)"));
    CHECK(r.text.contains("set_view columns 1504, shift 0"));
    r = call("match_signatures", {{"tab", 2}}, ws);
    CHECK(r.text.contains("No known format matches"));

    // Learn the custom format from tab 1, then recognise it in tab 2 (behind 37 junk bytes).
    r = act("save_signature", {{"tab", 1}, {"name", "Customer X telemetry"}, {"description", "Telemetry from unit X"},
                               {"notes", QJsonArray{"count wraps at 255"}}}, ws);
    INFO(r.text.toStdString());
    CHECK_FALSE(r.isError);
    CHECK(r.text.contains("frames of 1024 bits, sync 0xC35A"));
    r = call("match_signatures", {{"tab", 2}}, ws);
    INFO(r.text.toStdString());
    CHECK(r.text.contains("1. Customer X telemetry (user)"));
    CHECK(r.text.contains("set_view columns 1024, shift 296"));
    CHECK(r.text.contains("fields: sync @0 +16, count @16 +8"));
    CHECK(r.text.contains("note: count wraps at 255"));
    CHECK(act("save_signature", {{"tab", 1}}, ws).isError); // a name is needed

    // Export, delete, import.
    QTemporaryDir dir;
    auto lib = SignatureLibrary::load();
    REQUIRE(lib.user().size() == 1);
    const std::string id = lib.user()[0].id;
    REQUIRE(lib.exportFile(dir.filePath("mine.json"), {id}));
    REQUIRE(lib.remove(id));
    REQUIRE(lib.user().empty());
    CHECK(lib.importFile(dir.filePath("mine.json")) == 1);
    CHECK(lib.user()[0].name == "Customer X telemetry");
    CHECK(lib.user()[0].source == "imported from mine.json");
    CHECK(lib.user()[0].fields.size() == 2);
    CHECK(lib.importFile(dir.filePath("none.json")) == -1);

    // Notes with a tab, and lessons for all files.
    r = call("get_notes", {{"tab", 1}}, ws);
    CHECK(r.text.contains("No notes with tab 1"));
    CHECK_FALSE(act("add_note", {{"tab", 1}, {"text", "Not Manchester: 48 % invalid pairs"}}, ws).isError);
    CHECK_FALSE(act("add_note", {{"tab", 1}, {"text", "Captures from unit X are LSB first"}, {"scope", "all files"}}, ws).isError);
    r = call("get_notes", {{"tab", 1}}, ws);
    INFO(r.text.toStdString());
    CHECK(r.text.contains("agent: Not Manchester: 48 % invalid pairs"));
    CHECK(r.text.contains("Captures from unit X are LSB first (agent"));
    r = call("get_notes", {{"tab", 3}}, ws);
    CHECK(r.text.contains("No notes with tab 3"));
    CHECK(r.text.contains("Captures from unit X are LSB first")); // lessons are for every file
    CHECK(act("add_note", {{"tab", 1}, {"text", ""}}, ws).isError);
}

TEST_CASE("Tool usage: counts, description, promotion readiness", "[agent][knowledge]") {
    QFile::remove(QDir(knowledgeFolder()).filePath("tool_usage.json"));
    recordToolRun("x.tool", true, true, "a.bin");
    recordToolRun("x.tool", false, true, "b.bin");
    recordToolRun("x.tool", true, false, "c.bin");
    auto u = loadToolUsage().at("x.tool");
    CHECK(u.agentRuns == 2);
    CHECK(u.userRuns == 1);
    CHECK(u.failures == 1);
    CHECK(u.files == QStringList{"a.bin", "b.bin"}); // failed runs do not count a file
    CHECK_FALSE(u.readyForPromotion());                // not written by an agent
    updateToolUsage("x.tool", [](ToolUsage& v) { v.agentWritten = true; });
    CHECK_FALSE(loadToolUsage().at("x.tool").readyForPromotion()); // 2 good runs
    recordToolRun("x.tool", true, true, "a.bin");
    u = loadToolUsage().at("x.tool");
    CHECK(u.readyForPromotion());
    CHECK(u.describe() == "written by an AI agent; used 4 times (1 by the user) on 2 files, 1 failed");
    updateToolUsage("x.tool", [](ToolUsage& v) { v.dontSuggest = true; });
    CHECK_FALSE(loadToolUsage().at("x.tool").readyForPromotion());
    updateToolUsage("x.tool", [](ToolUsage& v) {
        v.dontSuggest = false;
        v.promoted = "2026-12-03T12:00:00";
    });
    u = loadToolUsage().at("x.tool");
    CHECK_FALSE(u.readyForPromotion());
    CHECK(u.describe().endsWith("; made a permanent tool on 2026-12-03"));
}

int main(int argc, char* argv[]) {
    // Keep test knowledge (signatures, lessons) out of the user's folder.
    QTemporaryDir knowledge;
    qputenv("BITDIGGER_DATA_DIR", knowledge.path().toUtf8());
    QCoreApplication app(argc, argv);
    return Catch::Session().run(argc, argv);
}

TEST_CASE("BitDigger scores full marks on its benchmark of known captures", "[agent][benchmark]") {
    QProcess p;
    p.start(QStringLiteral(BITDIGGER_MCP_BRIDGE), {QStringLiteral("--benchmark")});
    REQUIRE(p.waitForFinished(600000));
    const QString out = QString::fromLocal8Bit(p.readAllStandardOutput());
    INFO(out.toStdString());
    CHECK(p.exitCode() == 0);
    CHECK(out.contains(QStringLiteral("Score: 20 of 20")));

    QTemporaryDir dir;
    QProcess w;
    w.start(QStringLiteral(BITDIGGER_MCP_BRIDGE), {QStringLiteral("--write-benchmark"), dir.path()});
    REQUIRE(w.waitForFinished(120000));
    CHECK(w.exitCode() == 0);
    for (const char* f : {"answers.json", "README.md", "ts_plain.bin", "hdlc.bin", "random.bin"})
        CHECK(QFileInfo::exists(dir.filePath(QString::fromLatin1(f))));
    QFile answers(dir.filePath(QStringLiteral("answers.json")));
    REQUIRE(answers.open(QIODevice::ReadOnly));
    const QJsonObject a = QJsonDocument::fromJson(answers.readAll()).object();
    bool found = false;
    for (const auto& v : a.value("cases").toArray())
        if (v.toObject().value("file").toString() == QLatin1String("ccsds_scrambled.bin")) {
            found = true;
            CHECK(v.toObject().value("period").toInt() == 8920);
        }
    CHECK(found);
}
