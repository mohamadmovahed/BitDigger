// SPDX-License-Identifier: GPL-3.0-or-later
// DVB-S2 BBFrame analysis and the transport stream analyzer.
#include "gui/MainWindow.h"

#include "core/DvbS2.h"
#include "core/TsAnalysis.h"
#include "gui/BbFrameWindow.h"
#include "gui/BitView.h"
#include "gui/TsAnalyzerWindow.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QSpinBox>
#include <QStatusBar>
#include <QVBoxLayout>

namespace bd {

namespace {
/// Asks for the part of the data to analyse; false when cancelled.
bool askScope(QWidget* parent, const QString& title, const QString& text, bool hasSelection, bool& selectionOnly, bool* anyBit, bool* ipv6) {
    QDialog d(parent);
    d.setWindowTitle(title);
    auto* scope = new QComboBox(&d);
    scope->setObjectName("scope");
    scope->addItems({QObject::tr("Whole data"), QObject::tr("Selection")});
    scope->setCurrentIndex(hasSelection ? 1 : 0);
    scope->setEnabled(hasSelection);
    auto* form = new QFormLayout;
    form->addRow(QObject::tr("Analyse:"), scope);
    QCheckBox* bit = nullptr;
    QCheckBox* v6 = nullptr;
    if (anyBit) {
        bit = new QCheckBox(QObject::tr("Look for frames at every bit (slower; for captures not aligned to bytes)"), &d);
        form->addRow(QString(), bit);
    }
    if (ipv6) {
        v6 = new QCheckBox(QObject::tr("Also find IPv6 packets (checked by their TCP / UDP checksum)"), &d);
        v6->setChecked(true);
        form->addRow(QString(), v6);
    }
    auto* note = new QLabel(text, &d);
    note->setWordWrap(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    auto* layout = new QVBoxLayout(&d);
    layout->addWidget(note);
    layout->addLayout(form);
    layout->addWidget(buttons);
    if (d.exec() != QDialog::Accepted) return false;
    selectionOnly = scope->currentIndex() == 1;
    if (anyBit) *anyBit = bit->isChecked();
    if (ipv6) *ipv6 = v6->isChecked();
    return true;
}
} // namespace

void MainWindow::bbFrameAnalysis() {
    if (!m_source || m_source->bitSize() == 0 || m_current < 0) return;
    if (jobRunning()) {
        statusBar()->showMessage(tr("Another task is running; cancel it first"), 3000);
        return;
    }
    const bool hasSelection = m_view->hasUserSelection();
    bool selectionOnly = false, anyBit = false, ipv6 = true;
    if (!askScope(this, tr("BBFrame Analysis"),
                  tr("Finds DVB-S2 / S2X baseband frames (a 10-byte BBHEADER with a correct CRC-8) and tries every IP "
                     "encapsulation on their data fields: IP, byte-swapped IP, MPEG-TS with the sync byte or with CRC-8, "
                     "and GSE in four variants. The one that explains the most data is marked."),
                  hasSelection, selectionOnly, &anyBit, &ipv6)) {
        return;
    }
    const BitPos begin = selectionOnly ? m_view->selectionStart() : 0;
    const BitPos end = selectionOnly ? m_view->selectionEnd() : m_source->bitSize();
    const QString title = m_docs[static_cast<std::size_t>(m_current)]->title;
    auto result = std::make_shared<BbAnalysis>();
    auto control = std::make_shared<JobControl>();
    auto task = std::make_shared<Task>();
    task->label = tr("Analysing BBFrames");
    task->control = control.get();
    task->owner = control;
    BbOptions options;
    options.anyBit = anyBit;
    options.ipv6 = ipv6;
    task->work = [source = m_source, begin, end, options, control, result] {
        *result = analyzeBbFrames(*source, begin, end, options, *control);
        JobResult r;
        r.cancelled = control->cancelled();
        return r;
    };
    task->done = [this, result, title, source = m_source](const JobResult& r, double) {
        if (r.cancelled) return;
        auto* w = new BbFrameWindow(result, title, this);
        w->setSource(source);
        w->jumpTo = [this, source](BitPos pos, std::uint64_t bits) {
            if (m_source != source) {
                statusBar()->showMessage(tr("Switch to the tab that was analysed to show the frame"), 4000);
                return;
            }
            m_view->selectRange(pos, bits);
            m_view->setFocus();
        };
        w->openTab = [this](std::shared_ptr<const BitSource> bits, const QString& t, const QString& origin, std::uint64_t rowBits,
                            std::vector<std::uint64_t> lengths) {
            if (!bits || bits->bitSize() == 0) return;
            addDerivedDocument(std::move(bits), t, origin, {}, makePacketLengths(rowBits, std::move(lengths)));
            if (rowBits) m_rowSpin->setValue(static_cast<int>(std::min<std::uint64_t>(rowBits, std::uint64_t{1} << 20)));
        };
        w->analyzeTs = [this](std::shared_ptr<const BitSource> ts, const QString& t) { runTsAnalysis(std::move(ts), 0, ~BitPos{0}, t, false); };
        w->show();
        statusBar()->showMessage(result->frames.empty() ? tr("No BBFrames found") : tr("%L1 BBFrames found").arg(result->frames.size()), 5000);
    };
    runTask(task);
}

void MainWindow::tsAnalyzer() {
    if (!m_source || m_source->bitSize() == 0 || m_current < 0) return;
    if (jobRunning()) {
        statusBar()->showMessage(tr("Another task is running; cancel it first"), 3000);
        return;
    }
    const bool hasSelection = m_view->hasUserSelection() && m_view->selectionEnd() - m_view->selectionStart() > 188 * 8;
    bool selectionOnly = false;
    if (hasSelection && !askScope(this, tr("Transport Stream Analyzer"),
                                  tr("Decodes the MPEG transport stream: services, PIDs and the PSI / SI tables."), true, selectionOnly,
                                  nullptr, nullptr)) {
        return;
    }
    runTsAnalysis(m_source, selectionOnly ? m_view->selectionStart() : 0, selectionOnly ? m_view->selectionEnd() : m_source->bitSize(),
                  m_docs[static_cast<std::size_t>(m_current)]->title, true);
}

void MainWindow::runTsAnalysis(std::shared_ptr<const BitSource> source, BitPos begin, BitPos end, const QString& title, bool linked) {
    if (jobRunning()) {
        statusBar()->showMessage(tr("Another task is running; cancel it first"), 3000);
        return;
    }
    auto result = std::make_shared<TsAnalysis>();
    auto control = std::make_shared<JobControl>();
    auto task = std::make_shared<Task>();
    task->label = tr("Analysing the transport stream");
    task->control = control.get();
    task->owner = control;
    task->work = [source, begin, end, control, result] {
        *result = analyzeTransportStream(*source, begin, std::min(end, source->bitSize()), *control);
        JobResult r;
        r.cancelled = control->cancelled();
        return r;
    };
    task->done = [this, result, title, source, linked](const JobResult& r, double) {
        if (r.cancelled) return;
        if (result->packetSize == 0) {
            statusBar()->showMessage(tr("No MPEG transport stream found (0x47 every 188, 192 or 204 bytes)"), 5000);
            return;
        }
        auto* w = new TsAnalyzerWindow(result, title, this);
        if (linked) {
            w->setJumpHandler([this, source](BitPos pos, std::uint64_t bits) {
                if (m_source != source) {
                    statusBar()->showMessage(tr("Switch to the tab that was analysed to show the packet"), 4000);
                    return;
                }
                m_view->selectRange(pos, bits);
            });
        }
        w->show();
    };
    runTask(task);
}

} // namespace bd
