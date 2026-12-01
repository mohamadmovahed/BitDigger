// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Model Context Protocol (JSON-RPC 2.0, one JSON message per line) for one client: initialize, ping,
// tools/list, tools/call and cancellation. What a tools/call does is up to the owner (run it here, or forward
// it to the running application).

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <functional>

namespace bd::agent {

class McpServer {
public:
    using Send = std::function<void(const QJsonObject& message)>;
    /// A tools/call request: answer it later with toolResult() or an error, through `send`.
    using CallHandler = std::function<void(const QJsonObject& request)>;
    using CancelHandler = std::function<void(const QJsonValue& requestId)>;

    using ToolList = std::function<QJsonArray()>;
    McpServer(QString serverName, Send send, CallHandler onCall, CancelHandler onCancel = {}, ToolList tools = {});

    /// One line (one JSON-RPC message) from the client.
    void handleLine(const QByteArray& line);
    void handleMessage(const QJsonObject& message);

    /// A tools/call result: the text, and a PNG picture first when there is one.
    static QJsonObject toolResult(const QJsonValue& id, const QString& text, bool isError, const QByteArray& png = {});
    static QJsonObject errorResponse(const QJsonValue& id, int code, const QString& message);
    static QJsonObject progressNotification(const QJsonValue& token, double progress, double total, const QString& message);

    /// Protocol versions this server speaks, newest first.
    static const QStringList& protocolVersions();

private:
    QString m_name;
    Send m_send;
    CallHandler m_onCall;
    CancelHandler m_onCancel;
    ToolList m_tools;
};

/// The local socket name the application listens on (per user). BITDIGGER_MCP_SOCKET overrides it.
QString agentSocketName();

} // namespace bd::agent
