// SPDX-License-Identifier: GPL-3.0-or-later
// Tools > Framing > Find Frame Structure: period, frame start and sync word in one step.

#include "gui/MainWindow.h"

#include "core/FrameFinder.h"
#include "gui/BitView.h"
#include "gui/FieldPanel.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QStatusBar>
#include <QTableWidget>
#include <QVBoxLayout>

namespace bd {

namespace {
QString syncText(const std::string& bits) {
    if (bits.size() % 4 != 0) return QString::fromStdString(bits);
    QString hex = QStringLiteral("0x");
    for (std::size_t i = 0; i < bits.size(); i += 4) {
        int v = 0;
        for (int k = 0; k < 4; ++k) v = v * 2 + (bits[i + static_cast<std::size_t>(k)] == '1');
        hex += QString::number(v, 16).toUpper();
    }
    return hex;
}
} // namespace

void MainWindow::findFrameStructureTool() {
    if (!m_source || m_source->bitSize() == 0) return;
    if (jobRunning()) {
        statusBar()->showMessage(tr("Another task is running; cancel it first"), 3000);
        return;
    }
    FrameFinderOptions o;
    const std::vector<DiffRun> selected = selectedRanges();
    std::uint64_t selectedBits = 0;
    for (const DiffRun& r : selected) selectedBits += r.length;
    if (m_view->hasUserSelection() && selectedBits > 4096 && !selected.empty()) {
        o.begin = selected.front().start;
        o.end = selected.back().start + selected.back().length;
    }
    auto found = std::make_shared<std::vector<FrameCandidate>>();
    auto control = std::make_shared<JobControl>();
    auto task = std::make_shared<Task>();
    task->label = tr("Finding the frame structure");
    task->control = control.get();
    task->owner = control;
    task->work = [source = m_source, o, control, found] {
        *found = findFrameStructure(*source, o, *control);
        JobResult r;
        r.cancelled = control->cancelled();
        return r;
    };
    task->done = [this, found](const JobResult& r, double) {
        if (r.cancelled) return;
        if (found->empty()) {
            QMessageBox::information(this, tr("Find Frame Structure"),
                                     tr("No periodic structure stands out: the autocorrelation has no peak above noise.\n\n"
                                        "The data may be scrambled, compressed or encrypted, or framed with varying lengths "
                                        "(look for flags such as 0x7E with Search, or try the descrambler search)."));
            return;
        }
        QDialog d(this);
        d.setWindowTitle(tr("Find Frame Structure"));
        auto* table = new QTableWidget(static_cast<int>(found->size()), 5, &d);
        table->setObjectName("candidates");
        table->setHorizontalHeaderLabels({tr("Frame length"), tr("Frames start at"), tr("Sync (constant bits)"), tr("Frames matching"), tr("Confidence")});
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->verticalHeader()->hide();
        for (int i = 0; i < table->rowCount(); ++i) {
            const FrameCandidate& c = (*found)[static_cast<std::size_t>(i)];
            const QString len = c.period % 8 ? tr("%1 bits").arg(c.period) : tr("%1 bits (%2 bytes)").arg(c.period).arg(c.period / 8);
            table->setItem(i, 0, new QTableWidgetItem(len));
            table->setItem(i, 1, new QTableWidgetItem(tr("bit %1").arg(c.shift)));
            table->setItem(i, 2, new QTableWidgetItem(c.sync.empty() ? tr("none") : tr("%1 (%2 bits)").arg(syncText(c.sync)).arg(c.constantBits)));
            table->setItem(i, 3, new QTableWidgetItem(c.sync.empty() ? QStringLiteral("-") : QStringLiteral("%1 %").arg(c.syncHits * 100, 0, 'f', 1)));
            table->setItem(i, 4, new QTableWidgetItem(QStringLiteral("%1 %").arg(qRound(c.confidence * 100))));
        }
        table->resizeColumnsToContents();
        table->horizontalHeader()->setStretchLastSection(true);
        table->selectRow(0);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &d);
        auto* apply = buttons->addButton(tr("Apply"), QDialogButtonBox::AcceptRole);
        apply->setObjectName("apply");
        apply->setToolTip(tr("Set the columns and shift so frames line up, and add a \"sync\" field"));
        connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
        connect(table, &QTableWidget::cellDoubleClicked, &d, &QDialog::accept);
        auto* layout = new QVBoxLayout(&d);
        layout->addWidget(new QLabel(tr("Frame lengths from the autocorrelation; the frame start and sync word from the bits that "
                                        "are the same in every frame, checked against the data."),
                                     &d));
        layout->addWidget(table);
        layout->addWidget(buttons);
        d.resize(720, 260);
        if (d.exec() != QDialog::Accepted) return;
        const int row = std::max(0, table->currentRow());
        const FrameCandidate& c = (*found)[static_cast<std::size_t>(row)];
        m_rowSpin->setValue(static_cast<int>(c.period));
        m_shiftSpin->setValue(static_cast<int>(std::min<std::uint64_t>(c.shift, static_cast<std::uint64_t>(m_shiftSpin->maximum()))));
        if (!c.sync.empty()) {
            std::vector<Field> fields = m_fieldPanel->fields();
            Field sync;
            sync.name = QStringLiteral("sync");
            sync.offset = 0;
            sync.length = std::min<std::uint64_t>(c.constantBits, 64);
            sync.type = sync.length % 4 == 0 ? FieldType::Hex : FieldType::Binary;
            sync.note = tr("Constant in every frame (Find Frame Structure)");
            const auto same = std::find_if(fields.begin(), fields.end(), [](const Field& f) { return f.name == QLatin1String("sync"); });
            if (same != fields.end()) {
                sync.color = same->color;
                *same = sync;
            } else {
                sync.color = m_fieldPanel->nextColor();
                fields.push_back(sync);
            }
            m_fieldPanel->setFields(fields);
        }
        statusBar()->showMessage(tr("Rows of %1 bits from bit %2").arg(c.period).arg(c.shift), 5000);
    };
    runTask(task);
}

} // namespace bd
