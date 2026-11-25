// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Field.h"

#include <QColor>
#include <QDialog>
#include <QWidget>

#include <vector>

class QCheckBox;
class QComboBox;
class QTableWidget;

namespace bd {

class BitSource;

/// A named bit range inside every frame.
struct Field {
    QString name;
    std::uint64_t offset = 0; ///< bits from the frame start
    std::uint64_t length = 8;
    QColor color;
    FieldType type = FieldType::Unsigned;
    QString note; ///< free text, exported in reports
};

/// Table of fields: name, position, type, and the value in the frame under the cursor.
class FieldPanel : public QWidget {
    Q_OBJECT
public:
    explicit FieldPanel(QWidget* parent = nullptr);

    const std::vector<Field>& fields() const { return m_fields; }
    void setFields(std::vector<Field> fields);
    int addField(Field field);
    void updateField(int index, std::uint64_t offset, std::uint64_t length);
    void selectField(int index);
    int selectedField() const;
    QColor nextColor() const;

    /// Shows each field's value in the frame starting at `frameStart`.
    void updateValues(const BitSource* source, BitPos frameStart, std::uint64_t rowBits, const BcdOptions& bcd);

signals:
    void fieldsChanged();
    void selectionChanged(int index);
    void addFromSelectionRequested();
    void sortRequested();

private:
    void rebuild();
    void onItemChanged(int row, int column);
    void removeSelected();

    std::vector<Field> m_fields;
    QTableWidget* m_table;
    bool m_updating = false;
    const BitSource* m_source = nullptr;
    BitPos m_frameStart = 0;
    std::uint64_t m_rowBits = 0;
    BcdOptions m_bcd;
};

/// Chooses up to three fields to sort the frames by.
class SortDialog : public QDialog {
    Q_OBJECT
public:
    struct Key {
        int field = -1;
        bool descending = false;
    };

    SortDialog(const std::vector<Field>& fields, int preselect, QWidget* parent = nullptr);

    std::vector<Key> keys() const;
    bool uniqueKeys() const;

private:
    QComboBox* m_field[3];
    QComboBox* m_order[3];
    QCheckBox* m_unique;
};

} // namespace bd
