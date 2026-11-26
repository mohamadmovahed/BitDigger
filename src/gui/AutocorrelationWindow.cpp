// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/AutocorrelationWindow.h"

#include "gui/AnalysisWidgets.h"
#include "gui/Theme.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSplitter>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace bd {

namespace {
constexpr int kLeft = 58, kRight = 14, kTop = 12, kBottom = 30;

/// Tick step of about `target` ticks over `span`: 1, 2 or 5 times a power of ten.
double niceStep(double span, int target) {
    const double raw = span / std::max(1, target);
    const double p = std::pow(10.0, std::floor(std::log10(raw)));
    for (double m : {1.0, 2.0, 5.0, 10.0}) {
        if (raw <= m * p) return m * p;
    }
    return 10 * p;
}
} // namespace

// ---- plot ----------------------------------------------------------------------------------------------

CorrelationPlot::CorrelationPlot(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setMinimumSize(400, 220);
    setFocusPolicy(Qt::ClickFocus);
    setCursor(Qt::CrossCursor);
}

void CorrelationPlot::setData(std::shared_ptr<const std::vector<double>> values) {
    m_v = std::move(values);
    m_marked = -1;
    m_hasRange = false;
    resetView();
}

void CorrelationPlot::setTool(Tool tool) { m_tool = tool; }

void CorrelationPlot::setFixedScale(bool fixed) {
    m_fixed = fixed;
    m_yZoomed = false;
    fitY();
    update();
}

void CorrelationPlot::resetView() {
    const double n = m_v ? static_cast<double>(m_v->size()) : 1;
    setView(0, std::max(1.0, n - 1));
}

void CorrelationPlot::setView(double first, double last) {
    const double n = m_v ? static_cast<double>(m_v->size()) - 1 : 1;
    if (last - first < 4) { // at least a few lags
        const double mid = (first + last) / 2;
        first = mid - 2;
        last = mid + 2;
    }
    if (first < 0) { last -= first; first = 0; }
    if (last > n) { first -= last - n; last = n; }
    m_x0 = std::max(0.0, first);
    m_x1 = std::max(m_x0 + 1, last);
    m_yZoomed = false;
    fitY();
    update();
    emit viewChanged();
}

void CorrelationPlot::fitY() {
    if (m_yZoomed) return;
    if (m_fixed || !m_v || m_v->empty()) {
        m_y0 = -1.05;
        m_y1 = 1.05;
        return;
    }
    // Fit the visible values; lag 0 (always 1) is left out so the other peaks are readable.
    const auto from = static_cast<std::size_t>(std::max(1.0, std::floor(m_x0)));
    const auto to = std::min(m_v->size() - 1, static_cast<std::size_t>(std::ceil(m_x1)));
    double lo = 0, hi = 0;
    for (std::size_t i = from; i <= to && i < m_v->size(); ++i) {
        lo = std::min(lo, (*m_v)[i]);
        hi = std::max(hi, (*m_v)[i]);
    }
    const double pad = std::max(0.02, (hi - lo) * 0.08);
    m_y0 = std::max(-1.05, lo - pad);
    m_y1 = std::min(1.05, hi + pad);
}

QRectF CorrelationPlot::plotRect() const { return QRectF(kLeft, kTop, width() - kLeft - kRight, height() - kTop - kBottom); }
double CorrelationPlot::xToPx(double lag) const { const QRectF r = plotRect(); return r.left() + (lag - m_x0) / (m_x1 - m_x0) * r.width(); }
double CorrelationPlot::yToPx(double v) const { const QRectF r = plotRect(); return r.bottom() - (v - m_y0) / (m_y1 - m_y0) * r.height(); }
double CorrelationPlot::pxToY(double y) const { const QRectF r = plotRect(); return m_y0 + (r.bottom() - y) / r.height() * (m_y1 - m_y0); }
double CorrelationPlot::lagAt(double x) const { const QRectF r = plotRect(); return m_x0 + (x - r.left()) / r.width() * (m_x1 - m_x0); }

long long CorrelationPlot::findMaximum(std::uint64_t from, std::uint64_t to) {
    if (!m_v || m_v->size() < 2) return -1;
    from = std::max<std::uint64_t>(from, 1);
    to = std::min<std::uint64_t>(to, m_v->size() - 1);
    if (from > to) return -1;
    std::uint64_t best = from;
    for (std::uint64_t k = from + 1; k <= to; ++k) {
        if ((*m_v)[k] > (*m_v)[best]) best = k;
    }
    m_rangeFrom = from;
    m_rangeTo = to;
    m_hasRange = true;
    m_marked = static_cast<long long>(best);
    update();
    emit maximumFound(from, to, best, (*m_v)[best]);
    return m_marked;
}

void CorrelationPlot::markLag(long long lag) {
    m_marked = lag;
    m_hasRange = false;
    if (lag >= 0 && (lag < m_x0 || lag > m_x1)) { // bring it into view
        const double span = m_x1 - m_x0;
        setView(static_cast<double>(lag) - span / 2, static_cast<double>(lag) + span / 2);
    }
    update();
}

void CorrelationPlot::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QPalette pal = palette();
    p.fillRect(rect(), pal.color(QPalette::Window));
    const QRectF r = plotRect();
    p.fillRect(r, pal.color(QPalette::Base));
    const QColor grid = pal.color(QPalette::Mid);
    const QColor text = pal.color(QPalette::Text);
    QColor faint = grid;
    faint.setAlpha(90);
    QFont small = font();
    small.setPointSizeF(small.pointSizeF() * 0.85);
    p.setFont(small);
    const QFontMetrics fm(small);

    // Grid and axes.
    const double ys = niceStep(m_y1 - m_y0, 6);
    for (double y = std::ceil(m_y0 / ys) * ys; y <= m_y1 + 1e-9; y += ys) {
        const double py = yToPx(y);
        p.setPen(QPen(std::abs(y) < 1e-9 ? grid : faint, 1));
        p.drawLine(QPointF(r.left(), py), QPointF(r.right(), py));
        p.setPen(text);
        p.drawText(QRectF(0, py - 8, kLeft - 6, 16), Qt::AlignRight | Qt::AlignVCenter, QString::number(y, 'g', 3));
    }
    const double xs = std::max(1.0, niceStep(m_x1 - m_x0, std::max(2, static_cast<int>(r.width() / 90))));
    for (double x = std::ceil(m_x0 / xs) * xs; x <= m_x1 + 1e-9; x += xs) {
        const double px = xToPx(x);
        p.setPen(QPen(faint, 1));
        p.drawLine(QPointF(px, r.top()), QPointF(px, r.bottom()));
        p.setPen(text);
        p.drawText(QRectF(px - 50, r.bottom() + 4, 100, 16), Qt::AlignHCenter | Qt::AlignTop, QLocale().toString(static_cast<qlonglong>(std::llround(x))));
    }
    p.setPen(text);
    p.drawText(QRectF(r.left(), height() - 14, r.width(), 14), Qt::AlignHCenter, tr("lag (bits)"));

    p.save();
    p.setClipRect(r);
    // Find Maximum range.
    if (m_hasRange) {
        QColor band = accentColor();
        band.setAlpha(35);
        p.fillRect(QRectF(QPointF(xToPx(static_cast<double>(m_rangeFrom)), r.top()), QPointF(xToPx(static_cast<double>(m_rangeTo)), r.bottom())), band);
    }
    // The curve: one min..max line per pixel when dense, a line through the points otherwise.
    if (m_v && !m_v->empty()) {
        const QColor line = accentColor();
        const double perPx = (m_x1 - m_x0) / std::max(1.0, r.width());
        const auto last = static_cast<double>(m_v->size() - 1);
        if (perPx > 1.5) {
            p.setPen(QPen(line, 1));
            for (int x = 0; x < static_cast<int>(r.width()); ++x) {
                const double a = m_x0 + x * perPx, b = std::min(last, a + perPx);
                if (a > last) break;
                double lo = 1e9, hi = -1e9;
                for (auto k = static_cast<std::size_t>(std::max(0.0, std::floor(a))); k <= static_cast<std::size_t>(b); ++k) {
                    lo = std::min(lo, (*m_v)[k]);
                    hi = std::max(hi, (*m_v)[k]);
                }
                p.drawLine(QPointF(r.left() + x + 0.5, yToPx(hi)), QPointF(r.left() + x + 0.5, yToPx(lo)));
            }
        } else {
            QPainterPath path;
            const auto from = static_cast<std::size_t>(std::max(0.0, std::floor(m_x0) - 1));
            const auto to = static_cast<std::size_t>(std::min(last, std::ceil(m_x1) + 1));
            for (std::size_t k = from; k <= to; ++k) {
                const QPointF pt(xToPx(static_cast<double>(k)), yToPx((*m_v)[k]));
                k == from ? path.moveTo(pt) : path.lineTo(pt);
            }
            p.setPen(QPen(line, 1.6));
            p.drawPath(path);
            if (perPx < 0.12) { // points
                p.setBrush(line);
                for (std::size_t k = from; k <= to; ++k) p.drawEllipse(QPointF(xToPx(static_cast<double>(k)), yToPx((*m_v)[k])), 2.5, 2.5);
            }
        }
    }
    // The marked maximum.
    if (m_v && m_marked >= 0 && m_marked < static_cast<long long>(m_v->size())) {
        const double px = xToPx(static_cast<double>(m_marked)), py = yToPx((*m_v)[static_cast<std::size_t>(m_marked)]);
        const QColor mark(214, 69, 69);
        p.setPen(QPen(mark, 1, Qt::DashLine));
        p.drawLine(QPointF(px, r.top()), QPointF(px, r.bottom()));
        p.setPen(QPen(mark, 2));
        p.setBrush(pal.color(QPalette::Base));
        p.drawEllipse(QPointF(px, py), 5, 5);
        const QString label = tr("lag %1: %2").arg(QLocale().toString(m_marked)).arg((*m_v)[static_cast<std::size_t>(m_marked)], 0, 'f', 4);
        const double lw = fm.horizontalAdvance(label) + 12;
        QRectF box(px + 8, std::max(r.top() + 2, py - 24), lw, fm.height() + 6);
        if (box.right() > r.right()) box.moveRight(px - 8);
        p.setPen(Qt::NoPen);
        p.setBrush(mark);
        p.drawRoundedRect(box, 4, 4);
        p.setPen(Qt::white);
        p.drawText(box, Qt::AlignCenter, label);
    }
    // Hover line.
    if (m_hoverX >= r.left() && !m_dragging) {
        p.setPen(QPen(grid, 1, Qt::DotLine));
        p.drawLine(QPointF(m_hoverX, r.top()), QPointF(m_hoverX, r.bottom()));
    }
    // The rectangle / range being dragged.
    if (m_dragging) {
        QColor band = accentColor();
        band.setAlpha(50);
        QRectF sel = QRectF(m_dragStart, m_dragNow).normalized();
        if (m_tool == Tool::FindMax || std::abs(m_dragNow.y() - m_dragStart.y()) < 8) sel = QRectF(QPointF(sel.left(), r.top()), QPointF(sel.right(), r.bottom()));
        p.setPen(QPen(accentColor(), 1));
        p.setBrush(band);
        p.drawRect(sel);
    }
    p.restore();
    p.setPen(grid);
    p.setBrush(Qt::NoBrush);
    p.drawRect(r);
}

void CorrelationPlot::mousePressEvent(QMouseEvent* e) {
    if (e->button() == Qt::MiddleButton) {
        m_panning = true;
        m_panLast = e->position();
        setCursor(Qt::ClosedHandCursor);
    } else if (e->button() == Qt::LeftButton && plotRect().contains(e->position())) {
        m_dragging = true;
        m_dragStart = m_dragNow = e->position();
    } else if (e->button() == Qt::RightButton) {
        resetView();
    }
}

void CorrelationPlot::mouseMoveEvent(QMouseEvent* e) {
    const QPointF pos = e->position();
    if (m_panning) {
        const double dx = (pos.x() - m_panLast.x()) / plotRect().width() * (m_x1 - m_x0);
        m_panLast = pos;
        setView(m_x0 - dx, m_x1 - dx);
        return;
    }
    if (m_dragging) {
        m_dragNow = QPointF(std::clamp(pos.x(), plotRect().left(), plotRect().right()), std::clamp(pos.y(), plotRect().top(), plotRect().bottom()));
        update();
    }
    const QRectF r = plotRect();
    if (r.contains(pos) && m_v && !m_v->empty()) {
        m_hoverX = pos.x();
        const auto lag = static_cast<std::uint64_t>(std::clamp(std::llround(lagAt(pos.x())), 0LL, static_cast<long long>(m_v->size() - 1)));
        emit hovered(true, lag, (*m_v)[lag]);
    } else {
        m_hoverX = -1;
        emit hovered(false, 0, 0);
    }
    update();
}

void CorrelationPlot::mouseReleaseEvent(QMouseEvent* e) {
    if (m_panning && e->button() == Qt::MiddleButton) {
        m_panning = false;
        setCursor(Qt::CrossCursor);
        return;
    }
    if (!m_dragging || e->button() != Qt::LeftButton) return;
    m_dragging = false;
    const double a = lagAt(std::min(m_dragStart.x(), m_dragNow.x())), b = lagAt(std::max(m_dragStart.x(), m_dragNow.x()));
    const bool click = std::abs(m_dragNow.x() - m_dragStart.x()) < 4;
    if (m_tool == Tool::FindMax) {
        if (click) { // a click: the nearest local peak around the pointer (± 2 % of the view)
            const double w = std::max(2.0, (m_x1 - m_x0) * 0.02);
            findMaximum(static_cast<std::uint64_t>(std::max(0.0, a - w)), static_cast<std::uint64_t>(std::max(0.0, a + w)));
        } else {
            findMaximum(static_cast<std::uint64_t>(std::ceil(std::max(0.0, a))), static_cast<std::uint64_t>(std::floor(std::max(0.0, b))));
        }
        return;
    }
    if (click) return;
    const bool box = std::abs(m_dragNow.y() - m_dragStart.y()) >= 8;
    setView(a, b);
    if (box && !m_fixed) { // also zoom the values
        m_y1 = pxToY(std::min(m_dragStart.y(), m_dragNow.y()));
        m_y0 = pxToY(std::max(m_dragStart.y(), m_dragNow.y()));
        m_yZoomed = true;
    }
    update();
}

void CorrelationPlot::mouseDoubleClickEvent(QMouseEvent*) { resetView(); }

void CorrelationPlot::wheelEvent(QWheelEvent* e) {
    const double steps = e->angleDelta().y() / 120.0;
    if (steps == 0) return;
    const double anchor = lagAt(e->position().x());
    const double f = std::pow(0.8, steps);
    setView(anchor - (anchor - m_x0) * f, anchor + (m_x1 - anchor) * f);
}

void CorrelationPlot::leaveEvent(QEvent*) {
    m_hoverX = -1;
    emit hovered(false, 0, 0);
    update();
}

// ---- window --------------------------------------------------------------------------------------------

std::vector<std::pair<std::uint64_t, double>> AutocorrelationWindow::peaks(const std::vector<double>& v, std::size_t count) {
    std::vector<std::pair<std::uint64_t, double>> out;
    for (std::size_t k = 1; k + 1 < v.size(); ++k) {
        if (v[k] > v[k - 1] && v[k] >= v[k + 1] && v[k] > 0) out.emplace_back(k, v[k]);
    }
    if (v.size() >= 2 && v.back() > v[v.size() - 2] && v.back() > 0) out.emplace_back(v.size() - 1, v.back());
    std::stable_sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.second > b.second; });
    if (out.size() > count) out.resize(count);
    return out;
}

AutocorrelationWindow::AutocorrelationWindow(std::shared_ptr<const std::vector<double>> values, std::uint64_t bits, const QString& title, QWidget* parent,
                                             bool meanRemoved)
    : QDialog(parent), m_v(std::move(values)) {
    setWindowTitle(tr("Autocorrelation — %1").arg(title));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(1100, 620);
    m_plot = new CorrelationPlot(this);
    m_plot->setData(m_v);

    auto tool = [this](const QString& text, const QString& tip) {
        auto* b = new QToolButton(this);
        b->setText(text);
        b->setToolTip(tip);
        b->setCheckable(true);
        b->setAutoRaise(true);
        b->setToolButtonStyle(Qt::ToolButtonTextOnly);
        return b;
    };
    m_zoomTool = tool(tr("🔍 Zoom"), tr("Drag a range (or a rectangle) to zoom into it. Wheel: zoom at the pointer; right-click or "
                                        "double-click: show all; middle button: pan."));
    m_maxTool = tool(tr("▲ Find Maximum"), tr("Drag over a range of lags to mark its largest correlation (click: the peak nearest the pointer)."));
    m_zoomTool->setObjectName("zoomTool");
    m_maxTool->setObjectName("maxTool");
    auto* group = new QButtonGroup(this);
    group->addButton(m_zoomTool);
    group->addButton(m_maxTool);
    m_zoomTool->setChecked(true);
    connect(m_zoomTool, &QToolButton::toggled, this, [this](bool on) { if (on) m_plot->setTool(CorrelationPlot::Tool::Zoom); });
    connect(m_maxTool, &QToolButton::toggled, this, [this](bool on) { if (on) m_plot->setTool(CorrelationPlot::Tool::FindMax); });
    auto* reset = new QToolButton(this);
    reset->setText(tr("Show All"));
    reset->setAutoRaise(true);
    connect(reset, &QToolButton::clicked, m_plot, &CorrelationPlot::resetView);
    m_fixed = new QCheckBox(tr("Scale −1 … +1"), this);
    m_fixed->setToolTip(tr("A fixed value axis instead of fitting the visible values (lag 0 is always 1 and is left out of the fit)"));
    connect(m_fixed, &QCheckBox::toggled, m_plot, &CorrelationPlot::setFixedScale);
    m_useWidth = new QToolButton(this);
    m_useWidth->setText(tr("Use as Row Width"));
    m_useWidth->setToolTip(tr("Set the row width (columns) of the data view to the marked lag: a frame period"));
    m_useWidth->setEnabled(false);
    connect(m_useWidth, &QToolButton::clicked, this, [this] {
        if (m_plot->markedLag() > 0) emit rowWidthRequested(static_cast<std::uint64_t>(m_plot->markedLag()));
    });
    m_readout = new QLabel(this);
    m_readout->setMinimumWidth(220);
    m_result = new QLabel(tr("Choose ▲ Find Maximum and drag over the plot"), this);
    QFont bold = m_result->font();
    bold.setBold(true);
    m_result->setFont(bold);
    m_result->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto* bar = new QHBoxLayout;
    bar->addWidget(m_zoomTool);
    bar->addWidget(m_maxTool);
    bar->addWidget(reset);
    bar->addSpacing(12);
    bar->addWidget(m_fixed);
    bar->addStretch(1);
    bar->addWidget(m_readout);

    m_peaks = makeTable({tr("Lag"), tr("Correlation")}, this);
    m_peaks->setItemDelegateForColumn(1, new PercentBarDelegate(m_peaks));
    const auto top = peaks(*m_v, 20);
    m_peaks->setRowCount(static_cast<int>(top.size()));
    for (int i = 0; i < static_cast<int>(top.size()); ++i) {
        m_peaks->setItem(i, 0, numberItem(static_cast<double>(top[static_cast<std::size_t>(i)].first), QLocale().toString(static_cast<qulonglong>(top[static_cast<std::size_t>(i)].first))));
        auto* v = numberItem(top[static_cast<std::size_t>(i)].second, QString::number(top[static_cast<std::size_t>(i)].second, 'f', 4));
        v->setData(Qt::UserRole, top[static_cast<std::size_t>(i)].second);
        m_peaks->setItem(i, 1, v);
    }
    m_peaks->resizeColumnsToContents();
    m_peaks->setColumnWidth(1, 110);
    m_peaks->setMaximumWidth(250);
    m_peaks->setToolTip(tr("The strongest local peaks; click one to mark it"));
    connect(m_peaks, &QTableWidget::cellClicked, this, [this](int row) {
        m_plot->markLag(static_cast<long long>(m_peaks->item(row, 0)->text().remove(QLocale().groupSeparator()).toULongLong()));
        showMarked();
    });

    auto* side = new QVBoxLayout;
    side->addWidget(new QLabel(tr("<b>Strongest peaks</b>"), this));
    side->addWidget(m_peaks, 1);
    auto* main = new QHBoxLayout;
    main->addWidget(m_plot, 1);
    main->addLayout(side);

    auto* bottom = new QHBoxLayout;
    bottom->addWidget(m_result, 1);
    bottom->addWidget(m_useWidth);
    auto* info = new QLabel(meanRemoved ? tr("%L1 bits taken as −1 / +1 and centred on their mean m, lags 0 – %L2. "
                                             "r(k) = Σ (x(i) − m)(x(i+k) − m) / ((N − k)(1 − m²)).").arg(bits).arg(m_v->size() - 1)
                                        : tr("%L1 bits taken as −1 / +1, lags 0 – %L2. r(k) = Σ x(i)·x(i+k) / (N − k).").arg(bits).arg(m_v->size() - 1),
                            this);
    info->setStyleSheet(QStringLiteral("color: %1").arg(palette().color(QPalette::PlaceholderText).name()));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(bar);
    layout->addLayout(main, 1);
    layout->addLayout(bottom);
    layout->addWidget(info);
    layout->addWidget(buttons);

    connect(m_plot, &CorrelationPlot::hovered, this, [this](bool over, std::uint64_t lag, double v) {
        m_readout->setText(over ? tr("lag %L1:  %2").arg(lag).arg(v, 0, 'f', 4) : QString());
    });
    connect(m_plot, &CorrelationPlot::maximumFound, this, [this](std::uint64_t from, std::uint64_t to, std::uint64_t, double) {
        showMarked();
        m_result->setText(m_result->text() + tr("   (in lags %L1 – %L2)").arg(from).arg(to));
    });
}

void AutocorrelationWindow::showMarked() {
    const long long lag = m_plot->markedLag();
    if (lag < 0) return;
    m_result->setText(tr("Maximum at lag %L1: correlation %2").arg(lag).arg((*m_v)[static_cast<std::size_t>(lag)], 0, 'f', 4));
    m_useWidth->setEnabled(lag > 0);
    m_useWidth->setText(tr("Use %L1 as Row Width").arg(lag));
}

} // namespace bd
