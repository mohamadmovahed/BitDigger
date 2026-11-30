// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/ChatPanel.h"

#include "gui/MathInput.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSettings>
#include <QTextBrowser>
#include <QUrl>
#include <QVBoxLayout>

namespace bd {

using agent::ChatSettings;

namespace {
/// Ctrl+Enter sends.
class InputEdit : public QPlainTextEdit {
public:
    std::function<void()> onSend;
    using QPlainTextEdit::QPlainTextEdit;

protected:
    void keyPressEvent(QKeyEvent* e) override {
        if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && (e->modifiers() & Qt::ControlModifier)) {
            if (onSend) onSend();
            return;
        }
        QPlainTextEdit::keyPressEvent(e);
    }
};

QString providerKey(int index) {
    return index == 0 ? QStringLiteral("anthropic") : QStringLiteral("openai");
}
} // namespace

QString ChatPanel::linkify(const QString& markdown) {
    static const QRegularExpression re(QStringLiteral(R"(\b(bits?)\s+(\d+)(?:\s*(?:-|–|to)\s*(\d+))?)"));
    QStringList parts = markdown.split(QLatin1Char('`'));
    for (qsizetype i = 0; i < parts.size(); i += 2) { // even parts are outside `code`
        QString out;
        qsizetype last = 0;
        auto it = re.globalMatch(parts[i]);
        while (it.hasNext()) {
            const auto m = it.next();
            const qulonglong a = m.captured(2).toULongLong();
            const qulonglong b = m.captured(3).isEmpty() ? a : m.captured(3).toULongLong();
            out += parts[i].mid(last, m.capturedStart() - last);
            if (b >= a) out += QStringLiteral("[%1](bd://bits/%2/%3)").arg(m.captured(0)).arg(a).arg(b);
            else out += m.captured(0);
            last = m.capturedEnd();
        }
        parts[i] = out + parts[i].mid(last);
    }
    return parts.join(QLatin1Char('`'));
}

ChatPanel::ChatPanel(agent::AgentServer& server, QWidget* parent) : QWidget(parent), m_agent(new agent::ChatAgent(server, this)) {
    QSettings s;
    auto* settingsBox = new QGroupBox(tr("Model"), this);
    m_settingsBox = settingsBox;
    settingsBox->setCheckable(true);
    settingsBox->setChecked(s.value("chat/showSettings", true).toBool());
    auto* settingsBody = new QWidget(settingsBox);
    m_provider = new QComboBox(settingsBody);
    m_provider->setObjectName("chatProvider");
    m_provider->addItems({tr("Anthropic (Claude)"), tr("OpenAI-compatible (OpenAI, Ollama, LM Studio, ...)")});
    m_provider->setCurrentIndex(s.value("chat/provider", 0).toInt() == 1 ? 1 : 0);
    m_model = new QComboBox(settingsBody);
    m_model->setObjectName("chatModel");
    m_model->setEditable(true);
    m_baseUrl = new QLineEdit(settingsBody);
    m_baseUrl->setObjectName("chatBaseUrl");
    m_key = new QLineEdit(settingsBody);
    m_key->setObjectName("chatKey");
    m_key->setEchoMode(QLineEdit::Password);
    m_rememberKey = new QCheckBox(tr("Remember (stored unencrypted in BitDigger's settings)"), settingsBody);
    m_effort = new QComboBox(settingsBody);
    m_effort->setObjectName("chatEffort");
    m_effort->addItem(tr("Model default"), QString());
    for (const char* e : {"low", "medium", "high", "xhigh", "max"}) m_effort->addItem(QString::fromLatin1(e), QString::fromLatin1(e));
    m_effort->setToolTip(tr("How hard the model thinks: higher is more thorough, slower and costs more"));
    m_maxCalls = new ExprSpinBox(settingsBody);
    m_maxCalls->setObjectName("chatMaxCalls");
    m_maxCalls->setRange(1, 500);
    m_maxCalls->setValue(s.value("chat/maxCalls", 40).toInt());
    m_maxCalls->setToolTip(tr("Tool calls per question before the assistant sums up and asks to continue"));
    auto* form = new QFormLayout(settingsBody);
    form->setContentsMargins(0, 0, 0, 0);
    form->addRow(tr("Provider:"), m_provider);
    form->addRow(tr("Model:"), m_model);
    form->addRow(tr("Server URL:"), m_baseUrl);
    form->addRow(tr("API key:"), m_key);
    form->addRow(QString(), m_rememberKey);
    form->addRow(tr("Effort:"), m_effort);
    form->addRow(tr("Tool calls per question:"), m_maxCalls);
    auto* boxLayout = new QVBoxLayout(settingsBox);
    boxLayout->addWidget(settingsBody);
    connect(settingsBox, &QGroupBox::toggled, this, [settingsBody](bool on) {
        settingsBody->setVisible(on);
        QSettings().setValue("chat/showSettings", on);
    });
    settingsBody->setVisible(settingsBox->isChecked());

    m_hint = new QLabel(this);
    m_hint->setWordWrap(true);
    m_hint->setStyleSheet(QStringLiteral("color: palette(mid);"));

    m_view = new QTextBrowser(this);
    m_view->setObjectName("chatTranscript");
    m_view->setOpenLinks(false);
    m_view->setPlaceholderText(tr("Ask about the data in the open tabs, e.g. \"What is in this file?\" or \"Find the frame "
                                  "structure and name the header fields.\""));
    connect(m_view, &QTextBrowser::anchorClicked, this, [this](const QUrl& url) {
        if (url.scheme() != QLatin1String("bd")) return;
        const QStringList p = url.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
        if (url.host() == QLatin1String("bits") && p.size() == 2) {
            const quint64 a = p[0].toULongLong(), b = p[1].toULongLong();
            emit selectBits(a, b - a + 1);
        }
    });

    auto* input = new InputEdit(this);
    input->setObjectName("chatInput");
    input->setPlaceholderText(tr("Message (Ctrl+Enter sends)"));
    input->setMaximumHeight(64);
    input->onSend = [this] { sendInput(); };
    m_input = input;
    m_send = new QPushButton(tr("Send"), this);
    m_send->setObjectName("chatSend");
    m_stop = new QPushButton(tr("Stop"), this);
    m_stop->setEnabled(false);
    auto* fresh = new QPushButton(tr("New Chat"), this);
    fresh->setToolTip(tr("Forget the conversation"));
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(fresh);
    buttons->addStretch();
    buttons->addWidget(m_stop);
    buttons->addWidget(m_send);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->addWidget(settingsBox);
    layout->addWidget(m_hint);
    layout->addWidget(m_view, 1);
    layout->addWidget(m_input);
    layout->addLayout(buttons);

    connect(m_send, &QPushButton::clicked, this, &ChatPanel::sendInput);
    connect(m_stop, &QPushButton::clicked, m_agent, &agent::ChatAgent::stop);
    connect(fresh, &QPushButton::clicked, this, [this] {
        m_agent->reset();
        m_transcript.clear();
        m_view->clear();
    });
    connect(m_provider, &QComboBox::currentIndexChanged, this, [this](int i) {
        QSettings().setValue("chat/provider", i);
        loadProviderSettings();
    });
    connect(m_model, &QComboBox::currentTextChanged, this, [this](const QString& t) {
        QSettings().setValue("chat/model/" + providerKey(m_provider->currentIndex()), t);
        updateHint();
    });
    connect(m_baseUrl, &QLineEdit::textChanged, this, [this](const QString& t) {
        QSettings().setValue("chat/baseUrl/" + providerKey(m_provider->currentIndex()), t);
        updateHint();
    });
    auto saveKey = [this] {
        const QString key = "chat/key/" + providerKey(m_provider->currentIndex());
        if (m_rememberKey->isChecked()) QSettings().setValue(key, m_key->text());
        else QSettings().remove(key);
    };
    connect(m_key, &QLineEdit::textChanged, this, saveKey);
    connect(m_rememberKey, &QCheckBox::toggled, this, saveKey);
    connect(m_effort, &QComboBox::currentIndexChanged, this, [this] { QSettings().setValue("chat/effort", m_effort->currentData()); });
    connect(m_maxCalls, &QSpinBox::valueChanged, this, [](int v) { QSettings().setValue("chat/maxCalls", v); });

    connect(m_agent, &agent::ChatAgent::assistantText, this, [this](const QString& t) { append(linkify(t)); });
    connect(m_agent, &agent::ChatAgent::toolCall, this, [this](const QString& name, const QString& args) {
        QString a = args;
        if (a.size() > 160) a = a.left(157) + QStringLiteral("...");
        append(QStringLiteral("> *tool* `%1 %2`").arg(name, a));
    });
    connect(m_agent, &agent::ChatAgent::toolResult, this, [this](const QString&, const QString& summary, bool isError) {
        append(QStringLiteral("> %1 %2").arg(isError ? QStringLiteral("**✗**") : QStringLiteral("→"), summary.toHtmlEscaped()));
    });
    connect(m_agent, &agent::ChatAgent::notice, this, [this](const QString& t) { append(QStringLiteral("*%1*").arg(t)); });
    connect(m_agent, &agent::ChatAgent::failed, this, [this](const QString& t) { append(QStringLiteral("**Error:** %1").arg(t.toHtmlEscaped())); });
    connect(m_agent, &agent::ChatAgent::busyChanged, this, [this](bool busy) {
        m_send->setEnabled(!busy);
        m_stop->setEnabled(busy);
    });

    const int effort = m_effort->findData(s.value("chat/effort", QStringLiteral("high")).toString());
    m_effort->setCurrentIndex(effort >= 0 ? effort : 0);
    loadProviderSettings();
}

void ChatPanel::loadProviderSettings() {
    QSettings s;
    const bool anthropic = m_provider->currentIndex() == 0;
    const QString p = providerKey(m_provider->currentIndex());
    {
        const QSignalBlocker b1(m_model), b2(m_baseUrl), b3(m_key), b4(m_rememberKey);
        m_model->clear();
        if (anthropic) m_model->addItems({"claude-opus-5-5", "claude-sonnet-5-5", "claude-haiku-5-5", "claude-fable-5-2"});
        m_model->setCurrentText(s.value("chat/model/" + p, anthropic ? QStringLiteral("claude-opus-5-5") : QString()).toString());
        m_model->lineEdit()->setPlaceholderText(anthropic ? QString() : tr("e.g. llama3.1, qwen2.5-coder, gpt-4.1"));
        m_baseUrl->setText(s.value("chat/baseUrl/" + p).toString());
        m_baseUrl->setPlaceholderText(anthropic ? QStringLiteral("https://api.anthropic.com")
                                                : tr("http://localhost:11434/v1 (Ollama); LM Studio: http://localhost:1234/v1"));
        const QString key = s.value("chat/key/" + p).toString();
        m_key->setText(key);
        m_rememberKey->setChecked(!key.isEmpty());
        m_key->setPlaceholderText(anthropic ? tr("or set ANTHROPIC_API_KEY") : tr("if the server needs one (or OPENAI_API_KEY)"));
    }
    m_effort->setEnabled(anthropic);
    updateHint();
}

void ChatPanel::updateHint() {
    applySettings();
    const ChatSettings& c = m_agent->settings();
    const QString host = QUrl(c.effectiveBaseUrl()).host();
    const bool local = host == QLatin1String("localhost") || host == QLatin1String("127.0.0.1") || host == QLatin1String("::1");
    m_hint->setText(local ? tr("The model runs on this computer (%1). What tools return follows the data policy in View > AI Agents.").arg(host)
                          : tr("Your questions and tool results go to %1. What tools return follows the data policy in View > AI "
                               "Agents; actions ask according to its permissions.").arg(host));
}

void ChatPanel::applySettings() {
    ChatSettings c;
    c.provider = m_provider->currentIndex() == 0 ? ChatSettings::Provider::Anthropic : ChatSettings::Provider::OpenAICompatible;
    c.model = m_model->currentText();
    c.baseUrl = m_baseUrl->text();
    c.apiKey = m_key->text();
    c.effort = m_effort->currentData().toString();
    c.maxToolCalls = m_maxCalls->value();
    m_agent->setSettings(c);
}

void ChatPanel::sendInput() {
    const QString text = m_input->toPlainText().trimmed();
    if (text.isEmpty() || m_agent->busy()) return;
    applySettings();
    m_settingsBox->setChecked(false); // room for the conversation; one click shows the settings again
    m_input->clear();
    QString quoted = text;
    quoted.replace(QLatin1Char('\n'), QStringLiteral("  \n"));
    append(QStringLiteral("**You:** %1").arg(quoted));
    m_agent->send(text);
}

void ChatPanel::append(const QString& markdown) {
    if (!m_transcript.isEmpty()) m_transcript += QStringLiteral("\n\n");
    m_transcript += markdown;
    m_view->setMarkdown(m_transcript);
    m_view->verticalScrollBar()->setValue(m_view->verticalScrollBar()->maximum());
}

} // namespace bd
