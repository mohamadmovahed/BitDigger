// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The application's side of agent access: listens on a per-user local socket (named pipe on Windows) for the
// bitdigger-mcp bridge, speaks MCP to it and runs the agent tools on worker threads.

#include "agent/AgentTools.h"

#include <QObject>
#include <QThreadPool>

#include <map>
#include <memory>

class QLocalServer;
class QLocalSocket;

namespace bd::agent {

class McpServer;

class AgentServer : public QObject {
    Q_OBJECT
public:
    explicit AgentServer(Workspace& workspace, QObject* parent = nullptr);
    ~AgentServer() override;

    /// Starts listening on agentSocketName(). False (with a reason) when another BitDigger already serves agents.
    bool start(QString* error = nullptr);
    void stop();
    bool isListening() const;
    int clientCount() const { return static_cast<int>(m_connections.size()); }
    /// Tool calls running on worker threads (they read the tabs' data: do not edit data meanwhile).
    int runningCalls() const { return m_running; }
    void cancelAll();

signals:
    void callStarted(int callId, const QString& tool, const QString& arguments);
    void callFinished(int callId, const QString& summary, bool isError, double seconds);
    void clientsChanged(int count);
    void runningChanged(int running);

private:
    struct Connection;
    void accept();
    void handleCall(int connectionId, const QJsonObject& request);
    void handleAction(int connectionId, const QJsonValue& id, int callId, std::shared_ptr<ActionRequest> request);
    void finishCall(int connectionId, const QJsonValue& id, int callId, const CallResult& result, double seconds);
    void send(int connectionId, const QJsonObject& message);

    Workspace& m_workspace;
    QLocalServer* m_server = nullptr;
    std::map<int, std::unique_ptr<Connection>> m_connections;
    int m_nextConnection = 1;
    int m_nextCall = 1;
    int m_running = 0;
    QThreadPool m_pool;
};

} // namespace bd::agent
