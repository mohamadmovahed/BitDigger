// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/IndexBase.h"
#include "gui/MathInput.h"
#include "gui/SelectionPanel.h"

#include "core/FrameSort.h"
#include "core/Offsets.h"
#include "gui/BitView.h"

#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QSettings>
#include <QVBoxLayout>

#include <algorithm>

namespace bd {

namespace {
std::optional<std::uint64_t> numberOf(const QLineEdit* e) {
    return parseOffset(e->text().trimmed().toStdString(), OffsetUnit::Bit);
}
/// An index field (start / end): the shown number back to 0-based.
std::optional<std::uint64_t> indexOf(const QLineEdit* e) {
    const auto v = numberOf(e);
    std::uint64_t i = 0;
    if (!v || !fromShownIndex(*v, i)) return std::nullopt;
    return i;
}
} // namespace

SelectionPanel::SelectionPanel(BitView* view, QWidget* parent) : QWidget(parent), m_view(view) {
    m_title = new QLabel(this);
    m_title->setWordWrap(true);
    m_summary = new QLabel(this);
    m_summary->setWordWrap(true);

    m_streamBox = new QGroupBox(tr("Bits"), this);
    m_unit = new QComboBox(m_streamBox);
    m_unit->addItems({tr("Bits"), tr("Bytes")});
    m_unit->setCurrentIndex(QSettings().value("selection/unit", 0).toInt());
    m_stream = makeRange(m_streamBox, tr("Length:"));
    static_cast<QFormLayout*>(m_streamBox->layout())->insertRow(0, tr("Unit:"), m_unit);
    m_rowsBox = new QGroupBox(tr("Rows"), this);
    m_rows = makeRange(m_rowsBox, tr("Height:"));
    m_columnsBox = new QGroupBox(tr("Columns (bits in the row)"), this);
    m_columns = makeRange(m_columnsBox, tr("Width:"));

    const std::pair<Range*, const char*> names[] = {{&m_stream, "stream"}, {&m_rows, "rows"}, {&m_columns, "columns"}};
    for (const auto& [r, n] : names) {
        r->start->setObjectName(QStringLiteral("%1Start").arg(QLatin1String(n)));
        r->end->setObjectName(QStringLiteral("%1End").arg(QLatin1String(n)));
        r->length->setObjectName(QStringLiteral("%1Length").arg(QLatin1String(n)));
    }
    m_unit->setObjectName("unit");

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->addWidget(m_title);
    layout->addWidget(m_streamBox);
    layout->addWidget(m_rowsBox);
    layout->addWidget(m_columnsBox);
    layout->addWidget(m_summary);
    layout->addStretch();

    connect(m_unit, &QComboBox::currentIndexChanged, this, [this](int i) {
        QSettings().setValue("selection/unit", i);
        refresh();
    });
    const std::pair<Range*, int> ranges[] = {{&m_stream, 0}, {&m_rows, 1}, {&m_columns, 2}};
    for (const auto& [r, kind] : ranges) {
        Range* range = r;
        const int k = kind;
        auto count = [this, k]() -> std::uint64_t {
            if (k == 0) return m_view->source() ? (m_view->source()->bitSize() + streamScale() - 1) / streamScale() : 0;
            if (k == 1) return rowTotal();
            return m_view->rowBits();
        };
        // Apply only numbers the user changed (editingFinished also fires when the focus just moves on).
        const std::pair<QLineEdit*, Edited> fields[] = {{range->start, Edited::Start}, {range->end, Edited::End},
                                                        {range->length, Edited::Length}};
        for (const auto& [e, which] : fields) {
            QLineEdit* line = e;
            const Edited w = which;
            connect(line, &QLineEdit::editingFinished, this, [this, range, count, line, w] {
                if (!line->isModified()) return;
                line->setModified(false);
                edited(*range, w, count());
            });
        }
    }
    refresh();
}

SelectionPanel::Range SelectionPanel::makeRange(QGroupBox* box, const QString& lengthLabel) {
    auto* form = new QFormLayout(box);
    Range r;
    auto edit = [box](const QString& tip) {
        auto* e = new QLineEdit(box);
        e->setToolTip(tip);
        e->setPlaceholderText(QObject::tr("number, 0x hex or e.g. 188*8"));
        return enableMath(e);
    };
    r.start = edit(tr("First index. Changing it moves the range and keeps its length."));
    r.end = edit(tr("Last index, included. Changing it changes the length."));
    r.length = edit(tr("Number of items. Changing it moves the end."));
    form->addRow(tr("Start:"), r.start);
    form->addRow(tr("End:"), r.end);
    form->addRow(lengthLabel, r.length);
    return r;
}

std::uint64_t SelectionPanel::streamScale() const {
    return m_unit->currentIndex() == 1 ? 8 : 1;
}

std::uint64_t SelectionPanel::rowTotal() const {
    if (m_view->rowOrder()) return m_view->rowOrder()->rowCount();
    return m_view->geometry().rowCount();
}

std::optional<std::pair<std::uint64_t, std::uint64_t>> SelectionPanel::read(const Range& r) {
    const auto a = indexOf(r.start), b = indexOf(r.end);
    if (!a || !b || *b < *a) return std::nullopt;
    return std::make_pair(*a, *b);
}

void SelectionPanel::setRange(const Range& r, std::uint64_t first, std::uint64_t last) {
    r.start->setText(QString::number(shownIndex(first)));
    r.end->setText(QString::number(shownIndex(last)));
    r.length->setText(QString::number(last - first + 1));
}

void SelectionPanel::edited(Range& r, Edited which, std::uint64_t count) {
    if (m_updating || count == 0) return;
    // The values before this edit (start and end are consistent with the length after the last refresh).
    auto s = indexOf(r.start), e = indexOf(r.end), n = numberOf(r.length);
    std::uint64_t first = s.value_or(0), last = e.value_or(first), len = n.value_or(1);
    switch (which) {
    case Edited::Start: // move the range, keep its length
        len = std::max<std::uint64_t>(1, len);
        first = std::min(first, count - 1);
        last = std::min(first + len - 1, count - 1);
        break;
    case Edited::End: // change the length
        last = std::min(last, count - 1);
        if (last < first) first = last;
        break;
    case Edited::Length: // move the end
        len = std::max<std::uint64_t>(1, len);
        first = std::min(first, count - 1);
        last = std::min(first + len - 1, count - 1);
        break;
    }
    setRange(r, first, last);
    apply();
}

void SelectionPanel::apply() {
    if (!m_view->source() || m_view->source()->bitSize() == 0) return;
    m_updating = true;
    switch (m_view->selectTool()) {
    case BitView::SelectTool::Stream:
        if (const auto r = read(m_stream)) {
            const std::uint64_t k = streamScale();
            const BitPos size = m_view->source()->bitSize();
            const BitPos start = std::min<BitPos>(r->first * k, size - 1);
            const BitPos end = std::min<BitPos>((r->second + 1) * k, size);
            m_view->selectRange(start, end - start);
        }
        break;
    case BitView::SelectTool::Rows:
        if (const auto r = read(m_rows)) m_view->selectRows(r->first, r->second);
        break;
    case BitView::SelectTool::Columns:
        if (const auto c = read(m_columns)) m_view->selectWholeColumns(c->first, c->second - c->first + 1);
        break;
    case BitView::SelectTool::Box: {
        const auto r = read(m_rows), c = read(m_columns);
        if (r && c) m_view->selectColumns(r->first, r->second, c->first, c->second - c->first + 1);
        break;
    }
    }
    m_updating = false;
    refresh();
}

void SelectionPanel::refresh() {
    if (m_updating) return;
    const BitView::SelectTool tool = m_view->selectTool();
    static const char* titles[] = {QT_TR_NOOP("Stream select: bits from a start to an end"),
                                   QT_TR_NOOP("Row select: whole rows"),
                                   QT_TR_NOOP("Column select: the same bits in every row"),
                                   QT_TR_NOOP("Box select: the same bits in a range of rows")};
    m_title->setText(QStringLiteral("<b>%1</b><br>%2").arg(tr(titles[static_cast<int>(tool)]),
                                                           tr("Drag in the data, or type the limits and press Enter.")));
    m_streamBox->setVisible(tool == BitView::SelectTool::Stream);
    m_rowsBox->setVisible(tool == BitView::SelectTool::Rows || tool == BitView::SelectTool::Box);
    m_columnsBox->setVisible(tool == BitView::SelectTool::Columns || tool == BitView::SelectTool::Box);
    const bool haveData = m_view->source() && m_view->source()->bitSize() > 0;
    setEnabled(haveData);
    if (!haveData) {
        m_summary->clear();
        return;
    }
    const QLocale loc;
    const BitSelection sel = m_view->selection();
    const std::uint64_t rowBits = m_view->rowBits();
    // Cleared (only the cursor) while a row / column tool is active: nothing to show.
    if ((tool != BitView::SelectTool::Stream && sel.mode == SelectionMode::Linear) ||
        (tool == BitView::SelectTool::Stream && !m_view->isRealSelection(sel))) {
        // The limits start at the cursor, so typing a length (or end) selects from there.
        const BitPos c = m_view->cursor();
        const RowGeometry& g = m_view->geometry();
        const std::uint64_t k = streamScale();
        setRange(m_stream, c / k, c / k);
        const std::uint64_t row = g.rowOf(c);
        setRange(m_rows, row, row);
        const std::uint64_t col = c >= g.shift ? (c - g.shift) % g.rowBits : 0;
        setRange(m_columns, col, col);
        m_summary->setText(tr("No selection: the limits start at the cursor."));
        return;
    }
    switch (sel.mode) {
    case SelectionMode::Linear: {
        const std::uint64_t k = streamScale();
        setRange(m_stream, sel.start / k, (sel.end - 1) / k);
        m_summary->setText(tr("%L1 bits selected of %L2.").arg(sel.end - sel.start).arg(m_view->source()->bitSize()));
        break;
    }
    case SelectionMode::Rows:
        setRange(m_rows, sel.firstRow, sel.lastRow);
        m_summary->setText(tr("%L1 rows × %L2 bits, of %L3 rows.").arg(sel.rowCount()).arg(rowBits).arg(rowTotal()));
        break;
    case SelectionMode::Columns:
        setRange(m_rows, sel.firstRow, sel.lastRow);
        setRange(m_columns, sel.column, sel.column + sel.columnBits - 1);
        m_summary->setText(tr("%L1 rows × %L2 bits = %L3 bits; rows have %L4 bits.")
                               .arg(sel.rowCount())
                               .arg(sel.columnBits)
                               .arg(sel.rowCount() * sel.columnBits)
                               .arg(rowBits));
        break;
    }
}

void SelectionPanel::focusFirst() {
    QLineEdit* e = m_view->selectTool() == BitView::SelectTool::Stream ? m_stream.start
                   : m_view->selectTool() == BitView::SelectTool::Columns ? m_columns.start
                                                                          : m_rows.start;
    e->setFocus();
    e->selectAll();
}

} // namespace bd
