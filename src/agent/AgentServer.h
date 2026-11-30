// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The application's side of agent access. Every client goes through callTool(): MCP clients over the per-user
// local socket (the bitdigger-mcp bridge) or over HTTP (McpHttpServer), and the in-app chat panel. Calls run on
// worker threads; actions wait for the user's approval through the workspace.

#include "agent/AgentTools.h"

#include <QObject>
#include <QThreadPool>

#include <map>
#include <memory>

class QLocalServer;
class QLocalSocket;

namespace bd::agent {

class McpServer;
class McpHttpServer;

class AgentServer : public QObject {
    Q_OBJECT
public:
    explicit AgentServer(Workspace& workspace, QObject* parent = nullptr);
    ~AgentServer() override;

    // ---- calls ----
    using Done = std::function<void(const CallResult& result)>;
    using Progress = std::function<void(double done, double total)>;
    /// Runs one tool call; `done` is called once, on this thread (possibly before callTool returns).
    /// Returns the call's id, for cancelCall().
    int callTool(const QString& name, const QJsonObject& args, Done done, Progress progress = {}, const QString& client = {});
    void cancelCall(int callId);
    void cancelAll();
    /// Tool calls computing on worker threads (they read the tabs' data: do not edit data meanwhile).
    int runningCalls() const { return m_running; }
    /// Calls not answered yet (running, or waiting for approval).
    int pendingCalls() const { return static_cast<int>(m_calls.size()); }
    Workspace& workspace() { return m_workspace; }

    // ---- MCP sessions (one per connected client) ----
    using Send = std::function<void(const QJsonObject& message)>;
    int openSession(Send send, const QString& client);
    void sessionMessage(int sessionId, const QJsonObject& message);
    void sessionLine(int sessionId, const QByteArray& line);
    void closeSession(int sessionId);
    bool hasSession(int sessionId) const { return m_sessions.count(sessionId) > 0; }

    // ---- local socket (bitdigger-mcp) ----
    /// Starts listening on agentSocketName(). False (with a reason) when another BitDigger already serves agents.
    bool start(QString* error = nullptr);
    /// Stops both transports and ends every session.
    void stop();
    bool isListening() const;

    // ---- HTTP ----
    McpHttpServer* http() { return m_http; }

    int clientCount() const { return static_cast<int>(m_sessions.size()); }

signals:
    void callStarted(int callId, const QString& tool, const QString& arguments);
    void callFinished(int callId, const QString& summary, bool isError, double seconds);
    void clientsChanged(int count);
    void runningChanged(int running);

private:
    struct Call;
    struct Session;
    void finish(int callId, const CallResult& result);
    void runJob(int callId, CallJob job);
    void runAction(int callId, std::shared_ptr<ActionRequest> request);
    void acceptLocal();

    Workspace& m_workspace;
    QLocalServer* m_server = nullptr;
    McpHttpServer* m_http = nullptr;
    std::map<int, std::unique_ptr<Call>> m_calls;
    std::map<int, std::unique_ptr<Session>> m_sessions;
    std::map<int, QLocalSocket*> m_localSockets; ///< by session
    int m_nextSession = 1;
    int m_nextCall = 1;
    int m_running = 0;
    QThreadPool m_pool;
};

} // namespace bd::agent
