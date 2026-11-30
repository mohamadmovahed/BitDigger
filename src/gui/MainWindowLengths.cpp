// SPDX-License-Identifier: GPL-3.0-or-later
// Packet lengths from a field of each row, and clearing them.
#include "gui/MainWindow.h"
#include "gui/MathInput.h"

#include "gui/BitView.h"
#include "gui/IndexBase.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStatusBar>
#include <QVBoxLayout>

namespace bd {

void MainWindow::lengthsFromField() {
    if (!m_source || m_source->bitSize() == 0 || m_current < 0) return;
    const auto& fields = m_fieldPanel->fields();
    if (fields.empty()) {
        QMessageBox::information(this, tr("Set Packet Lengths from Field"),
                                 tr("Define the length field first: drag across the ruler over it (or select its bits in a "
                                    "row and press Ctrl+D)."));
        return;
    }
    const RowGeometry g = m_view->geometry();
    QSettings settings;
    QDialog d(this);
    d.setWindowTitle(tr("Set Packet Lengths from Field"));
    auto* field = new QComboBox(&d);
    field->setObjectName("field");
    for (const Field& f : fields) {
        field->addItem(tr("%1  (bits %2–%3)").arg(f.name).arg(shownIndex(f.offset)).arg(shownIndex(f.offset + f.length - 1)));
    }
    field->setCurrentIndex(std::max(0, m_fieldPanel->selectedField()));
    auto* unit = new QComboBox(&d);
    unit->setObjectName("unit");
    unit->addItems({tr("Bytes"), tr("Bits"), tr("16-bit words"), tr("32-bit words")});
    unit->setCurrentIndex(settings.value("lengths/unit", 0).toInt());
    auto* order = new QComboBox(&d);
    order->setObjectName("order");
    order->addItems({tr("Big endian (most significant byte first)"), tr("Little endian")});
    order->setCurrentIndex(settings.value("lengths/littleEndian", false).toBool() ? 1 : 0);
    auto* from = new QComboBox(&d);
    from->setObjectName("from");
    from->addItems({tr("The start of the row (e.g. IPv4 total length)"), tr("The start of the field"),
                    tr("The end of the field (e.g. the bytes after a length field)")});
    from->setCurrentIndex(settings.value("lengths/from", 0).toInt());
    auto* add = new ExprSpinBox(&d);
    add->setObjectName("add");
    add->setRange(-65536, 65536);
    add->setSuffix(tr(" bytes"));
    add->setValue(settings.value("lengths/add", 0).toInt());
    add->setToolTip(tr("Added to the length, e.g. a header or CRC the length field does not count (negative to subtract)"));
    auto* example = new QLabel(&d);
    example->setWordWrap(true);
    auto* form = new QFormLayout;
    form->addRow(tr("Length field:"), field);
    form->addRow(tr("Counts:"), unit);
    form->addRow(tr("Byte order:"), order);
    form->addRow(tr("Counted from:"), from);
    form->addRow(tr("Plus:"), add);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Set Lengths"));
    connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    auto* layout = new QVBoxLayout(&d);
    layout->addWidget(new QLabel(tr("Each row's packet length is read from a field of the row: the rows become packets "
                                    "padded to the row width (a Length column, sorting and filtering by length, packet "
                                    "tools)."),
                                 &d));
    layout->addLayout(form);
    layout->addWidget(example);
    layout->addWidget(buttons);

    // The length of row r with the settings in the dialog.
    static const std::uint64_t units[] = {8, 1, 16, 32};
    auto lengthOf = [&](std::uint64_t r) -> std::uint64_t {
        const Field& f = fields[static_cast<std::size_t>(std::max(0, field->currentIndex()))];
        return packetLengthFromField(*m_source, g, r, f.offset, f.length, units[unit->currentIndex()], order->currentIndex() == 1,
                                     static_cast<LengthBase>(from->currentIndex()), add->value());
    };
    auto update = [&] {
        const Field& f = fields[static_cast<std::size_t>(std::max(0, field->currentIndex()))];
        order->setEnabled(f.length % 8 == 0 && f.length > 8);
        if (f.offset + f.length > g.rowBits) {
            example->setText(tr("<span style='color:#c0392b'>The field does not fit in the row width.</span>"));
            buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
            return;
        }
        QStringList rows;
        for (std::uint64_t r = 0; r < std::min<std::uint64_t>(4, g.rowCount()); ++r) {
            const std::uint64_t l = lengthOf(r);
            rows << (l % 8 ? tr("row %1: %2 bits").arg(shownIndex(r)).arg(l) : tr("row %1: %2 bytes").arg(shownIndex(r)).arg(l / 8));
        }
        example->setText(tr("First rows: %1. Rows are %2 bytes wide; longer lengths are cut to the row.")
                             .arg(rows.join(QStringLiteral(", ")))
                             .arg(g.rowBits / 8));
        buttons->button(QDialogButtonBox::Ok)->setEnabled(true);
    };
    for (QComboBox* c : {field, unit, order, from}) connect(c, &QComboBox::currentIndexChanged, &d, update);
    connect(add, &QSpinBox::valueChanged, &d, update);
    update();
    if (d.exec() != QDialog::Accepted) return;
    settings.setValue("lengths/unit", unit->currentIndex());
    settings.setValue("lengths/littleEndian", order->currentIndex() == 1);
    settings.setValue("lengths/from", from->currentIndex());
    settings.setValue("lengths/add", add->value());

    const Field& f = fields[static_cast<std::size_t>(std::max(0, field->currentIndex()))];
    setCurrentLengths(bd::lengthsFromField(*m_source, g, f.offset, f.length, units[unit->currentIndex()], order->currentIndex() == 1,
                                       static_cast<LengthBase>(from->currentIndex()), add->value()));
    statusBar()->showMessage(tr("Packet lengths set for %L1 rows from field \"%2\"")
                                 .arg(g.rowCount())
                                 .arg(fields[static_cast<std::size_t>(field->currentIndex())].name),
                             5000);
}

void MainWindow::clearLengths() {
    if (m_current < 0 || !m_docs[static_cast<std::size_t>(m_current)]->lengths) {
        statusBar()->showMessage(tr("This tab has no packet lengths"), 3000);
        return;
    }
    setCurrentLengths(nullptr);
    statusBar()->showMessage(tr("Packet lengths cleared: the rows are plain rows again"), 4000);
}

} // namespace bd
