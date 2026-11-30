// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// MCP over HTTP ("Streamable HTTP" transport, answering with JSON): POST /mcp with one JSON-RPC message per
// request. For clients that connect by URL instead of starting bitdigger-mcp. Listens on localhost unless the
// user allows other computers; every request needs the bearer token, and browser origins other than localhost
// are refused (DNS rebinding).

#include <QHostAddress>
#include <QObject>
#include <QString>

#include <map>

class QTcpServer;
class QTcpSocket;

namespace bd::agent {

class AgentServer;

class McpHttpServer : public QObject {
    Q_OBJECT
public:
    McpHttpServer(AgentServer& server, QObject* parent = nullptr);

    /// Port 0 picks a free port. `allowRemote` listens on every network interface (the token is still needed).
    bool start(quint16 port, bool allowRemote, const QString& token, QString* error = nullptr);
    void stop();
    bool isListening() const;
    quint16 port() const;
    /// e.g. "http://127.0.0.1:8765/mcp"
    QString url() const;
    QString token() const { return m_token; }
    static QString newToken();

private:
    struct Request;
    void accept();
    void readClient(QTcpSocket* socket);
    void handle(QTcpSocket* socket, const Request& request);
    static void reply(QTcpSocket* socket, int status, const QByteArray& body, const QList<QPair<QByteArray, QByteArray>>& headers = {},
                      const QByteArray& contentType = "application/json");

    AgentServer& m_agent;
    QTcpServer* m_server = nullptr;
    QString m_token;
    bool m_remote = false;
    std::map<QString, int> m_sessions; ///< agent sessions by Mcp-Session-Id
    /// Requests waiting for a tool result: by session and JSON-RPC id.
    std::map<std::pair<int, QString>, QTcpSocket*> m_waiting;
};

} // namespace bd::agent
