// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/DvbS2.h"

#include <QDialog>

#include <functional>
#include <memory>

class QTableView;
class QTableWidget;
class QTabWidget;
class QTextBrowser;
class QPushButton;

namespace bd {

/// DVB-S2 BBFrame analysis results: the frames found, their stream settings (MATYPE), and how well each IP
/// encapsulation explains the data fields, with actions to open or save what was extracted.
class BbFrameWindow : public QDialog {
    Q_OBJECT
public:
    BbFrameWindow(std::shared_ptr<const BbAnalysis> analysis, const QString& title, QWidget* parent = nullptr);

    /// Shows a frame in the data view (bit position, bits). Without it double-click does nothing.
    std::function<void(BitPos pos, std::uint64_t bits)> jumpTo;
    /// Opens bits in a new tab.
    /// Opens bits in a new tab; `lengths` (bits per row, may be empty) when the rows are packets.
    std::function<void(std::shared_ptr<const BitSource> bits, const QString& title, const QString& origin, std::uint64_t rowBits,
                       std::vector<std::uint64_t> lengths)>
        openTab;
    /// Opens the Transport Stream Analyzer on TS packets.
    std::function<void(std::shared_ptr<const BitSource> ts, const QString& title)> analyzeTs;

    QTabWidget* tabs() const { return m_tabs; }
    /// The analysed data (for "Frames to New Tab": the frames are copied from it).
    void setSource(std::shared_ptr<const BitSource> source) { m_source = std::move(source); }
    /// Selects an encapsulation row (index in BbAnalysis::results).
    void selectResult(int index);
    int selectedResult() const;

private:
    QWidget* encapsulationPage();
    QWidget* streamPage();
    QWidget* framesPage();
    void showDetails(int index);
    void updateButtons();

    std::shared_ptr<const BbAnalysis> m_a;
    std::shared_ptr<const BitSource> m_source;
    QString m_title;
    QTabWidget* m_tabs;
    QTableWidget* m_results = nullptr;
    QTextBrowser* m_details = nullptr;
    QPushButton* m_openIp = nullptr;
    QPushButton* m_savePcap = nullptr;
    QPushButton* m_openTs = nullptr;
    QPushButton* m_analyzeTs = nullptr;
    QPushButton* m_openPdus = nullptr;
    QPushButton* m_saveBlocks = nullptr;
};

} // namespace bd
