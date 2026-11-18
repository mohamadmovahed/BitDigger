// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"

#include <QDialog>

#include <optional>

class QComboBox;
class QLabel;
class QLineEdit;
class QDialogButtonBox;

namespace bd {

/// Asks for a byte or bit offset ("1234", "0x4D2", "0x4D2.5").
class GotoDialog : public QDialog {
    Q_OBJECT
public:
    GotoDialog(std::uint64_t totalBits, QWidget* parent = nullptr);

    std::optional<BitPos> position() const;

private:
    void validate();

    std::uint64_t m_totalBits;
    QLineEdit* m_edit;
    QComboBox* m_unit;
    QLabel* m_hint;
    QDialogButtonBox* m_buttons;
};

} // namespace bd
