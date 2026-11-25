// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/TsAnalysis.h"

#include <QDialog>

#include <functional>
#include <memory>

class QTabWidget;
class QTableWidget;
class QTreeWidget;

namespace bd {

/// Transport stream analysis results: summary cards, services with their streams, PID statistics and every
/// table decoded as a tree.
class TsAnalyzerWindow : public QDialog {
    Q_OBJECT
public:
    TsAnalyzerWindow(std::shared_ptr<const TsAnalysis> analysis, const QString& title, QWidget* parent = nullptr);

    /// Called for "Show in Data" (a packet's bit position and size); without it the actions are hidden.
    void setJumpHandler(std::function<void(BitPos pos, std::uint64_t bits)> jump);

    QTabWidget* tabs() const { return m_tabs; }
    /// The whole analysis as a self-contained HTML page.
    QString html() const;

private:
    QWidget* summaryPage();
    QWidget* servicesPage();
    QWidget* pidsPage();
    QWidget* tablesPage();
    void jumpToPid(std::uint16_t pid);

    std::shared_ptr<const TsAnalysis> m_a;
    QString m_title;
    QTabWidget* m_tabs;
    QTableWidget* m_pids = nullptr;
    QTreeWidget* m_services = nullptr;
    std::function<void(BitPos, std::uint64_t)> m_jump;
};

} // namespace bd
