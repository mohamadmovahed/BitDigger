// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QWidget>

#include <cstdint>
#include <optional>

class QComboBox;
class QGroupBox;
class QLabel;
class QLineEdit;

namespace bd {

class BitView;

/// The current selection tool's limits as editable numbers, kept in step with the view: dragging updates the
/// numbers, editing a number updates the selection. Each range has a start, an end and a length (height for
/// rows, width for columns); changing one updates the others: the length moves the end, the end changes the
/// length, the start moves the range and keeps its length.
class SelectionPanel : public QWidget {
    Q_OBJECT
public:
    explicit SelectionPanel(BitView* view, QWidget* parent = nullptr);

    /// Reads the selection from the view.
    void refresh();
    /// Puts the keyboard focus on the first number of the current tool.
    void focusFirst();

private:
    struct Range {
        QLineEdit* start = nullptr;
        QLineEdit* end = nullptr;
        QLineEdit* length = nullptr;
    };
    enum class Edited { Start, End, Length };

    Range makeRange(QGroupBox* box, const QString& lengthLabel);
    void edited(Range& r, Edited which, std::uint64_t count);
    void apply();
    std::uint64_t streamScale() const;
    std::uint64_t rowTotal() const;
    static void setRange(const Range& r, std::uint64_t first, std::uint64_t last);
    static std::optional<std::pair<std::uint64_t, std::uint64_t>> read(const Range& r);

    BitView* m_view;
    QLabel* m_title;
    QLabel* m_summary;
    QGroupBox* m_streamBox;
    QGroupBox* m_rowsBox;
    QGroupBox* m_columnsBox;
    QComboBox* m_unit;
    Range m_stream, m_rows, m_columns;
    bool m_updating = false;
};

} // namespace bd
