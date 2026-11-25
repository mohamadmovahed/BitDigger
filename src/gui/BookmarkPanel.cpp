// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/BookmarkPanel.h"

#include "core/Offsets.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QHeaderView>
#include <QKeyEvent>
#include <QPixmap>
#include <QPushButton>
#include <QTableView>
#include <QVBoxLayout>

#include <algorithm>

namespace bd {

// ---- model --------------------------------------------------------------------------------------

int BookmarkModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_items.size());
}

int BookmarkModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant BookmarkModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() >= rowCount()) {
        return {};
    }
    const Bookmark& b = at(index.row());
    switch (index.column()) {
    case NameColumn:
        if (role == Qt::DisplayRole || role == Qt::EditRole) {
            return b.name;
        }
        if (role == Qt::DecorationRole) {
            QPixmap swatch(12, 12);
            swatch.fill(b.color);
            return swatch;
        }
        break;
    case OffsetColumn:
        if (role == Qt::DisplayRole) {
            return QStringLiteral("0x") + QString::fromStdString(formatByteBitHex(b.start));
        }
        if (role == Qt::ToolTipRole) {
            return tr("Bit %1").arg(b.start);
        }
        break;
    case LengthColumn:
        if (role == Qt::DisplayRole) {
            return tr("%1 bits").arg(b.length);
        }
        break;
    case NoteColumn:
        if (role == Qt::DisplayRole || role == Qt::EditRole || role == Qt::ToolTipRole) {
            return b.note;
        }
        break;
    default:
        break;
    }
    return {};
}

bool BookmarkModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    if (!index.isValid() || (index.column() != NameColumn && index.column() != NoteColumn) || role != Qt::EditRole) {
        return false;
    }
    Bookmark& b = m_items[static_cast<std::size_t>(index.row())];
    (index.column() == NameColumn ? b.name : b.note) = value.toString();
    emit dataChanged(index, index);
    emit bookmarksChanged();
    return true;
}

QVariant BookmarkModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return {};
    }
    switch (section) {
    case NameColumn:
        return tr("Name");
    case OffsetColumn:
        return tr("Offset");
    case LengthColumn:
        return tr("Length");
    case NoteColumn:
        return tr("Note");
    default:
        return {};
    }
}

Qt::ItemFlags BookmarkModel::flags(const QModelIndex& index) const {
    Qt::ItemFlags f = QAbstractTableModel::flags(index);
    if (index.column() == NameColumn || index.column() == NoteColumn) {
        f |= Qt::ItemIsEditable;
    }
    return f;
}

int BookmarkModel::add(Bookmark bookmark) {
    const auto it = std::upper_bound(m_items.begin(), m_items.end(), bookmark.start,
                                     [](BitPos pos, const Bookmark& b) { return pos < b.start; });
    const int row = static_cast<int>(it - m_items.begin());
    beginInsertRows({}, row, row);
    m_items.insert(it, std::move(bookmark));
    endInsertRows();
    emit bookmarksChanged();
    return row;
}

void BookmarkModel::remove(int row) {
    if (row < 0 || row >= rowCount()) {
        return;
    }
    beginRemoveRows({}, row, row);
    m_items.erase(m_items.begin() + row);
    endRemoveRows();
    emit bookmarksChanged();
}

void BookmarkModel::clear() {
    setBookmarks({});
}

void BookmarkModel::setBookmarks(std::vector<Bookmark> items) {
    std::sort(items.begin(), items.end(), [](const Bookmark& a, const Bookmark& b) { return a.start < b.start; });
    beginResetModel();
    m_items = std::move(items);
    endResetModel();
    emit bookmarksChanged();
}

QColor BookmarkModel::nextColor() const {
    static const QColor kPalette[] = {QColor(230, 126, 34), QColor(46, 204, 113), QColor(155, 89, 182),
                                      QColor(231, 76, 60),  QColor(52, 152, 219), QColor(241, 196, 15),
                                      QColor(26, 188, 156), QColor(236, 64, 122)};
    return kPalette[m_items.size() % std::size(kPalette)];
}

// ---- panel --------------------------------------------------------------------------------------

BookmarkPanel::BookmarkPanel(BookmarkModel* model, QWidget* parent) : QWidget(parent), m_model(model) {
    m_view = new QTableView(this);
    m_view->setModel(model);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setSelectionMode(QAbstractItemView::SingleSelection);
    m_view->setEditTriggers(QAbstractItemView::EditKeyPressed | QAbstractItemView::SelectedClicked);
    m_view->verticalHeader()->hide();
    m_view->horizontalHeader()->setStretchLastSection(true);
    m_view->horizontalHeader()->setSectionResizeMode(BookmarkModel::NameColumn, QHeaderView::Stretch);
    m_view->horizontalHeader()->setSectionResizeMode(BookmarkModel::OffsetColumn, QHeaderView::ResizeToContents);
    m_view->horizontalHeader()->setSectionResizeMode(BookmarkModel::LengthColumn, QHeaderView::ResizeToContents);

    auto* add = new QPushButton(tr("Add"), this);
    add->setToolTip(tr("Bookmark the selection (Ctrl+B)"));
    auto* remove = new QPushButton(tr("Remove"), this);
    remove->setToolTip(tr("Remove the selected bookmark (Delete)"));

    auto* buttons = new QHBoxLayout;
    buttons->addWidget(add);
    buttons->addWidget(remove);
    buttons->addStretch();

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_view);
    layout->addLayout(buttons);

    connect(add, &QPushButton::clicked, this, &BookmarkPanel::addRequested);
    connect(remove, &QPushButton::clicked, this, &BookmarkPanel::removeSelected);
    connect(m_view, &QTableView::activated, this, [this](const QModelIndex& index) {
        // Return in the name editor also reaches the view; jumping then would steal focus from the editor
        // while Qt is still closing it.
        if (qobject_cast<QLineEdit*>(QApplication::focusWidget()) && m_view->isAncestorOf(QApplication::focusWidget())) {
            return;
        }
        if (index.isValid()) {
            emit activated(m_model->at(index.row()));
        }
    });
    connect(m_view, &QTableView::clicked, this, [this](const QModelIndex& index) {
        if (index.isValid() && index.column() != BookmarkModel::NameColumn) {
            emit activated(m_model->at(index.row()));
        }
    });

    auto* del = new QAction(this);
    del->setShortcut(QKeySequence::Delete);
    del->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(del, &QAction::triggered, this, &BookmarkPanel::removeSelected);
    m_view->addAction(del);
}

void BookmarkPanel::selectRow(int row, bool edit) {
    const QModelIndex index = m_model->index(row, BookmarkModel::NameColumn);
    m_view->setCurrentIndex(index);
    m_view->scrollTo(index);
    if (edit) {
        m_view->edit(index);
    }
}

void BookmarkPanel::removeSelected() {
    const QModelIndex index = m_view->currentIndex();
    if (index.isValid()) {
        m_model->remove(index.row());
    }
}

} // namespace bd
