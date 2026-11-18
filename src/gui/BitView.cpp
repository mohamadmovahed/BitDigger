// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/BitView.h"

#include <QFontDatabase>
#include <QKeyEvent>
#include <QPainter>
#include <QScrollBar>

#include <algorithm>
#include <cmath>
#include <limits>

namespace bd {

namespace {
constexpr int kPad = 6;            // horizontal padding (px) around gutter and data
constexpr int kMinPointSize = 6;
constexpr int kMaxPointSize = 48;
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

/// Column ruler above the data: shows the bit offset within the row at group starts.
class BitViewRuler : public QWidget {
public:
    explicit BitViewRuler(BitView* view) : QWidget(view), m_view(view) {}

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        m_view->paintRuler(p, rect());
    }

private:
    BitView* m_view;
};

BitView::BitView(QWidget* parent) : QAbstractScrollArea(parent) {
    m_ruler = new BitViewRuler(this); // created first: font changes below update it

    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setStyleHint(QFont::Monospace);
    mono.setFixedPitch(true);
    setFont(mono);

    setFocusPolicy(Qt::StrongFocus);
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

    updateFontMetrics();
}

// ---- configuration ------------------------------------------------------------------------------

void BitView::setSource(std::shared_ptr<const BitSource> source) {
    m_source = std::move(source);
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
    const std::uint64_t oldRow = m_geometry.rowOf(m_cursor);
    const long long screenLine =
        oldRow >= m_topRow && oldRow < m_topRow + visibleRows() ? static_cast<long long>(oldRow - m_topRow) : 0;

    change();

    m_cursor = snapToUnit(m_cursor);
    m_anchor = snapToUnit(m_anchor);
    updateScrollBars();
    const std::uint64_t newRow = m_geometry.rowOf(m_cursor);
    setTopRow(newRow >= static_cast<std::uint64_t>(screenLine) ? newRow - screenLine : 0);
    ensureCursorVisible();
    m_ruler->update();
    viewport()->update();
    emit cursorChanged();
}

void BitView::setFormat(DisplayFormat format) {
    if (format != m_format) {
        relayout([&] { m_format = format; });
    }
}

void BitView::setRowBits(std::uint64_t bits) {
    bits = std::clamp<std::uint64_t>(bits, 1, kMaxRowBits);
    if (bits != m_geometry.rowBits) {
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
    bits = std::min(bits, m_geometry.rowBits - 1);
    if (bits != m_geometry.shift) {
        relayout([&] { m_geometry.shift = bits; });
    }
}

void BitView::setOffsetStyle(OffsetStyle style) {
    m_offsetStyle = style;
    updateScrollBars();
    m_ruler->update();
    viewport()->update();
}

void BitView::zoom(int steps) {
    QFont f = font();
    const int size = std::clamp(f.pointSize() + steps, kMinPointSize, kMaxPointSize);
    if (size != f.pointSize()) {
        f.setPointSize(size);
        setFont(f); // triggers changeEvent(FontChange)
        emit zoomChanged(size);
    }
}

void BitView::changeEvent(QEvent* event) {
    if (event->type() == QEvent::FontChange) {
        updateFontMetrics();
    }
    QAbstractScrollArea::changeEvent(event);
}

void BitView::updateFontMetrics() {
    const QFontMetrics fm(font());
    m_charWidth = std::max<qreal>(1.0, QFontMetricsF(font()).horizontalAdvance(QLatin1Char('0')));
    m_lineHeight = std::max(1, fm.height());
    m_ascent = fm.ascent();
    setViewportMargins(0, m_lineHeight + 4, 0, 0);
    m_ruler->update();
    updateScrollBars();
    viewport()->update();
}

void BitView::resizeEvent(QResizeEvent* event) {
    QAbstractScrollArea::resizeEvent(event);
    const QRect vp = viewport()->geometry();
    m_ruler->setGeometry(vp.left(), vp.top() - (m_lineHeight + 4), vp.width(), m_lineHeight + 4);
    updateScrollBars();
}

// ---- geometry helpers ---------------------------------------------------------------------------

RowLayout BitView::layout() const {
    return RowLayout{unitBits(m_format), m_geometry.rowBits, m_groupBits};
}

std::uint64_t BitView::visibleRows() const {
    return static_cast<std::uint64_t>(std::max(1, viewport()->height() / m_lineHeight));
}

BitPos BitView::snapToUnit(BitPos pos) const {
    if (m_geometry.rowCount() == 0) {
        return 0;
    }
    pos = std::clamp<BitPos>(pos, m_geometry.shift, m_geometry.totalBits - 1);
    const std::uint64_t row = m_geometry.rowOf(pos);
    const BitPos start = m_geometry.rowStart(row);
    const unsigned ub = unitBits(m_format);
    return start + ((pos - start) / ub) * ub;
}

BitPos BitView::lastUnitStart() const {
    return snapToUnit(m_geometry.totalBits ? m_geometry.totalBits - 1 : 0);
}

std::uint64_t BitView::unitLength(BitPos unitStart) const {
    const std::uint64_t row = m_geometry.rowOf(unitStart);
    const BitPos rowEnd = m_geometry.rowStart(row) + m_geometry.bitsInRow(row);
    return rowEnd > unitStart ? std::min<std::uint64_t>(unitBits(m_format), rowEnd - unitStart) : 0;
}

BitPos BitView::selectionStart() const {
    return std::min(m_cursor, m_anchor);
}

BitPos BitView::selectionEnd() const {
    if (m_geometry.rowCount() == 0) {
        return 0;
    }
    const BitPos last = std::max(m_cursor, m_anchor);
    return last + unitLength(last);
}

int BitView::gutterChars() const {
    switch (m_offsetStyle) {
    case OffsetStyle::ByteHex: {
        const std::uint64_t bytes = m_source ? m_source->byteSize() : 0;
        return std::max(8, digitsOf(bytes, 16)) + 2; // + ".b"
    }
    case OffsetStyle::BitDecimal:
        return digitsOf(m_geometry.totalBits, 10);
    case OffsetStyle::RowNumber:
        return digitsOf(m_geometry.rowCount(), 10);
    }
    return 8;
}

int BitView::gutterWidth() const {
    return static_cast<int>(std::ceil(gutterChars() * m_charWidth)) + 2 * kPad;
}

QString BitView::offsetText(std::uint64_t row) const {
    const BitPos start = m_geometry.rowStart(row);
    switch (m_offsetStyle) {
    case OffsetStyle::ByteHex: {
        const int digits = gutterChars() - 2;
        return QString::fromStdString(formatByteBitHex(start, digits));
    }
    case OffsetStyle::BitDecimal:
        return QString::fromStdString(formatDecimal(start, gutterChars()));
    case OffsetStyle::RowNumber:
        return QString::fromStdString(formatDecimal(row, gutterChars()));
    }
    return {};
}

BitPos BitView::bitAt(const QPoint& p) const {
    const std::uint64_t rows = m_geometry.rowCount();
    if (rows == 0) {
        return 0;
    }
    const int line = p.y() >= 0 ? p.y() / m_lineHeight : -1 - (-p.y() - 1) / m_lineHeight;
    long long row = static_cast<long long>(m_topRow) + line;
    row = std::clamp<long long>(row, 0, static_cast<long long>(rows - 1));

    const int xRel = p.x() - gutterWidth() - kPad + horizontalScrollBar()->value();
    const std::uint64_t column = xRel > 0 ? static_cast<std::uint64_t>(xRel / m_charWidth) : 0;
    const unsigned ub = unitBits(m_format);
    const std::uint64_t unitsInRow = (m_geometry.bitsInRow(row) + ub - 1) / ub;
    const std::uint64_t unit = std::min(layout().unitAtColumn(column), unitsInRow - 1);
    return m_geometry.rowStart(row) + unit * ub;
}

// ---- scrolling ----------------------------------------------------------------------------------

void BitView::updateScrollBars() {
    const std::uint64_t rows = m_geometry.rowCount();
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
}

void BitView::onVerticalSlider(int value) {
    if (m_syncingSlider) {
        return;
    }
    m_topRow = m_mapper.topRowForSlider(value);
    viewport()->update();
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
    if (m_geometry.rowCount() == 0) {
        return;
    }
    const std::uint64_t row = m_geometry.rowOf(m_cursor);
    const std::uint64_t visible = visibleRows();
    if (row < m_topRow) {
        setTopRow(row);
    } else if (row >= m_topRow + visible) {
        setTopRow(row - visible + 1);
    }

    // Horizontal
    const std::uint64_t unit = (m_cursor - m_geometry.rowStart(row)) / unitBits(m_format);
    const auto x = static_cast<long long>(columnX(layout().columnOfUnit(unit))) + kPad;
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
    if (m_geometry.rowCount() == 0) {
        QAbstractScrollArea::keyPressEvent(event);
        return;
    }
    const bool extend = event->modifiers() & Qt::ShiftModifier;
    const bool ctrl = event->modifiers() & Qt::ControlModifier;
    const std::uint64_t rowBits = m_geometry.rowBits;
    const std::uint64_t page = visibleRows() * rowBits;
    const std::uint64_t row = m_geometry.rowOf(m_cursor);
    const BitPos first = m_geometry.shift;
    const BitPos last = lastUnitStart();
    BitPos target = m_cursor;

    switch (event->key()) {
    case Qt::Key_Left:
        target = m_cursor > first ? snapToUnit(m_cursor - 1) : m_cursor;
        break;
    case Qt::Key_Right:
        target = std::min(last, m_cursor + unitLength(m_cursor));
        break;
    case Qt::Key_Up:
        if (ctrl) {
            scrollRows(-1);
            return;
        }
        target = row > 0 ? snapToUnit(m_cursor - rowBits) : m_cursor;
        break;
    case Qt::Key_Down:
        if (ctrl) {
            scrollRows(1);
            return;
        }
        target = m_cursor + rowBits <= last ? snapToUnit(m_cursor + rowBits) : m_cursor;
        break;
    case Qt::Key_PageUp:
        target = m_cursor >= first + page ? snapToUnit(m_cursor - page) : snapToUnit(m_cursor - (row * rowBits));
        break;
    case Qt::Key_PageDown:
        target = m_cursor + page <= last ? snapToUnit(m_cursor + page) : last;
        break;
    case Qt::Key_Home:
        target = ctrl ? first : m_geometry.rowStart(row);
        break;
    case Qt::Key_End:
        target = ctrl ? last : snapToUnit(m_geometry.rowStart(row) + m_geometry.bitsInRow(row) - 1);
        break;
    default:
        QAbstractScrollArea::keyPressEvent(event);
        return;
    }
    moveCursor(target, extend);
}

void BitView::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || m_geometry.rowCount() == 0) {
        return;
    }
    setFocus();
    const QPoint pos = event->position().toPoint();
    if (pos.x() < gutterWidth()) {
        // Click in the offset gutter selects the whole row.
        const BitPos bit = bitAt(QPoint(gutterWidth() + kPad, pos.y()));
        const std::uint64_t row = m_geometry.rowOf(bit);
        if (!(event->modifiers() & Qt::ShiftModifier)) {
            m_anchor = m_geometry.rowStart(row);
        }
        moveCursor(snapToUnit(m_geometry.rowStart(row) + m_geometry.bitsInRow(row) - 1), true);
        return;
    }
    moveCursor(bitAt(pos), event->modifiers() & Qt::ShiftModifier);
    m_dragging = true;
    m_lastMousePos = pos;
    m_autoScrollTimer.start();
}

void BitView::mouseMoveEvent(QMouseEvent* event) {
    if (!m_dragging) {
        return;
    }
    m_lastMousePos = event->position().toPoint();
    moveCursor(bitAt(m_lastMousePos), true);
}

void BitView::mouseReleaseEvent(QMouseEvent* event) {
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
    const int delta = event->angleDelta().y();
    if (event->modifiers() & Qt::ControlModifier) {
        if (delta != 0) {
            zoom(delta > 0 ? 1 : -1);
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

    const std::uint64_t rows = m_geometry.rowCount();
    if (!m_source || rows == 0) {
        p.setPen(pal.color(QPalette::PlaceholderText));
        p.drawText(area, Qt::AlignCenter,
                   m_source ? tr("No data to show") : tr("Open a file (Ctrl+O) or drop it here"));
        return;
    }

    p.setFont(font());
    const QColor textColor = pal.color(QPalette::Text);
    const QColor dimColor = blend(textColor, pal.color(QPalette::Base), 0.55);
    const QColor selBg = pal.color(QPalette::Highlight);
    const QColor selText = pal.color(QPalette::HighlightedText);
    const QColor gutterBg = pal.color(QPalette::AlternateBase);

    const int gw = gutterWidth();
    p.fillRect(QRect(0, 0, gw, area.height()), gutterBg);
    p.setPen(blend(textColor, pal.color(QPalette::Base), 0.8));
    p.drawLine(gw - 1, 0, gw - 1, area.height());

    const RowLayout lay = layout();
    const unsigned ub = lay.unitBits;
    const std::uint64_t gu = lay.groupUnits();
    const int hscroll = horizontalScrollBar()->value();
    const int xData = gw + kPad - hscroll;
    const int avail = area.width() - gw;
    const std::uint64_t firstCol = static_cast<std::uint64_t>(std::max(0, hscroll - kPad) / m_charWidth);
    const std::uint64_t lastCol = firstCol + static_cast<std::uint64_t>(avail / m_charWidth) + 2;
    const BitPos selStart = selectionStart();
    const BitPos selEnd = selectionEnd();
    const QRect dataClip(gw, 0, avail, area.height());

    const std::uint64_t linesToDraw = static_cast<std::uint64_t>(area.height() / m_lineHeight) + 1;
    QString mainText;
    QString dimText;

    for (std::uint64_t i = 0; i < linesToDraw; ++i) {
        const std::uint64_t row = m_topRow + i;
        if (row >= rows) {
            break;
        }
        const int y = static_cast<int>(i) * m_lineHeight;
        const BitPos rs = m_geometry.rowStart(row);
        const std::uint64_t bits = m_geometry.bitsInRow(row);
        const std::uint64_t unitsInRow = (bits + ub - 1) / ub;

        // Offset gutter
        p.setClipping(false);
        p.setPen(dimColor);
        p.drawText(kPad, y + m_ascent, offsetText(row));
        p.setClipRect(dataClip);

        // Visible unit range in this row
        const std::uint64_t uA = lay.unitAtColumn(firstCol);
        if (uA >= unitsInRow) {
            continue;
        }
        const std::uint64_t uB = std::min(lay.unitAtColumn(lastCol), unitsInRow - 1);
        const BitPos visStart = rs + uA * ub;
        const BitPos visEnd = std::min<BitPos>(rs + (uB + 1) * ub, rs + bits);
        renderRow(*m_source, visStart, visEnd - visStart, m_format, m_rowText, &m_rowFlags);

        mainText.clear();
        dimText.clear();
        for (std::uint64_t u = uA, k = 0; u <= uB && k < m_rowText.size(); ++u, ++k) {
            if (gu && u > uA && u % gu == 0) {
                mainText += QLatin1Char(' ');
                dimText += QLatin1Char(' ');
            }
            const QChar ch = QLatin1Char(m_rowText[k]);
            if (m_rowFlags[k] == UnitNormal) {
                mainText += ch;
                dimText += QLatin1Char(' ');
            } else {
                mainText += QLatin1Char(' ');
                dimText += ch;
            }
        }
        const qreal xText = xData + columnX(lay.columnOfUnit(uA));

        // Selection background
        QRect selRect;
        if (selEnd > rs && selStart < rs + bits) {
            const std::uint64_t s0 = (std::max(selStart, rs) - rs) / ub;
            const std::uint64_t s1 = (std::min(selEnd, rs + bits) - 1 - rs) / ub;
            const int x0 = qRound(xData + columnX(lay.columnOfUnit(s0)));
            const int x1 = qRound(xData + columnX(lay.columnOfUnit(s1) + 1));
            selRect = QRect(x0, y, x1 - x0, m_lineHeight);
            p.fillRect(selRect, selBg);
        }

        p.setPen(textColor);
        p.drawText(QPointF(xText, y + m_ascent), mainText);
        p.setPen(dimColor);
        p.drawText(QPointF(xText, y + m_ascent), dimText);

        if (!selRect.isNull()) {
            p.save();
            p.setClipRect(selRect.intersected(dataClip));
            p.setPen(selText);
            p.drawText(QPointF(xText, y + m_ascent), mainText);
            p.drawText(QPointF(xText, y + m_ascent), dimText);
            p.restore();
        }

        // Cursor outline
        if (m_geometry.rowOf(m_cursor) == row && m_cursor >= rs) {
            const std::uint64_t cu = (m_cursor - rs) / ub;
            const qreal cx = xData + columnX(lay.columnOfUnit(cu));
            QPen pen(hasFocus() ? textColor : dimColor);
            pen.setWidth(1);
            p.setPen(pen);
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(cx + 0.5, y + 0.5, m_charWidth - 1, m_lineHeight - 1));
        }
    }
}

void BitView::paintRuler(QPainter& p, const QRect& rect) {
    const QPalette& pal = palette();
    const QColor textColor = pal.color(QPalette::Text);
    const QColor bg = pal.color(QPalette::AlternateBase);
    p.fillRect(rect, bg);
    p.setPen(blend(textColor, pal.color(QPalette::Base), 0.8));
    p.drawLine(rect.left(), rect.bottom(), rect.right(), rect.bottom());
    if (!m_source || m_geometry.rowCount() == 0) {
        return;
    }
    p.setFont(font());
    const int gw = gutterWidth();
    p.setPen(blend(textColor, pal.color(QPalette::Base), 0.45));
    const QString unitLabel = m_offsetStyle == OffsetStyle::RowNumber ? tr("row") : tr("offset");
    p.drawText(QRect(kPad, 0, gw - 2 * kPad, rect.height()), Qt::AlignVCenter | Qt::AlignLeft, unitLabel);
    p.setClipRect(QRect(gw, 0, rect.width() - gw, rect.height()));

    // Label the bit offset inside the row at each group start (or every 8 units without grouping),
    // skipping labels that would overlap the previous one.
    const RowLayout lay = layout();
    const std::uint64_t units = lay.unitsPerRow();
    const std::uint64_t step = lay.groupUnits() ? lay.groupUnits() : 8;
    const int xData = gw + kPad - horizontalScrollBar()->value();
    int nextFreeX = std::numeric_limits<int>::min();
    for (std::uint64_t u = 0; u < units; u += step) {
        const int x = qRound(xData + columnX(lay.columnOfUnit(u)));
        if (x > rect.right()) {
            break;
        }
        const QString label = QString::number(u * lay.unitBits);
        const int w = qRound((label.size() + 1) * m_charWidth);
        if (x >= nextFreeX && x + w > gw) {
            p.drawText(x, m_ascent + 2, label);
            nextFreeX = x + w;
        }
    }
}

QString BitView::selectionText(std::size_t maxChars) const {
    QString out;
    if (!m_source || m_geometry.rowCount() == 0) {
        return out;
    }
    const BitPos s = selectionStart();
    const BitPos e = selectionEnd();
    const std::uint64_t firstRow = m_geometry.rowOf(s);
    const std::uint64_t lastRow = m_geometry.rowOf(e - 1);
    std::string text;
    for (std::uint64_t row = firstRow; row <= lastRow; ++row) {
        const BitPos rs = m_geometry.rowStart(row);
        const BitPos a = std::max(s, rs);
        const BitPos b = std::min(e, rs + m_geometry.bitsInRow(row));
        renderRow(*m_source, a, b - a, m_format, text);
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
