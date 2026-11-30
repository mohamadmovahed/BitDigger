// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/BitView.h"

#include "gui/Theme.h"
#include "gui/IndexBase.h"

#include <QFontDatabase>
#include <QHelpEvent>
#include <QToolTip>
#include <QApplication>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QRegion>
#include <QScrollBar>

#include <algorithm>
#include <cmath>
#include <limits>

namespace bd {

namespace {
constexpr int kPad = 6;            // horizontal padding (px) around gutter and data
constexpr int kMinPointSize = 6;
constexpr int kMaxPointSize = 48;
constexpr int kMaxPixelSize = 64;
constexpr std::uint64_t kMaxRowBits = 1u << 20;

int digitsOf(std::uint64_t value, unsigned base) {
    int digits = 1;
    while (value >= base) {
        value /= base;
        ++digits;
    }
    return digits;
}

QColor blend(const QColor& a, const QColor& b, double t) {
    return QColor::fromRgbF(static_cast<float>(a.redF() * (1 - t) + b.redF() * t),
                            static_cast<float>(a.greenF() * (1 - t) + b.greenF() * t),
                            static_cast<float>(a.blueF() * (1 - t) + b.blueF() * t));
}
} // namespace

/// Column ruler above the data: bit offsets within the row, and the fields as bands that can be created and
/// resized with the mouse.
class BitViewRuler : public QWidget {
public:
    explicit BitViewRuler(BitView* view) : QWidget(view), m_view(view) {
        setMouseTracking(true);
        setToolTip(QObject::tr("Drag here to select whole columns (the same bits in every row); right-click > Add Field "
                               "from Selection makes a field of them.\nCtrl+drag defines a field directly. Drag a field's "
                               "edge to resize it; click a field to select its columns."));
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        m_view->paintRuler(p, rect());
    }
    bool event(QEvent* e) override {
        if (e->type() == QEvent::ToolTip) {
            auto* help = static_cast<QHelpEvent*>(e);
            const QString text = m_view->rulerToolTip(help->pos());
            QToolTip::showText(help->globalPos(), text.isEmpty() ? toolTip() : text, this);
            return true;
        }
        return QWidget::event(e);
    }
    void mousePressEvent(QMouseEvent* e) override { m_view->rulerMousePress(e); }
    void contextMenuEvent(QContextMenuEvent* e) override { emit m_view->contextMenuRequested(e->globalPos()); }
    void mouseMoveEvent(QMouseEvent* e) override { m_view->rulerMouseMove(e); }
    void mouseReleaseEvent(QMouseEvent* e) override { m_view->rulerMouseRelease(e); }

private:
    BitView* m_view;
};

BitView::BitView(QWidget* parent) : QAbstractScrollArea(parent) {
    m_ruler = new BitViewRuler(this); // created first: font changes below update it
    viewport()->setMouseTracking(true); // report the data under the pointer (status bar)

    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setStyleHint(QFont::Monospace);
    mono.setFixedPitch(true);
    setFont(mono);

    setFocusPolicy(Qt::StrongFocus);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    viewport()->setCursor(Qt::IBeamCursor);

    m_geometry.rowBits = 64;

    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, &BitView::onVerticalSlider);
    connect(horizontalScrollBar(), &QScrollBar::valueChanged, this, [this] {
        viewport()->update();
        m_ruler->update();
    });
    m_autoScrollTimer.setInterval(40);
    connect(&m_autoScrollTimer, &QTimer::timeout, this, &BitView::autoScroll);
    m_inertiaTimer.setInterval(16);
    connect(&m_inertiaTimer, &QTimer::timeout, this, &BitView::inertiaStep);

    updateFontMetrics();
}

// ---- configuration ------------------------------------------------------------------------------

void BitView::setSource(std::shared_ptr<const BitSource> source, bool keepPosition) {
    const bool sameSize = m_source && source && m_geometry.totalBits == source->bitSize(); // the same object may have changed
    m_source = std::move(source);
    if (keepPosition && sameSize) {
        viewport()->update();
        emit cursorChanged();
        return;
    }
    m_extra.clear(); // kept selections refer to the old rows
    if (keepPosition && m_source && m_source->bitSize() > 0) { // edited data: same place, new length
        clearOrderSilently();
        m_geometry.totalBits = m_source->bitSize();
        const BitPos last = m_geometry.totalBits - 1;
        m_cursor = snapToUnit(std::min(m_cursor, last));
        m_anchor = snapToUnit(std::min(m_anchor, last));
        updateScrollBars();
        m_ruler->update();
        viewport()->update();
        emit cursorChanged();
        return;
    }
    clearOrderSilently();
    m_geometry.totalBits = m_source ? m_source->bitSize() : 0;
    m_topRow = 0;
    m_cursor = m_anchor = snapToUnit(m_geometry.shift);
    updateScrollBars();
    setTopRow(0);
    m_ruler->update();
    emit cursorChanged();
}

template <typename Change> void BitView::relayout(Change&& change) {
    // Keep the cursor on the same screen line across layout changes.
    const std::uint64_t oldRow = rowOfPos(m_cursor);
    const long long screenLine =
        oldRow >= m_topRow && oldRow < m_topRow + visibleRows() ? static_cast<long long>(oldRow - m_topRow) : 0;

    change();

    m_cursor = snapToUnit(m_cursor);
    m_anchor = snapToUnit(m_anchor);
    updateScrollBars();
    const std::uint64_t newRow = rowOfPos(m_cursor);
    setTopRow(newRow >= static_cast<std::uint64_t>(screenLine) ? newRow - screenLine : 0);
    ensureCursorVisible();
    m_ruler->update();
    viewport()->update();
    emit cursorChanged();
    emit viewSettingsChanged();
}

void BitView::setFormat(DisplayFormat format) {
    if (format != m_format) {
        relayout([&] {
            m_format = format;
            updateCellMetrics();
        });
    }
}

void BitView::setRowBits(std::uint64_t bits) {
    m_extra.clear(); // kept selections refer to the old rows
    bits = std::clamp<std::uint64_t>(bits, 1, kMaxRowBits);
    if (bits != m_geometry.rowBits) {
        clearOrderSilently();
        relayout([&] {
            m_geometry.rowBits = bits;
            m_geometry.shift = std::min(m_geometry.shift, bits - 1);
        });
    }
}

void BitView::setGroupBits(std::uint64_t bits) {
    if (bits != m_groupBits) {
        relayout([&] { m_groupBits = bits; });
    }
}

void BitView::setShift(std::uint64_t bits) {
    m_extra.clear(); // kept selections refer to the old rows
    bits = std::min(bits, m_geometry.rowBits - 1);
    if (bits != m_geometry.shift) {
        clearOrderSilently();
        relayout([&] { m_geometry.shift = bits; });
    }
}

void BitView::setOffsetStyle(OffsetStyle style) {
    m_offsetStyle = style;
    updateScrollBars();
    m_ruler->update();
    viewport()->update();
}

void BitView::setBcdOptions(const BcdOptions& options) {
    if (options == m_bcdOptions) {
        return;
    }
    relayout([&] {
        m_bcdOptions = options;
        m_bcdTable = makeBcdTable(options);
    });
}

void BitView::setMarks(std::vector<Mark> marks) {
    std::sort(marks.begin(), marks.end(), [](const Mark& a, const Mark& b) { return a.start < b.start; });
    m_marks = std::move(marks);
    viewport()->update();
}

QColor BitView::imageBackground() const {
    return isDarkTheme() ? QColor(64, 72, 86) : QColor(146, 156, 172);
}

namespace {
constexpr int kStatsStrip = 8;
}

int BitView::rulerHeight() const {
    return 2 * m_fontLineHeight + 6 + (m_columnStats ? kStatsStrip + 2 : 0); // labels + field bands (+ statistics)
}

void BitView::refreshAll() {
    setViewportMargins(0, rulerHeight(), 0, 0);
    updateScrollBars();
    m_ruler->update();
    viewport()->update();
}

void BitView::setColumnStats(std::shared_ptr<const ColumnStats> stats) {
    const bool resize = static_cast<bool>(stats) != static_cast<bool>(m_columnStats);
    m_columnStats = std::move(stats);
    m_columnKinds = m_columnStats ? classifyColumns(*m_columnStats) : std::vector<ColumnKind>{};
    if (resize) {
        setViewportMargins(0, rulerHeight(), 0, 0);
        const QRect vp = viewport()->geometry();
        m_ruler->setGeometry(vp.left(), vp.top() - rulerHeight(), vp.width(), rulerHeight());
        updateScrollBars();
    }
    m_ruler->update();
}

bool BitView::columnStatsShown() const {
    return m_columnStats && m_columnStats->rowBits == m_geometry.rowBits && m_columnStats->shift == m_geometry.shift;
}

long long BitView::rulerBitAtX(int x) const {
    if (!m_source || rowCount() == 0 || x < gutterWidth()) {
        return -1;
    }
    const unsigned ub = viewUnitBits();
    const std::uint64_t unit = unitAtX(x);
    qreal x0 = 0, x1 = 0;
    const std::uint64_t first = unit * ub;
    const std::uint64_t len = std::min<std::uint64_t>(ub, m_geometry.rowBits - std::min(first, m_geometry.rowBits));
    if (len == 0 || !fieldSpan(first, len, x0, x1) || x < x0 || x >= x1) {
        return -1;
    }
    const auto k = static_cast<std::uint64_t>((x - x0) / std::max<qreal>(1e-6, (x1 - x0) / qreal(len)));
    return static_cast<long long>(first + std::min(k, len - 1));
}

QString BitView::rulerToolTip(const QPoint& pos) const {
    if (!columnStatsShown() || pos.y() < 2 * m_fontLineHeight + 4) {
        return {};
    }
    const long long bit = rulerBitAtX(pos.x());
    if (bit < 0 || static_cast<std::size_t>(bit) >= m_columnKinds.size()) {
        return {};
    }
    const auto c = static_cast<std::size_t>(bit);
    return tr("Bit %1: %2\nOnes: %3 %   Changes from row to row: %4 %\n(%L5 rows)")
        .arg(shownIndex(static_cast<std::uint64_t>(bit)))
        .arg(QString::fromLatin1(columnKindName(m_columnKinds[c])))
        .arg(100.0 * m_columnStats->ones[c], 0, 'f', 1)
        .arg(100.0 * m_columnStats->changes[c], 0, 'f', 1)
        .arg(m_columnStats->rows);
}

void BitView::setFields(std::vector<FieldMark> fields) {
    m_fields = std::move(fields);
    m_ruler->update();
    viewport()->update();
}

bool BitView::fieldSpan(std::uint64_t offset, std::uint64_t length, qreal& x0, qreal& x1) const {
    if (length == 0 || offset + length > m_geometry.rowBits) {
        return false;
    }
    const RowLayout lay = layout();
    const qreal xData = gutterWidth() + kPad - horizontalScrollBar()->value();
    x0 = xData + columnX(lay.columnOfUnit(offset / lay.unitBits));
    x1 = xData + columnX(lay.columnOfUnit((offset + length - 1) / lay.unitBits) + 1);
    return true;
}

std::uint64_t BitView::unitAtX(int x) const {
    const RowLayout lay = layout();
    const int xRel = x - gutterWidth() - kPad + horizontalScrollBar()->value();
    const std::uint64_t column = xRel > 0 ? static_cast<std::uint64_t>(xRel / m_charWidth) : 0;
    return std::min(lay.unitAtColumn(column), lay.unitsPerRow() - 1);
}

bool BitView::dragPreview(std::uint64_t& offset, std::uint64_t& length) const {
    if (m_rulerDrag == RulerDrag::None || m_rulerDrag == RulerDrag::Select) {
        return false;
    }
    const unsigned ub = viewUnitBits();
    const std::uint64_t a = std::min(m_dragAnchor, m_dragUnit);
    const std::uint64_t b = std::max(m_dragAnchor, m_dragUnit);
    offset = a * ub;
    length = std::min<std::uint64_t>((b + 1) * ub, m_geometry.rowBits) - offset;
    return true;
}

void BitView::rulerMousePress(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !m_source || rowCount() == 0) {
        return;
    }
    const int x = event->position().toPoint().x();
    if (x < gutterWidth()) {
        return;
    }
    const unsigned ub = viewUnitBits();
    // Edges first (resize), then bodies (select).
    for (int i = static_cast<int>(m_fields.size()) - 1; i >= 0; --i) {
        const FieldMark& f = m_fields[static_cast<std::size_t>(i)];
        qreal x0 = 0, x1 = 0;
        if (!fieldSpan(f.offset, f.length, x0, x1)) {
            continue;
        }
        if (std::abs(x - x0) <= 4 || std::abs(x - x1) <= 4) {
            const bool left = std::abs(x - x0) <= std::abs(x - x1);
            m_rulerDrag = RulerDrag::Resize;
            m_dragField = i;
            m_dragAnchor = left ? (f.offset + f.length - 1) / ub : f.offset / ub;
            m_dragUnit = unitAtX(x);
            return;
        }
    }
    for (int i = static_cast<int>(m_fields.size()) - 1; i >= 0; --i) {
        const FieldMark& f = m_fields[static_cast<std::size_t>(i)];
        qreal x0 = 0, x1 = 0;
        if (fieldSpan(f.offset, f.length, x0, x1) && x > x0 && x < x1 && event->position().y() > m_fontLineHeight) {
            selectWholeColumns(f.offset, f.length);
            emit fieldClicked(i);
            return;
        }
    }
    m_dragField = -1;
    if (event->modifiers() & Qt::ControlModifier) {
        keepSelection(); // Ctrl+drag: add these columns to the selection
    } else if (!(event->modifiers() & Qt::ShiftModifier)) {
        m_extra.clear();
    }
    {
        // Drag: select whole columns. Shift extends the current column selection.
        m_rulerDrag = RulerDrag::Select;
        m_dragUnit = unitAtX(x);
        const BitSelection sel = selection();
        if ((event->modifiers() & Qt::ShiftModifier) && !(event->modifiers() & Qt::ControlModifier) &&
            sel.mode == SelectionMode::Columns && sel.columnBits > 0) {
            const std::uint64_t a = sel.column / ub, b = (sel.column + sel.columnBits - 1) / ub;
            m_dragAnchor = m_dragUnit < a ? b : a;
        } else {
            m_dragAnchor = m_dragUnit;
        }
        selectRulerColumns();
        return;
    }
    m_ruler->update();
    viewport()->update();
}

void BitView::rulerMouseMove(QMouseEvent* event) {
    const int x = event->position().toPoint().x();
    if (m_rulerDrag == RulerDrag::None) {
        // Hover feedback: resize cursor on field edges.
        bool onEdge = false;
        for (const FieldMark& f : m_fields) {
            qreal x0 = 0, x1 = 0;
            if (fieldSpan(f.offset, f.length, x0, x1) && (std::abs(x - x0) <= 4 || std::abs(x - x1) <= 4)) {
                onEdge = true;
            }
        }
        m_ruler->setCursor(onEdge ? Qt::SizeHorCursor : Qt::ArrowCursor);
        return;
    }
    m_dragUnit = unitAtX(x);
    if (m_rulerDrag == RulerDrag::Select) {
        selectRulerColumns();
        return;
    }
    m_ruler->update();
    viewport()->update();
}

void BitView::selectRulerColumns() {
    const unsigned ub = viewUnitBits();
    const std::uint64_t a = std::min(m_dragAnchor, m_dragUnit), b = std::max(m_dragAnchor, m_dragUnit);
    const std::uint64_t first = a * ub;
    const std::uint64_t last = std::min<std::uint64_t>((b + 1) * ub, m_geometry.rowBits);
    if (last > first) {
        selectWholeColumns(first, last - first);
    }
    m_ruler->update();
}

void BitView::rulerMouseRelease(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || m_rulerDrag == RulerDrag::None) {
        return;
    }
    std::uint64_t offset = 0, length = 0;
    dragPreview(offset, length);
    const RulerDrag drag = m_rulerDrag;
    m_rulerDrag = RulerDrag::None;
    m_ruler->update();
    viewport()->update();
    if (drag == RulerDrag::Select) {
        return;
    }
    if (drag == RulerDrag::Create) {
        emit fieldCreated(offset, length);
    } else {
        emit fieldResized(m_dragField, offset, length);
    }
}

void BitView::contextMenuEvent(QContextMenuEvent* event) {
    if (m_interaction == Interaction::Zoom && event->reason() == QContextMenuEvent::Mouse) {
        zoomAt(-1, event->pos()); // Zoom tool: right-click zooms out
        return;
    }
    if (m_source && rowCount() > 0 && event->pos().x() >= gutterWidth()) {
        const BitPos bit = bitAt(event->pos());
        if (bit < selectionStart() || bit >= selectionEnd()) {
            moveCursor(bit, false);
        }
    }
    emit contextMenuRequested(event->globalPos());
}

void BitView::paintFields(QPainter& p, bool overlay) {
    const int height = static_cast<int>(std::min<std::uint64_t>(rowCount() - m_topRow, visibleRows() + 1)) * m_lineHeight;
    auto draw = [&](std::uint64_t offset, std::uint64_t length, QColor color, bool dashed) {
        qreal x0 = 0, x1 = 0;
        if (!fieldSpan(offset, length, x0, x1)) {
            return;
        }
        QColor fill = color;
        fill.setAlpha(overlay ? 60 : 45);
        p.fillRect(QRectF(x0, 0, x1 - x0, height), fill);
        QPen pen(color, 1, dashed ? Qt::DashLine : Qt::SolidLine);
        p.setPen(pen);
        p.drawLine(QPointF(x0 + 0.5, 0), QPointF(x0 + 0.5, height));
        p.drawLine(QPointF(x1 - 0.5, 0), QPointF(x1 - 0.5, height));
    };
    for (std::size_t i = 0; i < m_fields.size(); ++i) {
        if (m_rulerDrag == RulerDrag::Resize && static_cast<int>(i) == m_dragField) {
            continue;
        }
        draw(m_fields[i].offset, m_fields[i].length, m_fields[i].color, false);
    }
    std::uint64_t offset = 0, length = 0;
    if (dragPreview(offset, length)) {
        const QColor c = m_dragField >= 0 ? m_fields[static_cast<std::size_t>(m_dragField)].color
                                          : palette().color(QPalette::Highlight);
        draw(offset, length, c, true);
    }
}

void BitView::setMarkProvider(MarkProvider provider) {
    m_markProvider = std::move(provider);
    viewport()->update();
}

void BitView::selectRange(BitPos start, std::uint64_t length) {
    m_cleared = false;
    if (rowCount() == 0) {
        return;
    }
    setSelectionMode(SelectionMode::Linear);
    m_anchor = snapToUnit(start);
    const BitPos last = start + (length ? length - 1 : 0);
    m_cursor = snapToUnit(last);
    // Show the start of the range rather than its end.
    const std::uint64_t row = rowOfPos(m_anchor);
    if (row < m_topRow || row >= m_topRow + visibleRows()) {
        const std::uint64_t context = visibleRows() / 4;
        setTopRow(row > context ? row - context : 0);
    }
    viewport()->update();
    emit cursorChanged();
}

bool BitView::swapActive() const {
    return m_format == DisplayFormat::Bcd && m_bcdOptions.swapNibbles;
}

std::uint64_t BitView::swapUnit(std::uint64_t unit, std::uint64_t unitsInRow) const {
    if (!swapActive()) {
        return unit;
    }
    const std::uint64_t other = unit ^ 1;
    return other < unitsInRow ? other : unit;
}

std::uint64_t BitView::unitsInRow(std::uint64_t row) const {
    const unsigned ub = viewUnitBits();
    return (rowBitsOf(row) + ub - 1) / ub;
}

std::uint64_t BitView::displayColumnOf(BitPos unitStart) const {
    const std::uint64_t row = rowOfPos(unitStart);
    const std::uint64_t unit = (unitStart - rowStartOf(row)) / viewUnitBits();
    return layout().columnOfUnit(swapUnit(unit, unitsInRow(row)));
}

unsigned BitView::viewUnitBits() const {
    return m_format == DisplayFormat::Image ? m_pixelBits : unitBits(m_format);
}

void BitView::setPixelBits(unsigned bits) {
    bits = std::clamp(bits, 1u, kMaxPixelBits);
    if (bits != m_pixelBits) {
        relayout([&] { m_pixelBits = bits; });
    }
}

void BitView::setPixelSize(int size) {
    size = std::clamp(size, 1, kMaxPixelSize);
    if (size != m_pixelSize) {
        relayout([&] {
            m_pixelSize = size;
            updateCellMetrics();
        });
        emit pixelSizeChanged(size);
    }
}

void BitView::setOneIsWhite(bool white) {
    m_oneIsWhite = white;
    viewport()->update();
    emit viewSettingsChanged();
}

void BitView::zoom(int steps) {
    // Keep the point under the mouse in place; otherwise the middle of the view.
    QPoint anchor = viewport()->mapFromGlobal(QCursor::pos());
    if (!viewport()->rect().contains(anchor)) {
        anchor = viewport()->rect().center();
    }
    zoomAt(steps, anchor);
}

namespace {
constexpr int kPixelSizes[] = {1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64};
}

void BitView::zoomAt(int steps, QPoint anchor) {
    // The data point under the anchor, as fractional row and column (in cells).
    const int gw0 = gutterWidth();
    const double rowF = static_cast<double>(m_topRow) + static_cast<double>(anchor.y()) / m_lineHeight;
    const double colF = (anchor.x() - gw0 - kPad + horizontalScrollBar()->value()) / m_charWidth;

    if (m_format == DisplayFormat::Image) {
        const auto* it = std::lower_bound(std::begin(kPixelSizes), std::end(kPixelSizes), m_pixelSize);
        long idx = std::distance(std::begin(kPixelSizes), it) + steps;
        idx = std::clamp<long>(idx, 0, static_cast<long>(std::size(kPixelSizes)) - 1);
        setZoomLevel(kPixelSizes[idx]);
    } else {
        setZoomLevel(font().pointSize() + steps);
    }

    // Put that data point back under the anchor.
    const double top = rowF - static_cast<double>(anchor.y()) / m_lineHeight;
    setTopRow(top > 0 ? static_cast<std::uint64_t>(std::llround(top)) : 0);
    horizontalScrollBar()->setValue(static_cast<int>(std::lround(colF * m_charWidth - (anchor.x() - gutterWidth() - kPad))));
    m_ruler->update();
    viewport()->update();
}

void BitView::setZoomLevel(int size) {
    if (m_format == DisplayFormat::Image) {
        setPixelSize(size);
        return;
    }
    QFont f = font();
    size = std::clamp(size, kMinPointSize, kMaxPointSize);
    if (size != f.pointSize()) {
        f.setPointSize(size);
        setFont(f); // triggers changeEvent(FontChange)
        emit zoomChanged(size);
        emit viewSettingsChanged();
    }
}

void BitView::zoomToRect(const QRect& rectIn) {
    const QRect rect = rectIn.normalized();
    const int gw = gutterWidth();
    const int availW = std::max(1, viewport()->width() - gw - 2 * kPad);
    const int availH = std::max(1, viewport()->height());
    if (rect.width() < 2 || rect.height() < 2) {
        return;
    }
    // The data at the rectangle's centre, and how many cells the rectangle covers.
    const QPoint centre = rect.center();
    const double rowF = static_cast<double>(m_topRow) + static_cast<double>(centre.y()) / m_lineHeight;
    const double colF = (centre.x() - gw - kPad + horizontalScrollBar()->value()) / m_charWidth;
    const double cols = rect.width() / m_charWidth, rows = static_cast<double>(rect.height()) / m_lineHeight;
    if (m_format == DisplayFormat::Image) {
        // The largest pixel size at which the rectangle's cells fit.
        int best = kPixelSizes[0];
        for (int size : kPixelSizes) {
            if (cols * size <= availW && rows * size <= availH) best = size;
        }
        setZoomLevel(best);
    } else {
        // Cell size grows about in proportion to the point size.
        const double scale = std::min(availW / (cols * m_charWidth), static_cast<double>(availH) / (rows * m_lineHeight));
        setZoomLevel(static_cast<int>(std::floor(font().pointSize() * scale)));
        // Font metrics are not exactly proportional: step down while it does not fit.
        while (font().pointSize() > kMinPointSize &&
               (cols * m_charWidth > viewport()->width() - gutterWidth() - 2 * kPad || rows * m_lineHeight > availH)) {
            setZoomLevel(font().pointSize() - 1);
        }
    }
    // Centre the rectangle's data in the view.
    const QPoint mid(gutterWidth() + kPad + (viewport()->width() - gutterWidth() - kPad) / 2, availH / 2);
    const double top = rowF - static_cast<double>(mid.y()) / m_lineHeight;
    setTopRow(top > 0 ? static_cast<std::uint64_t>(std::llround(top)) : 0);
    horizontalScrollBar()->setValue(static_cast<int>(std::lround(colF * m_charWidth - (mid.x() - gutterWidth() - kPad))));
    m_ruler->update();
    viewport()->update();
}

void BitView::changeEvent(QEvent* event) {
    if (event->type() == QEvent::FontChange) {
        updateFontMetrics();
    }
    QAbstractScrollArea::changeEvent(event);
}

void BitView::updateFontMetrics() {
    const QFontMetrics fm(font());
    m_fontCharWidth = std::max<qreal>(1.0, QFontMetricsF(font()).horizontalAdvance(QLatin1Char('0')));
    m_fontLineHeight = std::max(1, fm.height());
    m_ascent = fm.ascent();
    setViewportMargins(0, rulerHeight(), 0, 0);
    updateCellMetrics();
}

void BitView::updateCellMetrics() {
    if (m_format == DisplayFormat::Image) {
        m_charWidth = m_pixelSize;
        m_lineHeight = m_pixelSize;
    } else {
        m_charWidth = m_fontCharWidth;
        m_lineHeight = m_fontLineHeight;
    }
    m_ruler->update();
    updateScrollBars();
    viewport()->update();
}

void BitView::resizeEvent(QResizeEvent* event) {
    QAbstractScrollArea::resizeEvent(event);
    const QRect vp = viewport()->geometry();
    m_ruler->setGeometry(vp.left(), vp.top() - rulerHeight(), vp.width(), rulerHeight());
    updateScrollBars();
}

// ---- geometry helpers ---------------------------------------------------------------------------

RowLayout BitView::layout() const {
    // Image mode has no group gaps: pixels stay contiguous so frame structure shows as straight lines.
    return RowLayout{viewUnitBits(), m_geometry.rowBits, m_format == DisplayFormat::Image ? 0 : m_groupBits};
}

std::uint64_t BitView::visibleRows() const {
    return static_cast<std::uint64_t>(std::max(1, viewport()->height() / m_lineHeight));
}

std::uint64_t BitView::rowCount() const {
    return m_order ? m_order->rowCount() : m_geometry.rowCount();
}

std::uint64_t BitView::frameOfRow(std::uint64_t row) const {
    return m_order ? m_order->frameAt(row) : row;
}

std::uint64_t BitView::rowOfPos(BitPos pos) const {
    const std::uint64_t frame = m_geometry.rowOf(pos);
    if (!m_order) {
        return frame;
    }
    return frame < m_order->frameCount() ? m_order->rowOfFrame(frame) : m_order->rowCount() - 1;
}

BitPos BitView::rowStartOf(std::uint64_t row) const {
    return m_geometry.rowStart(frameOfRow(row));
}

std::uint64_t BitView::rowBitsOf(std::uint64_t row) const {
    return m_geometry.bitsInRow(frameOfRow(row));
}

BitPos BitView::snapToUnit(BitPos pos) const {
    if (rowCount() == 0) {
        return 0;
    }
    pos = std::clamp<BitPos>(pos, m_geometry.shift, m_geometry.totalBits - 1);
    const std::uint64_t row = rowOfPos(pos);
    const BitPos start = rowStartOf(row);
    const std::uint64_t bits = rowBitsOf(row);
    if (pos < start || pos >= start + bits) {
        // Sorted view with unique keys: the frame is not shown; use the same column in its key's row.
        pos = start + std::min<std::uint64_t>((pos - m_geometry.shift) % m_geometry.rowBits, bits - 1);
    }
    const unsigned ub = viewUnitBits();
    return start + ((pos - start) / ub) * ub;
}

BitPos BitView::lastUnitStart() const {
    if (rowCount() == 0) {
        return 0;
    }
    const std::uint64_t last = rowCount() - 1;
    return rowStartOf(last) + (unitsInRow(last) - 1) * viewUnitBits();
}

void BitView::clearOrderSilently() {
    if (m_order) {
        m_order.reset();
        emit rowOrderChanged();
    }
}

void BitView::setRowOrder(std::shared_ptr<const FrameOrder> order) {
    m_extra.clear(); // kept selections refer to the old rows
    if (order == m_order) {
        return;
    }
    relayout([&] { m_order = std::move(order); });
    emit rowOrderChanged();
}

std::uint64_t BitView::unitLength(BitPos unitStart) const {
    const std::uint64_t row = rowOfPos(unitStart);
    const BitPos rowEnd = rowStartOf(row) + rowBitsOf(row);
    return rowEnd > unitStart ? std::min<std::uint64_t>(viewUnitBits(), rowEnd - unitStart) : 0;
}

BitSelection BitView::selection() const {
    BitSelection sel;
    sel.mode = m_selectionMode;
    if (rowCount() == 0) {
        return sel;
    }
    if (m_cleared) { // only the cursor
        sel.mode = SelectionMode::Linear;
        sel.start = m_cursor;
        sel.end = m_cursor + unitLength(m_cursor);
        return sel;
    }
    if (m_selectionMode == SelectionMode::Linear) {
        sel.start = std::min(m_cursor, m_anchor);
        const BitPos last = std::max(m_cursor, m_anchor);
        sel.end = last + unitLength(last);
        return sel;
    }
    const std::uint64_t ra = rowOfPos(m_anchor);
    const std::uint64_t rc = rowOfPos(m_cursor);
    sel.firstRow = std::min(ra, rc);
    sel.lastRow = std::max(ra, rc);
    if (m_selectionMode == SelectionMode::Columns && m_wholeColumns) {
        sel.firstRow = 0;
        sel.lastRow = rowCount() - 1;
    }
    if (m_selectionMode == SelectionMode::Columns) {
        const std::uint64_t ca = m_anchor - rowStartOf(ra);
        const std::uint64_t cc = m_cursor - rowStartOf(rc);
        sel.column = std::min(ca, cc);
        const std::uint64_t end = std::min<std::uint64_t>(std::max(ca, cc) + viewUnitBits(), m_geometry.rowBits);
        sel.columnBits = end - sel.column;
    }
    // Representative bit range: the whole rows (Rows), or the block in the first row (Columns).
    if (m_selectionMode == SelectionMode::Rows) {
        sel.start = rowStartOf(sel.firstRow);
        sel.end = m_order ? sel.start + rowBitsOf(sel.firstRow) : rowStartOf(sel.lastRow) + rowBitsOf(sel.lastRow);
    } else {
        sel.start = rowStartOf(sel.firstRow) + sel.column;
        sel.end = std::min(sel.start + sel.columnBits, rowStartOf(sel.firstRow) + rowBitsOf(sel.firstRow));
    }
    return sel;
}

std::vector<BitSelection> BitView::selections() const {
    std::vector<BitSelection> all = m_extra;
    all.push_back(selection());
    return all;
}

bool BitView::isRealSelection(const BitSelection& sel) const {
    return sel.mode != SelectionMode::Linear || sel.end - sel.start > unitLength(sel.start);
}

bool BitView::hasUserSelection() const {
    if (!m_extra.empty()) return true;
    if (m_cleared || !m_source) return false;
    const BitSelection s = selection();
    switch (s.mode) {
    case SelectionMode::Linear: return s.end - s.start > unitLength(s.start);
    case SelectionMode::Rows: return s.lastRow > s.firstRow || snapToUnit(m_anchor) != snapToUnit(m_cursor);
    case SelectionMode::Columns:
        return s.columnBits > viewUnitBits() || (!m_wholeColumns && s.lastRow > s.firstRow);
    }
    return false;
}

void BitView::keepSelection() {
    const BitSelection sel = selection();
    if (isRealSelection(sel)) {
        m_extra.push_back(sel);
    }
}

void BitView::clearSelection() {
    m_extra.clear();
    m_anchor = m_cursor;
    m_cleared = true;
    viewport()->update();
    m_ruler->update();
    emit cursorChanged();
}

void BitView::setByteBoundaries(int minPixel) {
    m_byteBoundaryPixel = std::max(0, minPixel);
    viewport()->update();
}

void BitView::setBitGrid(int minPixel) {
    m_bitGridPixel = std::max(0, minPixel);
    viewport()->update();
}

void BitView::paintBitGrid(QPainter& p, std::uint64_t firstCol, std::uint64_t lastCol) {
    if (m_bitGridPixel == 0 || m_pixelSize < m_bitGridPixel || !m_source) {
        return;
    }
    const RowLayout lay = layout();
    const std::uint64_t units = lay.unitsPerRow();
    if (firstCol >= units) {
        return;
    }
    const std::uint64_t uB = std::min(lastCol, units - 1);
    const unsigned ub = viewUnitBits();
    const qreal xData = gutterWidth() + kPad - horizontalScrollBar()->value();
    // Thin and neutral (seen on black and on white pixels), lighter than the byte lines.
    p.save();
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(QPen(QColor(128, 128, 128, 120), 1));
    const std::uint64_t last = std::min(m_topRow + visibleRows() + 1, rowCount());
    for (std::uint64_t row = m_topRow; row < last; ++row) {
        const std::uint64_t bits = rowBitsOf(row);
        const std::uint64_t rowUnits = std::min<std::uint64_t>(uB + 1, (bits + ub - 1) / ub);
        if (rowUnits <= firstCol) continue;
        const qreal y0 = static_cast<qreal>(row - m_topRow) * m_lineHeight;
        const qreal xL = xData + columnX(firstCol), xR = xData + columnX(rowUnits);
        // Vertical lines between pixels, the horizontal line under the row.
        for (std::uint64_t u = firstCol + 1; u < rowUnits; ++u) {
            const qreal x = xData + columnX(u);
            p.drawLine(QPointF(x, y0), QPointF(x, y0 + m_lineHeight - 1));
        }
        p.drawLine(QPointF(xL, y0 + m_lineHeight - 1), QPointF(xR - 1, y0 + m_lineHeight - 1));
    }
    p.restore();
}

void BitView::paintByteBoundaries(QPainter& p, std::uint64_t firstCol, std::uint64_t lastCol) {
    const unsigned ub = viewUnitBits();
    if (m_byteBoundaryPixel == 0 || m_pixelSize < m_byteBoundaryPixel || ub >= 8 || !m_source) {
        return;
    }
    const RowLayout lay = layout();
    const std::uint64_t units = lay.unitsPerRow();
    if (firstCol >= units) {
        return;
    }
    const std::uint64_t uB = std::min(lastCol, units - 1);
    const qreal xData = gutterWidth() + kPad - horizontalScrollBar()->value();
    // Visible on black and white pixels alike: the accent colour, wider at large zoom.
    QColor color = accentColor();
    color.setAlpha(210);
    // Thicker than the bit grid lines when those are shown.
    const bool grid = m_bitGridPixel != 0 && m_pixelSize >= m_bitGridPixel;
    p.setPen(QPen(color, m_pixelSize >= 20 ? 3 : (grid || m_pixelSize >= 16) ? 2 : 1));
    const std::uint64_t last = std::min(m_topRow + visibleRows() + 1, rowCount());
    for (std::uint64_t row = m_topRow; row < last; ++row) {
        const BitPos rs = rowStartOf(row);
        const std::uint64_t bits = rowBitsOf(row);
        const qreal y0 = static_cast<qreal>(row - m_topRow) * m_lineHeight;
        for (std::uint64_t u = firstCol; u <= uB && u * ub < bits; ++u) {
            const BitPos b = rs + u * ub;
            // A byte starts in this pixel: mark its left edge (pixels of several bits: where the byte starts).
            const std::uint64_t into = b % 8;
            if (into != 0 && into + ub <= 8) {
                continue;
            }
            const qreal x = xData + columnX(u) + (into == 0 ? 0.0 : static_cast<qreal>(8 - into) / ub * m_charWidth);
            p.drawLine(QPointF(x, y0), QPointF(x, y0 + m_lineHeight - 0.5));
        }
    }
}

void BitView::clearExtraSelections() {
    if (m_extra.empty()) {
        return;
    }
    m_extra.clear();
    viewport()->update();
    emit cursorChanged();
}

BitPos BitView::selectionStart() const {
    return selection().start;
}

BitPos BitView::selectionEnd() const {
    return selection().end;
}

void BitView::setSelectionMode(SelectionMode mode) {
    setSelectTool(mode == SelectionMode::Linear ? SelectTool::Stream : mode == SelectionMode::Rows ? SelectTool::Rows : SelectTool::Box);
}

BitView::SelectTool BitView::selectTool() const {
    switch (m_selectionMode) {
    case SelectionMode::Linear: return SelectTool::Stream;
    case SelectionMode::Rows: return SelectTool::Rows;
    case SelectionMode::Columns: return m_wholeColumns ? SelectTool::Columns : SelectTool::Box;
    }
    return SelectTool::Stream;
}

void BitView::setSelectTool(SelectTool tool) {
    const SelectionMode mode = tool == SelectTool::Stream ? SelectionMode::Linear
                               : tool == SelectTool::Rows ? SelectionMode::Rows
                                                          : SelectionMode::Columns;
    const bool whole = tool == SelectTool::Columns;
    if (mode == m_selectionMode && whole == m_wholeColumns) {
        return;
    }
    m_selectionMode = mode;
    m_wholeColumns = whole;
    m_cleared = false;
    viewport()->update();
    m_ruler->update();
    emit selectionModeChanged(mode);
    emit cursorChanged();
}

void BitView::selectWholeColumns(std::uint64_t column, std::uint64_t bits) {
    m_cleared = false;
    if (rowCount() == 0 || bits == 0) {
        return;
    }
    column = std::min(column, m_geometry.rowBits - 1);
    const std::uint64_t lastColumn = std::min(column + bits - 1, m_geometry.rowBits - 1);
    setSelectTool(SelectTool::Columns);
    // The rows of anchor and cursor do not matter (every row is selected): keep the cursor's row in view.
    const std::uint64_t row = std::min(rowOfPos(m_cursor), rowCount() - 1);
    const unsigned ub = viewUnitBits();
    auto unitAt = [&](std::uint64_t col) {
        const std::uint64_t c = std::min(col, rowBitsOf(row) - 1);
        return rowStartOf(row) + c / ub * ub;
    };
    m_anchor = unitAt(column);
    m_cursor = unitAt(lastColumn);
    viewport()->update();
    m_ruler->update();
    emit cursorChanged();
}

void BitView::selectRows(std::uint64_t firstRow, std::uint64_t lastRow) {
    m_cleared = false;
    if (rowCount() == 0) {
        return;
    }
    lastRow = std::min(lastRow, rowCount() - 1);
    firstRow = std::min(firstRow, lastRow);
    setSelectionMode(SelectionMode::Rows);
    m_anchor = rowStartOf(firstRow);
    m_cursor = rowStartOf(lastRow) + (unitsInRow(lastRow) - 1) * viewUnitBits();
    if (firstRow < m_topRow || firstRow >= m_topRow + visibleRows()) {
        setTopRow(firstRow);
    }
    viewport()->update();
    emit cursorChanged();
}

void BitView::selectColumns(std::uint64_t firstRow, std::uint64_t lastRow, std::uint64_t column, std::uint64_t bits,
                            bool scroll) {
    m_cleared = false;
    if (rowCount() == 0 || bits == 0) {
        return;
    }
    lastRow = std::min(lastRow, rowCount() - 1);
    firstRow = std::min(firstRow, lastRow);
    column = std::min(column, m_geometry.rowBits - 1);
    const std::uint64_t lastColumn = std::min(column + bits - 1, m_geometry.rowBits - 1);
    setSelectionMode(SelectionMode::Columns);
    const unsigned ub = viewUnitBits();
    auto unitAt = [&](std::uint64_t row, std::uint64_t col) {
        const std::uint64_t c = std::min(col, rowBitsOf(row) - 1);
        return rowStartOf(row) + c / ub * ub;
    };
    m_anchor = unitAt(firstRow, column);
    m_cursor = unitAt(lastRow, lastColumn);
    if (scroll && (firstRow < m_topRow || firstRow >= m_topRow + visibleRows())) {
        setTopRow(firstRow);
    }
    viewport()->update();
    emit cursorChanged();
}

bool BitView::selectedUnits(const BitSelection& sel, std::uint64_t row, std::uint64_t& u0, std::uint64_t& u1) const {
    const unsigned ub = viewUnitBits();
    const BitPos rs = rowStartOf(row);
    const std::uint64_t bits = rowBitsOf(row);
    switch (sel.mode) {
    case SelectionMode::Linear:
        if (sel.end <= rs || sel.start >= rs + bits) {
            return false;
        }
        u0 = (std::max(sel.start, rs) - rs) / ub;
        u1 = (std::min(sel.end, rs + bits) - 1 - rs) / ub;
        return true;
    case SelectionMode::Rows:
        if (row < sel.firstRow || row > sel.lastRow) {
            return false;
        }
        u0 = 0;
        u1 = (bits + ub - 1) / ub - 1;
        return true;
    case SelectionMode::Columns:
        if (row < sel.firstRow || row > sel.lastRow || sel.column >= bits) {
            return false;
        }
        u0 = sel.column / ub;
        u1 = (std::min(sel.column + sel.columnBits, bits) - 1) / ub;
        return true;
    }
    return false;
}

int BitView::gutterChars() const {
    switch (m_offsetStyle) {
    case OffsetStyle::ByteHex: {
        const std::uint64_t bytes = m_source ? m_source->byteSize() : 0;
        return std::max(8, digitsOf(bytes, 16)) + 2; // + ".b"
    }
    case OffsetStyle::BitDecimal:
        return digitsOf(m_geometry.totalBits + 1, 10);
    case OffsetStyle::RowNumber:
        return digitsOf(rowCount() + 1, 10);
    }
    return 8;
}

int BitView::gutterWidth() const {
    const int lc = lengthChars();
    return static_cast<int>(std::ceil((gutterChars() + (lc ? lc + 2 : 0)) * m_fontCharWidth)) + 2 * kPad;
}

void BitView::setRowLengths(std::shared_ptr<const std::vector<std::uint64_t>> lengths) {
    m_rowLengths = std::move(lengths);
    updateScrollBars();
    m_ruler->update();
    viewport()->update();
}

std::uint64_t BitView::rowLength(std::uint64_t displayRow) const {
    const std::uint64_t whole = rowBitsOf(displayRow);
    if (!m_rowLengths) return whole;
    const std::uint64_t frame = frameOfRow(displayRow);
    return frame < m_rowLengths->size() ? std::min((*m_rowLengths)[frame], whole) : whole;
}

void BitView::setLengthFormat(LengthFormat format) {
    m_lengthFormat = format;
    updateScrollBars();
    m_ruler->update();
    viewport()->update();
}

QString BitView::lengthText(std::uint64_t bits) const {
    switch (m_lengthFormat) {
    case LengthFormat::BitsDecimal: return QString::number(bits);
    case LengthFormat::BytesHex:
        return QStringLiteral("0x%1").arg(bits / 8, 0, 16).toUpper().replace(QStringLiteral("0X"), QStringLiteral("0x")) +
               (bits % 8 ? QStringLiteral(".%1").arg(bits % 8) : QString());
    case LengthFormat::BytesBinary: return QString::number(bits / 8, 2) + (bits % 8 ? QStringLiteral(".%1").arg(bits % 8) : QString());
    case LengthFormat::BytesDecimal: break;
    }
    return QString::number(bits / 8) + (bits % 8 ? QStringLiteral(".%1").arg(bits % 8) : QString());
}

int BitView::lengthChars() const {
    if (!m_rowLengths) return 0;
    // Wide enough for the whole row's length (the largest a length can be).
    return std::max(3, static_cast<int>(lengthText(m_geometry.rowBits).size() + (m_geometry.rowBits % 8 ? 0 : 2)));
}

void BitView::paintPadding(QPainter& p) {
    if (!m_rowLengths || !m_source) return;
    const RowLayout lay = layout();
    const qreal xData = gutterWidth() + kPad - horizontalScrollBar()->value();
    const qreal xEnd = xData + columnX(lay.columns());
    QColor hatch = palette().color(QPalette::Text);
    hatch.setAlpha(m_format == DisplayFormat::Image ? 140 : 110);
    QColor wash = palette().color(QPalette::Mid);
    wash.setAlpha(m_format == DisplayFormat::Image ? 150 : 110);
    const std::uint64_t last = std::min(m_topRow + visibleRows() + 1, rowCount());
    for (std::uint64_t row = m_topRow; row < last; ++row) {
        const std::uint64_t len = rowLength(row), whole = rowBitsOf(row);
        if (len >= whole) continue;
        // From the first unit wholly past the packet to the end of the row.
        const std::uint64_t unit = (len + lay.unitBits - 1) / lay.unitBits;
        const qreal x0 = unit >= lay.unitsPerRow() ? xEnd : xData + columnX(lay.columnOfUnit(unit));
        const QRectF r(x0, static_cast<qreal>(row - m_topRow) * m_lineHeight, xEnd - x0, m_lineHeight);
        p.fillRect(r, wash);
        p.fillRect(r, QBrush(hatch, Qt::BDiagPattern));
    }
}

QString BitView::offsetText(std::uint64_t row) const {
    const BitPos start = rowStartOf(row);
    switch (m_offsetStyle) {
    case OffsetStyle::ByteHex: {
        const int digits = gutterChars() - 2;
        return QString::fromStdString(formatByteBitHex(start, digits));
    }
    case OffsetStyle::BitDecimal:
        return QString::fromStdString(formatDecimal(shownIndex(start), gutterChars()));
    case OffsetStyle::RowNumber:
        return QString::fromStdString(formatDecimal(shownIndex(frameOfRow(row)), gutterChars()));
    }
    return {};
}

BitPos BitView::bitAt(const QPoint& p) const {
    const std::uint64_t rows = rowCount();
    if (rows == 0) {
        return 0;
    }
    const int line = p.y() >= 0 ? p.y() / m_lineHeight : -1 - (-p.y() - 1) / m_lineHeight;
    long long row = static_cast<long long>(m_topRow) + line;
    row = std::clamp<long long>(row, 0, static_cast<long long>(rows - 1));

    const int xRel = p.x() - gutterWidth() - kPad + horizontalScrollBar()->value();
    const std::uint64_t column = xRel > 0 ? static_cast<std::uint64_t>(xRel / m_charWidth) : 0;
    const unsigned ub = viewUnitBits();
    const std::uint64_t units = unitsInRow(static_cast<std::uint64_t>(row));
    const std::uint64_t shown = std::min(layout().unitAtColumn(column), units - 1);
    return rowStartOf(static_cast<std::uint64_t>(row)) + swapUnit(shown, units) * ub;
}

bool BitView::dataAt(const QPoint& p, std::uint64_t& row, std::uint64_t& column, BitPos& bit) const {
    const std::uint64_t rows = rowCount();
    if (!m_source || rows == 0 || p.y() < 0 || p.x() < gutterWidth()) {
        return false;
    }
    row = m_topRow + static_cast<std::uint64_t>(p.y() / m_lineHeight);
    if (row >= rows) {
        return false;
    }
    const int xRel = p.x() - gutterWidth() - kPad + horizontalScrollBar()->value();
    if (xRel < 0) {
        return false;
    }
    const std::uint64_t col = static_cast<std::uint64_t>(xRel / m_charWidth);
    const std::uint64_t units = unitsInRow(row);
    const std::uint64_t unit = layout().unitAtColumn(col);
    if (unit >= units || layout().columnOfUnit(unit) != col) {
        return false; // past the end of the row, or a gap between groups
    }
    const unsigned ub = viewUnitBits();
    column = swapUnit(unit, units) * ub;
    bit = rowStartOf(row) + column;
    return true;
}

bool BitView::viewportEvent(QEvent* event) {
    if (event->type() == QEvent::Leave) {
        emit pointerMoved(false, 0, 0, 0);
    }
    return QAbstractScrollArea::viewportEvent(event);
}

// ---- scrolling ----------------------------------------------------------------------------------

void BitView::updateScrollBars() {
    const std::uint64_t rows = rowCount();
    const std::uint64_t visible = visibleRows();
    m_mapper.setMaxTopRow(rows > visible ? rows - visible : 0);

    QScrollBar* v = verticalScrollBar();
    m_syncingSlider = true;
    v->setRange(0, m_mapper.sliderMaximum());
    if (m_mapper.isScaled()) {
        const double fraction = static_cast<double>(visible) / static_cast<double>(m_mapper.maxTopRow());
        v->setPageStep(std::max(1, static_cast<int>(fraction * ScrollMapper::kMaxSlider)));
        v->setSingleStep(1);
    } else {
        v->setPageStep(static_cast<int>(visible));
        v->setSingleStep(1);
    }
    m_syncingSlider = false;

    const long long dataWidth = static_cast<long long>(std::ceil(columnX(layout().columns()))) + 2 * kPad;
    const int avail = std::max(0, viewport()->width() - gutterWidth());
    QScrollBar* h = horizontalScrollBar();
    h->setRange(0, static_cast<int>(std::clamp<long long>(dataWidth - avail, 0, 1 << 30)));
    h->setPageStep(std::max(1, avail));
    h->setSingleStep(std::max(1, static_cast<int>(m_charWidth)));

    setTopRow(std::min(m_topRow, m_mapper.maxTopRow()));
}

void BitView::setTopRow(std::uint64_t row) {
    m_topRow = std::min(row, m_mapper.maxTopRow());
    m_syncingSlider = true;
    verticalScrollBar()->setValue(m_mapper.sliderForTopRow(m_topRow));
    m_syncingSlider = false;
    viewport()->update();
    emit topRowChanged();
}

void BitView::onVerticalSlider(int value) {
    if (m_syncingSlider) {
        return;
    }
    m_topRow = m_mapper.topRowForSlider(value);
    viewport()->update();
    emit topRowChanged();
}

void BitView::scrollRows(long long delta) {
    if (delta < 0) {
        const std::uint64_t up = static_cast<std::uint64_t>(-delta);
        setTopRow(m_topRow > up ? m_topRow - up : 0);
    } else {
        setTopRow(m_topRow + static_cast<std::uint64_t>(delta));
    }
}

void BitView::ensureCursorVisible() {
    if (rowCount() == 0) {
        return;
    }
    const std::uint64_t row = rowOfPos(m_cursor);
    const std::uint64_t visible = visibleRows();
    if (row < m_topRow) {
        setTopRow(row);
    } else if (row >= m_topRow + visible) {
        setTopRow(row - visible + 1);
    }

    // Horizontal
    const auto x = static_cast<long long>(columnX(displayColumnOf(m_cursor))) + kPad;
    const int cw = static_cast<int>(std::ceil(m_charWidth));
    const int avail = viewport()->width() - gutterWidth();
    QScrollBar* h = horizontalScrollBar();
    if (x < h->value()) {
        h->setValue(static_cast<int>(std::max(0LL, x - kPad)));
    } else if (x + cw > h->value() + avail) {
        h->setValue(static_cast<int>(x + cw - avail + kPad));
    }
}

void BitView::goTo(BitPos pos, bool extendSelection) {
    moveCursor(snapToUnit(pos), extendSelection);
}

void BitView::moveCursor(BitPos pos, bool extend) {
    m_cleared = false;
    m_cursor = pos;
    if (!extend) {
        m_anchor = pos;
    }
    ensureCursorVisible();
    viewport()->update();
    emit cursorChanged();
}

// ---- input --------------------------------------------------------------------------------------

void BitView::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space && event->modifiers() == Qt::NoModifier) {
        if (!event->isAutoRepeat()) {
            m_spaceHand = true;
            updateCursorShape();
        }
        return;
    }
    if (rowCount() == 0) {
        QAbstractScrollArea::keyPressEvent(event);
        return;
    }
    const bool extend = event->modifiers() & Qt::ShiftModifier;
    const bool ctrl = event->modifiers() & Qt::ControlModifier;
    const std::uint64_t page = visibleRows();
    const std::uint64_t rows = rowCount();
    const std::uint64_t row = rowOfPos(m_cursor);
    const BitPos first = rowStartOf(0);
    const BitPos last = lastUnitStart();
    BitPos target = m_cursor;

    const unsigned ub = viewUnitBits();
    const BitPos rs = rowStartOf(row);
    const std::uint64_t n = unitsInRow(row);
    // Displayed position of the cursor in its row (differs from bit order only for TBCD).
    const std::uint64_t shown = swapUnit((m_cursor - rs) / ub, n);
    auto unitAtShown = [&](std::uint64_t r, std::uint64_t d) {
        return rowStartOf(r) + swapUnit(d, unitsInRow(r)) * ub;
    };
    // Same column in another row (clamped to that row's length).
    auto sameColumn = [&](std::uint64_t r) {
        const BitPos start = rowStartOf(r);
        return start + std::min<std::uint64_t>((m_cursor - rs) / ub, unitsInRow(r) - 1) * ub;
    };

    switch (event->key()) {
    case Qt::Key_Left:
        if (shown > 0) {
            target = unitAtShown(row, shown - 1);
        } else if (row > 0) {
            target = unitAtShown(row - 1, unitsInRow(row - 1) - 1);
        }
        break;
    case Qt::Key_Right:
        if (shown + 1 < n) {
            target = unitAtShown(row, shown + 1);
        } else if (row + 1 < rows) {
            target = unitAtShown(row + 1, 0);
        }
        break;
    case Qt::Key_Up:
        if (ctrl) {
            scrollRows(-1);
            return;
        }
        target = row > 0 ? sameColumn(row - 1) : m_cursor;
        break;
    case Qt::Key_Down:
        if (ctrl) {
            scrollRows(1);
            return;
        }
        target = row + 1 < rows ? sameColumn(row + 1) : m_cursor;
        break;
    case Qt::Key_PageUp:
        target = sameColumn(row > page ? row - page : 0);
        break;
    case Qt::Key_PageDown:
        target = row + page < rows ? sameColumn(row + page) : last;
        break;
    case Qt::Key_Home:
        target = ctrl ? first : unitAtShown(row, 0);
        break;
    case Qt::Key_End:
        target = ctrl ? last : unitAtShown(row, n - 1);
        break;
    default:
        QAbstractScrollArea::keyPressEvent(event);
        return;
    }
    moveCursor(target, extend);
}

void BitView::setInteraction(Interaction mode) {
    m_interaction = mode;
    updateCursorShape();
}

void BitView::updateCursorShape() {
    if (handActive() || m_panning) {
        viewport()->setCursor(m_panning ? Qt::ClosedHandCursor : Qt::OpenHandCursor);
    } else if (m_interaction == Interaction::Zoom) {
        // A magnifier with the hot spot in the middle of its lens.
        static const QCursor magnifier(lineIcon(QStringLiteral("zoom-in")).pixmap(24, 24), 10, 10);
        viewport()->setCursor(magnifier);
    } else {
        viewport()->setCursor(Qt::IBeamCursor);
    }
}

void BitView::panBy(qreal dx, qreal dy) {
    QScrollBar* h = horizontalScrollBar();
    h->setValue(h->value() - qRound(dx));
    // Vertical movement in whole rows; keep the remainder so slow drags still move.
    const qreal rows = m_panRowRemainder - dy / m_lineHeight;
    const auto whole = static_cast<long long>(rows);
    m_panRowRemainder = rows - static_cast<qreal>(whole);
    if (whole != 0) {
        scrollRows(whole);
    }
}

void BitView::inertiaStep() {
    panBy(m_panVelocity.x() * 16, m_panVelocity.y() * 16);
    m_panVelocity *= 0.92;
    if (std::abs(m_panVelocity.x()) < 0.02 && std::abs(m_panVelocity.y()) < 0.02) {
        m_inertiaTimer.stop();
    }
}

void BitView::keyReleaseEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        m_spaceHand = false;
        updateCursorShape();
        return;
    }
    QAbstractScrollArea::keyReleaseEvent(event);
}

void BitView::focusOutEvent(QFocusEvent* event) {
    m_spaceHand = false;
    updateCursorShape();
    QAbstractScrollArea::focusOutEvent(event);
}

void BitView::mousePressEvent(QMouseEvent* event) {
    m_inertiaTimer.stop();
    const bool pan = event->button() == Qt::MiddleButton || (event->button() == Qt::LeftButton && handActive());
    if (pan) {
        setFocus();
        m_panning = true;
        m_panLast = event->position();
        m_panLastTime = event->timestamp();
        m_panVelocity = {};
        m_panRowRemainder = 0;
        updateCursorShape();
        return;
    }
    if (event->button() != Qt::LeftButton || rowCount() == 0) {
        return;
    }
    setFocus();
    if (m_interaction == Interaction::Zoom) {
        m_zoomDragging = true;
        m_zoomStart = m_zoomEnd = event->position().toPoint();
        return;
    }
    // Ctrl adds a new selection and keeps the current one; a plain click starts over.
    if (event->modifiers() & Qt::ControlModifier) {
        keepSelection();
    } else if (!(event->modifiers() & Qt::ShiftModifier)) {
        m_extra.clear();
    }
    const QPoint pos = event->position().toPoint();
    if (pos.x() < gutterWidth()) {
        // Click in the offset gutter selects the whole row.
        const BitPos bit = bitAt(QPoint(gutterWidth() + kPad, pos.y()));
        const std::uint64_t row = rowOfPos(bit);
        if (!(event->modifiers() & Qt::ShiftModifier)) {
            m_anchor = rowStartOf(row);
        }
        moveCursor(snapToUnit(rowStartOf(row) + rowBitsOf(row) - 1), true);
        return;
    }
    if (event->modifiers() & Qt::AltModifier) {
        setSelectTool(SelectTool::Box);
    }
    moveCursor(bitAt(pos), (event->modifiers() & Qt::ShiftModifier) && !(event->modifiers() & Qt::ControlModifier));
    m_dragging = true;
    m_lastMousePos = pos;
    m_autoScrollTimer.start();
}

void BitView::mouseMoveEvent(QMouseEvent* event) {
    {
        std::uint64_t row = 0, column = 0;
        BitPos bit = 0;
        const bool over = dataAt(event->position().toPoint(), row, column, bit);
        emit pointerMoved(over, row, column, bit);
    }
    if (m_panning) {
        const QPointF delta = event->position() - m_panLast;
        const qint64 dt = std::max<qint64>(1, static_cast<qint64>(event->timestamp()) - m_panLastTime);
        // Smoothed velocity for the glide after release.
        m_panVelocity = m_panVelocity * 0.6 + (delta / static_cast<qreal>(dt)) * 0.4;
        m_panLast = event->position();
        m_panLastTime = event->timestamp();
        panBy(delta.x(), delta.y());
        return;
    }
    if (m_zoomDragging) {
        m_zoomEnd = event->position().toPoint();
        viewport()->update();
        return;
    }
    if (!m_dragging) {
        return;
    }
    m_lastMousePos = event->position().toPoint();
    moveCursor(bitAt(m_lastMousePos), true);
}

void BitView::mouseReleaseEvent(QMouseEvent* event) {
    if (m_panning && (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton)) {
        m_panning = false;
        updateCursorShape();
        // Glide on if the view was still moving when the button was released.
        const bool recent = static_cast<qint64>(event->timestamp()) - m_panLastTime < 80;
        if (recent && std::hypot(m_panVelocity.x(), m_panVelocity.y()) > 0.3) {
            m_inertiaTimer.start();
        }
        return;
    }
    if (m_zoomDragging && event->button() == Qt::LeftButton) {
        m_zoomDragging = false;
        m_zoomEnd = event->position().toPoint();
        const QRect r = QRect(m_zoomStart, m_zoomEnd).normalized();
        if (r.width() < 6 && r.height() < 6) {
            // A click: zoom in at that point (Alt+click: out).
            zoomAt((event->modifiers() & Qt::AltModifier) ? -1 : 1, m_zoomEnd);
        } else {
            zoomToRect(r);
        }
        viewport()->update();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        m_dragging = false;
        m_autoScrollTimer.stop();
    }
}

void BitView::autoScroll() {
    if (!m_dragging) {
        m_autoScrollTimer.stop();
        return;
    }
    const QRect r = viewport()->rect();
    if (m_lastMousePos.y() < r.top() || m_lastMousePos.y() > r.bottom() || m_lastMousePos.x() > r.right()) {
        moveCursor(bitAt(m_lastMousePos), true);
    }
}

void BitView::wheelEvent(QWheelEvent* event) {
    m_inertiaTimer.stop();
    const int delta = event->angleDelta().y();
    if (event->modifiers() & Qt::ControlModifier) {
        if (delta != 0) {
            zoomAt(delta > 0 ? 1 : -1, event->position().toPoint());
        }
        event->accept();
        return;
    }
    if (event->modifiers() & Qt::ShiftModifier || event->angleDelta().x() != 0) {
        const int dx = event->angleDelta().x() != 0 ? event->angleDelta().x() : delta;
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - dx);
        event->accept();
        return;
    }
    // 3 rows per wheel notch (120 units), with remainder for high-resolution wheels.
    m_wheelRemainder += delta;
    const int rows = m_wheelRemainder / 40;
    m_wheelRemainder -= rows * 40;
    if (rows != 0) {
        scrollRows(-rows);
    }
    event->accept();
}

// ---- painting -----------------------------------------------------------------------------------

void BitView::paintEvent(QPaintEvent*) {
    QPainter p(viewport());
    const QPalette& pal = palette();
    const QRect area = viewport()->rect();
    p.fillRect(area, pal.base());

    if (!m_source || rowCount() == 0) {
        if (m_source) {
            p.setPen(pal.color(QPalette::PlaceholderText));
            p.drawText(area, Qt::AlignCenter, tr("No data to show"));
            return;
        }
        // Welcome screen
        const int iconSize = std::min(96, area.height() / 4);
        const QPoint c = area.center();
        paintAppIcon(p, QRectF(c.x() - iconSize / 2.0, c.y() - iconSize - 24, iconSize, iconSize));
        QFont title = QApplication::font();
        title.setPointSizeF(title.pointSizeF() * 1.8);
        title.setBold(true);
        p.setFont(title);
        p.setPen(pal.color(QPalette::Text));
        const int titleHeight = QFontMetrics(title).height();
        p.drawText(QRect(area.left(), c.y() - 12, area.width(), titleHeight), Qt::AlignHCenter, tr("BitDigger"));
        const QFont body = QApplication::font();
        p.setFont(body);
        p.setPen(pal.color(QPalette::PlaceholderText));
        p.drawText(QRect(area.left(), c.y() - 4 + titleHeight, area.width(), 3 * QFontMetrics(body).height()),
                   Qt::AlignHCenter,
                   tr("Open a binary file with Ctrl+O, or drop it here.\nFiles of any size open instantly."));
        return;
    }

    const int gw = gutterWidth();
    p.fillRect(QRect(0, 0, gw, area.height()), pal.color(QPalette::AlternateBase));
    p.setPen(blend(pal.color(QPalette::Text), pal.color(QPalette::Base), 0.8));
    p.drawLine(gw - 1, 0, gw - 1, area.height());
    paintGutterLabels(p);

    const int hscroll = horizontalScrollBar()->value();
    const int avail = area.width() - gw;
    const std::uint64_t firstCol = static_cast<std::uint64_t>(std::max(0, hscroll - kPad) / m_charWidth);
    const std::uint64_t lastCol = firstCol + static_cast<std::uint64_t>(avail / m_charWidth) + 2;

    p.setClipRect(QRect(gw, 0, avail, area.height()));
    if (m_format == DisplayFormat::Image) {
        // Neutral blue-gray where there are no bits, so empty space never looks like 0 or 1 bits.
        p.fillRect(QRect(gw, 0, avail, area.height()), imageBackground());
        paintImageRows(p, firstCol, lastCol);
        paintBitGrid(p, firstCol, lastCol);
        paintByteBoundaries(p, firstCol, lastCol);
        paintFields(p, true);
        paintSelection(p, true);
    } else {
        paintFields(p, false);
        paintTextRows(p, firstCol, lastCol);
    }
    paintPadding(p);
    paintMarks(p);
    paintCursor(p);
    if (m_zoomDragging) {
        // The rectangle the Zoom tool will fill the view with.
        p.setClipping(false);
        const QRect r = QRect(m_zoomStart, m_zoomEnd).normalized();
        QColor fill = palette().color(QPalette::Highlight);
        fill.setAlpha(40);
        p.fillRect(r, fill);
        p.setPen(QPen(palette().color(QPalette::Highlight), 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawRect(r.adjusted(0, 0, -1, -1));
    }
}

void BitView::paintGutterLabels(QPainter& p) {
    const QPalette& pal = palette();
    p.setFont(font());
    p.setPen(blend(pal.color(QPalette::Text), pal.color(QPalette::Base), 0.55));
    const std::uint64_t rows = rowCount();
    // In Image mode rows can be 1 px tall: label only every Nth row (N a power of two) so labels fit.
    std::uint64_t every = 1;
    while (static_cast<std::uint64_t>(m_lineHeight) * every < static_cast<std::uint64_t>(m_fontLineHeight)) {
        every *= 2;
    }
    const int tickX = gutterWidth() - 1;
    const std::uint64_t lines = static_cast<std::uint64_t>(viewport()->height() / m_lineHeight) + 1;
    const std::uint64_t first = (m_topRow + every - 1) / every * every;
    for (std::uint64_t row = first; row < m_topRow + lines && row < rows; row += every) {
        const int y = static_cast<int>(row - m_topRow) * m_lineHeight;
        p.drawText(kPad, y + m_ascent, offsetText(row));
        if (const int lc = lengthChars()) { // the packet length, right-aligned after the offset
            const QString text = lengthText(rowLength(row));
            const qreal x = kPad + (gutterChars() + 2 + lc) * m_fontCharWidth - static_cast<qreal>(text.size()) * m_fontCharWidth;
            const QPen keep = p.pen();
            p.setPen(blend(accentColor(), pal.color(QPalette::Base), 0.15));
            p.drawText(QPointF(x, y + m_ascent), text);
            p.setPen(keep);
        }
        if (every > 1) {
            p.drawLine(tickX - 4, y, tickX, y);
        }
    }
}

void BitView::paintTextRows(QPainter& p, std::uint64_t firstCol, std::uint64_t lastCol) {
    const QPalette& pal = palette();
    p.setFont(font());
    const QColor textColor = pal.color(QPalette::Text);
    const QColor baseColor = pal.color(QPalette::Base);
    const bool dark = baseColor.lightnessF() < 0.5;
    // One color per character style: normal, dim (partial / non-printable), invalid, special (BCD filler/sign).
    enum Style { Normal, Dim, Invalid, Special, StyleCount };
    const QColor colors[StyleCount] = {textColor, blend(textColor, baseColor, 0.55),
                                       dark ? QColor(255, 110, 100) : QColor(200, 30, 30),
                                       dark ? QColor(110, 170, 255) : QColor(30, 90, 200)};
    auto styleOf = [](char flag) {
        switch (flag) {
        case UnitNormal:
            return Normal;
        case UnitInvalid:
            return Invalid;
        case UnitSpecial:
            return Special;
        default:
            return Dim;
        }
    };
    const QColor selBg = pal.color(QPalette::Highlight);
    const QColor selText = pal.color(QPalette::HighlightedText);
    const QRect dataClip = p.clipBoundingRect().toAlignedRect();

    const RowLayout lay = layout();
    const unsigned ub = lay.unitBits;
    const std::uint64_t gu = lay.groupUnits();
    const bool swap = swapActive();
    const qreal xData = gutterWidth() + kPad - horizontalScrollBar()->value();
    const std::vector<BitSelection> sels = selections();
    const std::uint64_t rows = rowCount();
    const std::uint64_t linesToDraw = static_cast<std::uint64_t>(viewport()->height() / m_lineHeight) + 1;
    QString texts[StyleCount];

    for (std::uint64_t i = 0; i < linesToDraw && m_topRow + i < rows; ++i) {
        const std::uint64_t row = m_topRow + i;
        const int y = static_cast<int>(i) * m_lineHeight;
        const BitPos rs = rowStartOf(row);
        const std::uint64_t bits = rowBitsOf(row);
        const std::uint64_t n = (bits + ub - 1) / ub;

        std::uint64_t uA = lay.unitAtColumn(firstCol);
        if (uA >= n) {
            continue;
        }
        std::uint64_t uB = std::min(lay.unitAtColumn(lastCol), n - 1);
        if (swap) { // render whole pairs so they can be swapped
            uA &= ~std::uint64_t{1};
            uB = std::min(uB | 1, n - 1);
        }
        const BitPos visStart = rs + uA * ub;
        const BitPos visEnd = std::min<BitPos>(rs + (uB + 1) * ub, rs + bits);
        renderRow(*m_source, visStart, visEnd - visStart, m_format, m_rowText, &m_rowFlags, &m_bcdTable);
        if (swap) {
            swapUnitPairs(m_rowText);
            swapUnitPairs(m_rowFlags);
        }

        for (QString& t : texts) {
            t.clear();
        }
        for (std::uint64_t u = uA, k = 0; u <= uB && k < m_rowText.size(); ++u, ++k) {
            if (gu && u > uA && u % gu == 0) {
                for (QString& t : texts) {
                    t += QLatin1Char(' ');
                }
            }
            const int style = styleOf(m_rowFlags[k]);
            for (int st = 0; st < StyleCount; ++st) {
                texts[st] += st == style ? QLatin1Char(m_rowText[k]) : QLatin1Char(' ');
            }
        }
        const QPointF textPos(xData + columnX(lay.columnOfUnit(uA)), y + m_ascent);

        // Selection: one span, or (TBCD) one cell per selected unit at its displayed position.
        QRegion selRegion;
        std::uint64_t s0 = 0, s1 = 0;
        for (const BitSelection& sel : sels) {
            if (!selectedUnits(sel, row, s0, s1)) {
                continue;
            }
            auto cellRect = [&](std::uint64_t c0, std::uint64_t c1) {
                const int x0 = qRound(xData + columnX(lay.columnOfUnit(c0)));
                const int x1 = qRound(xData + columnX(lay.columnOfUnit(c1) + 1));
                return QRect(x0, y, x1 - x0, m_lineHeight);
            };
            if (!swap) {
                selRegion += cellRect(s0, s1);
            } else {
                for (std::uint64_t u = std::max(s0, uA); u <= std::min(s1, uB); ++u) {
                    const std::uint64_t d = swapUnit(u, n);
                    selRegion += cellRect(d, d);
                }
            }
        }
        if (!selRegion.isEmpty()) {
            selRegion &= dataClip;
            for (const QRect& r : selRegion) {
                p.fillRect(r, selBg);
            }
        }

        for (int st = 0; st < StyleCount; ++st) {
            p.setPen(colors[st]);
            p.drawText(textPos, texts[st]);
        }
        if (!selRegion.isEmpty()) {
            p.save();
            p.setClipRegion(selRegion);
            p.setPen(selText);
            for (const QString& t : texts) {
                p.drawText(textPos, t);
            }
            p.restore();
        }
    }
}

void BitView::paintMarks(QPainter& p) {
    const std::uint64_t rows = rowCount();
    const std::uint64_t lines = std::min<std::uint64_t>(visibleRows() + 1, rows - m_topRow);
    if (lines == 0) {
        return;
    }
    // Rows are contiguous in the file unless the view is sorted: then ask for each row separately.
    if (!m_order) {
        m_providedMarks.clear();
        if (m_markProvider) {
            const std::uint64_t lastRow = m_topRow + lines - 1;
            m_markProvider(rowStartOf(m_topRow), rowStartOf(lastRow) + rowBitsOf(lastRow), m_providedMarks);
        }
        for (std::uint64_t row = m_topRow; row < m_topRow + lines; ++row) {
            paintMarkRow(p, m_providedMarks, row);
        }
    } else if (m_markProvider) {
        for (std::uint64_t row = m_topRow; row < m_topRow + lines; ++row) {
            m_providedMarks.clear();
            m_markProvider(rowStartOf(row), rowStartOf(row) + rowBitsOf(row), m_providedMarks);
            paintMarkRow(p, m_providedMarks, row);
        }
    }
    for (std::uint64_t row = m_topRow; row < m_topRow + lines; ++row) {
        paintMarkRow(p, m_marks, row);
    }
}

void BitView::paintMarkRow(QPainter& p, const std::vector<Mark>& marks, std::uint64_t row) {
    if (marks.empty()) {
        return;
    }
    const RowLayout lay = layout();
    const unsigned ub = lay.unitBits;
    const qreal xData = gutterWidth() + kPad - horizontalScrollBar()->value();
    const bool image = m_format == DisplayFormat::Image;
    const BitPos rs = rowStartOf(row);
    const BitPos re = rs + rowBitsOf(row);
    const qreal y = static_cast<qreal>(row - m_topRow) * m_lineHeight;

    // Marks are sorted by start; skip those that start too early to reach this row.
    std::uint64_t reach = 1;
    for (const Mark& m : marks) {
        reach = std::max(reach, m.length);
    }
    auto it = std::lower_bound(marks.begin(), marks.end(), rs > reach ? rs - reach : 0,
                               [](const Mark& m, BitPos pos) { return m.start < pos; });
    for (; it != marks.end() && it->start < re; ++it) {
        const Mark& mark = *it;
        const BitPos markEnd = mark.start + std::max<std::uint64_t>(mark.length, 1);
        if (markEnd <= rs) {
            continue;
        }
        const std::uint64_t s0 = (std::max(mark.start, rs) - rs) / ub;
        const std::uint64_t s1 = (std::min(markEnd, re) - 1 - rs) / ub;
        const qreal x0 = xData + columnX(lay.columnOfUnit(s0));
        const qreal x1 = xData + columnX(lay.columnOfUnit(s1) + 1);
        if (image || mark.fill) {
            QColor c = mark.color;
            c.setAlpha(image ? 110 : 80);
            p.fillRect(QRectF(x0, y, x1 - x0, m_lineHeight), c);
        } else {
            p.fillRect(QRectF(x0, y + m_lineHeight - 2, x1 - x0, 2), mark.color);
        }
        if (!mark.fill && mark.start >= rs) {
            // Gutter marker on the row where a bookmark starts.
            p.save();
            p.setClipping(false);
            p.fillRect(QRectF(0, y, 4, std::max(m_lineHeight, 3)), mark.color);
            p.restore();
        }
    }
}

void BitView::paintImageRows(QPainter& p, std::uint64_t firstCol, std::uint64_t lastCol) {
    const RowLayout lay = layout(); // no groups in Image mode: column == unit
    const unsigned ub = lay.unitBits;
    const std::uint64_t unitsPerRow = lay.unitsPerRow();
    if (firstCol >= unitsPerRow) {
        return;
    }
    const std::uint64_t uA = firstCol;
    const std::uint64_t uB = std::min(lastCol, unitsPerRow - 1);
    const std::uint64_t rows = rowCount();
    const std::uint64_t lines =
        std::min<std::uint64_t>(static_cast<std::uint64_t>(viewport()->height() / m_lineHeight) + 1,
                                rows - m_topRow);
    const int cols = static_cast<int>(uB - uA + 1);
    if (m_image.width() != cols || m_image.height() != static_cast<int>(lines)) {
        m_image = QImage(cols, static_cast<int>(lines), QImage::Format_RGB32);
    }
    m_grayBuffer.resize(static_cast<std::size_t>(cols));
    const QRgb noData = imageBackground().rgb();

    for (std::uint64_t i = 0; i < lines; ++i) {
        const std::uint64_t row = m_topRow + i;
        auto* line = reinterpret_cast<QRgb*>(m_image.scanLine(static_cast<int>(i)));
        const BitPos rs = rowStartOf(row);
        const std::uint64_t bits = rowBitsOf(row);
        const std::uint64_t unitsInRow = (bits + ub - 1) / ub;
        std::uint64_t n = 0;
        if (uA < unitsInRow) {
            const BitPos visStart = rs + uA * ub;
            const BitPos visEnd = std::min<BitPos>(rs + (uB + 1) * ub, rs + bits);
            n = renderGray(*m_source, visStart, visEnd - visStart, ub, m_oneIsWhite, m_grayBuffer.data());
        }
        for (std::uint64_t k = 0; k < n; ++k) {
            const int g = m_grayBuffer[k];
            line[k] = qRgb(g, g, g);
        }
        std::fill(line + n, line + cols, noData);
    }

    // Integer pixel size: scaling keeps hard edges (no smoothing).
    const qreal x = gutterWidth() + kPad - horizontalScrollBar()->value() + columnX(uA);
    p.drawImage(QRectF(x, 0, cols * m_charWidth, static_cast<qreal>(lines) * m_lineHeight), m_image);
}

void BitView::paintSelection(QPainter& p, bool translucent) {
    for (const BitSelection& sel : selections()) {
        // A single selected unit is shown by the cursor alone.
        if (isRealSelection(sel)) {
            paintSelection(p, translucent, sel);
        }
    }
}

void BitView::paintSelection(QPainter& p, bool translucent, const BitSelection& sel) {
    QColor color = palette().color(QPalette::Highlight);
    if (translucent) {
        color.setAlpha(110);
    }
    const RowLayout lay = layout();
    const qreal xData = gutterWidth() + kPad - horizontalScrollBar()->value();
    const std::uint64_t last = std::min(m_topRow + visibleRows() + 1, rowCount());
    for (std::uint64_t row = m_topRow; row < last; ++row) {
        std::uint64_t s0 = 0, s1 = 0;
        if (!selectedUnits(sel, row, s0, s1)) {
            continue;
        }
        const qreal x0 = xData + columnX(lay.columnOfUnit(s0));
        const qreal x1 = xData + columnX(lay.columnOfUnit(s1) + 1);
        const int y = static_cast<int>(row - m_topRow) * m_lineHeight;
        p.fillRect(QRectF(x0, y, x1 - x0, m_lineHeight), color);
    }
}

void BitView::paintCursor(QPainter& p) {
    const std::uint64_t row = rowOfPos(m_cursor);
    if (row < m_topRow || row > m_topRow + visibleRows() || m_cursor < m_geometry.shift) {
        return;
    }
    const qreal cx = gutterWidth() + kPad - horizontalScrollBar()->value() + columnX(displayColumnOf(m_cursor));
    const qreal y = static_cast<qreal>(row - m_topRow) * m_lineHeight;
    const QPalette& pal = palette();
    p.setBrush(Qt::NoBrush);
    if (m_format == DisplayFormat::Image) {
        // Two-tone frame around the pixel, visible on both black and white.
        const QRectF cell(cx, y, m_charWidth, m_lineHeight);
        QPen outer(pal.color(QPalette::Highlight));
        outer.setWidth(2);
        p.setPen(outer);
        p.drawRect(cell.adjusted(-2, -2, 2, 2));
        p.setPen(QPen(Qt::white, 1));
        p.drawRect(cell.adjusted(-0.5, -0.5, 0.5, 0.5));
        return;
    }
    const QColor textColor = pal.color(QPalette::Text);
    p.setPen(QPen(hasFocus() ? textColor : blend(textColor, pal.color(QPalette::Base), 0.55), 1));
    p.drawRect(QRectF(cx + 0.5, y + 0.5, m_charWidth - 1, m_lineHeight - 1));
}

void BitView::paintRuler(QPainter& p, const QRect& rect) {
    const QPalette& pal = palette();
    const QColor textColor = pal.color(QPalette::Text);
    p.fillRect(rect, pal.color(QPalette::AlternateBase));
    p.setPen(blend(textColor, pal.color(QPalette::Base), 0.8));
    p.drawLine(rect.left(), rect.bottom(), rect.right(), rect.bottom());
    if (!m_source || rowCount() == 0) {
        return;
    }
    p.setFont(font());
    const int gw = gutterWidth();
    const QColor labelColor = blend(textColor, pal.color(QPalette::Base), 0.45);
    p.setPen(labelColor);
    const QString unitLabel = m_order ? tr("sorted") : m_offsetStyle == OffsetStyle::RowNumber ? tr("frame") : tr("offset");
    p.drawText(QRect(kPad, 0, gw - 2 * kPad, m_fontLineHeight + 2), Qt::AlignVCenter | Qt::AlignLeft, unitLabel);
    p.drawText(QRect(kPad, m_fontLineHeight + 3, gw - 2 * kPad, m_fontLineHeight), Qt::AlignVCenter | Qt::AlignLeft,
               tr("fields"));
    if (lengthChars()) { // heading of the Length column, right-aligned over it
        p.drawText(QRect(kPad, 0, gw - 2 * kPad, m_fontLineHeight + 2), Qt::AlignVCenter | Qt::AlignRight,
                   m_lengthFormat == LengthFormat::BitsDecimal ? tr("bits") : tr("bytes"));
    }
    p.setClipRect(QRect(gw, 0, rect.width() - gw, rect.height()));

    // Label the bit offset inside the row. The step starts at one group (text) or one unit (image) and
    // doubles until labels no longer overlap.
    const RowLayout lay = layout();
    const std::uint64_t units = lay.unitsPerRow();
    const qreal minSpacing = (QString::number(m_geometry.rowBits).size() + 1) * m_fontCharWidth;
    std::uint64_t step = lay.groupUnits() ? lay.groupUnits() : 1;
    while (step < units && columnX(lay.columnOfUnit(step)) < minSpacing) {
        step *= 2;
    }
    const qreal xData = gw + kPad - horizontalScrollBar()->value();
    const std::uint64_t firstUnit = lay.unitAtColumn(
        static_cast<std::uint64_t>(std::max(0, horizontalScrollBar()->value() - kPad) / m_charWidth));
    for (std::uint64_t u = firstUnit / step * step; u < units; u += step) {
        const qreal x = xData + columnX(lay.columnOfUnit(u));
        if (x > rect.right()) {
            break;
        }
        p.drawText(QPointF(x, m_ascent + 2), QString::number(shownIndex(u * lay.unitBits)));
        if (m_format == DisplayFormat::Image) {
            p.drawLine(QPointF(x, m_fontLineHeight + 1), QPointF(x, m_fontLineHeight + 3));
        }
    }

    // Column statistics strip
    if (columnStatsShown()) {
        const qreal top = 2 * m_fontLineHeight + 5;
        const QColor base = pal.color(QPalette::Base);
        const unsigned ub = viewUnitBits();
        const std::uint64_t lastUnit = std::min<std::uint64_t>(units, lay.unitAtColumn(static_cast<std::uint64_t>(
                                                                           std::max(0, horizontalScrollBar()->value() + rect.width()) / m_charWidth)) + 2);
        for (std::uint64_t u = firstUnit; u < lastUnit; ++u) {
            const std::uint64_t first = u * ub;
            const std::uint64_t len = std::min<std::uint64_t>(ub, m_geometry.rowBits - std::min(first, m_geometry.rowBits));
            qreal x0 = 0, x1 = 0;
            if (len == 0 || !fieldSpan(first, len, x0, x1)) {
                continue;
            }
            const qreal w = (x1 - x0) / qreal(len);
            for (std::uint64_t k = 0; k < len; ++k) {
                const std::size_t c = static_cast<std::size_t>(first + k);
                QColor color;
                switch (m_columnKinds[c]) {
                case ColumnKind::Constant:
                    color = m_columnStats->ones[c] >= 0.5f ? QColor(0x5b, 0x62, 0x70) : QColor(0xc8, 0xcd, 0xd5);
                    break;
                case ColumnKind::Counter:
                    color = QColor(0x2e, 0x9d, 0x5b);
                    break;
                case ColumnKind::Random:
                    color = QColor(0xd6, 0x45, 0x41);
                    break;
                case ColumnKind::Varying: {
                    const double p = std::clamp<double>(m_columnStats->ones[c], 1e-9, 1 - 1e-9);
                    const double h = -(p * std::log2(p) + (1 - p) * std::log2(1 - p));
                    color = blend(base, QColor(0xf0, 0xa0, 0x30), 0.35 + 0.65 * h);
                    break;
                }
                }
                p.fillRect(QRectF(x0 + k * w, top, std::max<qreal>(w, 1.0), kStatsStrip), color);
            }
        }
    }

    // Field bands
    const QRectF band(0, m_fontLineHeight + 3, 0, m_fontLineHeight);
    auto drawBand = [&](std::uint64_t offset, std::uint64_t length, QColor color, const QString& name, bool selected,
                        bool dashed) {
        qreal x0 = 0, x1 = 0;
        if (!fieldSpan(offset, length, x0, x1)) {
            return;
        }
        const QRectF r(x0, band.top(), x1 - x0, band.height());
        QColor fill = color;
        fill.setAlpha(dashed ? 90 : 170);
        p.fillRect(r, fill);
        p.setPen(QPen(selected ? textColor : color.darker(140), selected ? 2 : 1, dashed ? Qt::DashLine : Qt::SolidLine));
        p.drawRect(r.adjusted(0.5, 0.5, -0.5, -0.5));
        p.setPen(textColor);
        const QString label = p.fontMetrics().elidedText(name, Qt::ElideRight, static_cast<int>(r.width()) - 4);
        p.drawText(r.adjusted(2, 0, -2, 0), Qt::AlignVCenter | Qt::AlignLeft, label);
    };
    for (std::size_t i = 0; i < m_fields.size(); ++i) {
        const FieldMark& f = m_fields[i];
        if (m_rulerDrag == RulerDrag::Resize && static_cast<int>(i) == m_dragField) {
            continue;
        }
        drawBand(f.offset, f.length, f.color, f.name, f.selected, false);
    }
    std::uint64_t offset = 0, length = 0;
    if (dragPreview(offset, length)) {
        const bool resizing = m_dragField >= 0;
        drawBand(offset, length,
                 resizing ? m_fields[static_cast<std::size_t>(m_dragField)].color : pal.color(QPalette::Highlight),
                 resizing ? m_fields[static_cast<std::size_t>(m_dragField)].name
                          : tr("%1 bits @ %2").arg(length).arg(offset),
                 false, true);
    }
}

QString BitView::selectionText(std::size_t maxChars) const {
    QString out;
    for (const BitSelection& sel : selections()) {
        if (!m_extra.empty() && !isRealSelection(sel)) {
            continue;
        }
        if (!out.isEmpty()) {
            out += QLatin1Char('\n');
        }
        out += selectionText(sel, maxChars - std::min<std::size_t>(maxChars, static_cast<std::size_t>(out.size())));
        if (static_cast<std::size_t>(out.size()) >= maxChars) {
            break;
        }
    }
    return out;
}

QString BitView::selectionText(const BitSelection& sel, std::size_t maxChars) const {
    QString out;
    if (!m_source || rowCount() == 0) {
        return out;
    }
    if (sel.mode != SelectionMode::Linear) {
        // One line per selected row (or block row), in display order.
        const DisplayFormat format = m_format == DisplayFormat::Image ? DisplayFormat::Binary : m_format;
        std::string line;
        // Rows are walked one by one (consecutive rows would otherwise come as one merged range).
        BitSelection perRow = sel;
        if (sel.mode == SelectionMode::Rows) {
            perRow.mode = SelectionMode::Columns;
            perRow.column = 0;
            perRow.columnBits = m_geometry.rowBits;
        }
        forEachSegment(perRow, m_geometry, m_order.get(), [&](BitPos pos, std::uint64_t bits) {
            renderRow(*m_source, pos, bits, format, line, nullptr, &m_bcdTable);
            if (swapActive()) {
                swapUnitPairs(line);
            }
            if (!out.isEmpty()) {
                out += QLatin1Char('\n');
            }
            out += QString::fromLatin1(line.data(), static_cast<qsizetype>(line.size()));
            return static_cast<std::size_t>(out.size()) < maxChars;
        });
        if (static_cast<std::size_t>(out.size()) > maxChars) {
            out.truncate(static_cast<qsizetype>(maxChars));
        }
        return out;
    }
    // The selection is a bit range of the file, so copy it frame by frame in file order.
    const BitPos s = sel.start;
    const BitPos e = sel.end;
    const RowGeometry& g = m_geometry;
    const unsigned ub = viewUnitBits();
    std::string text;
    for (std::uint64_t frame = g.rowOf(s); frame <= g.rowOf(e - 1); ++frame) {
        const BitPos rs = g.rowStart(frame);
        const std::uint64_t bits = g.bitsInRow(frame);
        const BitPos a = std::max(s, rs);
        const BitPos b = std::min(e, rs + bits);
        if (b <= a) {
            continue;
        }
        if (swapActive()) {
            // Copy what is shown: render the whole row, swap nibble pairs, then cut the displayed span.
            const std::uint64_t n = (bits + ub - 1) / ub;
            renderRow(*m_source, rs, bits, m_format, text, nullptr, &m_bcdTable);
            swapUnitPairs(text);
            std::uint64_t dMin = n, dMax = 0;
            for (std::uint64_t u = (a - rs) / ub; u <= (b - 1 - rs) / ub; ++u) {
                dMin = std::min(dMin, swapUnit(u, n));
                dMax = std::max(dMax, swapUnit(u, n));
            }
            text = text.substr(dMin, dMax - dMin + 1);
        } else {
            renderRow(*m_source, a, b - a, m_format == DisplayFormat::Image ? DisplayFormat::Binary : m_format, text,
                      nullptr, &m_bcdTable);
        }
        if (!out.isEmpty()) {
            out += QLatin1Char('\n');
        }
        out += QString::fromLatin1(text.data(), static_cast<qsizetype>(text.size()));
        if (static_cast<std::size_t>(out.size()) >= maxChars) {
            out.truncate(static_cast<qsizetype>(maxChars));
            break;
        }
    }
    return out;
}

} // namespace bd
