// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/EntropyPanel.h"

#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>

namespace bd {

class EntropyGraph : public QWidget {
public:
    explicit EntropyGraph(EntropyPanel* panel) : QWidget(panel), m_panel(panel) {
        setMouseTracking(true);
        setMinimumHeight(90);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
    std::vector<float> blocks;
    BitPos total = 0;
    BitPos visStart = 0, visEnd = 0;

protected:
    QRectF plotRect() const { return QRectF(rect()).adjusted(28, 6, -6, -16); }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QPalette& pal = palette();
        p.fillRect(rect(), pal.color(QPalette::Base));
        const QRectF r = plotRect();
        QColor grid = pal.color(QPalette::Text);
        grid.setAlpha(40);
        QColor label = pal.color(QPalette::Text);
        label.setAlpha(150);
        QFont f = font();
        f.setPointSizeF(f.pointSizeF() * 0.85);
        p.setFont(f);
        for (int v : {0, 2, 4, 6, 8}) {
            const qreal y = r.bottom() - r.height() * v / 8.0;
            p.setPen(grid);
            p.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
            p.setPen(label);
            p.drawText(QRectF(0, y - 8, r.left() - 4, 16), Qt::AlignRight | Qt::AlignVCenter, QString::number(v));
        }
        if (blocks.empty() || total == 0) {
            return;
        }
        // Visible part of the view.
        if (visEnd > visStart) {
            const qreal x0 = r.left() + r.width() * double(visStart) / double(total);
            const qreal x1 = r.left() + r.width() * double(visEnd) / double(total);
            QColor band = pal.color(QPalette::Highlight);
            band.setAlpha(60);
            p.fillRect(QRectF(x0, r.top(), std::max<qreal>(2, x1 - x0), r.height()), band);
        }
        QPainterPath path;
        path.moveTo(r.left(), r.bottom());
        const std::size_t n = blocks.size();
        for (std::size_t i = 0; i < n; ++i) {
            const qreal x0 = r.left() + r.width() * double(i) / double(n);
            const qreal x1 = r.left() + r.width() * double(i + 1) / double(n);
            const qreal y = r.bottom() - r.height() * std::clamp(blocks[i], 0.f, 8.f) / 8.0;
            path.lineTo(x0, y);
            path.lineTo(x1, y);
        }
        path.lineTo(r.right(), r.bottom());
        path.closeSubpath();
        QLinearGradient g(0, r.bottom(), 0, r.top());
        g.setColorAt(0.0, QColor(0x3d, 0x7e, 0xd8));
        g.setColorAt(0.55, QColor(0x2e, 0x9d, 0x5b));
        g.setColorAt(0.85, QColor(0xf0, 0xa0, 0x30));
        g.setColorAt(1.0, QColor(0xd6, 0x45, 0x41));
        p.setPen(Qt::NoPen);
        p.setBrush(g);
        p.drawPath(path);
        p.setPen(label);
        p.drawText(QRectF(r.left(), r.bottom() + 1, r.width(), 14), Qt::AlignLeft | Qt::AlignTop, QStringLiteral("0"));
        p.drawText(QRectF(r.left(), r.bottom() + 1, r.width(), 14), Qt::AlignRight | Qt::AlignTop,
                   QStringLiteral("0x%1").arg(QString::number(total / 8, 16).toUpper()));
    }
    BitPos posAt(qreal x) const {
        const QRectF r = plotRect();
        const double t = std::clamp((x - r.left()) / std::max<qreal>(1, r.width()), 0.0, 1.0);
        return static_cast<BitPos>(t * double(total)) / 8 * 8;
    }
    void mousePressEvent(QMouseEvent* e) override {
        if (total && e->button() == Qt::LeftButton) emit m_panel->jumpTo(std::min(posAt(e->position().x()), total - 1));
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (!total || blocks.empty()) return;
        if (e->buttons() & Qt::LeftButton) emit m_panel->jumpTo(std::min(posAt(e->position().x()), total - 1));
        const BitPos pos = posAt(e->position().x());
        const auto i = std::min<std::size_t>(blocks.size() - 1, static_cast<std::size_t>(double(pos) / double(total) * blocks.size()));
        QToolTip::showText(e->globalPosition().toPoint(),
                           tr("Byte 0x%1: entropy %2 bits/byte").arg(QString::number(pos / 8, 16).toUpper()).arg(blocks[i], 0, 'f', 2),
                           this);
    }

private:
    EntropyPanel* m_panel;
};

EntropyPanel::EntropyPanel(QWidget* parent) : QWidget(parent) {
    m_graph = new EntropyGraph(this);
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->addWidget(m_graph, 1);
    layout->addWidget(m_status);
}

void EntropyPanel::setEntropy(std::vector<float> blocks, BitPos totalBits) {
    m_graph->blocks = std::move(blocks);
    m_graph->total = totalBits;
    float lo = 8, hi = 0;
    for (float v : m_graph->blocks) {
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    m_status->setText(m_graph->blocks.empty()
                          ? tr("No data")
                          : tr("%1 blocks, entropy %2 – %3 bits/byte. Near 8: compressed or encrypted; 4–5: text; "
                               "0: constant. Click to go there.")
                                .arg(m_graph->blocks.size())
                                .arg(lo, 0, 'f', 2)
                                .arg(hi, 0, 'f', 2));
    m_graph->update();
}

void EntropyPanel::setComputing(bool computing) {
    if (computing) m_status->setText(tr("Computing..."));
}

void EntropyPanel::clear() {
    setEntropy({}, 0);
}

void EntropyPanel::setVisibleRange(BitPos start, BitPos end) {
    if (start == m_graph->visStart && end == m_graph->visEnd) return;
    m_graph->visStart = start;
    m_graph->visEnd = end;
    m_graph->update();
}

} // namespace bd
