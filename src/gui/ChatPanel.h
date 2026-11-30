// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "agent/ChatAgent.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTextBrowser;

namespace bd {

/// View > AI Chat: talk with a language model about the data. It uses the same tools, data policy and
/// permissions as MCP agents (View > AI Agents). Providers: Anthropic, or any OpenAI-compatible endpoint
/// (OpenAI, Ollama, LM Studio, ...). "bit N" / "bits A-B" in answers are links that select those bits.
class ChatPanel : public QWidget {
    Q_OBJECT
public:
    ChatPanel(agent::AgentServer& server, QWidget* parent = nullptr);
    agent::ChatAgent* agent() { return m_agent; }
    /// Sends the text in the input box (as the Send button does).
    void sendInput();
    QString transcriptMarkdown() const { return m_transcript; }
    /// "bit 5", "bits 8-15" -> markdown links bd://bits/start/end (not inside `code`).
    static QString linkify(const QString& markdown);

signals:
    void selectBits(quint64 start, quint64 length);

private:
    void append(const QString& markdown);
    void applySettings();
    void loadProviderSettings();
    void updateHint();

    agent::ChatAgent* m_agent;
    QGroupBox* m_settingsBox;
    QComboBox* m_provider;
    QComboBox* m_model;
    QLineEdit* m_baseUrl;
    QLineEdit* m_key;
    QCheckBox* m_rememberKey;
    QComboBox* m_effort;
    QSpinBox* m_maxCalls;
    QLabel* m_hint;
    QTextBrowser* m_view;
    QPlainTextEdit* m_input;
    QPushButton* m_send;
    QPushButton* m_stop;
    QString m_transcript;
};

} // namespace bd
