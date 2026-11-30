// SPDX-License-Identifier: GPL-3.0-or-later
#include "agent/AgentServer.h"

#include "agent/McpServer.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QTimer>

#include <exception>

namespace bd::agent {

struct AgentServer::Connection {
    QLocalSocket* socket = nullptr;
    QByteArray buffer;
    std::unique_ptr<McpServer> mcp;
    std::map<QString, std::shared_ptr<JobControl>> running; ///< by JSON-RPC id
    std::map<QString, int> approvals;                       ///< calls waiting for the user, by JSON-RPC id
};

namespace {
QString idKey(const QJsonValue& id) {
    return id.isString() ? QStringLiteral("s:") + id.toString() : QStringLiteral("n:") + QString::number(id.toDouble(), 'g', 17);
}
QString compact(const QJsonObject& o) {
    QString s = QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
    return s.size() > 300 ? s.left(297) + QStringLiteral("...") : s;
}
} // namespace

AgentServer::AgentServer(Workspace& workspace, QObject* parent) : QObject(parent), m_workspace(workspace) {
    m_pool.setMaxThreadCount(4);
}

AgentServer::~AgentServer() {
    cancelAll();
    m_pool.waitForDone();
}

bool AgentServer::start(QString* error) {
    if (isListening()) return true;
    if (!m_server) {
        m_server = new QLocalServer(this);
        m_server->setSocketOptions(QLocalServer::UserAccessOption);
        connect(m_server, &QLocalServer::newConnection, this, &AgentServer::accept);
    }
    const QString name = agentSocketName();
    // Only one BitDigger serves agents. Ask first: on Unix, listen() could silently replace a live socket.
    QLocalSocket probe;
    probe.connectToServer(name);
    if (probe.waitForConnected(300)) {
        probe.abort();
        if (error) *error = tr("Another BitDigger window already serves AI agents.");
        return false;
    }
    QLocalServer::removeServer(name); // a socket file left by a crashed instance
    if (m_server->listen(name)) return true;
    if (error) *error = m_server->errorString();
    return false;
}

void AgentServer::stop() {
    if (m_server) m_server->close();
    cancelAll();
    for (auto& [id, c] : m_connections) {
        c->socket->disconnect(this);
        c->socket->disconnectFromServer();
        c->socket->deleteLater();
    }
    m_connections.clear();
    emit clientsChanged(0);
}

bool AgentServer::isListening() const {
    return m_server && m_server->isListening();
}

void AgentServer::cancelAll() {
    for (auto& [id, c] : m_connections)
        for (auto& [key, control] : c->running) control->cancel();
}

void AgentServer::accept() {
    while (QLocalSocket* socket = m_server->nextPendingConnection()) {
        const int cid = m_nextConnection++;
        auto c = std::make_unique<Connection>();
        c->socket = socket;
        c->mcp = std::make_unique<McpServer>(
            QStringLiteral("bitdigger"), [this, cid](const QJsonObject& m) { send(cid, m); },
            [this, cid](const QJsonObject& request) { handleCall(cid, request); },
            [this, cid](const QJsonValue& requestId) {
                const auto it = m_connections.find(cid);
                if (it == m_connections.end()) return;
                const QString key = idKey(requestId);
                if (const auto a = it->second->approvals.find(key); a != it->second->approvals.end()) {
                    const int callId = a->second;
                    it->second->approvals.erase(a);
                    it->second->running.erase(key);
                    m_workspace.withdrawApproval(callId);
                    finishCall(cid, requestId, callId, {tr("Cancelled before the user answered."), true, tr("cancelled")}, 0);
                    return;
                }
                const auto run = it->second->running.find(key);
                if (run != it->second->running.end()) run->second->cancel();
            });
        connect(socket, &QLocalSocket::readyRead, this, [this, cid] {
            const auto it = m_connections.find(cid);
            if (it == m_connections.end()) return;
            Connection& conn = *it->second;
            conn.buffer += conn.socket->readAll();
            qsizetype nl;
            while ((nl = conn.buffer.indexOf('\n')) >= 0) {
                const QByteArray line = conn.buffer.left(nl);
                conn.buffer.remove(0, nl + 1);
                conn.mcp->handleLine(line);
                if (m_connections.find(cid) == m_connections.end()) return;
            }
        });
        connect(socket, &QLocalSocket::disconnected, this, [this, cid] {
            const auto it = m_connections.find(cid);
            if (it == m_connections.end()) return;
            for (auto& [key, control] : it->second->running) control->cancel();
            for (auto& [key, callId] : it->second->approvals) m_workspace.withdrawApproval(callId);
            it->second->socket->deleteLater();
            m_connections.erase(it);
            emit clientsChanged(clientCount());
        });
        m_connections.emplace(cid, std::move(c));
        emit clientsChanged(clientCount());
    }
}

void AgentServer::send(int connectionId, const QJsonObject& message) {
    const auto it = m_connections.find(connectionId);
    if (it == m_connections.end()) return;
    it->second->socket->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
    it->second->socket->flush();
}

void AgentServer::handleCall(int connectionId, const QJsonObject& request) {
    const QJsonValue id = request.value("id");
    const QJsonObject params = request.value("params").toObject();
    const QString name = params.value("name").toString();
    const QJsonObject args = params.value("arguments").toObject();
    const QJsonValue token = params.value("_meta").toObject().value("progressToken");
    const int callId = m_nextCall++;
    emit callStarted(callId, name, compact(args));

    QElapsedTimer clock;
    clock.start();
    auto prepared = prepareCall(name, args, m_workspace);
    if (auto* done = std::get_if<CallResult>(&prepared)) {
        finishCall(connectionId, id, callId, *done, clock.elapsed() / 1000.0);
        return;
    }
    if (auto* action = std::get_if<ActionRequest>(&prepared)) {
        handleAction(connectionId, id, callId, std::make_shared<ActionRequest>(std::move(*action)));
        return;
    }
    CallJob job = std::get<CallJob>(std::move(prepared));
    auto control = std::make_shared<JobControl>();
    m_connections[connectionId]->running[idKey(id)] = control;
    ++m_running;
    emit runningChanged(m_running);

    QPointer<QTimer> progress;
    if (!token.isUndefined() && !token.isNull()) {
        progress = new QTimer(this);
        connect(progress, &QTimer::timeout, this, [this, connectionId, token, control] {
            send(connectionId, McpServer::progressNotification(token, double(control->done()), double(control->total()), {}));
        });
        progress->start(1000);
    }
    QPointer<AgentServer> self(this);
    m_pool.start([self, job = std::move(job), control, connectionId, id, callId, clock, progress]() mutable {
        CallResult r;
        try {
            r = job(*control);
        } catch (const std::exception& e) {
            r = {QStringLiteral("The tool failed: %1").arg(QString::fromUtf8(e.what())), true, QStringLiteral("failed")};
        }
        const double seconds = clock.elapsed() / 1000.0;
        if (!self) return;
        QMetaObject::invokeMethod(self.data(), [self, connectionId, id, callId, r, seconds, progress] {
            if (!self) return;
            if (progress) progress->deleteLater();
            --self->m_running;
            const auto it = self->m_connections.find(connectionId);
            if (it != self->m_connections.end()) it->second->running.erase(idKey(id));
            self->finishCall(connectionId, id, callId, r, seconds);
            emit self->runningChanged(self->m_running);
        }, Qt::QueuedConnection);
    });
}

void AgentServer::handleAction(int connectionId, const QJsonValue& id, int callId, std::shared_ptr<ActionRequest> request) {
    const QString key = idKey(id);
    auto control = std::make_shared<JobControl>();
    Connection& conn = *m_connections.at(connectionId);
    conn.running[key] = control;
    conn.approvals[key] = callId;
    QElapsedTimer clock;
    clock.start();
    QPointer<AgentServer> self(this);
    m_workspace.requestApproval(callId, *request, [self, connectionId, id, key, callId, request, control, clock](bool approved, QString reason) {
        if (!self) return;
        const auto it = self->m_connections.find(connectionId);
        if (it == self->m_connections.end() || !it->second->approvals.count(key)) return; // cancelled meanwhile
        it->second->approvals.erase(key);
        if (!approved) {
            it->second->running.erase(key);
            self->finishCall(connectionId, id, callId,
                             {tr("The user did not allow this: %1").arg(reason.isEmpty() ? tr("declined") : reason), true, tr("declined")},
                             clock.elapsed() / 1000.0);
            return;
        }
        auto apply = [self, connectionId, id, key, callId, request, clock](std::any computed, bool cancelled, QString failure) {
            if (!self) return;
            if (const auto c = self->m_connections.find(connectionId); c != self->m_connections.end()) c->second->running.erase(key);
            CallResult r;
            if (cancelled) {
                r = {tr("Cancelled."), true, tr("cancelled")};
            } else if (!failure.isEmpty()) {
                r = {tr("The action failed: %1").arg(failure), true, tr("failed")};
            } else {
                try {
                    r = request->apply(computed);
                } catch (const std::exception& e) {
                    r = {tr("The action failed: %1").arg(QString::fromUtf8(e.what())), true, tr("failed")};
                }
            }
            self->finishCall(connectionId, id, callId, r, clock.elapsed() / 1000.0);
        };
        if (!request->compute) {
            apply(std::any(), false, {});
            return;
        }
        ++self->m_running;
        emit self->runningChanged(self->m_running);
        self->m_pool.start([self, request, control, apply]() mutable {
            std::any computed;
            std::string failure;
            try {
                computed = request->compute(*control);
            } catch (const std::exception& e) {
                failure = e.what();
            }
            if (!self) return;
            QMetaObject::invokeMethod(self.data(), [self, apply, computed = std::move(computed), control, failure]() mutable {
                if (!self) return;
                --self->m_running;
                emit self->runningChanged(self->m_running);
                apply(std::move(computed), control->cancelled(), QString::fromStdString(failure));
            }, Qt::QueuedConnection);
        });
    });
}

void AgentServer::finishCall(int connectionId, const QJsonValue& id, int callId, const CallResult& result, double seconds) {
    send(connectionId, McpServer::toolResult(id, result.text, result.isError));
    emit callFinished(callId, result.summary.isEmpty() ? (result.isError ? tr("error") : tr("done")) : result.summary,
                      result.isError, seconds);
}

} // namespace bd::agent
