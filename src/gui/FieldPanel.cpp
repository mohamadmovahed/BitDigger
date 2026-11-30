// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/IndexBase.h"
#include "gui/MathInput.h"
#include "gui/FieldPanel.h"

#include "core/BitSource.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QVBoxLayout>

namespace bd {

namespace {
enum Column { NameColumn, OffsetColumn, LengthColumn, TypeColumn, ValueColumn, NoteColumn, ColumnCount };

QString typeName(FieldType t) {
    return QString::fromLatin1(fieldTypeName(t).data(), static_cast<qsizetype>(fieldTypeName(t).size()));
}

/// Offset/length cells edit with a spin box that allows large bit counts.
class BitsDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex& index) const override {
        auto* spin = new ExprSpinBox(parent);
        spin->setRange(index.column() == LengthColumn ? 1 : indexBase(), 1 << 20);
        return spin;
    }
};
} // namespace

FieldPanel::FieldPanel(QWidget* parent) : QWidget(parent) {
    m_table = new QTableWidget(0, ColumnCount, this);
    m_table->setHorizontalHeaderLabels({tr("Name"), tr("Offset"), tr("Bits"), tr("Type"), tr("Value"), tr("Note")});
    m_table->verticalHeader()->hide();
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->horizontalHeader()->setSectionResizeMode(NameColumn, QHeaderView::Interactive);
    const int cw = fontMetrics().horizontalAdvance('0');
    m_table->setColumnWidth(NameColumn, cw * 10);
    m_table->setColumnWidth(OffsetColumn, cw * 7);
    m_table->setColumnWidth(LengthColumn, cw * 5);
    m_table->setColumnWidth(TypeColumn, cw * 12);
    m_table->setColumnWidth(ValueColumn, cw * 16);
    m_table->setMinimumWidth(cw * 50);
    m_table->setItemDelegateForColumn(OffsetColumn, new BitsDelegate(m_table));
    m_table->setItemDelegateForColumn(LengthColumn, new BitsDelegate(m_table));

    auto* add = new QPushButton(tr("Add"), this);
    add->setToolTip(tr("Make a field from the selected bits (Ctrl+D). You can also drag across the ruler."));
    auto* remove = new QPushButton(tr("Remove"), this);
    auto* sort = new QPushButton(tr("Sort Frames..."), this);
    sort->setToolTip(tr("Sort the rows (frames) by one or more fields"));
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(add);
    buttons->addWidget(remove);
    buttons->addStretch();
    buttons->addWidget(sort);

    auto* hint = new QLabel(tr("Select columns (drag across the ruler; Ctrl+drag adds more), then Ctrl+D or "
                               "right-click > Add Field from Selection: one field per selection."), this);
    hint->setWordWrap(true);
    hint->setEnabled(false);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_table);
    layout->addWidget(hint);
    layout->addLayout(buttons);

    connect(add, &QPushButton::clicked, this, &FieldPanel::addFromSelectionRequested);
    connect(remove, &QPushButton::clicked, this, &FieldPanel::removeSelected);
    connect(sort, &QPushButton::clicked, this, &FieldPanel::sortRequested);
    connect(m_table, &QTableWidget::cellChanged, this, &FieldPanel::onItemChanged);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, [this] { emit selectionChanged(selectedField()); });

    auto* del = new QAction(this);
    del->setShortcut(QKeySequence::Delete);
    del->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(del, &QAction::triggered, this, &FieldPanel::removeSelected);
    m_table->addAction(del);
}

QColor FieldPanel::nextColor() const {
    static const QColor kPalette[] = {QColor(52, 152, 219), QColor(231, 76, 60),  QColor(46, 204, 113),
                                      QColor(155, 89, 182), QColor(241, 196, 15), QColor(230, 126, 34),
                                      QColor(26, 188, 156), QColor(236, 64, 122)};
    return kPalette[m_fields.size() % std::size(kPalette)];
}

void FieldPanel::setFields(std::vector<Field> fields) {
    m_fields = std::move(fields);
    rebuild();
    emit fieldsChanged();
}

int FieldPanel::addField(Field field) {
    m_fields.push_back(std::move(field));
    rebuild();
    const int index = static_cast<int>(m_fields.size()) - 1;
    selectField(index);
    emit fieldsChanged();
    return index;
}

void FieldPanel::updateField(int index, std::uint64_t offset, std::uint64_t length) {
    if (index < 0 || index >= static_cast<int>(m_fields.size())) {
        return;
    }
    m_fields[static_cast<std::size_t>(index)].offset = offset;
    m_fields[static_cast<std::size_t>(index)].length = std::max<std::uint64_t>(1, length);
    rebuild();
    selectField(index);
    emit fieldsChanged();
}

void FieldPanel::selectField(int index) {
    if (index >= 0 && index < m_table->rowCount()) {
        m_table->selectRow(index);
    }
}

int FieldPanel::selectedField() const {
    const auto rows = m_table->selectionModel()->selectedRows();
    return rows.isEmpty() ? -1 : rows.first().row();
}

void FieldPanel::removeSelected() {
    const int i = selectedField();
    if (i < 0) {
        return;
    }
    m_fields.erase(m_fields.begin() + i);
    rebuild();
    selectField(std::min(i, static_cast<int>(m_fields.size()) - 1));
    emit fieldsChanged();
}

void FieldPanel::rebuild() {
    m_updating = true;
    const int selected = selectedField();
    m_table->setRowCount(static_cast<int>(m_fields.size()));
    for (int r = 0; r < static_cast<int>(m_fields.size()); ++r) {
        const Field& f = m_fields[static_cast<std::size_t>(r)];
        QPixmap swatch(12, 12);
        swatch.fill(f.color);
        auto* name = new QTableWidgetItem(QIcon(swatch), f.name);
        auto* offset = new QTableWidgetItem;
        offset->setData(Qt::EditRole, static_cast<qulonglong>(shownIndex(f.offset)));
        auto* length = new QTableWidgetItem;
        length->setData(Qt::EditRole, static_cast<qulonglong>(f.length));
        auto* value = new QTableWidgetItem;
        value->setFlags(value->flags() & ~Qt::ItemIsEditable);
        value->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        m_table->setItem(r, NameColumn, name);
        m_table->setItem(r, OffsetColumn, offset);
        m_table->setItem(r, LengthColumn, length);
        m_table->setItem(r, ValueColumn, value);
        auto* note = new QTableWidgetItem(f.note);
        note->setToolTip(f.note);
        m_table->setItem(r, NoteColumn, note);

        auto* type = new QComboBox(m_table);
        for (FieldType t : kAllFieldTypes) {
            type->addItem(typeName(t), static_cast<int>(t));
        }
        type->setCurrentIndex(type->findData(static_cast<int>(f.type)));
        connect(type, &QComboBox::activated, this, [this, type, r] {
            if (r < static_cast<int>(m_fields.size())) {
                m_fields[static_cast<std::size_t>(r)].type = static_cast<FieldType>(type->currentData().toInt());
                updateValues(m_source, m_frameStart, m_rowBits, m_bcd);
                emit fieldsChanged();
            }
        });
        m_table->setCellWidget(r, TypeColumn, type);
    }
    if (selected >= 0) {
        selectField(std::min(selected, static_cast<int>(m_fields.size()) - 1));
    }
    m_updating = false;
    updateValues(m_source, m_frameStart, m_rowBits, m_bcd);
}

void FieldPanel::onItemChanged(int row, int column) {
    if (m_updating || row < 0 || row >= static_cast<int>(m_fields.size())) {
        return;
    }
    Field& f = m_fields[static_cast<std::size_t>(row)];
    const QTableWidgetItem* item = m_table->item(row, column);
    switch (column) {
    case NameColumn:
        f.name = item->text();
        break;
    case OffsetColumn: {
        std::uint64_t o = 0;
        f.offset = fromShownIndex(item->data(Qt::EditRole).toULongLong(), o) ? o : 0;
        break;
    }
    case LengthColumn:
        f.length = std::max<qulonglong>(1, item->data(Qt::EditRole).toULongLong());
        break;
    case NoteColumn:
        f.note = item->text();
        emit fieldsChanged();
        return;
    default:
        return;
    }
    updateValues(m_source, m_frameStart, m_rowBits, m_bcd);
    emit fieldsChanged();
}

void FieldPanel::updateValues(const BitSource* source, BitPos frameStart, std::uint64_t rowBits,
                              const BcdOptions& bcd) {
    m_source = source;
    m_frameStart = frameStart;
    m_rowBits = rowBits;
    m_bcd = bcd;
    m_updating = true;
    for (int r = 0; r < static_cast<int>(m_fields.size()) && r < m_table->rowCount(); ++r) {
        const Field& f = m_fields[static_cast<std::size_t>(r)];
        QTableWidgetItem* item = m_table->item(r, ValueColumn);
        if (!item) {
            continue;
        }
        if (!source) {
            item->setText({});
        } else if (f.offset + f.length > rowBits) {
            item->setText(tr("(outside the row)"));
        } else {
            item->setText(QString::fromStdString(formatField(*source, frameStart + f.offset, f.length, f.type, bcd)));
        }
        item->setToolTip(item->text());
    }
    m_updating = false;
}

// ---- sort dialog --------------------------------------------------------------------------------

SortDialog::SortDialog(const std::vector<Field>& fields, int preselect, QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Sort Frames"));
    auto* form = new QFormLayout;
    auto* intro = new QLabel(tr("Rows are shown in key order; frames with equal keys keep their file order. "
                                "The data is not changed."),
                             this);
    intro->setWordWrap(true);
    for (int k = 0; k < 3; ++k) {
        m_field[k] = new QComboBox(this);
        if (k > 0) {
            m_field[k]->addItem(tr("(none)"), -1);
        }
        for (int i = 0; i < static_cast<int>(fields.size()); ++i) {
            const Field& f = fields[static_cast<std::size_t>(i)];
            m_field[k]->addItem(tr("%1  (%2 bits @ %3, %4)").arg(f.name).arg(f.length).arg(shownIndex(f.offset)).arg(typeName(f.type)), i);
        }
        m_order[k] = new QComboBox(this);
        m_order[k]->addItem(tr("Ascending"));
        m_order[k]->addItem(tr("Descending"));
        auto* row = new QHBoxLayout;
        row->addWidget(m_field[k], 1);
        row->addWidget(m_order[k]);
        form->addRow(k == 0 ? tr("Sort by:") : tr("Then by:"), row);
    }
    if (preselect >= 0) {
        m_field[0]->setCurrentIndex(m_field[0]->findData(preselect));
    }
    m_unique = new QCheckBox(tr("Show only the first frame of each distinct key"), this);
    form->addRow(m_unique);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Sort"));
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addLayout(form);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

std::vector<SortDialog::Key> SortDialog::keys() const {
    std::vector<Key> keys;
    for (int k = 0; k < 3; ++k) {
        const int field = m_field[k]->currentData().toInt();
        if (field >= 0) {
            keys.push_back({field, m_order[k]->currentIndex() == 1});
        }
    }
    return keys;
}

bool SortDialog::uniqueKeys() const {
    return m_unique->isChecked();
}

} // namespace bd
