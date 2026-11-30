// SPDX-License-Identifier: GPL-3.0-or-later
#include "agent/McpHttpServer.h"

#include "agent/AgentServer.h"
#include "agent/McpServer.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>
#include <QUuid>

namespace bd::agent {

namespace {
constexpr qsizetype kMaxHeader = 64 * 1024;
constexpr qsizetype kMaxBody = 16 * 1024 * 1024;

QString idKey(const QJsonValue& id) {
    return id.isString() ? QStringLiteral("s:") + id.toString() : QStringLiteral("n:") + QString::number(id.toDouble(), 'g', 17);
}

QByteArray statusText(int status) {
    switch (status) {
    case 200: return "OK";
    case 202: return "Accepted";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 413: return "Payload Too Large";
    default: return "Error";
    }
}

/// Browsers send Origin; only pages from this computer may talk to BitDigger.
bool originAllowed(const QByteArray& origin) {
    if (origin.isEmpty() || origin == "null") return origin.isEmpty();
    const QString host = QUrl(QString::fromUtf8(origin)).host();
    return host == QLatin1String("localhost") || host == QLatin1String("127.0.0.1") || host == QLatin1String("::1") ||
           host == QLatin1String("[::1]");
}
} // namespace

struct McpHttpServer::Request {
    QByteArray method, path;
    std::map<QByteArray, QByteArray> headers; ///< lower-case names
    QByteArray body;
    QByteArray header(const char* name) const {
        const auto it = headers.find(QByteArray(name));
        return it == headers.end() ? QByteArray() : it->second;
    }
};

McpHttpServer::McpHttpServer(AgentServer& server, QObject* parent) : QObject(parent), m_agent(server) {}

QString McpHttpServer::newToken() {
    QByteArray bytes(24, '\0');
    for (auto& b : bytes) b = static_cast<char>(QRandomGenerator::system()->bounded(256));
    return QString::fromLatin1(bytes.toHex());
}

bool McpHttpServer::start(quint16 port, bool allowRemote, const QString& token, QString* error) {
    stop();
    if (token.size() < 16) {
        if (error) *error = tr("The access token is too short.");
        return false;
    }
    m_token = token;
    m_remote = allowRemote;
    m_server = new QTcpServer(this);
    connect(m_server, &QTcpServer::newConnection, this, &McpHttpServer::accept);
    if (!m_server->listen(allowRemote ? QHostAddress::Any : QHostAddress::LocalHost, port)) {
        if (error) *error = m_server->errorString();
        m_server->deleteLater();
        m_server = nullptr;
        return false;
    }
    return true;
}

void McpHttpServer::stop() {
    if (m_server) {
        m_server->close();
        m_server->deleteLater();
        m_server = nullptr;
    }
    for (const auto& [id, sid] : m_sessions) m_agent.closeSession(sid);
    m_sessions.clear();
    for (const auto& [key, socket] : m_waiting) socket->abort();
    m_waiting.clear();
}

bool McpHttpServer::isListening() const {
    return m_server && m_server->isListening();
}

quint16 McpHttpServer::port() const {
    return m_server ? m_server->serverPort() : 0;
}

QString McpHttpServer::url() const {
    return QStringLiteral("http://%1:%2/mcp").arg(m_remote ? QStringLiteral("<this computer>") : QStringLiteral("127.0.0.1")).arg(port());
}

void McpHttpServer::accept() {
    while (QTcpSocket* socket = m_server->nextPendingConnection()) {
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { readClient(socket); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
            for (auto it = m_waiting.begin(); it != m_waiting.end();) {
                if (it->second == socket) it = m_waiting.erase(it);
                else ++it;
            }
            socket->deleteLater();
        });
    }
}

void McpHttpServer::readClient(QTcpSocket* socket) {
    QByteArray buffer = socket->property("buffer").toByteArray() + socket->readAll();
    const qsizetype end = buffer.indexOf("\r\n\r\n");
    if (end < 0) {
        if (buffer.size() > kMaxHeader) reply(socket, 413, "{}");
        else socket->setProperty("buffer", buffer);
        return;
    }
    Request req;
    const QList<QByteArray> lines = buffer.left(end).split('\n');
    const QList<QByteArray> first = lines.value(0).trimmed().split(' ');
    req.method = first.value(0);
    req.path = first.value(1);
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const qsizetype colon = lines[i].indexOf(':');
        if (colon > 0) req.headers[lines[i].left(colon).trimmed().toLower()] = lines[i].mid(colon + 1).trimmed();
    }
    const qsizetype length = req.header("content-length").toLongLong();
    if (length > kMaxBody) {
        reply(socket, 413, "{}");
        return;
    }
    if (buffer.size() - (end + 4) < length) {
        socket->setProperty("buffer", buffer); // wait for the rest of the body
        return;
    }
    req.body = buffer.mid(end + 4, length);
    socket->setProperty("buffer", QByteArray());
    handle(socket, req);
}

void McpHttpServer::reply(QTcpSocket* socket, int status, const QByteArray& body, const QList<QPair<QByteArray, QByteArray>>& headers,
                          const QByteArray& contentType) {
    QByteArray out = "HTTP/1.1 " + QByteArray::number(status) + ' ' + statusText(status) + "\r\n";
    if (!body.isEmpty()) out += "Content-Type: " + contentType + "\r\n";
    out += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    for (const auto& [k, v] : headers) out += k + ": " + v + "\r\n";
    out += "Connection: close\r\n\r\n" + body;
    socket->write(out);
    socket->disconnectFromHost();
}

void McpHttpServer::handle(QTcpSocket* socket, const Request& req) {
    const QByteArray path = req.path.left(req.path.indexOf('?') < 0 ? req.path.size() : req.path.indexOf('?'));
    if (path != "/mcp" && path != "/mcp/") {
        reply(socket, 404, R"({"error":"BitDigger serves MCP at /mcp"})");
        return;
    }
    if (!originAllowed(req.header("origin"))) {
        reply(socket, 403, R"({"error":"origin not allowed"})");
        return;
    }
    if (req.header("authorization") != "Bearer " + m_token.toLatin1()) {
        reply(socket, 401, R"j({"error":"missing or wrong bearer token (see View > AI Agents in BitDigger)"})j",
              {{"WWW-Authenticate", "Bearer"}});
        return;
    }
    const QString sessionHeader = QString::fromLatin1(req.header("mcp-session-id"));
    if (req.method == "DELETE") {
        const auto it = m_sessions.find(sessionHeader);
        if (it == m_sessions.end()) {
            reply(socket, 404, "{}");
            return;
        }
        m_agent.closeSession(it->second);
        m_sessions.erase(it);
        reply(socket, 200, {});
        return;
    }
    if (req.method != "POST") {
        // No server-initiated stream (GET): everything comes back as the answer to a POST.
        reply(socket, 405, {}, {{"Allow", "POST, DELETE"}});
        return;
    }
    QJsonParseError perr;
    const QJsonDocument doc = QJsonDocument::fromJson(req.body, &perr);
    if (perr.error != QJsonParseError::NoError || !doc.isObject()) {
        reply(socket, 400, QJsonDocument(McpServer::errorResponse(QJsonValue::Null, -32700, QStringLiteral("Parse error"))).toJson(QJsonDocument::Compact));
        return;
    }
    const QJsonObject msg = doc.object();
    const bool isInitialize = msg.value("method").toString() == QLatin1String("initialize");
    int sid = 0;
    QString newSession;
    if (isInitialize) {
        newSession = QUuid::createUuid().toString(QUuid::WithoutBraces);
        QPointer<McpHttpServer> self(this);
        sid = m_agent.openSession(
            [self, newSession](const QJsonObject& m) {
                if (!self) return;
                const auto s = self->m_sessions.find(newSession);
                if (s == self->m_sessions.end() || !m.contains("id")) return; // notifications have no HTTP request to go to
                const auto w = self->m_waiting.find({s->second, idKey(m.value("id"))});
                if (w == self->m_waiting.end()) return;
                QTcpSocket* out = w->second;
                self->m_waiting.erase(w);
                reply(out, 200, QJsonDocument(m).toJson(QJsonDocument::Compact), {{"Mcp-Session-Id", newSession.toLatin1()}});
            },
            QStringLiteral("HTTP"));
        m_sessions[newSession] = sid;
    } else {
        const auto it = m_sessions.find(sessionHeader);
        if (it == m_sessions.end() || !m_agent.hasSession(it->second)) {
            reply(socket, 404, R"({"error":"unknown session: initialize first"})");
            return;
        }
        sid = it->second;
    }
    if (!msg.contains("id") || msg.contains("result") || msg.contains("error")) {
        // A notification or a response: accepted, nothing to answer.
        m_agent.sessionMessage(sid, msg);
        reply(socket, 202, {});
        return;
    }
    m_waiting[{sid, idKey(msg.value("id"))}] = socket;
    m_agent.sessionMessage(sid, msg); // the answer arrives through the session's send (now or when the call ends)
}

} // namespace bd::agent
