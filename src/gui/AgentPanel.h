// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "agent/AgentTools.h"

#include <QWidget>

#include <deque>
#include <functional>
#include <map>

class QCheckBox;
class QComboBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTreeWidget;
class QTreeWidgetItem;

namespace bd {

namespace agent {
class AgentServer;
}

/// View > AI Agents: switches agent access (MCP) on and off, sets the data policy, shows how to register the
/// bitdigger-mcp bridge in AI clients and logs every tool call agents make.
class AgentPanel : public QWidget {
    Q_OBJECT
public:
    AgentPanel(agent::AgentServer* server, QWidget* parent = nullptr);

    agent::DataPolicy policy() const;
    /// Where bitdigger-mcp is: next to the BitDigger executable.
    static QString bridgePath();
    /// Starts the server when the user left agent access on last time.
    void restore();

    enum class Permission { Allow, Ask, Never };
    Permission permission(agent::ActionKind kind) const;
    /// Applies the user's permission for the kind of action: answers now (allow / never) or queues the request
    /// in the panel until the user allows or denies it.
    void requestApproval(int callId, const agent::ActionRequest& request, std::function<void(bool, QString)> answer);
    void withdrawApproval(int callId);
    int pendingApprovals() const { return static_cast<int>(m_pending.size()); }
    /// Answers the first waiting request (as the Allow / Deny buttons do).
    void answerFirst(bool allow);

signals:
    void accessChanged(bool on);
    /// A request waits for the user (show the panel); an empty title when none waits any more.
    void approvalNeeded(const QString& title);

private:
    void setEnabledAccess(bool on);
    void updateStatus();
    void savePolicy();
    void restartHttp();
    void updateSetupText();

    agent::AgentServer* m_server;
    QCheckBox* m_enable;
    QLabel* m_status;
    QComboBox* m_level;
    QSpinBox* m_maxBits;
    QCheckBox* m_selectionOnly;
    QCheckBox* m_reports;
    QCheckBox* m_images;
    QPlainTextEdit* m_setup;
    QCheckBox* m_httpEnable;
    QSpinBox* m_httpPort;
    QCheckBox* m_httpRemote;
    QLineEdit* m_httpToken;
    QString m_httpError;
    QTreeWidget* m_log;
    QPushButton* m_cancel;
    std::map<int, QTreeWidgetItem*> m_items; ///< running calls

    struct Pending {
        int callId;
        agent::ActionKind kind;
        QString title, details;
        std::function<void(bool, QString)> answer;
    };
    void showPending();
    std::deque<Pending> m_pending;
    QComboBox* m_permission[3] = {};
    QGroupBox* m_approvalBox;
    QLabel* m_approvalTitle;
    QPlainTextEdit* m_approvalDetails;
    QPushButton* m_allow;
    QPushButton* m_deny;
    QPushButton* m_always;
};

} // namespace bd
