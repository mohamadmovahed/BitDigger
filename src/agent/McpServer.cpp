// SPDX-License-Identifier: GPL-3.0-or-later
#include "agent/McpServer.h"

#include "agent/AgentTools.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStringList>

namespace bd::agent {

namespace {
constexpr int kParseError = -32700;
constexpr int kInvalidRequest = -32600;
constexpr int kMethodNotFound = -32601;
} // namespace

McpServer::McpServer(QString serverName, Send send, CallHandler onCall, CancelHandler onCancel, ToolList tools)
    : m_name(std::move(serverName)), m_send(std::move(send)), m_onCall(std::move(onCall)), m_onCancel(std::move(onCancel)),
      m_tools(std::move(tools)) {}

const QStringList& McpServer::protocolVersions() {
    static const QStringList versions{QStringLiteral("2025-11-25"), QStringLiteral("2025-06-18"),
                                      QStringLiteral("2025-03-26"), QStringLiteral("2024-11-05")};
    return versions;
}

QJsonObject McpServer::toolResult(const QJsonValue& id, const QString& text, bool isError, const QByteArray& png) {
    QJsonArray content;
    if (!png.isEmpty())
        content.append(QJsonObject{{"type", "image"}, {"data", QString::fromLatin1(png.toBase64())}, {"mimeType", "image/png"}});
    content.append(QJsonObject{{"type", "text"}, {"text", text}});
    return {{"jsonrpc", "2.0"}, {"id", id}, {"result", QJsonObject{{"content", content}, {"isError", isError}}}};
}

QJsonObject McpServer::errorResponse(const QJsonValue& id, int code, const QString& message) {
    return {{"jsonrpc", "2.0"}, {"id", id}, {"error", QJsonObject{{"code", code}, {"message", message}}}};
}

QJsonObject McpServer::progressNotification(const QJsonValue& token, double progress, double total, const QString& message) {
    QJsonObject params{{"progressToken", token}, {"progress", progress}};
    if (total > 0) params["total"] = total;
    if (!message.isEmpty()) params["message"] = message;
    return {{"jsonrpc", "2.0"}, {"method", "notifications/progress"}, {"params", params}};
}

void McpServer::handleLine(const QByteArray& line) {
    const QByteArray trimmed = line.trimmed();
    if (trimmed.isEmpty()) return;
    QJsonParseError perr;
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed, &perr);
    if (perr.error != QJsonParseError::NoError) {
        m_send(errorResponse(QJsonValue::Null, kParseError, QStringLiteral("Parse error: ") + perr.errorString()));
        return;
    }
    if (doc.isArray()) { // JSON-RPC batch (older protocol versions)
        for (const QJsonValue& v : doc.array()) handleMessage(v.toObject());
        return;
    }
    handleMessage(doc.object());
}

void McpServer::handleMessage(const QJsonObject& msg) {
    const QString method = msg.value("method").toString();
    const bool isRequest = msg.contains("id");
    const QJsonValue id = msg.value("id");
    if (method.isEmpty()) {
        if (isRequest && !msg.contains("result") && !msg.contains("error"))
            m_send(errorResponse(id, kInvalidRequest, QStringLiteral("Invalid request")));
        return; // a response to something we never ask: ignore
    }
    if (!isRequest) {
        if (method == QLatin1String("notifications/cancelled") && m_onCancel)
            m_onCancel(msg.value("params").toObject().value("requestId"));
        return; // notifications/initialized and others need no answer
    }
    if (method == QLatin1String("initialize")) {
        const QString asked = msg.value("params").toObject().value("protocolVersion").toString();
        const QString version = protocolVersions().contains(asked) ? asked : protocolVersions().front();
        m_send({{"jsonrpc", "2.0"},
                {"id", id},
                {"result", QJsonObject{{"protocolVersion", version},
                                       {"capabilities", QJsonObject{{"tools", QJsonObject{{"listChanged", false}}}}},
                                       {"serverInfo", QJsonObject{{"name", m_name},
                                                                  {"title", "BitDigger"},
                                                                  {"version", QStringLiteral(BITDIGGER_VERSION)}}},
                                       {"instructions", serverInstructions()}}}});
        return;
    }
    if (method == QLatin1String("ping")) {
        m_send({{"jsonrpc", "2.0"}, {"id", id}, {"result", QJsonObject{}}});
        return;
    }
    if (method == QLatin1String("tools/list")) {
        m_send({{"jsonrpc", "2.0"}, {"id", id}, {"result", QJsonObject{{"tools", m_tools ? m_tools() : toolDefinitions()}}}});
        return;
    }
    if (method == QLatin1String("tools/call")) {
        m_onCall(msg);
        return;
    }
    if (method == QLatin1String("resources/list") || method == QLatin1String("prompts/list")) {
        // Not offered (no capability), but some clients ask anyway.
        m_send({{"jsonrpc", "2.0"}, {"id", id},
                {"result", QJsonObject{{method.startsWith(QLatin1String("resources")) ? "resources" : "prompts", QJsonArray{}}}}});
        return;
    }
    m_send(errorResponse(id, kMethodNotFound, QStringLiteral("Method not found: ") + method));
}

QString agentSocketName() {
    const QString overrideName = qEnvironmentVariable("BITDIGGER_MCP_SOCKET");
    if (!overrideName.isEmpty()) return overrideName;
    QString user = qEnvironmentVariable("USER");
    if (user.isEmpty()) user = qEnvironmentVariable("USERNAME");
    const QByteArray hash = QCryptographicHash::hash(user.toUtf8(), QCryptographicHash::Sha1).toHex().left(12);
    return QStringLiteral("bitdigger-mcp-") + QString::fromLatin1(hash);
}

} // namespace bd::agent
