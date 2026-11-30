// SPDX-License-Identifier: GPL-3.0-or-later
// AI agent access: the agent tools, the MCP protocol and the bitdigger-mcp bridge talking to a running server.

#include "agent/AgentServer.h"
#include "agent/AgentTools.h"
#include "agent/McpServer.h"
#include "core/BitSource.h"
#include "tools/BuiltinTools.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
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
    CHECK(tools.size() == 19);
    int actions = 0;
    for (const QJsonValue& t : tools) actions += t["annotations"].toObject()["readOnlyHint"].toBool() ? 0 : 1;
    CHECK(actions == 9);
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
    explicit BridgeClient(const QString& socket) {
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("BITDIGGER_MCP_SOCKET", socket);
        process.setProcessEnvironment(env);
        process.start(QStringLiteral(BITDIGGER_MCP_BRIDGE), {});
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

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    return Catch::Session().run(argc, argv);
}
