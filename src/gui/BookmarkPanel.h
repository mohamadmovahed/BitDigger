// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"

#include <QAbstractTableModel>
#include <QColor>
#include <QWidget>

#include <vector>

class QTableView;

namespace bd {

struct Bookmark {
    QString name;
    BitPos start = 0;
    std::uint64_t length = 1;
    QColor color;
    QString note; ///< free text, exported in reports
};

/// Bookmarks sorted by start position. The name column is editable.
class BookmarkModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { NameColumn, OffsetColumn, LengthColumn, NoteColumn, ColumnCount };

    using QAbstractTableModel::QAbstractTableModel;

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;

    /// Inserts in sorted position and returns the row.
    int add(Bookmark bookmark);
    void remove(int row);
    void clear();
    const std::vector<Bookmark>& bookmarks() const { return m_items; }
    void setBookmarks(std::vector<Bookmark> items);
    const Bookmark& at(int row) const { return m_items[static_cast<std::size_t>(row)]; }

    /// Next color from a fixed palette, cycling.
    QColor nextColor() const;

signals:
    void bookmarksChanged();

private:
    std::vector<Bookmark> m_items;
};

class BookmarkPanel : public QWidget {
    Q_OBJECT
public:
    explicit BookmarkPanel(BookmarkModel* model, QWidget* parent = nullptr);

    void selectRow(int row, bool edit = false);

signals:
    void activated(const bd::Bookmark& bookmark);
    void addRequested();

private:
    void removeSelected();

    BookmarkModel* m_model;
    QTableView* m_view;
};

} // namespace bd
