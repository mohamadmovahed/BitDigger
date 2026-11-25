// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/AnalysisWidgets.h"

#include "gui/Theme.h"

#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace bd {

StatCard::StatCard(const QString& caption, const QString& value, const QString& note, QWidget* parent) : QFrame(parent) {
    setObjectName("statCard");
    setFrameShape(QFrame::StyledPanel);
    const QColor base = palette().color(QPalette::Base);
    const QColor line = palette().color(QPalette::Mid);
    setStyleSheet(QStringLiteral("QFrame#statCard { background: %1; border: 1px solid %2; border-radius: 8px; }")
                      .arg(base.name(), line.name()));
    auto* cap = new QLabel(caption.toUpper(), this);
    QFont small = cap->font();
    small.setPointSizeF(small.pointSizeF() * 0.8);
    small.setBold(true);
    cap->setFont(small);
    cap->setStyleSheet(QStringLiteral("color: %1; border: none;").arg(palette().color(QPalette::PlaceholderText).name()));
    m_value = new QLabel(value, this);
    QFont big = m_value->font();
    big.setPointSizeF(big.pointSizeF() * 1.6);
    big.setBold(true);
    m_value->setFont(big);
    m_value->setStyleSheet(QStringLiteral("border: none;"));
    m_value->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 8, 12, 8);
    layout->setSpacing(2);
    layout->addWidget(cap);
    layout->addWidget(m_value);
    if (!note.isEmpty()) {
        auto* n = new QLabel(note, this);
        n->setWordWrap(true);
        n->setStyleSheet(QStringLiteral("color: %1; border: none;").arg(palette().color(QPalette::PlaceholderText).name()));
        layout->addWidget(n);
    }
    layout->addStretch(1);
}

void StatCard::setTone(int tone) {
    const QString color = tone == Good ? QStringLiteral("#2e9d55") : tone == Bad ? QStringLiteral("#d64545") : QString();
    m_value->setStyleSheet(color.isEmpty() ? QStringLiteral("border: none;") : QStringLiteral("border: none; color: %1;").arg(color));
}

QWidget* cardGrid(const std::vector<StatCard*>& cards, int columns, QWidget* parent) {
    auto* w = new QWidget(parent);
    auto* grid = new QGridLayout(w);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(8);
    for (std::size_t i = 0; i < cards.size(); ++i) {
        cards[i]->setParent(w);
        grid->addWidget(cards[i], static_cast<int>(i) / columns, static_cast<int>(i) % columns);
    }
    for (int c = 0; c < columns; ++c) grid->setColumnStretch(c, 1);
    return w;
}

void PercentBarDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const {
    const QVariant v = index.data(Qt::UserRole);
    if (v.isValid()) {
        const double f = std::clamp(v.toDouble(), 0.0, 1.0);
        QColor bar = accentColor();
        bar.setAlpha(70);
        QRect r = option.rect.adjusted(2, 3, -2, -3);
        r.setWidth(std::max(1, static_cast<int>(r.width() * f)));
        painter->save();
        painter->setPen(Qt::NoPen);
        painter->setBrush(bar);
        painter->drawRoundedRect(r, 3, 3);
        painter->restore();
    }
    QStyledItemDelegate::paint(painter, option, index);
}

namespace {
class NumberItem : public QTableWidgetItem {
public:
    NumberItem(double v, const QString& text) : QTableWidgetItem(text), m_v(v) { setTextAlignment(Qt::AlignRight | Qt::AlignVCenter); }
    bool operator<(const QTableWidgetItem& other) const override {
        if (const auto* o = dynamic_cast<const NumberItem*>(&other)) return m_v < o->m_v;
        return QTableWidgetItem::operator<(other);
    }

private:
    double m_v;
};
} // namespace

QTableWidgetItem* numberItem(double value, const QString& text) { return new NumberItem(value, text); }

QTableWidget* makeTable(const QStringList& headers, QWidget* parent) {
    auto* t = new QTableWidget(0, static_cast<int>(headers.size()), parent);
    t->setHorizontalHeaderLabels(headers);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setAlternatingRowColors(true);
    t->verticalHeader()->hide();
    t->verticalHeader()->setDefaultSectionSize(t->fontMetrics().height() + 8);
    t->horizontalHeader()->setStretchLastSection(true);
    t->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    t->setWordWrap(false);
    return t;
}

QTreeWidget* makeTree(const QStringList& headers, QWidget* parent) {
    auto* t = new QTreeWidget(parent);
    t->setHeaderLabels(headers);
    t->setAlternatingRowColors(true);
    t->setUniformRowHeights(true);
    t->header()->setStretchLastSection(true);
    return t;
}

} // namespace bd
