// SPDX-License-Identifier: GPL-3.0-or-later
// AI agent access (MCP): MainWindow as the agents' workspace, and the AI Agents panel.

#include "gui/MainWindow.h"

#include "agent/AgentServer.h"
#include "gui/AgentPanel.h"
#include "gui/BitView.h"
#include "gui/FieldPanel.h"
#include "gui/IndexBase.h"
#include "gui/ToolRegistry.h"

#include <QDockWidget>
#include <QLabel>
#include <QStatusBar>

namespace bd {

std::vector<agent::TabSnapshot> MainWindow::tabs() const {
    std::vector<agent::TabSnapshot> out;
    for (std::size_t i = 0; i < m_docs.size(); ++i) {
        const Document& d = *m_docs[i];
        agent::TabSnapshot t;
        t.id = d.agentId;
        t.title = d.title;
        t.origin = d.origin;
        t.filePath = d.filePath;
        t.indexBase = indexBase();
        t.current = static_cast<int>(i) == m_current;
        if (t.current) {
            // The tab on screen: the data as displayed, the view's rows, fields and selection.
            if (!m_source) continue;
            t.source = m_source;
            t.geometry = m_view->geometry();
            for (const Field& f : m_fieldPanel->fields()) t.fields.push_back({f.name.toStdString(), f.offset, f.length});
            if (currentLengths()) t.lengths = d.lengths;
            if (m_view->hasUserSelection()) {
                const auto ranges = selectedRanges();
                if (!ranges.empty()) {
                    t.hasSelection = true;
                    t.selectionStart = ranges.front().start;
                    t.selectionEnd = ranges.back().start + ranges.back().length;
                    t.selectionText = selectionDescription();
                }
            }
        } else {
            // Another tab: its stored view state (bit order, inversion, rows).
            const std::shared_ptr<const BitSource> base = d.editable ? std::shared_ptr<const BitSource>(d.editable) : d.base;
            if (!base) continue;
            t.source = applyTransform(base, {d.view.value("lsbFirst").toBool(), d.view.value("invert").toBool()});
            t.geometry.totalBits = t.source->bitSize();
            t.geometry.rowBits = static_cast<std::uint64_t>(std::max(1, d.view.value("rowBits").toInt(8)));
            t.geometry.shift = static_cast<std::uint64_t>(std::max(0, d.view.value("shift").toInt(0)));
            for (const Field& f : d.fields) t.fields.push_back({f.name.toStdString(), f.offset, f.length});
            if (d.lengths && d.lengths->matches(t.geometry)) t.lengths = d.lengths;
        }
        out.push_back(std::move(t));
    }
    return out;
}

std::vector<const ITool*> MainWindow::analysisTools() const {
    std::vector<const ITool*> out;
    if (m_tools)
        for (const auto& t : m_tools->tools()) out.push_back(t.get());
    return out;
}

agent::DataPolicy MainWindow::policy() const {
    return m_agentPanel ? m_agentPanel->policy() : agent::DataPolicy{agent::DataPolicy::Level::StatisticsOnly};
}

bool MainWindow::agentReading() const {
    return m_agentServer && m_agentServer->runningCalls() > 0;
}

void MainWindow::createAgentPanel() {
    m_agentServer = std::make_unique<agent::AgentServer>(*this);
    m_agentPanel = new AgentPanel(m_agentServer.get(), this);
    m_agentDock = new QDockWidget(tr("AI Agents"), this);
    m_agentDock->setObjectName("agentDock");
    m_agentDock->setWidget(m_agentPanel);
    addDockWidget(Qt::BottomDockWidgetArea, m_agentDock);
    tabifyDockWidget(m_resultsDock, m_agentDock);
    m_agentDock->hide();
    m_agentDock->toggleViewAction()->setText(tr("AI Agents (MCP)"));

    m_agentStatus = new QLabel(this);
    m_agentStatus->setToolTip(tr("AI agents can read the open tabs (View > AI Agents)"));
    m_agentStatus->hide();
    statusBar()->addPermanentWidget(m_agentStatus);
    auto update = [this] {
        const bool on = m_agentServer->isListening();
        m_agentStatus->setVisible(on);
        if (!on) return;
        const int running = m_agentServer->runningCalls();
        m_agentStatus->setText(running ? tr("AI agent working...") : m_agentServer->clientCount() ? tr("AI agent connected") : tr("AI agents on"));
    };
    connect(m_agentPanel, &AgentPanel::accessChanged, this, update);
    connect(m_agentServer.get(), &agent::AgentServer::clientsChanged, this, update);
    connect(m_agentServer.get(), &agent::AgentServer::runningChanged, this, update);
    m_agentPanel->restore();
}

} // namespace bd
