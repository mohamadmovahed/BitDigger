// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/SelectRangeDialog.h"
#include "gui/MathInput.h"

#include "core/Offsets.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace bd {

namespace {
QLineEdit* numberEdit(QWidget* parent, std::uint64_t value) {
    auto* e = new QLineEdit(QString::number(value), parent);
    e->setPlaceholderText(QObject::tr("number, 0x hex or e.g. 188*8"));
    return enableMath(e);
}

std::optional<std::uint64_t> number(const QLineEdit* e) {
    return parseOffset(e->text().toStdString(), OffsetUnit::Bit);
}
} // namespace

SelectRangeDialog::SelectRangeDialog(const BitSelection& current, std::uint64_t totalBits, std::uint64_t rowCount,
                                     std::uint64_t rowBits, QWidget* parent)
    : QDialog(parent), m_totalBits(totalBits), m_rowCount(rowCount), m_rowBits(rowBits), m_result(current) {
    setWindowTitle(tr("Select Range"));
    m_mode = new QComboBox(this);
    m_mode->addItem(tr("Linear: from start to end"), static_cast<int>(SelectionMode::Linear));
    m_mode->addItem(tr("Rows: whole rows"), static_cast<int>(SelectionMode::Rows));
    m_mode->addItem(tr("Columns: the same bits in a range of rows"), static_cast<int>(SelectionMode::Columns));
    m_mode->setCurrentIndex(m_mode->findData(static_cast<int>(current.mode)));
    m_spec = new QComboBox(this);
    m_spec->addItem(tr("First and last"));
    m_spec->addItem(tr("First and length"));
    m_spec->setToolTip(tr("Give the end of the range as its last index or as its length"));

    // Linear page
    auto* linear = new QWidget(this);
    auto* lf = new QFormLayout(linear);
    m_unit = new QComboBox(linear);
    m_unit->addItem(tr("Bits"));
    m_unit->addItem(tr("Bytes"));
    m_unit->setCurrentIndex(QSettings().value("selectRange/unit", 0).toInt());
    m_start = numberEdit(linear, current.start);
    m_end = numberEdit(linear, current.end > current.start ? current.end - 1 : current.start);
    if (m_unit->currentIndex() == 1) {
        m_start->setText(QString::number(current.start / 8));
        m_end->setText(QString::number(current.end > 0 ? (current.end - 1) / 8 : 0));
    }
    lf->addRow(tr("Unit:"), m_unit);
    lf->addRow(tr("First:"), m_start);
    lf->addRow(tr("Last (included):"), m_end);
    m_secondLabels.push_back({qobject_cast<QLabel*>(lf->labelForField(m_end)), {tr("Last (included):"), tr("Length:")}});

    // Rows page
    auto* rows = new QWidget(this);
    auto* rf = new QFormLayout(rows);
    m_rowFirst = numberEdit(rows, current.firstRow);
    m_rowLast = numberEdit(rows, current.lastRow);
    rf->addRow(tr("First row:"), m_rowFirst);
    rf->addRow(tr("Last row (included):"), m_rowLast);
    m_secondLabels.push_back({qobject_cast<QLabel*>(rf->labelForField(m_rowLast)), {tr("Last row (included):"), tr("Number of rows:")}});

    // Columns page
    auto* cols = new QWidget(this);
    auto* cf = new QFormLayout(cols);
    m_blockRowFirst = numberEdit(cols, current.firstRow);
    m_blockRowLast = numberEdit(cols, current.lastRow);
    m_colFirst = numberEdit(cols, current.column);
    m_colLast = numberEdit(cols, current.columnBits ? current.column + current.columnBits - 1 : current.column);
    m_allRows = new QCheckBox(tr("All rows (whole columns)"), cols);
    m_allRows->setChecked(current.mode == SelectionMode::Columns && current.firstRow == 0 && current.lastRow + 1 >= rowCount);
    cf->addRow(m_allRows);
    cf->addRow(tr("First row:"), m_blockRowFirst);
    cf->addRow(tr("Last row (included):"), m_blockRowLast);
    cf->addRow(tr("First bit in the row:"), m_colFirst);
    cf->addRow(tr("Last bit in the row (included):"), m_colLast);
    m_secondLabels.push_back({qobject_cast<QLabel*>(cf->labelForField(m_blockRowLast)), {tr("Last row (included):"), tr("Number of rows:")}});
    m_secondLabels.push_back({qobject_cast<QLabel*>(cf->labelForField(m_colLast)), {tr("Last bit in the row (included):"), tr("Number of bits:")}});
    connect(m_allRows, &QCheckBox::toggled, this, [this](bool all) {
        m_blockRowFirst->setEnabled(!all);
        m_blockRowLast->setEnabled(!all);
        validate();
    });
    m_blockRowFirst->setEnabled(!m_allRows->isChecked());
    m_blockRowLast->setEnabled(!m_allRows->isChecked());

    // Names for tests and accessibility.
    m_mode->setObjectName("mode");
    m_spec->setObjectName("spec");
    m_allRows->setObjectName("allRows");
    const std::pair<QLineEdit*, const char*> names[] = {{m_start, "start"}, {m_end, "end"}, {m_rowFirst, "rowFirst"},
                                                        {m_rowLast, "rowLast"}, {m_blockRowFirst, "blockRowFirst"},
                                                        {m_blockRowLast, "blockRowLast"}, {m_colFirst, "colFirst"},
                                                        {m_colLast, "colLast"}};
    for (const auto& [e, n] : names) e->setObjectName(n);

    m_pages = new QStackedWidget(this);
    m_pages->addWidget(linear);
    m_pages->addWidget(rows);
    m_pages->addWidget(cols);
    m_pages->setCurrentIndex(m_mode->currentIndex());

    auto* limits = new QLabel(tr("Data: %L1 bits, %L2 rows of %L3 bits. Indexes start at 0.")
                                  .arg(totalBits)
                                  .arg(rowCount)
                                  .arg(rowBits),
                              this);
    limits->setEnabled(false);
    m_info = new QLabel(this);
    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_buttons->button(QDialogButtonBox::Ok)->setText(tr("Select"));

    auto* layout = new QVBoxLayout(this);
    auto* top = new QFormLayout;
    top->addRow(tr("Select:"), m_mode);
    top->addRow(tr("Range given as:"), m_spec);
    layout->addLayout(top);
    layout->addWidget(m_pages);
    layout->addWidget(limits);
    layout->addWidget(m_info);
    layout->addWidget(m_buttons);
    setMinimumWidth(440);

    connect(m_mode, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_pages->setCurrentIndex(i);
        validate();
    });
    connect(m_unit, &QComboBox::currentIndexChanged, this, &SelectRangeDialog::validate);
    const int spec = QSettings().value("selectRange/spec", 0).toInt();
    if (spec == 1) {
        m_spec->setCurrentIndex(1);
        switchSpec(1);
    }
    connect(m_spec, &QComboBox::currentIndexChanged, this, &SelectRangeDialog::switchSpec);
    for (QLineEdit* e : {m_start, m_end, m_rowFirst, m_rowLast, m_blockRowFirst, m_blockRowLast, m_colFirst, m_colLast}) {
        connect(e, &QLineEdit::textChanged, this, &SelectRangeDialog::validate);
    }
    connect(m_buttons, &QDialogButtonBox::accepted, this, [this] {
        QSettings().setValue("selectRange/unit", m_unit->currentIndex());
        QSettings().setValue("selectRange/spec", m_spec->currentIndex());
        accept();
    });
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    validate();
}

bool SelectRangeDialog::lengthMode() const {
    return m_spec->currentIndex() == 1;
}

void SelectRangeDialog::switchSpec(int spec) {
    // Convert the second number of every pair: last <-> length (= last - first + 1).
    const std::pair<QLineEdit*, QLineEdit*> pairs[] = {
        {m_start, m_end}, {m_rowFirst, m_rowLast}, {m_blockRowFirst, m_blockRowLast}, {m_colFirst, m_colLast}};
    for (const auto& [first, second] : pairs) {
        const auto a = number(first), b = number(second);
        if (!a || !b) continue;
        const QSignalBlocker block(second);
        if (spec == 1) {
            second->setText(QString::number(*b >= *a ? *b - *a + 1 : 1));
        } else {
            second->setText(QString::number(*a + std::max<std::uint64_t>(*b, 1) - 1));
        }
    }
    for (const auto& [label, texts] : m_secondLabels) {
        if (label) label->setText(spec == 1 ? texts.second : texts.first);
    }
    validate();
}

std::optional<std::uint64_t> SelectRangeDialog::lastOf(const QLineEdit* first, const QLineEdit* second, QString* error) const {
    const auto a = number(first), b = number(second);
    if (!a || !b) return std::nullopt;
    if (lengthMode()) {
        if (*b == 0) {
            *error = tr("A length must be at least 1.");
            return std::nullopt;
        }
        return *a + *b - 1;
    }
    return *b;
}

void SelectRangeDialog::validate() {
    const QLocale loc;
    QString error;
    BitSelection s;
    s.mode = static_cast<SelectionMode>(m_mode->currentData().toInt());
    switch (s.mode) {
    case SelectionMode::Linear: {
        const auto a = number(m_start);
        const auto b = lastOf(m_start, m_end, &error);
        const std::uint64_t scale = m_unit->currentIndex() == 1 ? 8 : 1;
        if (!error.isEmpty()) {
        } else if (!a || !b) {
            error = lengthMode() ? tr("Enter the first index and the length.") : tr("Enter the first and last index.");
        } else if (*b < *a) {
            error = tr("The last index is before the first.");
        } else if (*a * scale >= m_totalBits) {
            error = tr("The first index is beyond the end of the data.");
        } else {
            s.start = *a * scale;
            s.end = std::min(m_totalBits, (*b + 1) * scale);
            m_info->setText(tr("%L1 bits selected").arg(s.end - s.start));
        }
        break;
    }
    case SelectionMode::Rows: {
        const auto a = number(m_rowFirst);
        const auto b = lastOf(m_rowFirst, m_rowLast, &error);
        if (!error.isEmpty()) {
        } else if (!a || !b) {
            error = lengthMode() ? tr("Enter the first row and the number of rows.") : tr("Enter the first and last row.");
        } else if (*b < *a) {
            error = tr("The last row is before the first.");
        } else if (*a >= m_rowCount) {
            error = tr("The first row is beyond the last row of the data (%L1).").arg(m_rowCount - 1);
        } else {
            s.firstRow = *a;
            s.lastRow = std::min(*b, m_rowCount - 1);
            m_info->setText(tr("%L1 rows selected").arg(s.lastRow - s.firstRow + 1));
        }
        break;
    }
    case SelectionMode::Columns: {
        const bool all = m_allRows->isChecked();
        const auto a = all ? std::optional<std::uint64_t>(0) : number(m_blockRowFirst);
        const auto b = all ? std::optional<std::uint64_t>(m_rowCount ? m_rowCount - 1 : 0) : lastOf(m_blockRowFirst, m_blockRowLast, &error);
        const auto c = number(m_colFirst);
        const auto d = lastOf(m_colFirst, m_colLast, &error);
        if (!error.isEmpty()) {
        } else if (!a || !b || !c || !d) {
            error = tr("Enter the rows and the bits in the row.");
        } else if (*b < *a || *d < *c) {
            error = tr("A last index is before its first index.");
        } else if (*a >= m_rowCount) {
            error = tr("The first row is beyond the last row of the data (%L1).").arg(m_rowCount - 1);
        } else if (*c >= m_rowBits) {
            error = tr("The first bit is beyond the row width (%L1 bits).").arg(m_rowBits);
        } else {
            s.firstRow = *a;
            s.lastRow = std::min(*b, m_rowCount - 1);
            s.column = *c;
            s.columnBits = std::min(*d, m_rowBits - 1) - *c + 1;
            m_info->setText(tr("%L1 rows × %L2 bits selected").arg(s.lastRow - s.firstRow + 1).arg(s.columnBits));
        }
        break;
    }
    }
    if (!error.isEmpty()) {
        m_info->setText(QStringLiteral("<span style='color:#c0392b'>%1</span>").arg(error.toHtmlEscaped()));
    } else {
        m_result = s;
    }
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(error.isEmpty());
}

} // namespace bd
