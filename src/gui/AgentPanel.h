// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "agent/AgentTools.h"

#include <QWidget>

#include <map>

class QCheckBox;
class QComboBox;
class QLabel;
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

signals:
    void accessChanged(bool on);

private:
    void setEnabledAccess(bool on);
    void updateStatus();
    void savePolicy();

    agent::AgentServer* m_server;
    QCheckBox* m_enable;
    QLabel* m_status;
    QComboBox* m_level;
    QSpinBox* m_maxBits;
    QCheckBox* m_selectionOnly;
    QCheckBox* m_reports;
    QPlainTextEdit* m_setup;
    QTreeWidget* m_log;
    QPushButton* m_cancel;
    std::map<int, QTreeWidgetItem*> m_items; ///< running calls
};

} // namespace bd
