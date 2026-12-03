// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/AgentPanel.h"

#include "agent/AgentServer.h"
#include "agent/McpHttpServer.h"
#include "gui/MathInput.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QTime>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace bd {

using agent::DataPolicy;

QString AgentPanel::bridgePath() {
#ifdef Q_OS_WIN
    const QString exe = QStringLiteral("bitdigger-mcp.exe");
#else
    const QString exe = QStringLiteral("bitdigger-mcp");
#endif
    return QDir::toNativeSeparators(QDir(QCoreApplication::applicationDirPath()).filePath(exe));
}

AgentPanel::AgentPanel(agent::AgentServer* server, QWidget* parent) : QWidget(parent), m_server(server) {
    QSettings s;
    m_enable = new QCheckBox(tr("Allow AI agents to use BitDigger (MCP)"), this);
    m_enable->setObjectName("agentEnable");
    m_enable->setToolTip(tr("Lets AI clients such as Claude Code, Codex, Gemini CLI or LM Studio analyse the open tabs "
                            "through the bitdigger-mcp program. Agents can only read; what they may see is set below."));
    m_status = new QLabel(this);
    m_status->setWordWrap(true);

    auto* policyBox = new QGroupBox(tr("What agents may see"), this);
    m_level = new QComboBox(policyBox);
    m_level->setObjectName("agentLevel");
    m_level->addItems({tr("Statistics only (no raw bits)"), tr("Limited raw bits"), tr("Full access")});
    m_level->setToolTip(tr("Statistics only: sizes, statistics, search positions and tool reports, never the bits "
                           "themselves.\nLimited: also raw bits, up to the number below per call.\nFull: any bits."));
    m_level->setCurrentIndex(std::clamp(s.value("agents/level", 1).toInt(), 0, 2));
    m_maxBits = new ExprSpinBox(policyBox);
    m_maxBits->setObjectName("agentMaxBits");
    m_maxBits->setRange(8, 1 << 20);
    m_maxBits->setSuffix(tr(" bits"));
    m_maxBits->setValue(s.value("agents/maxBits", 8192).toInt());
    m_maxBits->setToolTip(tr("Raw bits an agent may read in one call (Limited)"));
    m_selectionOnly = new QCheckBox(tr("Raw bits only from inside my selection"), policyBox);
    m_selectionOnly->setObjectName("agentSelectionOnly");
    m_selectionOnly->setChecked(s.value("agents/selectionOnly", false).toBool());
    m_reports = new QCheckBox(tr("Allow analysis tool reports (they may quote decoded content)"), policyBox);
    m_reports->setObjectName("agentReports");
    m_reports->setChecked(s.value("agents/reports", true).toBool());
    auto* form = new QFormLayout(policyBox);
    form->addRow(tr("Access:"), m_level);
    form->addRow(tr("Raw bits per call:"), m_maxBits);
    form->addRow(m_selectionOnly);
    form->addRow(m_reports);
    m_images = new QCheckBox(tr("Allow pictures of the data (render_view)"), policyBox);
    m_images->setObjectName("agentImages");
    m_images->setToolTip(tr("Agents may look at the bits as a picture (one pixel per bit). A picture shows raw data: "
                            "with Limited access it is capped at 4 Mbit; never with Statistics only."));
    m_images->setChecked(s.value("agents/images", true).toBool());
    form->addRow(m_images);

    // What agents may change. Defaults: the view and notes are allowed; new tabs, lengths, signatures and Python ask.
    const char* keys[] = {"agents/permView", "agents/permCreate", "agents/permCode", "agents/permMemory"};
    const QString labels[] = {tr("Change the view:"), tr("Open tabs, lengths, signatures:"), tr("Add Python tools:"),
                              tr("Write notes and lessons:")};
    const QString tips[] = {tr("Switch tabs, set columns / shift / format, select, go to, add fields and bookmarks"),
                            tr("Open tool output as new tabs, set or clear packet lengths, save format signatures"),
                            tr("Save and load Python tool scripts written by the agent (you always see the code first)"),
                            tr("Keep analysis notes with a file and lessons for all files (View > Notes shows and edits them)")};
    const char* names[] = {"agentPermView", "agentPermCreate", "agentPermCode", "agentPermMemory"};
    for (int k = 0; k < 4; ++k) {
        auto* c = new QComboBox(policyBox);
        c->setObjectName(names[k]);
        if (k == 2) {
            c->addItem(tr("Ask me"), static_cast<int>(Permission::Ask));
        } else {
            c->addItem(tr("Allow"), static_cast<int>(Permission::Allow));
            c->addItem(tr("Ask me"), static_cast<int>(Permission::Ask));
        }
        c->addItem(tr("Never"), static_cast<int>(Permission::Never));
        const int stored = s.value(keys[k], static_cast<int>(k == 0 || k == 3 ? Permission::Allow : Permission::Ask)).toInt();
        const int index = c->findData(stored);
        c->setCurrentIndex(index >= 0 ? index : c->findData(static_cast<int>(Permission::Ask)));
        c->setToolTip(tips[k]);
        const QString key = QLatin1String(keys[k]);
        connect(c, &QComboBox::currentIndexChanged, this, [c, key] { QSettings().setValue(key, c->currentData()); });
        form->addRow(labels[k], c);
        m_permission[k] = c;
    }

    auto* setupBox = new QGroupBox(tr("Connect an AI client"), this);
    m_setup = new QPlainTextEdit(setupBox);
    m_setup->setReadOnly(true);
    m_setup->setLineWrapMode(QPlainTextEdit::NoWrap);
    // HTTP endpoint for clients that connect by URL.
    m_httpEnable = new QCheckBox(tr("Also serve MCP over HTTP on port"), setupBox);
    m_httpEnable->setObjectName("agentHttp");
    m_httpEnable->setToolTip(tr("For clients that connect by URL instead of starting bitdigger-mcp. Every request needs the "
                                "access token below."));
    m_httpEnable->setChecked(s.value("agents/http", false).toBool());
    m_httpPort = new ExprSpinBox(setupBox);
    m_httpPort->setObjectName("agentHttpPort");
    m_httpPort->setRange(0, 65535);
    m_httpPort->setSpecialValueText(tr("any free"));
    m_httpPort->setValue(s.value("agents/httpPort", 8765).toInt());
    m_httpRemote = new QCheckBox(tr("Allow other computers"), setupBox);
    m_httpRemote->setObjectName("agentHttpRemote");
    m_httpRemote->setToolTip(tr("Listen on every network interface, not only this computer. Anyone on the network with the "
                                "token can then read your data within the policy: use it only on networks you trust."));
    m_httpRemote->setChecked(s.value("agents/httpRemote", false).toBool());
    QString token = s.value("agents/httpToken").toString();
    if (token.size() < 16) {
        token = agent::McpHttpServer::newToken();
        s.setValue("agents/httpToken", token);
    }
    m_httpToken = new QLineEdit(token, setupBox);
    m_httpToken->setObjectName("agentHttpToken");
    m_httpToken->setReadOnly(true);
    m_httpToken->setEchoMode(QLineEdit::PasswordEchoOnEdit);
    auto* newToken = new QPushButton(tr("New Token"), setupBox);
    newToken->setToolTip(tr("Replace the token: clients configured with the old one stop working"));
    auto* httpRow = new QHBoxLayout;
    httpRow->addWidget(m_httpEnable);
    httpRow->addWidget(m_httpPort);
    httpRow->addWidget(m_httpRemote);
    httpRow->addStretch();
    auto* tokenRow = new QHBoxLayout;
    tokenRow->addWidget(new QLabel(tr("Token:"), setupBox));
    tokenRow->addWidget(m_httpToken, 1);
    tokenRow->addWidget(newToken);
    connect(newToken, &QPushButton::clicked, this, [this] {
        m_httpToken->setText(agent::McpHttpServer::newToken());
        QSettings().setValue("agents/httpToken", m_httpToken->text());
        restartHttp();
    });
    connect(m_httpEnable, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue("agents/http", on);
        restartHttp();
    });
    connect(m_httpRemote, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue("agents/httpRemote", on);
        restartHttp();
    });
    connect(m_httpPort, &QSpinBox::editingFinished, this, [this] {
        QSettings().setValue("agents/httpPort", m_httpPort->value());
        restartHttp();
    });
    updateSetupText();
    m_setup->setMaximumHeight(130);
    auto* copy = new QPushButton(tr("Copy"), setupBox);
    connect(copy, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(m_setup->toPlainText()); });
    auto* setupLayout = new QVBoxLayout(setupBox);
    auto* hint = new QLabel(tr("Register bitdigger-mcp once in your AI client, then ask it about the data open here."), setupBox);
    hint->setWordWrap(true);
    setupLayout->addWidget(hint);
    setupLayout->addWidget(m_setup);
    setupLayout->addWidget(copy, 0, Qt::AlignRight);
    setupLayout->addLayout(httpRow);
    setupLayout->addLayout(tokenRow);

    m_log = new QTreeWidget(this);
    m_log->setObjectName("agentLog");
    m_log->setRootIsDecorated(false);
    m_log->setHeaderLabels({tr("Time"), tr("Tool"), tr("Arguments"), tr("Result"), tr("Seconds")});
    m_log->header()->setSectionResizeMode(3, QHeaderView::Stretch);
    m_log->setColumnWidth(0, 70);
    m_log->setColumnWidth(1, 150);
    m_log->setColumnWidth(2, 320);
    m_log->setMinimumHeight(120);
    m_cancel = new QPushButton(tr("Cancel Running Calls"), this);
    auto* clear = new QPushButton(tr("Clear Log"), this);
    connect(m_cancel, &QPushButton::clicked, m_server, &agent::AgentServer::cancelAll);
    connect(clear, &QPushButton::clicked, this, [this] {
        for (int i = m_log->topLevelItemCount() - 1; i >= 0; --i) {
            QTreeWidgetItem* item = m_log->topLevelItem(i);
            bool running = false;
            for (const auto& [id, it] : m_items) running = running || it == item;
            if (!running) delete m_log->takeTopLevelItem(i);
        }
    });
    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    buttons->addWidget(m_cancel);
    buttons->addWidget(clear);

    m_approvalBox = new QGroupBox(tr("An AI agent asks"), this);
    m_approvalBox->setObjectName("agentApproval");
    m_approvalBox->setStyleSheet(QStringLiteral("QGroupBox#agentApproval { border: 2px solid #e67e22; border-radius: 4px; margin-top: 8px; padding-top: 6px; }"
                                                "QGroupBox#agentApproval::title { subcontrol-origin: margin; left: 8px; color: #e67e22; font-weight: bold; }"));
    m_approvalTitle = new QLabel(m_approvalBox);
    m_approvalTitle->setWordWrap(true);
    m_approvalTitle->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_approvalDetails = new QPlainTextEdit(m_approvalBox);
    m_approvalDetails->setReadOnly(true);
    m_approvalDetails->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_approvalDetails->setMinimumHeight(140);
    m_allow = new QPushButton(tr("Allow"), m_approvalBox);
    m_allow->setObjectName("agentAllow");
    m_deny = new QPushButton(tr("Deny"), m_approvalBox);
    m_deny->setObjectName("agentDeny");
    m_always = new QPushButton(m_approvalBox);
    m_always->setObjectName("agentAlways");
    auto* approvalButtons = new QHBoxLayout;
    approvalButtons->addStretch();
    approvalButtons->addWidget(m_always);
    approvalButtons->addWidget(m_deny);
    approvalButtons->addWidget(m_allow);
    auto* approvalLayout = new QVBoxLayout(m_approvalBox);
    approvalLayout->addWidget(m_approvalTitle);
    approvalLayout->addWidget(m_approvalDetails);
    approvalLayout->addLayout(approvalButtons);
    m_approvalBox->hide();
    connect(m_allow, &QPushButton::clicked, this, [this] { answerFirst(true); });
    connect(m_deny, &QPushButton::clicked, this, [this] { answerFirst(false); });
    connect(m_always, &QPushButton::clicked, this, [this] {
        if (m_pending.empty()) return;
        QComboBox* c = m_permission[static_cast<int>(m_pending.front().kind)];
        c->setCurrentIndex(c->findData(static_cast<int>(Permission::Allow)));
        answerFirst(true);
    });

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->addWidget(m_enable);
    layout->addWidget(m_status);
    layout->addWidget(m_approvalBox);
    auto* boxes = new QHBoxLayout;
    boxes->addWidget(policyBox, 2);
    boxes->addWidget(setupBox, 3);
    layout->addLayout(boxes);
    layout->addWidget(new QLabel(tr("Activity (every tool call agents make):"), this));
    layout->addWidget(m_log, 1);
    layout->addLayout(buttons);

    connect(m_enable, &QCheckBox::toggled, this, &AgentPanel::setEnabledAccess);
    connect(m_level, &QComboBox::currentIndexChanged, this, [this] { savePolicy(); });
    connect(m_maxBits, &QSpinBox::valueChanged, this, [this] { savePolicy(); });
    connect(m_selectionOnly, &QCheckBox::toggled, this, [this] { savePolicy(); });
    connect(m_reports, &QCheckBox::toggled, this, [this] { savePolicy(); });
    connect(m_images, &QCheckBox::toggled, this, [this] { savePolicy(); });
    connect(m_server, &agent::AgentServer::clientsChanged, this, &AgentPanel::updateStatus);
    connect(m_server, &agent::AgentServer::runningChanged, this, &AgentPanel::updateStatus);
    connect(m_server, &agent::AgentServer::callStarted, this, [this](int id, const QString& tool, const QString& args) {
        auto* item = new QTreeWidgetItem({QTime::currentTime().toString(QStringLiteral("HH:mm:ss")), tool, args, tr("running..."), {}});
        item->setToolTip(2, args);
        m_log->addTopLevelItem(item);
        m_log->scrollToItem(item);
        m_items[id] = item;
        while (m_log->topLevelItemCount() > 1000) delete m_log->takeTopLevelItem(0);
    });
    connect(m_server, &agent::AgentServer::callFinished, this, [this](int id, const QString& summary, bool isError, double seconds) {
        const auto it = m_items.find(id);
        if (it == m_items.end()) return;
        QTreeWidgetItem* item = it->second;
        m_items.erase(it);
        item->setText(3, summary);
        item->setToolTip(3, summary);
        item->setText(4, QString::number(seconds, 'f', seconds < 10 ? 2 : 0));
        if (isError) item->setForeground(3, QColor(0xc0, 0x39, 0x2b));
    });
    savePolicy();
    updateStatus();
}

void AgentPanel::restore() {
    if (QSettings().value("agents/enabled", false).toBool()) m_enable->setChecked(true);
}

DataPolicy AgentPanel::policy() const {
    DataPolicy p;
    p.level = static_cast<DataPolicy::Level>(m_level->currentIndex());
    p.maxBitsPerCall = static_cast<std::uint64_t>(m_maxBits->value());
    p.selectionOnly = m_selectionOnly->isChecked();
    p.allowToolReports = m_reports->isChecked();
    p.allowImages = m_images->isChecked();
    return p;
}

void AgentPanel::savePolicy() {
    QSettings s;
    s.setValue("agents/level", m_level->currentIndex());
    s.setValue("agents/maxBits", m_maxBits->value());
    s.setValue("agents/selectionOnly", m_selectionOnly->isChecked());
    s.setValue("agents/reports", m_reports->isChecked());
    s.setValue("agents/images", m_images->isChecked());
    const bool limited = m_level->currentIndex() == 1;
    m_maxBits->setEnabled(limited);
    m_selectionOnly->setEnabled(limited);
    m_images->setEnabled(m_level->currentIndex() != 0);
}

void AgentPanel::setEnabledAccess(bool on) {
    if (on) {
        QString error;
        if (!m_server->start(&error)) {
            const QSignalBlocker block(m_enable);
            m_enable->setChecked(false);
            m_status->setText(QStringLiteral("<span style='color:#c0392b'>%1</span>").arg(error.toHtmlEscaped()));
            emit accessChanged(false);
            return;
        }
    } else {
        m_server->stop();
    }
    QSettings().setValue("agents/enabled", on);
    if (on) restartHttp();
    updateStatus();
    emit accessChanged(on);
}

void AgentPanel::updateStatus() {
    m_cancel->setEnabled(m_server->runningCalls() > 0);
    if (!m_server->isListening()) {
        if (m_status->text().isEmpty() || !m_status->text().startsWith(QLatin1String("<span")))
            m_status->setText(tr("Off: agents cannot reach BitDigger."));
        return;
    }
    QString s = m_server->clientCount() == 0 ? tr("On, waiting for an AI client.")
                                             : tr("On, %n client(s) connected.", nullptr, m_server->clientCount());
    if (m_server->http()->isListening()) s += tr(" HTTP: %1").arg(m_server->http()->url());
    else if (!m_httpError.isEmpty()) s += tr(" HTTP failed: %1").arg(m_httpError);
    if (m_server->runningCalls() > 0) s += tr(" Working on %n call(s); editing waits until they finish.", nullptr, m_server->runningCalls());
    if (!QFileInfo::exists(bridgePath())) s += tr("\nbitdigger-mcp was not found next to BitDigger.");
    m_status->setText(s);
}

AgentPanel::Permission AgentPanel::permission(agent::ActionKind kind) const {
    return static_cast<Permission>(m_permission[static_cast<int>(kind)]->currentData().toInt());
}

void AgentPanel::requestApproval(int callId, const agent::ActionRequest& request, std::function<void(bool, QString)> answer) {
    switch (permission(request.kind)) {
    case Permission::Allow:
        answer(true, {});
        return;
    case Permission::Never:
        answer(false, tr("the user does not let agents %1 (View > AI Agents).").arg(QLatin1String(agent::actionKindName(request.kind))));
        return;
    case Permission::Ask:
        break;
    }
    if (const auto it = m_items.find(callId); it != m_items.end()) it->second->setText(3, tr("waiting for your approval..."));
    m_pending.push_back({callId, request.kind, request.title, request.details, std::move(answer)});
    showPending();
    emit approvalNeeded(request.title);
}

void AgentPanel::withdrawApproval(int callId) {
    for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
        if (it->callId == callId) {
            m_pending.erase(it);
            break;
        }
    }
    showPending();
    if (m_pending.empty()) emit approvalNeeded(QString());
}

void AgentPanel::answerFirst(bool allow) {
    if (m_pending.empty()) return;
    Pending p = std::move(m_pending.front());
    m_pending.pop_front();
    showPending();
    if (const auto it = m_items.find(p.callId); it != m_items.end()) it->second->setText(3, allow ? tr("running...") : tr("declined"));
    p.answer(allow, allow ? QString() : tr("the user declined."));
    if (m_pending.empty()) emit approvalNeeded(QString());
}

void AgentPanel::showPending() {
    if (m_pending.empty()) {
        m_approvalBox->hide();
        return;
    }
    const Pending& p = m_pending.front();
    m_approvalBox->setTitle(m_pending.size() > 1 ? tr("An AI agent asks (%1 more waiting)").arg(m_pending.size() - 1)
                                                 : tr("An AI agent asks"));
    m_approvalTitle->setText(p.title);
    m_approvalDetails->setPlainText(p.details);
    m_approvalDetails->setVisible(!p.details.isEmpty());
    m_always->setVisible(p.kind != agent::ActionKind::Code);
    m_always->setText(tr("Always Allow: %1").arg(QLatin1String(agent::actionKindName(p.kind))));
    m_approvalBox->show();
    m_allow->setFocus();
}

void AgentPanel::restartHttp() {
    m_httpError.clear();
    m_server->http()->stop();
    if (m_server->isListening() && m_httpEnable->isChecked()) {
        QString error;
        if (!m_server->http()->start(static_cast<quint16>(m_httpPort->value()), m_httpRemote->isChecked(), m_httpToken->text(), &error))
            m_httpError = error;
    }
    updateSetupText();
    updateStatus();
}

void AgentPanel::updateSetupText() {
    const QString path = bridgePath();
    const QString quoted = path.contains(QLatin1Char(' ')) ? QStringLiteral("\"%1\"").arg(path) : path;
    QString json = path;
    json.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    QString text = tr("# Claude Code\nclaude mcp add bitdigger -- %1\n\n"
                      "# Codex CLI\ncodex mcp add bitdigger -- %1\n\n"
                      "# Gemini CLI\ngemini mcp add bitdigger %1\n\n"
                      "# JSON config (Claude Desktop, Cursor, LM Studio and others)\n"
                      "{\"mcpServers\": {\"bitdigger\": {\"command\": \"%2\"}}}\n")
                       .arg(quoted, json);
    if (m_server->http()->isListening()) {
        const QString url = QStringLiteral("http://127.0.0.1:%1/mcp").arg(m_server->http()->port());
        const QString token = m_httpToken->text();
        text += tr("\n# Over HTTP (URL and token)\n"
                   "claude mcp add --transport http bitdigger %1 --header \"Authorization: Bearer %2\"\n"
                   "{\"mcpServers\": {\"bitdigger\": {\"type\": \"http\", \"url\": \"%1\", "
                   "\"headers\": {\"Authorization\": \"Bearer %2\"}}}}\n")
                    .arg(url, token);
        if (m_httpRemote->isChecked()) text += tr("# From other computers use this computer's address instead of 127.0.0.1.\n");
    }
    m_setup->setPlainText(text);
}

} // namespace bd
