// SPDX-License-Identifier: GPL-3.0-or-later
// bitdigger-mcp: the Model Context Protocol server that AI clients start (stdio transport). It answers the
// protocol itself and forwards tool calls to the running BitDigger over a local socket, so agents work on the
// tabs the user has open. Register it in a client, e.g.  claude mcp add bitdigger -- /path/to/bitdigger-mcp

#include "agent/AgentServer.h"
#include "agent/McpHttpServer.h"
#include "agent/McpServer.h"
#include "mcp_bridge/Headless.h"
#include "agent/Benchmark.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QElapsedTimer>
#include <QLocalSocket>
#include <QTimer>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <set>
#include <string>
#include <thread>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

using namespace bd::agent;

namespace {

void writeLine(const QByteArray& line) {
    std::fwrite(line.constData(), 1, static_cast<std::size_t>(line.size()), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}
void writeMessage(const QJsonObject& m) {
    writeLine(QJsonDocument(m).toJson(QJsonDocument::Compact));
}
QString idKey(const QJsonValue& id) {
    return id.isString() ? QStringLiteral("s:") + id.toString() : QStringLiteral("n:") + QString::number(id.toDouble(), 'g', 17);
}

const QString kNotRunning = QStringLiteral(
    "BitDigger is not running, or AI agent access is switched off. Ask the user to open BitDigger and switch on "
    "AI agent access (View > AI Agents, \"Allow AI agents to use BitDigger\"), then try again.");

class Bridge {
public:
    Bridge()
        : m_mcp(QStringLiteral("bitdigger"), writeMessage, [this](const QJsonObject& r) { forward(r); },
                [this](const QJsonValue& id) { cancel(id); }) {
        QObject::connect(&m_socket, &QLocalSocket::readyRead, &m_socket, [this] { fromApp(); });
        QObject::connect(&m_socket, &QLocalSocket::disconnected, &m_socket, [this] { lost(); });
    }
    void fromClient(const QByteArray& line) { m_mcp.handleLine(line); }
    QObject* context() { return &m_socket; }
    bool idle() const { return m_pending.empty(); }

private:
    bool ensureConnected() {
        if (m_socket.state() == QLocalSocket::ConnectedState) return true;
        m_socket.abort();
        m_socket.connectToServer(agentSocketName());
        return m_socket.waitForConnected(2000);
    }
    void forward(const QJsonObject& request) {
        const QJsonValue id = request.value("id");
        if (!ensureConnected()) {
            writeMessage(McpServer::toolResult(id, kNotRunning, true));
            return;
        }
        m_pending.insert(idKey(id));
        m_pendingIds.push_back(id);
        m_socket.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
        m_socket.flush();
    }
    void cancel(const QJsonValue& id) {
        if (m_socket.state() != QLocalSocket::ConnectedState) return;
        const QJsonObject n{{"jsonrpc", "2.0"}, {"method", "notifications/cancelled"}, {"params", QJsonObject{{"requestId", id}}}};
        m_socket.write(QJsonDocument(n).toJson(QJsonDocument::Compact) + '\n');
        m_socket.flush();
    }
    void fromApp() {
        m_buffer += m_socket.readAll();
        qsizetype nl;
        while ((nl = m_buffer.indexOf('\n')) >= 0) {
            const QByteArray line = m_buffer.left(nl).trimmed();
            m_buffer.remove(0, nl + 1);
            if (line.isEmpty()) continue;
            const QJsonObject m = QJsonDocument::fromJson(line).object();
            if (m.contains("id") && !m.contains("method")) m_pending.erase(idKey(m.value("id")));
            writeLine(line); // responses and progress notifications go to the client as they are
        }
    }
    void lost() {
        m_buffer.clear();
        for (const QJsonValue& id : m_pendingIds) {
            if (m_pending.count(idKey(id)))
                writeMessage(McpServer::toolResult(id, QStringLiteral("BitDigger closed the connection (it quit, or "
                                                                      "agent access was switched off)."), true));
        }
        m_pending.clear();
        m_pendingIds.clear();
    }

    QLocalSocket m_socket;
    McpServer m_mcp;
    QByteArray m_buffer;
    std::set<QString> m_pending;
    std::vector<QJsonValue> m_pendingIds;
};

/// Reads stdin lines on a thread and hands them to `handle` on the main thread. At the end of input it quits once
/// `idle()` says no answer is pending (at most a minute later).
template <typename F, typename Idle>
void readStdin(QObject* context, F handle, Idle idle) {
    std::thread([context, handle, idle] {
        std::string line;
        while (std::getline(std::cin, line)) {
            QMetaObject::invokeMethod(context, [handle, l = QByteArray::fromStdString(line)] { handle(l); }, Qt::QueuedConnection);
        }
        QMetaObject::invokeMethod(context, [idle] {
            auto* timer = new QTimer(QCoreApplication::instance());
            auto* clock = new QElapsedTimer;
            clock->start();
            QObject::connect(timer, &QTimer::timeout, [idle, clock] {
                if (idle() || clock->elapsed() > 60000) QCoreApplication::quit();
            });
            timer->start(20);
        }, Qt::QueuedConnection);
    }).detach();
}

int runHeadless(int argc, char** argv) {
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    QCoreApplication app(argc, argv);
    // The same knowledge folder (format signatures, lessons) as the BitDigger window.
    QCoreApplication::setOrganizationName(QStringLiteral("BitDigger"));
    QCoreApplication::setApplicationName(QStringLiteral("BitDigger"));
    QStringList args = QCoreApplication::arguments().mid(1);
    bd::headless::Options options;
    if (const QString e = bd::headless::parseOptions(args, options); !e.isEmpty()) {
        std::fprintf(stderr, "%s\n", e.toLocal8Bit().constData());
        return 2;
    }
    int httpPort = -1;
    if (const qsizetype i = args.indexOf(QStringLiteral("--http")); i >= 0) httpPort = args.value(i + 1).toInt();
    bd::headless::Workspace workspace(options);
    for (const QString& f : options.files) {
        QString error;
        if (!workspace.openFile(f, &error)) std::fprintf(stderr, "bitdigger-mcp: cannot open %s: %s\n", f.toLocal8Bit().constData(), error.toLocal8Bit().constData());
    }
    AgentServer server(workspace);
    if (httpPort >= 0) {
        QString token = qEnvironmentVariable("BITDIGGER_MCP_TOKEN");
        if (token.size() < 16) token = McpHttpServer::newToken();
        QString error;
        if (!server.http()->start(static_cast<quint16>(httpPort), false, token, &error)) {
            std::fprintf(stderr, "bitdigger-mcp: HTTP: %s\n", error.toLocal8Bit().constData());
            return 1;
        }
        std::fprintf(stderr, "bitdigger-mcp (headless): MCP at http://127.0.0.1:%d/mcp\nAuthorization: Bearer %s\n",
                     server.http()->port(), token.toLocal8Bit().constData());
        std::fflush(stderr);
        return app.exec();
    }
    const int session = server.openSession(writeMessage, QStringLiteral("stdio"));
    readStdin(&server, [&server, session](const QByteArray& line) { server.sessionLine(session, line); },
              [&server] { return server.pendingCalls() == 0; });
    const int rc = app.exec();
    std::fflush(stdout);
    std::_Exit(rc);
}

} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--version") {
            std::printf("bitdigger-mcp %s\n", BITDIGGER_VERSION);
            return 0;
        }
        if (a == "--help" || a == "-h") {
            std::printf("bitdigger-mcp: MCP server (stdio) that lets AI agents analyse the data open in BitDigger.\n"
                        "Start BitDigger and switch on AI agent access, then register this program in an MCP client,\n"
                        "e.g.  claude mcp add bitdigger -- %s\n\n%s\n"
                        "bitdigger-mcp --benchmark            score BitDigger's analysis on captures with known answers\n"
                        "bitdigger-mcp --write-benchmark DIR  write those captures and their answers (to score AI agents)\n",
                        argv[0],
                        bd::headless::usage().toLocal8Bit().constData());
            return 0;
        }
    }
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--benchmark") {
            // BitDigger's own analysis on captures with known answers (exit code 1 when a check fails).
            QCoreApplication app(argc, argv);
            bd::headless::Workspace tools(bd::headless::Options{});
            const auto checks = bd::agent::runBenchmark(tools.analysisTools());
            std::printf("%s", bd::agent::benchmarkReport(checks).toLocal8Bit().constData());
            return std::all_of(checks.begin(), checks.end(), [](const auto& c) { return c.passed; }) ? 0 : 1;
        }
        if (a == "--write-benchmark") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "--write-benchmark needs a folder\n");
                return 2;
            }
            QCoreApplication app(argc, argv);
            QString error;
            if (!bd::agent::writeBenchmark(QString::fromLocal8Bit(argv[i + 1]), &error)) {
                std::fprintf(stderr, "%s\n", error.toLocal8Bit().constData());
                return 1;
            }
            std::printf("Benchmark captures, answers.json and README.md written to %s\n", argv[i + 1]);
            return 0;
        }
    }
    bool headless = false;
    for (int i = 1; i < argc; ++i) headless = headless || std::string(argv[i]) == "--headless";
    if (headless) return runHeadless(argc, argv);
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    QCoreApplication app(argc, argv);
    Bridge bridge;
    // stdin is read on a thread (no portable way to watch it in the event loop on Windows).
    readStdin(bridge.context(), [&bridge](const QByteArray& l) { bridge.fromClient(l); }, [&bridge] { return bridge.idle(); });
    const int rc = app.exec();
    std::fflush(stdout);
    std::_Exit(rc); // the stdin thread may still be blocked in getline
}
