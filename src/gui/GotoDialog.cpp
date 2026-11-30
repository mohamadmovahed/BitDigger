// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/IndexBase.h"
#include "gui/MathInput.h"
#include "gui/GotoDialog.h"

#include "core/Offsets.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>

namespace bd {

GotoDialog::GotoDialog(std::uint64_t totalBits, QWidget* parent) : QDialog(parent), m_totalBits(totalBits) {
    setWindowTitle(tr("Go to Offset"));
    m_edit = new QLineEdit(this);
    m_edit->setPlaceholderText(tr("e.g. 1024, 0x400, 0x400.3, 188*16"));
    enableMath(m_edit);
    m_unit = new QComboBox(this);
    m_unit->addItem(tr("Byte offset"));
    m_unit->addItem(tr("Bit offset"));
    m_unit->setCurrentIndex(QSettings().value("goto/unit", 0).toInt());
    m_hint = new QLabel(this);
    m_hint->setWordWrap(true);
    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);

    auto* form = new QFormLayout(this);
    form->addRow(tr("Offset:"), m_edit);
    form->addRow(tr("Unit:"), m_unit);
    form->addRow(m_hint);
    form->addRow(m_buttons);

    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_edit, &QLineEdit::textChanged, this, &GotoDialog::validate);
    connect(m_unit, &QComboBox::currentIndexChanged, this, &GotoDialog::validate);
    connect(this, &QDialog::accepted, this, [this] { QSettings().setValue("goto/unit", m_unit->currentIndex()); });
    validate();
}

std::optional<BitPos> GotoDialog::position() const {
    const auto unit = m_unit->currentIndex() == 0 ? OffsetUnit::Byte : OffsetUnit::Bit;
    auto pos = parseOffset(m_edit->text().toStdString(), unit);
    // Bit numbers count from the index base; byte offsets are addresses (from 0x0).
    if (pos && unit == OffsetUnit::Bit) {
        std::uint64_t zero = 0;
        if (!fromShownIndex(*pos, zero)) return std::nullopt;
        pos = zero;
    }
    if (!pos || *pos >= m_totalBits) {
        return std::nullopt;
    }
    return pos;
}

void GotoDialog::validate() {
    const auto pos = position();
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(pos.has_value());
    if (m_edit->text().trimmed().isEmpty()) {
        m_hint->setText(tr("Decimal, or hex with 0x prefix / h suffix. Byte offsets accept .bit (0-7)."));
    } else if (!pos) {
        m_hint->setText(tr("Invalid or beyond end of data."));
    } else {
        m_hint->setText(tr("Bit %1 (byte 0x%2)")
                            .arg(shownIndex(*pos))
                            .arg(QString::fromStdString(formatByteBitHex(*pos))));
    }
}

} // namespace bd
