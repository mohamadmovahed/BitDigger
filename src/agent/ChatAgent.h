// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The in-app chat: a conversation with a language model that uses BitDigger's agent tools (through
// AgentServer::callTool, so the data policy, permissions and activity log apply as for MCP clients).
// Providers: the Anthropic Messages API, and any OpenAI-compatible chat completions endpoint (OpenAI, Ollama,
// LM Studio, llama.cpp server, vLLM, ...).

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>

#include <vector>

class QNetworkAccessManager;
class QNetworkReply;

namespace bd::agent {

class AgentServer;

struct ChatSettings {
    enum class Provider { Anthropic, OpenAICompatible };
    Provider provider = Provider::Anthropic;
    QString baseUrl;        ///< empty: https://api.anthropic.com, or http://localhost:11434/v1 (Ollama)
    QString model;          ///< empty: claude-opus-5-5 (Anthropic)
    QString apiKey;         ///< empty: ANTHROPIC_API_KEY / OPENAI_API_KEY from the environment
    QString effort = QStringLiteral("high"); ///< Anthropic output_config.effort; empty = the model's default
    int maxToolCalls = 40;  ///< per question: the agent stops and asks to continue after this many
    int maxTokens = 16000;

    QString effectiveBaseUrl() const;
    QString effectiveModel() const;
    QString effectiveApiKey() const;
};

class ChatAgent : public QObject {
    Q_OBJECT
public:
    ChatAgent(AgentServer& server, QObject* parent = nullptr);
    ~ChatAgent() override;

    void setSettings(const ChatSettings& settings) { m_settings = settings; }
    const ChatSettings& settings() const { return m_settings; }

    /// Sends a question; the answer, tool calls and errors arrive as signals.
    void send(const QString& text);
    /// Stops the request and the tool calls in progress.
    void stop();
    /// Forgets the conversation.
    void reset();
    bool busy() const { return m_busy; }

    /// The system prompt the model gets (agent instructions + chat specifics).
    static QString systemPrompt();

signals:
    void assistantText(const QString& text);
    void toolCall(const QString& name, const QString& arguments);
    void toolResult(const QString& name, const QString& summary, bool isError);
    void notice(const QString& text); ///< stopped, budget reached, refusal, ...
    void failed(const QString& error);
    void busyChanged(bool busy);

private:
    struct PendingTool {
        QString id, name;
        QJsonObject args;
        QString result;
        QByteArray png;
        bool isError = false;
        bool done = false;
    };
    void request();
    void handleReply(QNetworkReply* reply);
    void handleAnthropic(const QJsonObject& response);
    void handleOpenAI(const QJsonObject& response);
    void runTools();
    void toolsDone();
    /// The results of m_pending as messages in the provider's format.
    void appendResults();
    void finish();
    void setBusy(bool busy);
    QJsonArray toolsForProvider() const;

    AgentServer& m_server;
    ChatSettings m_settings;
    QNetworkAccessManager* m_net;
    QPointer<QNetworkReply> m_reply;
    QJsonArray m_messages; ///< in the provider's format
    std::vector<PendingTool> m_pending;
    std::vector<int> m_runningCalls;
    int m_toolCalls = 0;   ///< this question
    int m_questionIndex = -1;   ///< message holding this question's text
    bool m_questionMerged = false; ///< the text was added as a block to an earlier user turn
    int m_generation = 0;  ///< bumped by send() and stop(): late tool results of an earlier question are ignored
    bool m_busy = false;
    bool m_stopped = false;
    ChatSettings::Provider m_conversationProvider = ChatSettings::Provider::Anthropic;
};

} // namespace bd::agent
