// SPDX-License-Identifier: GPL-3.0-or-later
// Insert the data of another tab into this one: rows or columns at one place, interleaved rows, every N rows.
#include "gui/MainWindow.h"
#include "gui/MathInput.h"

#include "core/ExtractRows.h"
#include "gui/BitView.h"
#include "gui/IndexBase.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStatusBar>
#include <QVBoxLayout>

namespace bd {

void MainWindow::insertTab() {
    if (!m_source || m_source->bitSize() == 0 || m_current < 0) return;
    if (m_docs.size() < 2) {
        statusBar()->showMessage(tr("Open a second tab to insert"), 3000);
        return;
    }
    if (jobRunning()) {
        statusBar()->showMessage(tr("Another task is running; cancel it first"), 3000);
        return;
    }
    const RowGeometry ga = m_view->geometry();
    // The position from the selection: before = its first row / column, after = its last.
    int mode0 = QSettings().value("insert/mode", 0).toInt();
    std::uint64_t selFirst = 0, selLast = 0;
    bool fromSelection = false;
    if (m_view->hasUserSelection()) {
        const BitSelection sel = m_view->selection();
        fromSelection = true;
        if (sel.mode == SelectionMode::Columns) {
            mode0 = 1;
            selFirst = sel.column;
            selLast = sel.column + sel.columnBits - 1;
        } else if (sel.mode == SelectionMode::Rows) {
            if (mode0 == 1) mode0 = 0;
            selFirst = sel.firstRow;
            selLast = sel.lastRow;
        } else {
            if (mode0 == 1) mode0 = 0;
            selFirst = ga.rowOf(m_view->selectionStart());
            selLast = ga.rowOf(m_view->selectionEnd() - 1);
        }
    } else {
        selFirst = selLast = ga.rowOf(m_view->cursor());
    }

    QDialog d(this);
    d.setWindowTitle(tr("Insert Tab"));
    auto* tab = new QComboBox(&d);
    tab->setObjectName("tab");
    std::vector<int> indexes;
    for (int i = 0; i < static_cast<int>(m_docs.size()); ++i) {
        if (i == m_current) continue;
        const Document& doc = *m_docs[static_cast<std::size_t>(i)];
        const int rb = std::max(1, doc.view.value("rowBits").toInt(static_cast<int>(ga.rowBits)));
        tab->addItem(tr("%1  (%L2 bits, rows of %3)").arg(doc.title).arg(doc.base->bitSize()).arg(rb));
        indexes.push_back(i);
    }
    auto* mode = new QComboBox(&d);
    mode->setObjectName("mode");
    mode->addItems({tr("Its rows at one place (cut to this tab's row width)"), tr("Its columns at one place (row by row)"),
                    tr("Its rows interleaved: one with every row"), tr("Its rows one by one, every N rows")});
    mode->setCurrentIndex(std::clamp(mode0, 0, 3));
    auto* side = new QComboBox(&d);
    side->setObjectName("side");
    side->addItems({tr("Before"), tr("After")});
    side->setCurrentIndex(QSettings().value("insert/after", true).toBool() ? 1 : 0);
    auto* position = new ExprSpinBox(&d);
    position->setObjectName("position");
    position->setGroupSeparatorShown(true);
    auto* every = new ExprSpinBox(&d);
    every->setObjectName("every");
    every->setRange(1, 1 << 30);
    every->setValue(QSettings().value("insert/every", 1).toInt());
    every->setSuffix(tr(" rows"));
    auto* info = new QLabel(&d);
    info->setWordWrap(true);
    auto* form = new QFormLayout;
    form->addRow(tr("Insert tab:"), tab);
    form->addRow(tr("How:"), mode);
    auto* whereRow = new QWidget(&d);
    auto* whereLayout = new QHBoxLayout(whereRow);
    whereLayout->setContentsMargins(0, 0, 0, 0);
    auto* whereLabel = new QLabel(&d);
    whereLayout->addWidget(side);
    whereLayout->addWidget(whereLabel);
    whereLayout->addWidget(position, 1);
    form->addRow(tr("Where:"), whereRow);
    form->addRow(tr("Every:"), every);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Insert"));
    connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    auto* layout = new QVBoxLayout(&d);
    layout->addLayout(form);
    layout->addWidget(info);
    layout->addWidget(buttons);

    auto geometryOf = [&](int docIndex) {
        const Document& doc = *m_docs[static_cast<std::size_t>(docIndex)];
        const auto rb = static_cast<std::uint64_t>(std::max(1, doc.view.value("rowBits").toInt(static_cast<int>(ga.rowBits))));
        const auto sh = static_cast<std::uint64_t>(std::max(0, doc.view.value("shift").toInt(0)));
        return RowGeometry{doc.base->bitSize(), rb, std::min(sh, rb - 1)};
    };
    bool userMovedPosition = false;
    auto update = [&] {
        const int m = mode->currentIndex();
        const bool cols = m == 1;
        const bool place = m <= 1;
        side->setEnabled(true);
        whereLabel->setText(place ? (cols ? tr("column") : tr("row")) : (m == 2 ? tr("each row") : tr("each group of rows")));
        position->setVisible(place);
        every->setEnabled(m == 3);
        const QSignalBlocker block(position);
        const std::uint64_t limit = cols ? ga.rowBits : std::max<std::uint64_t>(1, ga.rowCount());
        position->setRange(static_cast<int>(shownIndex(0)), static_cast<int>(shownIndex(std::min<std::uint64_t>(limit, 1u << 30) - 1)));
        if (!userMovedPosition) {
            std::uint64_t v = side->currentIndex() == 1 ? selLast : selFirst;
            if (cols && !fromSelection) v = side->currentIndex() == 1 ? ga.rowBits - 1 : 0;
            position->setValue(static_cast<int>(shownIndex(std::min(v, limit - 1))));
        }
        if (tab->currentIndex() < 0) return;
        const RowGeometry gb = geometryOf(indexes[static_cast<std::size_t>(tab->currentIndex())]);
        const std::uint64_t na = ga.rowCount(), nb = gb.rowCount(), wa = ga.rowBits, wb = gb.rowBits;
        QString text;
        switch (m) {
        case 0:
            text = tr("The other tab's %L1 bits become %L2 rows of %3 bits (the last one padded with zeros), inserted %4 row %L5.")
                       .arg(gb.totalBits - gb.shift).arg((gb.totalBits - gb.shift + wa - 1) / wa).arg(wa)
                       .arg(side->currentIndex() ? tr("after") : tr("before")).arg(position->value());
            break;
        case 1:
            text = tr("Each row gets the other tab's row (%1 bits): rows of %2 bits, %L3 rows.").arg(wb).arg(wa + wb).arg(std::max(na, nb));
            break;
        case 2:
            text = tr("Rows of %1 bits alternate: %L2 rows.").arg(std::max(wa, wb)).arg(2 * std::max(na, nb));
            break;
        default:
            text = (every->value() == 1 ? tr("One row of the other tab with every row: rows of %2 bits.")
                                        : tr("One row of the other tab every %L1 rows: rows of %2 bits.").arg(every->value()))
                       .arg(std::max(wa, wb));
        }
        if (m >= 1 && (na != nb || (m >= 2 && wa != wb))) {
            text += tr("\nSizes differ (this tab: %L1 rows of %2 bits, the other: %L3 rows of %4 bits): the shorter is padded with zeros.")
                        .arg(na).arg(wa).arg(nb).arg(wb);
        }
        info->setText(text);
    };
    connect(position, &QSpinBox::valueChanged, &d, [&] { userMovedPosition = true; update(); });
    for (QComboBox* c : {tab, mode, side}) connect(c, &QComboBox::currentIndexChanged, &d, update);
    connect(every, &QSpinBox::valueChanged, &d, [&](int v) {
        every->setSuffix(v == 1 ? tr(" row") : tr(" rows"));
        update();
    });
    every->setSuffix(every->value() == 1 ? tr(" row") : tr(" rows"));
    update();
    if (d.exec() != QDialog::Accepted || tab->currentIndex() < 0) return;

    QSettings().setValue("insert/mode", mode->currentIndex());
    QSettings().setValue("insert/after", side->currentIndex() == 1);
    QSettings().setValue("insert/every", every->value());
    const int bIndex = indexes[static_cast<std::size_t>(tab->currentIndex())];
    const Document& bDoc = *m_docs[static_cast<std::size_t>(bIndex)];
    const RowGeometry gb = geometryOf(bIndex);
    const auto b = applyTransform(bDoc.base, {bDoc.view.value("lsbFirst").toBool(), bDoc.view.value("invert").toBool()});
    InsertSpec spec;
    spec.mode = static_cast<InsertMode>(mode->currentIndex());
    spec.after = side->currentIndex() == 1;
    if (!fromShownIndex(static_cast<std::uint64_t>(position->value()), spec.index)) spec.index = 0;
    spec.everyN = static_cast<std::uint64_t>(every->value());

    const QString aTitle = m_docs[static_cast<std::size_t>(m_current)]->title, bTitle = bDoc.title;
    QString where;
    switch (spec.mode) {
    case InsertMode::RowsAt: where = tr("rows %1 row %2").arg(spec.after ? tr("after") : tr("before")).arg(position->value()); break;
    case InsertMode::ColumnsAt: where = tr("columns %1 column %2").arg(spec.after ? tr("after") : tr("before")).arg(position->value()); break;
    case InsertMode::Interleave: where = tr("a row %1 every row").arg(spec.after ? tr("after") : tr("before")); break;
    case InsertMode::EveryN:
        where = spec.everyN == 1 ? tr("a row %1 every row").arg(spec.after ? tr("after") : tr("before"))
                                 : tr("a row %1 every %2 rows").arg(spec.after ? tr("after") : tr("before")).arg(spec.everyN);
        break;
    }
    // Packet lengths of the result: every row keeps the length it had in its own tab (a tab without lengths:
    // whole rows). Columns inserted into rows make new rows, so they get none.
    const PacketLengths* aLen = currentLengths();
    std::shared_ptr<const PacketLengths> bLen = bDoc.lengths && bDoc.lengths->matches(gb) ? bDoc.lengths : nullptr;
    std::shared_ptr<const PacketLengths> outLengths;
    if ((aLen || bLen) && spec.mode != InsertMode::ColumnsAt) {
        const std::uint64_t na = ga.rowCount(), nb = gb.rowCount();
        auto lenA = [&](std::uint64_t r) { return r < na ? (aLen ? aLen->at(r) : ga.bitsInRow(r)) : 0; };
        auto lenB = [&](std::uint64_t r) { return r < nb ? (bLen ? bLen->at(r) : gb.bitsInRow(r)) : 0; };
        std::vector<std::uint64_t> l;
        std::uint64_t width = ga.rowBits;
        switch (spec.mode) {
        case InsertMode::RowsAt: {
            const std::uint64_t at = std::min(na, spec.index + (spec.after ? 1 : 0));
            for (std::uint64_t r = 0; r < at; ++r) l.push_back(lenA(r));
            const std::uint64_t bits = gb.totalBits - std::min(gb.totalBits, gb.shift);
            for (std::uint64_t done = 0; done < bits; done += ga.rowBits) l.push_back(std::min(ga.rowBits, bits - done));
            for (std::uint64_t r = at; r < na; ++r) l.push_back(lenA(r));
            break;
        }
        case InsertMode::Interleave:
            width = std::max(ga.rowBits, gb.rowBits);
            for (std::uint64_t r = 0; r < std::max(na, nb); ++r) {
                l.push_back(spec.after ? lenA(r) : lenB(r));
                l.push_back(spec.after ? lenB(r) : lenA(r));
            }
            break;
        case InsertMode::EveryN: {
            width = std::max(ga.rowBits, gb.rowBits);
            std::uint64_t next = 0;
            for (std::uint64_t r = 0; r < na; r += std::max<std::uint64_t>(1, spec.everyN)) {
                if (!spec.after) l.push_back(lenB(next++));
                for (std::uint64_t k = r; k < std::min(na, r + std::max<std::uint64_t>(1, spec.everyN)); ++k) l.push_back(lenA(k));
                if (spec.after) l.push_back(lenB(next++));
            }
            break;
        }
        case InsertMode::ColumnsAt: break;
        }
        outLengths = makePacketLengths(width, std::move(l), ga.shift);
    }
    struct Output {
        std::shared_ptr<const BitSource> bits;
        std::uint64_t rowBits = 0;
    };
    auto output = std::make_shared<Output>();
    auto control = std::make_shared<JobControl>();
    auto task = std::make_shared<Task>();
    task->label = tr("Inserting");
    task->control = control.get();
    task->owner = control;
    task->work = [a = m_source, ga, b, gb, spec, control, output] {
        BitWriter writer;
        output->rowBits = insertData(*a, ga, *b, gb, spec, writer, *control);
        JobResult r;
        r.cancelled = control->cancelled();
        if (!r.cancelled && writer.bitCount() > 0) output->bits = writer.finish("inserted");
        return r;
    };
    task->done = [this, output, aTitle, bTitle, where, shift = ga.shift, outLengths](const JobResult& r, double) {
        if (r.cancelled || !output->bits) return;
        addDerivedDocument(output->bits, tr("%1 with %2 (%3)").arg(aTitle, bTitle, where), tr("%1 inserted into %2: %3").arg(bTitle, aTitle, where),
                           {}, outLengths);
        m_rowSpin->setValue(static_cast<int>(std::min<std::uint64_t>(output->rowBits, std::uint64_t{1} << 20)));
        m_shiftSpin->setValue(static_cast<int>(std::min<std::uint64_t>(shift, static_cast<std::uint64_t>(m_shiftSpin->maximum()))));
        statusBar()->showMessage(tr("Inserted %1: rows of %2 bits").arg(bTitle).arg(output->rowBits), 5000);
    };
    runTask(task);
}

} // namespace bd
