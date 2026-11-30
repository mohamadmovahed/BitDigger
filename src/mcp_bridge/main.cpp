// SPDX-License-Identifier: GPL-3.0-or-later
// bitdigger-mcp: the Model Context Protocol server that AI clients start (stdio transport). It answers the
// protocol itself and forwards tool calls to the running BitDigger over a local socket, so agents work on the
// tabs the user has open. Register it in a client, e.g.  claude mcp add bitdigger -- /path/to/bitdigger-mcp

#include "agent/McpServer.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>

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
                        "e.g.  claude mcp add bitdigger -- %s\n", argv[0]);
            return 0;
        }
    }
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    QCoreApplication app(argc, argv);
    Bridge bridge;
    // stdin is read on a thread (no portable way to watch it in the event loop on Windows).
    std::thread([&bridge] {
        std::string line;
        while (std::getline(std::cin, line)) {
            QMetaObject::invokeMethod(bridge.context(), [&bridge, l = QByteArray::fromStdString(line)] { bridge.fromClient(l); },
                                      Qt::QueuedConnection);
        }
        QMetaObject::invokeMethod(QCoreApplication::instance(), [] { QCoreApplication::quit(); }, Qt::QueuedConnection);
    }).detach();
    const int rc = app.exec();
    std::fflush(stdout);
    std::_Exit(rc); // the stdin thread may still be blocked in getline
}
