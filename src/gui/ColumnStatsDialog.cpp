// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/IndexBase.h"
#include "gui/ColumnStatsDialog.h"

#include <QDialogButtonBox>
#include <QItemSelectionModel>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace bd {

namespace {
QString valueText(const std::string& bits) {
    if (bits.size() % 4 == 0 && bits.size() <= 64) {
        QString hex = QStringLiteral("0x");
        for (std::size_t i = 0; i < bits.size(); i += 4) {
            hex += QString::number(std::stoi(bits.substr(i, 4), nullptr, 2), 16).toUpper();
        }
        return hex;
    }
    QString b = QString::fromStdString(bits.size() > 64 ? bits.substr(0, 64) + "..." : bits);
    return b;
}
} // namespace

QString segmentName(const ColumnSegment& seg) {
    switch (seg.kind) {
    case ColumnKind::Constant:
        return QObject::tr("Constant %1").arg(valueText(seg.value));
    case ColumnKind::Counter:
        return seg.lsbFirst ? QObject::tr("Counter (LSB first)") : QObject::tr("Counter");
    case ColumnKind::Random:
        return QObject::tr("Random");
    case ColumnKind::Varying:
        return QObject::tr("Varying");
    }
    return {};
}

ColumnStatsDialog::ColumnStatsDialog(std::shared_ptr<const ColumnStats> stats, QWidget* parent)
    : QDialog(parent), m_segments(columnSegments(*stats)) {
    setWindowTitle(tr("Column Statistics"));
    auto* intro = new QLabel(
        tr("%L1 rows of %2 bits analysed. The strip under the ruler shows each bit: "
           "<span style='color:#5b6270'>&#9632;</span>/<span style='color:#c8cdd5'>&#9632;</span> constant 1/0, "
           "<span style='color:#2e9d5b'>&#9632;</span> counter, <span style='color:#d64541'>&#9632;</span> random, "
           "<span style='color:#f0a030'>&#9632;</span> varying (brighter = closer to 50 % ones). "
           "Hover over the strip for details.")
            .arg(stats->rows)
            .arg(stats->rowBits),
        this);
    intro->setWordWrap(true);

    auto* table = new QTableWidget(static_cast<int>(m_segments.size()), 5, this);
    table->setHorizontalHeaderLabels({tr("Offset"), tr("Bits"), tr("Kind"), tr("Value / order"), tr("Ones / changes")});
    table->verticalHeader()->hide();
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    for (int r = 0; r < table->rowCount(); ++r) {
        const ColumnSegment& s = m_segments[static_cast<std::size_t>(r)];
        double ones = 0, changes = 0;
        for (std::uint64_t c = s.offset; c < s.offset + s.length; ++c) {
            ones += stats->ones[c];
            changes += stats->changes[c];
        }
        ones /= double(s.length);
        changes /= double(s.length);
        QString detail;
        if (s.kind == ColumnKind::Constant) {
            detail = valueText(s.value);
        } else if (s.kind == ColumnKind::Counter) {
            detail = s.lsbFirst ? tr("LSB first") : tr("MSB first");
        }
        const QStringList cells{QString::number(shownIndex(s.offset)), QString::number(s.length),
                                QString::fromLatin1(columnKindName(s.kind)), detail,
                                tr("%1 % / %2 %").arg(100 * ones, 0, 'f', 1).arg(100 * changes, 0, 'f', 1)};
        for (int c = 0; c < cells.size(); ++c) {
            auto* item = new QTableWidgetItem(cells[c]);
            if (c < 2) {
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            }
            table->setItem(r, c, item);
        }
    }
    table->setSelectionMode(QAbstractItemView::MultiSelection);
    for (int r = 0; r < table->rowCount(); ++r) {
        if (m_segments[static_cast<std::size_t>(r)].kind != ColumnKind::Varying) {
            table->selectionModel()->select(table->model()->index(r, 0),
                                            QItemSelectionModel::Select | QItemSelectionModel::Rows);
        }
    }
    table->horizontalHeader()->setStretchLastSection(true);
    table->resizeColumnsToContents();

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    auto* add = buttons->addButton(tr("Add Selected as Fields"), QDialogButtonBox::AcceptRole);
    add->setToolTip(tr("Define a field for every selected row of the table"));
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(add, &QPushButton::clicked, this, [this, table] {
        for (const QModelIndex& i : table->selectionModel()->selectedRows()) {
            m_chosen.push_back(m_segments[static_cast<std::size_t>(i.row())]);
        }
        std::sort(m_chosen.begin(), m_chosen.end(), [](const auto& a, const auto& b) { return a.offset < b.offset; });
        accept();
    });

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addWidget(table, 1);
    layout->addWidget(buttons);
    resize(620, 420);
}

} // namespace bd
