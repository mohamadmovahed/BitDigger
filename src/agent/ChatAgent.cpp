// SPDX-License-Identifier: GPL-3.0-or-later
#include "agent/ChatAgent.h"

#include "agent/AgentServer.h"

#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

namespace bd::agent {

namespace {
constexpr const char* kAnthropicVersion = "2026-10-21";
constexpr const char* kFallbackBeta = "server-side-fallback-2026-07-01";

/// Models that take `fallbacks: "default"` (re-run a safety-classifier refusal on a suitable model).
bool supportsDefaultFallback(const QString& model) {
    static const QStringList models{"claude-fable-5-2", "claude-fable-5-1", "claude-opus-5-5", "claude-opus-5", "claude-sonnet-5-5"};
    return models.contains(model);
}

QString compact(const QJsonObject& o) {
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

/// An assistant turn as it must be sent back: after a mid-output fallback, thinking and tool_use blocks before
/// the last `fallback` block are left out (the fallback block itself stays where it is).
QJsonArray echoContent(const QJsonArray& content) {
    int lastFallback = -1;
    for (int i = 0; i < content.size(); ++i)
        if (content[i].toObject().value("type").toString() == QLatin1String("fallback")) lastFallback = i;
    if (lastFallback < 0) return content;
    QJsonArray out;
    for (int i = 0; i < content.size(); ++i) {
        const QString type = content[i].toObject().value("type").toString();
        if (i < lastFallback && (type == QLatin1String("thinking") || type == QLatin1String("redacted_thinking") || type == QLatin1String("tool_use")))
            continue;
        out.append(content[i]);
    }
    return out;
}
} // namespace

QString ChatSettings::effectiveBaseUrl() const {
    QString url = baseUrl.trimmed();
    if (url.isEmpty()) url = provider == Provider::Anthropic ? QStringLiteral("https://api.anthropic.com") : QStringLiteral("http://localhost:11434/v1");
    while (url.endsWith(QLatin1Char('/'))) url.chop(1);
    return url;
}

QString ChatSettings::effectiveModel() const {
    const QString m = model.trimmed();
    if (!m.isEmpty()) return m;
    return provider == Provider::Anthropic ? QStringLiteral("claude-opus-5-5") : QString();
}

QString ChatSettings::effectiveApiKey() const {
    if (!apiKey.trimmed().isEmpty()) return apiKey.trimmed();
    return qEnvironmentVariable(provider == Provider::Anthropic ? "ANTHROPIC_API_KEY" : "OPENAI_API_KEY");
}

ChatAgent::ChatAgent(AgentServer& server, QObject* parent) : QObject(parent), m_server(server), m_net(new QNetworkAccessManager(this)) {}

ChatAgent::~ChatAgent() {
    if (m_reply) m_reply->abort();
    for (int id : m_runningCalls) m_server.cancelCall(id);
}

QString ChatAgent::systemPrompt() {
    return serverInstructions() +
           QStringLiteral(
               "\n\nYou are the AI assistant inside BitDigger's chat panel, talking with the user who is looking at "
               "the data. Investigate with the tools rather than guessing, explain what you find briefly, and quote "
               "positions as \"bit N\" or \"bits A-B\" (0-based): BitDigger turns them into links that select those "
               "bits. Answer in the user's language.");
}

void ChatAgent::setBusy(bool busy) {
    if (m_busy == busy) return;
    m_busy = busy;
    emit busyChanged(busy);
}

void ChatAgent::reset() {
    stop();
    m_messages = {};
}

void ChatAgent::send(const QString& text) {
    if (m_busy || text.trimmed().isEmpty()) return;
    if (!m_messages.isEmpty() && m_conversationProvider != m_settings.provider) {
        m_messages = {};
        emit notice(tr("The provider changed: starting a new conversation."));
    }
    m_conversationProvider = m_settings.provider;
    if (m_settings.effectiveModel().isEmpty()) {
        emit failed(tr("Enter the model name (e.g. the name of a model loaded in Ollama or LM Studio)."));
        return;
    }
    if (m_settings.provider == ChatSettings::Provider::Anthropic && m_settings.effectiveApiKey().isEmpty()) {
        emit failed(tr("Enter an Anthropic API key, or set ANTHROPIC_API_KEY before starting BitDigger."));
        return;
    }
    // A question after a stopped request may follow another user turn: add it to that turn.
    const bool anthropic = m_settings.provider == ChatSettings::Provider::Anthropic;
    if (anthropic && !m_messages.isEmpty() && m_messages.last().toObject().value("role").toString() == QLatin1String("user")) {
        QJsonObject last = m_messages.last().toObject();
        QJsonArray content = last.value("content").isArray() ? last.value("content").toArray()
                                                              : QJsonArray{QJsonObject{{"type", "text"}, {"text", last.value("content").toString()}}};
        content.append(QJsonObject{{"type", "text"}, {"text", text}});
        last["content"] = content;
        m_messages[m_messages.size() - 1] = last;
        m_questionMerged = true;
    } else {
        m_messages.append(QJsonObject{{"role", "user"}, {"content", text}});
        m_questionMerged = false;
    }
    m_questionIndex = static_cast<int>(m_messages.size()) - 1;
    m_toolCalls = 0;
    m_stopped = false;
    ++m_generation;
    setBusy(true);
    request();
}

QJsonArray ChatAgent::toolsForProvider() const {
    QJsonArray defs = toolDefinitions();
    for (const QJsonValue& t : m_server.workspace().extraToolDefinitions()) defs.append(t);
    QJsonArray out;
    for (const QJsonValue& v : defs) {
        const QJsonObject t = v.toObject();
        if (m_settings.provider == ChatSettings::Provider::Anthropic) {
            out.append(QJsonObject{{"name", t["name"]}, {"description", t["description"]}, {"input_schema", t["inputSchema"]}});
        } else {
            out.append(QJsonObject{{"type", "function"},
                                   {"function", QJsonObject{{"name", t["name"]}, {"description", t["description"]}, {"parameters", t["inputSchema"]}}}});
        }
    }
    return out;
}

void ChatAgent::request() {
    const ChatSettings& s = m_settings;
    const QString model = s.effectiveModel();
    QNetworkRequest req;
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setTransferTimeout(10 * 60 * 1000);
    QJsonObject body;
    if (s.provider == ChatSettings::Provider::Anthropic) {
        req.setUrl(QUrl(s.effectiveBaseUrl() + QStringLiteral("/v1/messages")));
        req.setRawHeader("x-api-key", s.effectiveApiKey().toUtf8());
        req.setRawHeader("anthropic-version", kAnthropicVersion);
        body["model"] = model;
        body["max_tokens"] = s.maxTokens;
        body["system"] = QJsonArray{QJsonObject{{"type", "text"}, {"text", systemPrompt()}}};
        body["tools"] = toolsForProvider();
        body["messages"] = m_messages;
        body["cache_control"] = QJsonObject{{"type", "ephemeral"}}; // the tools, prompt and history repeat every turn
        if (!s.effort.isEmpty()) body["output_config"] = QJsonObject{{"effort", s.effort}};
        if (supportsDefaultFallback(model)) {
            // A safety-classifier refusal is re-run on a suitable model instead of ending the turn.
            req.setRawHeader("anthropic-beta", kFallbackBeta);
            body["fallbacks"] = QStringLiteral("default");
        }
    } else {
        req.setUrl(QUrl(s.effectiveBaseUrl() + QStringLiteral("/chat/completions")));
        if (const QString key = s.effectiveApiKey(); !key.isEmpty()) req.setRawHeader("Authorization", "Bearer " + key.toUtf8());
        QJsonArray messages{QJsonObject{{"role", "system"}, {"content", systemPrompt()}}};
        for (const QJsonValue& m : m_messages) messages.append(m);
        body["model"] = model;
        body["messages"] = messages;
        body["tools"] = toolsForProvider();
        body["tool_choice"] = QStringLiteral("auto");
    }
    QNetworkReply* reply = m_net->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    m_reply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply] { handleReply(reply); });
}

void ChatAgent::handleReply(QNetworkReply* reply) {
    reply->deleteLater();
    if (reply != m_reply) return;
    m_reply = nullptr;
    if (m_stopped) return;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray data = reply->readAll();
    const QJsonObject json = QJsonDocument::fromJson(data).object();
    if (reply->error() != QNetworkReply::NoError || status >= 400) {
        QString message = json.value("error").toObject().value("message").toString();
        if (message.isEmpty()) message = json.value("error").toString();
        if (message.isEmpty()) message = reply->errorString();
        emit failed(status ? tr("%1 (HTTP %2)").arg(message).arg(status) : message);
        finish();
        return;
    }
    if (m_settings.provider == ChatSettings::Provider::Anthropic) handleAnthropic(json);
    else handleOpenAI(json);
}

void ChatAgent::handleAnthropic(const QJsonObject& r) {
    const QString stop = r.value("stop_reason").toString();
    if (stop == QLatin1String("refusal")) {
        // Nothing to keep from a declined turn. When the question itself was declined (nothing ran yet), take it
        // out of the history, so the next question is not sent with it again.
        if (m_questionIndex == static_cast<int>(m_messages.size()) - 1 && m_questionIndex >= 0) {
            if (m_questionMerged) {
                QJsonObject last = m_messages.last().toObject();
                QJsonArray content = last.value("content").toArray();
                content.removeLast();
                last["content"] = content;
                m_messages[m_questionIndex] = last;
            } else {
                m_messages.removeLast();
            }
            m_questionIndex = -1;
        }
        const QString category = r.value("stop_details").toObject().value("category").toString();
        emit notice(category.isEmpty() ? tr("The model declined this request.") : tr("The model declined this request (%1).").arg(category));
        finish();
        return;
    }
    const QJsonArray content = r.value("content").toArray();
    m_messages.append(QJsonObject{{"role", "assistant"}, {"content", echoContent(content)}});
    m_pending.clear();
    for (const QJsonValue& v : content) {
        const QJsonObject b = v.toObject();
        const QString type = b.value("type").toString();
        if (type == QLatin1String("text") && !b.value("text").toString().trimmed().isEmpty()) emit assistantText(b.value("text").toString());
        if (type == QLatin1String("tool_use")) {
            PendingTool p;
            p.id = b.value("id").toString();
            p.name = b.value("name").toString();
            p.args = b.value("input").toObject();
            m_pending.push_back(p);
        }
    }
    if (stop == QLatin1String("tool_use") && !m_pending.empty()) {
        runTools();
        return;
    }
    if (stop == QLatin1String("pause_turn")) {
        request();
        return;
    }
    if (stop == QLatin1String("max_tokens")) emit notice(tr("The answer was cut off at the token limit."));
    finish();
}

void ChatAgent::handleOpenAI(const QJsonObject& r) {
    const QJsonObject choice = r.value("choices").toArray().at(0).toObject();
    QJsonObject message = choice.value("message").toObject();
    if (message.isEmpty()) {
        emit failed(tr("The server answered without a message."));
        finish();
        return;
    }
    message["role"] = QStringLiteral("assistant");
    m_messages.append(message);
    const QString text = message.value("content").toString();
    if (!text.trimmed().isEmpty()) emit assistantText(text);
    m_pending.clear();
    for (const QJsonValue& v : message.value("tool_calls").toArray()) {
        const QJsonObject call = v.toObject();
        const QJsonObject fn = call.value("function").toObject();
        PendingTool p;
        p.id = call.value("id").toString();
        p.name = fn.value("name").toString();
        const QJsonValue args = fn.value("arguments");
        if (args.isObject()) {
            p.args = args.toObject();
        } else {
            QJsonParseError err;
            const QJsonDocument d = QJsonDocument::fromJson(args.toString().toUtf8(), &err);
            if (!args.toString().trimmed().isEmpty() && (err.error != QJsonParseError::NoError || !d.isObject())) {
                p.result = tr("The arguments are not a valid JSON object: %1").arg(args.toString());
                p.isError = true;
                p.done = true;
            }
            p.args = d.object();
        }
        m_pending.push_back(p);
    }
    if (!m_pending.empty()) {
        runTools();
        return;
    }
    if (choice.value("finish_reason").toString() == QLatin1String("length")) emit notice(tr("The answer was cut off at the token limit."));
    finish();
}

void ChatAgent::runTools() {
    if (m_stopped) return;
    for (std::size_t i = 0; i < m_pending.size(); ++i) {
        PendingTool& p = m_pending[i];
        if (p.done) continue;
        if (m_toolCalls >= m_settings.maxToolCalls) {
            // Over budget: the model gets told, so it can sum up; the user can say "continue".
            p.result = tr("Not run: the tool-call budget for this question (%1 calls) is used up. Summarize what you found "
                          "and what you would check next; the user can ask you to continue.").arg(m_settings.maxToolCalls);
            p.isError = true;
            p.done = true;
            continue;
        }
        ++m_toolCalls;
        emit toolCall(p.name, compact(p.args));
        QPointer<ChatAgent> self(this);
        const QString name = p.name;
        const int id = m_server.callTool(
            p.name, p.args,
            [self, i, name, gen = m_generation](const CallResult& r) {
                if (!self || self->m_stopped || gen != self->m_generation || i >= self->m_pending.size()) return;
                PendingTool& t = self->m_pending[i];
                t.result = r.text;
                t.png = r.png;
                t.isError = r.isError;
                t.done = true;
                self->m_runningCalls.clear();
                emit self->toolResult(name, r.summary.isEmpty() ? (r.isError ? tr("error") : tr("done")) : r.summary, r.isError);
                QMetaObject::invokeMethod(self.data(), [self] { if (self) self->runTools(); }, Qt::QueuedConnection);
            },
            {}, QStringLiteral("chat"));
        if (!m_pending[i].done) m_runningCalls = {id};
        return; // one at a time: approvals come one by one
    }
    toolsDone();
}

void ChatAgent::appendResults() {
    if (m_settings.provider == ChatSettings::Provider::Anthropic) {
        QJsonArray results;
        for (const PendingTool& p : m_pending) {
            QJsonValue content = p.result;
            if (!p.png.isEmpty()) {
                // A picture (render_view) goes into the tool result next to its description.
                content = QJsonArray{QJsonObject{{"type", "image"},
                                                 {"source", QJsonObject{{"type", "base64"}, {"media_type", "image/png"},
                                                                        {"data", QString::fromLatin1(p.png.toBase64())}}}},
                                     QJsonObject{{"type", "text"}, {"text", p.result}}};
            }
            results.append(QJsonObject{{"type", "tool_result"}, {"tool_use_id", p.id}, {"content", content}, {"is_error", p.isError}});
        }
        m_messages.append(QJsonObject{{"role", "user"}, {"content", results}});
    } else {
        // Chat-completions tool messages carry text only.
        for (const PendingTool& p : m_pending)
            m_messages.append(QJsonObject{{"role", "tool"}, {"tool_call_id", p.id},
                                          {"content", p.png.isEmpty() ? p.result
                                                                      : p.result + tr("\n(A picture was made, but this provider "
                                                                                      "does not take pictures in tool results.)")}});
    }
}

void ChatAgent::toolsDone() {
    appendResults();
    m_pending.clear();
    if (m_toolCalls > m_settings.maxToolCalls + 5) { // the model ignored the budget notice
        emit notice(tr("Stopped after %1 tool calls. Ask the assistant to continue if you want more.").arg(m_toolCalls));
        finish();
        return;
    }
    request();
}

void ChatAgent::stop() {
    if (!m_busy) return;
    m_stopped = true;
    ++m_generation;
    if (m_reply) {
        m_reply->abort();
        m_reply = nullptr;
    }
    for (int id : m_runningCalls) m_server.cancelCall(id);
    m_runningCalls.clear();
    if (!m_pending.empty()) {
        // Every tool call needs a result before the conversation can go on.
        for (PendingTool& p : m_pending) {
            if (!p.done) {
                p.result = tr("Stopped by the user.");
                p.isError = true;
                p.done = true;
            }
        }
        appendResults();
        m_pending.clear();
    }
    emit notice(tr("Stopped."));
    setBusy(false);
}

void ChatAgent::finish() {
    m_pending.clear();
    m_runningCalls.clear();
    setBusy(false);
}

} // namespace bd::agent
