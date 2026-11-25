// SPDX-License-Identifier: GPL-3.0-or-later
// Small building blocks for the analysis windows: summary cards and a percentage bar in table cells.
#pragma once

#include <QFrame>
#include <QStyledItemDelegate>

#include <vector>

class QGridLayout;
class QLabel;
class QTableWidget;
class QTreeWidget;
class QTableWidgetItem;

namespace bd {

/// A card with a small caption, a large value and an optional note.
class StatCard : public QFrame {
public:
    StatCard(const QString& caption, const QString& value, const QString& note = {}, QWidget* parent = nullptr);
    /// good = green value, bad = red value (e.g. errors), neither = normal.
    void setTone(int tone);
    static constexpr int Normal = 0, Good = 1, Bad = 2;

private:
    QLabel* m_value;
};

/// Lays cards out in rows of `columns`.
QWidget* cardGrid(const std::vector<StatCard*>& cards, int columns, QWidget* parent);

/// Paints a bar behind the number for cells whose Qt::UserRole holds a fraction 0..1.
class PercentBarDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
};

/// A read-only, sortable table with the given headers and tidy defaults.
QTableWidget* makeTable(const QStringList& headers, QWidget* parent);
/// A tree with the given headers.
QTreeWidget* makeTree(const QStringList& headers, QWidget* parent);
/// A table item that sorts by number.
QTableWidgetItem* numberItem(double value, const QString& text);

} // namespace bd
