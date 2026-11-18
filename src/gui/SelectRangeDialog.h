// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Selection.h"

#include <QDialog>

#include <optional>

class QComboBox;
class QLabel;
class QLineEdit;
class QStackedWidget;
class QDialogButtonBox;

namespace bd {

/// Enter a selection by numbers: a linear start/end, a range of rows, or a block of rows x columns.
/// All indexes are 0-based and inclusive; numbers may be decimal or hex (0x...).
class SelectRangeDialog : public QDialog {
    Q_OBJECT
public:
    SelectRangeDialog(const BitSelection& current, std::uint64_t totalBits, std::uint64_t rowCount,
                      std::uint64_t rowBits, QWidget* parent = nullptr);

    /// The entered selection (valid after accept()).
    BitSelection selection() const { return m_result; }

private:
    void validate();

    std::uint64_t m_totalBits;
    std::uint64_t m_rowCount;
    std::uint64_t m_rowBits;
    BitSelection m_result;

    QComboBox* m_mode;
    QStackedWidget* m_pages;
    QComboBox* m_unit;
    QLineEdit* m_start;
    QLineEdit* m_end;
    QLineEdit* m_rowFirst;
    QLineEdit* m_rowLast;
    QLineEdit* m_blockRowFirst;
    QLineEdit* m_blockRowLast;
    QLineEdit* m_colFirst;
    QLineEdit* m_colLast;
    QLabel* m_info;
    QDialogButtonBox* m_buttons;
};

} // namespace bd
