// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/BitView.h"

#include <QFontDatabase>
#include <QKeyEvent>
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

void BitView::setSource(std::shared_ptr<const BitSource> source, bool keepPosition) {
    const bool sameSize = m_source && source && m_source->bitSize() == source->bitSize();
    m_source = std::move(source);
    if (keepPosition && sameSize) {
        viewport()->update();
        emit cursorChanged();
        return;
    }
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
        relayout([&] {
            m_format = format;
            updateCellMetrics();
        });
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

void BitView::setMarkProvider(MarkProvider provider) {
    m_markProvider = std::move(provider);
    viewport()->update();
}

void BitView::selectRange(BitPos start, std::uint64_t length) {
    if (m_geometry.rowCount() == 0) {
        return;
    }
    m_anchor = snapToUnit(start);
    const BitPos last = start + (length ? length - 1 : 0);
    m_cursor = snapToUnit(last);
    // Show the start of the range rather than its end.
    const std::uint64_t row = m_geometry.rowOf(m_anchor);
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
    return (m_geometry.bitsInRow(row) + ub - 1) / ub;
}

std::uint64_t BitView::displayColumnOf(BitPos unitStart) const {
    const std::uint64_t row = m_geometry.rowOf(unitStart);
    const std::uint64_t unit = (unitStart - m_geometry.rowStart(row)) / viewUnitBits();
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
}

void BitView::zoom(int steps) {
    if (m_format == DisplayFormat::Image) {
        // Step through comfortable pixel sizes.
        static constexpr int kSizes[] = {1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64};
        const auto* it = std::lower_bound(std::begin(kSizes), std::end(kSizes), m_pixelSize);
        long idx = std::distance(std::begin(kSizes), it) + steps;
        idx = std::clamp<long>(idx, 0, static_cast<long>(std::size(kSizes)) - 1);
        setPixelSize(kSizes[idx]);
        return;
    }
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
    m_fontCharWidth = std::max<qreal>(1.0, QFontMetricsF(font()).horizontalAdvance(QLatin1Char('0')));
    m_fontLineHeight = std::max(1, fm.height());
    m_ascent = fm.ascent();
    setViewportMargins(0, m_fontLineHeight + 4, 0, 0);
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
    m_ruler->setGeometry(vp.left(), vp.top() - (m_fontLineHeight + 4), vp.width(), m_fontLineHeight + 4);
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

BitPos BitView::snapToUnit(BitPos pos) const {
    if (m_geometry.rowCount() == 0) {
        return 0;
    }
    pos = std::clamp<BitPos>(pos, m_geometry.shift, m_geometry.totalBits - 1);
    const std::uint64_t row = m_geometry.rowOf(pos);
    const BitPos start = m_geometry.rowStart(row);
    const unsigned ub = viewUnitBits();
    return start + ((pos - start) / ub) * ub;
}

BitPos BitView::lastUnitStart() const {
    return snapToUnit(m_geometry.totalBits ? m_geometry.totalBits - 1 : 0);
}

std::uint64_t BitView::unitLength(BitPos unitStart) const {
    const std::uint64_t row = m_geometry.rowOf(unitStart);
    const BitPos rowEnd = m_geometry.rowStart(row) + m_geometry.bitsInRow(row);
    return rowEnd > unitStart ? std::min<std::uint64_t>(viewUnitBits(), rowEnd - unitStart) : 0;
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
    return static_cast<int>(std::ceil(gutterChars() * m_fontCharWidth)) + 2 * kPad;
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
    const unsigned ub = viewUnitBits();
    const std::uint64_t units = unitsInRow(static_cast<std::uint64_t>(row));
    const std::uint64_t shown = std::min(layout().unitAtColumn(column), units - 1);
    return m_geometry.rowStart(static_cast<std::uint64_t>(row)) + swapUnit(shown, units) * ub;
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

    const unsigned ub = viewUnitBits();
    const BitPos rs = m_geometry.rowStart(row);
    const std::uint64_t n = unitsInRow(row);
    // Displayed position of the cursor in its row (differs from bit order only for TBCD).
    const std::uint64_t shown = swapUnit((m_cursor - rs) / ub, n);
    auto unitAtShown = [&](std::uint64_t r, std::uint64_t d) {
        return m_geometry.rowStart(r) + swapUnit(d, unitsInRow(r)) * ub;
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
        } else if (row + 1 < m_geometry.rowCount()) {
            target = unitAtShown(row + 1, 0);
        }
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

    if (!m_source || m_geometry.rowCount() == 0) {
        p.setPen(pal.color(QPalette::PlaceholderText));
        p.drawText(area, Qt::AlignCenter,
                   m_source ? tr("No data to show") : tr("Open a file (Ctrl+O) or drop it here"));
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
        paintImageRows(p, firstCol, lastCol);
        paintSelection(p, true);
    } else {
        paintTextRows(p, firstCol, lastCol);
    }
    paintMarks(p);
    paintCursor(p);
}

void BitView::paintGutterLabels(QPainter& p) {
    const QPalette& pal = palette();
    p.setFont(font());
    p.setPen(blend(pal.color(QPalette::Text), pal.color(QPalette::Base), 0.55));
    const std::uint64_t rows = m_geometry.rowCount();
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
    const BitPos selStart = selectionStart();
    const BitPos selEnd = selectionEnd();
    const std::uint64_t rows = m_geometry.rowCount();
    const std::uint64_t linesToDraw = static_cast<std::uint64_t>(viewport()->height() / m_lineHeight) + 1;
    QString texts[StyleCount];

    for (std::uint64_t i = 0; i < linesToDraw && m_topRow + i < rows; ++i) {
        const std::uint64_t row = m_topRow + i;
        const int y = static_cast<int>(i) * m_lineHeight;
        const BitPos rs = m_geometry.rowStart(row);
        const std::uint64_t bits = m_geometry.bitsInRow(row);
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
        if (selEnd > rs && selStart < rs + bits) {
            const std::uint64_t s0 = (std::max(selStart, rs) - rs) / ub;
            const std::uint64_t s1 = (std::min(selEnd, rs + bits) - 1 - rs) / ub;
            auto cellRect = [&](std::uint64_t c0, std::uint64_t c1) {
                const int x0 = qRound(xData + columnX(lay.columnOfUnit(c0)));
                const int x1 = qRound(xData + columnX(lay.columnOfUnit(c1) + 1));
                return QRect(x0, y, x1 - x0, m_lineHeight);
            };
            if (!swap) {
                selRegion = cellRect(s0, s1);
            } else {
                for (std::uint64_t u = std::max(s0, uA); u <= std::min(s1, uB); ++u) {
                    const std::uint64_t d = swapUnit(u, n);
                    selRegion += cellRect(d, d);
                }
            }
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
    const std::uint64_t rows = m_geometry.rowCount();
    const std::uint64_t lines = std::min<std::uint64_t>(visibleRows() + 1, rows - m_topRow);
    const BitPos visStart = m_geometry.rowStart(m_topRow);
    const BitPos visEnd = m_geometry.rowStart(m_topRow + lines);
    m_providedMarks.clear();
    if (m_markProvider) {
        m_markProvider(visStart, visEnd, m_providedMarks);
    }
    for (const std::vector<Mark>* list : {&m_providedMarks, &m_marks}) {
        paintMarkList(p, *list, visStart, visEnd, lines);
    }
}

void BitView::paintMarkList(QPainter& p, const std::vector<Mark>& marks, BitPos visStart, BitPos visEnd,
                            std::uint64_t lines) {
    if (marks.empty()) {
        return;
    }
    const RowLayout lay = layout();
    const unsigned ub = lay.unitBits;
    const qreal xData = gutterWidth() + kPad - horizontalScrollBar()->value();
    const bool image = m_format == DisplayFormat::Image;

    for (const Mark& mark : marks) {
        if (mark.start >= visEnd) {
            break; // sorted by start
        }
        const BitPos markEnd = mark.start + std::max<std::uint64_t>(mark.length, 1);
        if (markEnd <= visStart) {
            continue;
        }
        const std::uint64_t r0 = std::max(m_topRow, m_geometry.rowOf(mark.start));
        const std::uint64_t r1 = std::min(m_topRow + lines - 1, m_geometry.rowOf(markEnd - 1));
        for (std::uint64_t row = r0; row <= r1; ++row) {
            const BitPos rs = m_geometry.rowStart(row);
            const std::uint64_t bits = m_geometry.bitsInRow(row);
            if (markEnd <= rs || mark.start >= rs + bits) {
                continue;
            }
            const std::uint64_t s0 = (std::max(mark.start, rs) - rs) / ub;
            const std::uint64_t s1 = (std::min(markEnd, rs + bits) - 1 - rs) / ub;
            const qreal x0 = xData + columnX(lay.columnOfUnit(s0));
            const qreal x1 = xData + columnX(lay.columnOfUnit(s1) + 1);
            const qreal y = static_cast<qreal>(row - m_topRow) * m_lineHeight;
            if (image || mark.fill) {
                QColor c = mark.color;
                c.setAlpha(image ? 110 : 80);
                p.fillRect(QRectF(x0, y, x1 - x0, m_lineHeight), c);
            } else {
                p.fillRect(QRectF(x0, y + m_lineHeight - 2, x1 - x0, 2), mark.color);
            }
        }
        // Gutter marker on the row where the mark starts.
        const std::uint64_t startRow = m_geometry.rowOf(mark.start);
        if (!mark.fill && startRow >= m_topRow && startRow < m_topRow + lines) {
            p.save();
            p.setClipping(false);
            const int y = static_cast<int>(startRow - m_topRow) * m_lineHeight;
            p.fillRect(QRect(0, y, 4, std::max(m_lineHeight, 3)), mark.color);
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
    const std::uint64_t rows = m_geometry.rowCount();
    const std::uint64_t lines =
        std::min<std::uint64_t>(static_cast<std::uint64_t>(viewport()->height() / m_lineHeight) + 1,
                                rows - m_topRow);
    const int cols = static_cast<int>(uB - uA + 1);
    if (m_image.width() != cols || m_image.height() != static_cast<int>(lines)) {
        m_image = QImage(cols, static_cast<int>(lines), QImage::Format_RGB32);
    }
    m_grayBuffer.resize(static_cast<std::size_t>(cols));
    const QRgb noData = palette().color(QPalette::Window).rgb();

    for (std::uint64_t i = 0; i < lines; ++i) {
        const std::uint64_t row = m_topRow + i;
        auto* line = reinterpret_cast<QRgb*>(m_image.scanLine(static_cast<int>(i)));
        const BitPos rs = m_geometry.rowStart(row);
        const std::uint64_t bits = m_geometry.bitsInRow(row);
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
    const BitPos selStart = selectionStart();
    const BitPos selEnd = selectionEnd();
    // A single selected unit is shown by the cursor alone.
    if (selEnd - selStart <= unitLength(selStart)) {
        return;
    }
    QColor color = palette().color(QPalette::Highlight);
    if (translucent) {
        color.setAlpha(110);
    }
    const RowLayout lay = layout();
    const unsigned ub = lay.unitBits;
    const qreal xData = gutterWidth() + kPad - horizontalScrollBar()->value();
    const std::uint64_t first = std::max(m_topRow, m_geometry.rowOf(selStart));
    const std::uint64_t last = std::min(m_topRow + visibleRows(), m_geometry.rowOf(selEnd - 1));
    for (std::uint64_t row = first; row <= last; ++row) {
        const BitPos rs = m_geometry.rowStart(row);
        const std::uint64_t bits = m_geometry.bitsInRow(row);
        if (selEnd <= rs || selStart >= rs + bits) {
            continue;
        }
        const std::uint64_t s0 = (std::max(selStart, rs) - rs) / ub;
        const std::uint64_t s1 = (std::min(selEnd, rs + bits) - 1 - rs) / ub;
        const qreal x0 = xData + columnX(lay.columnOfUnit(s0));
        const qreal x1 = xData + columnX(lay.columnOfUnit(s1) + 1);
        const int y = static_cast<int>(row - m_topRow) * m_lineHeight;
        p.fillRect(QRectF(x0, y, x1 - x0, m_lineHeight), color);
    }
}

void BitView::paintCursor(QPainter& p) {
    const std::uint64_t row = m_geometry.rowOf(m_cursor);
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
    if (!m_source || m_geometry.rowCount() == 0) {
        return;
    }
    p.setFont(font());
    const int gw = gutterWidth();
    const QColor labelColor = blend(textColor, pal.color(QPalette::Base), 0.45);
    p.setPen(labelColor);
    const QString unitLabel = m_offsetStyle == OffsetStyle::RowNumber ? tr("row") : tr("offset");
    p.drawText(QRect(kPad, 0, gw - 2 * kPad, rect.height()), Qt::AlignVCenter | Qt::AlignLeft, unitLabel);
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
        p.drawText(QPointF(x, m_ascent + 2), QString::number(u * lay.unitBits));
        if (m_format == DisplayFormat::Image) {
            p.drawLine(QPointF(x, rect.bottom() - 3), QPointF(x, rect.bottom()));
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
        if (swapActive()) {
            // Copy what is shown: render the whole row, swap nibble pairs, then cut the displayed span.
            const std::uint64_t n = unitsInRow(row);
            const unsigned ub = viewUnitBits();
            renderRow(*m_source, rs, m_geometry.bitsInRow(row), m_format, text, nullptr, &m_bcdTable);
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
