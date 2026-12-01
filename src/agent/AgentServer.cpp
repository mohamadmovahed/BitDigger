// SPDX-License-Identifier: GPL-3.0-or-later
#include "agent/AgentServer.h"

#include "agent/McpHttpServer.h"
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

struct AgentServer::Call {
    Done done;
    Progress progress;
    std::shared_ptr<JobControl> control = std::make_shared<JobControl>();
    bool awaitingApproval = false;
    QElapsedTimer clock;
    QTimer* progressTimer = nullptr;
};

struct AgentServer::Session {
    std::unique_ptr<McpServer> mcp;
    std::map<QString, int> calls; ///< call ids by JSON-RPC id
    QString client;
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
    m_http = new McpHttpServer(*this, this);
}

AgentServer::~AgentServer() {
    cancelAll();
    m_pool.waitForDone();
}

// ---- calls -------------------------------------------------------------------------------------------

int AgentServer::callTool(const QString& name, const QJsonObject& args, Done done, Progress progress, const QString& client) {
    const int callId = m_nextCall++;
    auto call = std::make_unique<Call>();
    call->done = std::move(done);
    call->progress = std::move(progress);
    call->clock.start();
    m_calls.emplace(callId, std::move(call));
    emit callStarted(callId, client.isEmpty() ? name : QStringLiteral("%1 (%2)").arg(name, client), compact(args));

    auto prepared = prepareCall(name, args, m_workspace);
    if (auto* r = std::get_if<CallResult>(&prepared)) {
        finish(callId, *r);
    } else if (auto* a = std::get_if<ActionRequest>(&prepared)) {
        runAction(callId, std::make_shared<ActionRequest>(std::move(*a)));
    } else {
        runJob(callId, std::get<CallJob>(std::move(prepared)));
    }
    return callId;
}

void AgentServer::finish(int callId, const CallResult& result) {
    const auto it = m_calls.find(callId);
    if (it == m_calls.end()) return;
    std::unique_ptr<Call> call = std::move(it->second);
    m_calls.erase(it);
    if (call->progressTimer) call->progressTimer->deleteLater();
    emit callFinished(callId, result.summary.isEmpty() ? (result.isError ? tr("error") : tr("done")) : result.summary,
                      result.isError, call->clock.elapsed() / 1000.0);
    if (call->done) call->done(result);
}

void AgentServer::runJob(int callId, CallJob job) {
    Call& call = *m_calls.at(callId);
    auto control = call.control;
    ++m_running;
    emit runningChanged(m_running);
    if (call.progress) {
        call.progressTimer = new QTimer(this);
        connect(call.progressTimer, &QTimer::timeout, this, [this, callId, control] {
            const auto it = m_calls.find(callId);
            if (it != m_calls.end() && it->second->progress) it->second->progress(double(control->done()), double(control->total()));
        });
        call.progressTimer->start(1000);
    }
    QPointer<AgentServer> self(this);
    m_pool.start([self, job = std::move(job), control, callId]() mutable {
        CallResult r;
        try {
            r = job(*control);
        } catch (const std::exception& e) {
            r = {QStringLiteral("The tool failed: %1").arg(QString::fromUtf8(e.what())), true, QStringLiteral("failed")};
        }
        if (!self) return;
        QMetaObject::invokeMethod(self.data(), [self, callId, r] {
            if (!self) return;
            --self->m_running;
            self->finish(callId, r);
            emit self->runningChanged(self->m_running);
        }, Qt::QueuedConnection);
    });
}

void AgentServer::runAction(int callId, std::shared_ptr<ActionRequest> request) {
    m_calls.at(callId)->awaitingApproval = true;
    QPointer<AgentServer> self(this);
    m_workspace.requestApproval(callId, *request, [self, callId, request](bool approved, QString reason) {
        if (!self) return;
        const auto it = self->m_calls.find(callId);
        if (it == self->m_calls.end() || !it->second->awaitingApproval) return; // cancelled meanwhile
        it->second->awaitingApproval = false;
        if (!approved) {
            self->finish(callId, {tr("The user did not allow this: %1").arg(reason.isEmpty() ? tr("declined") : reason), true, tr("declined")});
            return;
        }
        auto control = it->second->control;
        auto apply = [self, callId, request, control](std::any computed, QString failure) {
            if (!self) return;
            CallResult r;
            if (control->cancelled()) {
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
            self->finish(callId, r);
        };
        if (!request->compute) {
            apply(std::any(), {});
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
            QMetaObject::invokeMethod(self.data(), [self, apply, computed = std::move(computed), failure]() mutable {
                if (!self) return;
                --self->m_running;
                emit self->runningChanged(self->m_running);
                apply(std::move(computed), QString::fromStdString(failure));
            }, Qt::QueuedConnection);
        });
    });
}

void AgentServer::cancelCall(int callId) {
    const auto it = m_calls.find(callId);
    if (it == m_calls.end()) return;
    if (it->second->awaitingApproval) {
        it->second->awaitingApproval = false;
        m_workspace.withdrawApproval(callId);
        finish(callId, {tr("Cancelled before the user answered."), true, tr("cancelled")});
        return;
    }
    it->second->control->cancel();
}

void AgentServer::cancelAll() {
    std::vector<int> ids;
    for (const auto& [id, c] : m_calls) ids.push_back(id);
    for (int id : ids) cancelCall(id);
}

// ---- sessions ----------------------------------------------------------------------------------------

int AgentServer::openSession(Send send, const QString& client) {
    const int sid = m_nextSession++;
    auto s = std::make_unique<Session>();
    s->client = client;
    s->mcp = std::make_unique<McpServer>(
        QStringLiteral("bitdigger"), send,
        [this, sid, send](const QJsonObject& request) {
            const QJsonValue id = request.value("id");
            const QJsonObject params = request.value("params").toObject();
            const QJsonValue token = params.value("_meta").toObject().value("progressToken");
            Progress progress;
            if (!token.isUndefined() && !token.isNull())
                progress = [send, token](double done, double total) { send(McpServer::progressNotification(token, done, total, {})); };
            const QString key = idKey(id);
            QPointer<AgentServer> self(this);
            const QString client = m_sessions.at(sid)->client;
            // The call may finish at once: register it first, under a placeholder.
            m_sessions.at(sid)->calls[key] = 0;
            const int callId = callTool(params.value("name").toString(), params.value("arguments").toObject(),
                                        [self, sid, key, send, id](const CallResult& r) {
                                            if (!self) return;
                                            const auto s = self->m_sessions.find(sid);
                                            if (s == self->m_sessions.end()) return; // the client left
                                            s->second->calls.erase(key);
                                            send(McpServer::toolResult(id, r.text, r.isError, r.png));
                                        },
                                        progress, client);
            const auto s = m_sessions.find(sid);
            if (s != m_sessions.end() && s->second->calls.count(key)) s->second->calls[key] = callId;
        },
        [this, sid](const QJsonValue& requestId) {
            const auto s = m_sessions.find(sid);
            if (s == m_sessions.end()) return;
            const auto c = s->second->calls.find(idKey(requestId));
            if (c != s->second->calls.end() && c->second) cancelCall(c->second);
        },
        [this] {
            QJsonArray tools = toolDefinitions();
            for (const QJsonValue& t : m_workspace.extraToolDefinitions()) tools.append(t);
            return tools;
        });
    m_sessions.emplace(sid, std::move(s));
    emit clientsChanged(clientCount());
    return sid;
}

void AgentServer::sessionMessage(int sessionId, const QJsonObject& message) {
    const auto s = m_sessions.find(sessionId);
    if (s != m_sessions.end()) s->second->mcp->handleMessage(message);
}

void AgentServer::sessionLine(int sessionId, const QByteArray& line) {
    const auto s = m_sessions.find(sessionId);
    if (s != m_sessions.end()) s->second->mcp->handleLine(line);
}

void AgentServer::closeSession(int sessionId) {
    const auto s = m_sessions.find(sessionId);
    if (s == m_sessions.end()) return;
    std::vector<int> calls;
    for (const auto& [key, callId] : s->second->calls)
        if (callId) calls.push_back(callId);
    m_sessions.erase(s);
    for (int c : calls) cancelCall(c);
    emit clientsChanged(clientCount());
}

// ---- local socket ------------------------------------------------------------------------------------

bool AgentServer::start(QString* error) {
    if (isListening()) return true;
    if (!m_server) {
        m_server = new QLocalServer(this);
        m_server->setSocketOptions(QLocalServer::UserAccessOption);
        connect(m_server, &QLocalServer::newConnection, this, &AgentServer::acceptLocal);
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
    m_http->stop();
    for (auto& [sid, socket] : m_localSockets) {
        socket->disconnect(this);
        socket->disconnectFromServer();
        socket->deleteLater();
    }
    m_localSockets.clear();
    std::vector<int> sessions;
    for (const auto& [sid, s] : m_sessions) sessions.push_back(sid);
    for (int sid : sessions) closeSession(sid);
    cancelAll();
    emit clientsChanged(0);
}

bool AgentServer::isListening() const {
    return m_server && m_server->isListening();
}

void AgentServer::acceptLocal() {
    while (QLocalSocket* socket = m_server->nextPendingConnection()) {
        QPointer<QLocalSocket> sock(socket);
        const int sid = openSession(
            [sock](const QJsonObject& m) {
                if (!sock) return;
                sock->write(QJsonDocument(m).toJson(QJsonDocument::Compact) + '\n');
                sock->flush();
            },
            QString());
        m_localSockets[sid] = socket;
        auto buffer = std::make_shared<QByteArray>();
        connect(socket, &QLocalSocket::readyRead, this, [this, sid, socket, buffer] {
            *buffer += socket->readAll();
            qsizetype nl;
            while ((nl = buffer->indexOf('\n')) >= 0) {
                const QByteArray line = buffer->left(nl);
                buffer->remove(0, nl + 1);
                sessionLine(sid, line);
                if (!hasSession(sid)) return;
            }
        });
        connect(socket, &QLocalSocket::disconnected, this, [this, sid, socket] {
            m_localSockets.erase(sid);
            closeSession(sid);
            socket->deleteLater();
        });
    }
}

} // namespace bd::agent
