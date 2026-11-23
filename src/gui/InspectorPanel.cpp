// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/InspectorPanel.h"
#include "gui/IndexBase.h"

#include "core/Inspector.h"
#include "core/Offsets.h"

#include <QFontDatabase>
#include <QHeaderView>
#include <QLabel>
#include <QTableWidget>
#include <QVBoxLayout>

namespace bd {

InspectorPanel::InspectorPanel(QWidget* parent) : QWidget(parent) {
    m_title = new QLabel(this);
    m_title->setWordWrap(true);
    m_table = new QTableWidget(0, 2, this);
    m_table->setHorizontalHeaderLabels({tr("Type"), tr("Value")});
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_table->verticalHeader()->hide();
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectItems);
    m_table->setWordWrap(false);
    m_table->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    m_range = new QLabel(this);
    m_range->setWordWrap(true);
    m_range->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_range->hide();
    layout->addWidget(m_range);
    layout->addWidget(m_title);
    layout->addWidget(m_table);
}

void InspectorPanel::inspect(const BitSource* source, BitPos start, std::uint64_t selectionBits,
                             unsigned unitBits, const BcdOptions& bcd) {
    std::vector<InspectorRow> rows;
    if (!source || source->bitSize() == 0) {
        m_title->setText(tr("No data"));
    } else if (selectionBits > unitBits) {
        m_title->setText(tr("<b>Selection</b> at bit %1 (byte 0x%2)")
                             .arg(shownIndex(start))
                             .arg(QString::fromStdString(formatByteBitHex(start))));
        rows = inspectSelection(*source, start, selectionBits, bcd);
    } else {
        m_title->setText(tr("<b>At cursor</b>, bit %1 (byte 0x%2)<br>Select bits to inspect exactly those.")
                             .arg(shownIndex(start))
                             .arg(QString::fromStdString(formatByteBitHex(start))));
        rows = inspectAt(*source, start, bcd);
    }

    m_table->setRowCount(static_cast<int>(rows.size()));
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        const auto& r = rows[static_cast<std::size_t>(i)];
        auto* label = new QTableWidgetItem(QString::fromStdString(r.label));
        auto* value = new QTableWidgetItem(QString::fromStdString(r.value));
        value->setToolTip(value->text());
        m_table->setItem(i, 0, label);
        m_table->setItem(i, 1, value);
    }
}

void InspectorPanel::setRangeText(const QString& text) {
    m_range->setText(text);
    m_range->setVisible(!text.isEmpty());
}

} // namespace bd
