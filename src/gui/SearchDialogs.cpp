// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/SearchDialogs.h"
#include "gui/MathInput.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>

namespace bd {

namespace {

QComboBox* alignmentCombo(QWidget* parent, int current) {
    auto* c = new QComboBox(parent);
    c->addItem(QObject::tr("Byte boundaries (fastest)"), static_cast<int>(Alignment::Byte));
    c->addItem(QObject::tr("Nibble boundaries"), static_cast<int>(Alignment::Nibble));
    c->addItem(QObject::tr("Any bit (slower)"), static_cast<int>(Alignment::AnyBit));
    c->setCurrentIndex(c->findData(current));
    c->setToolTip(QObject::tr("Where a match may start. Data that is not byte-aligned needs \"Any bit\"."));
    return c;
}

QComboBox* bcdCodeCombo(QWidget* parent, BcdCode current) {
    auto* c = new QComboBox(parent);
    for (BcdCode code : kAllBcdCodes) {
        c->addItem(QString::fromLatin1(bcdCodeName(code).data(), static_cast<qsizetype>(bcdCodeName(code).size())),
                   static_cast<int>(code));
    }
    c->setCurrentIndex(c->findData(static_cast<int>(current)));
    return c;
}

QComboBox* encodingCombo(QWidget* parent, int current) {
    auto* c = new QComboBox(parent);
    c->addItem(QObject::tr("8-bit ASCII"), static_cast<int>(TextEncoding::Ascii8));
    c->addItem(QObject::tr("UTF-16 LE"), static_cast<int>(TextEncoding::Utf16LE));
    c->addItem(QObject::tr("UTF-16 BE"), static_cast<int>(TextEncoding::Utf16BE));
    c->setCurrentIndex(c->findData(current));
    return c;
}

QComboBox* bitOrderCombo(QWidget* parent, bool lsb) {
    auto* c = new QComboBox(parent);
    c->addItem(QObject::tr("MSB first"));
    c->addItem(QObject::tr("LSB first"));
    c->setCurrentIndex(lsb ? 1 : 0);
    c->setToolTip(QObject::tr("Bit order inside each character"));
    return c;
}

QSpinBox* maxHitsSpin(QWidget* parent, int value) {
    auto* s = new ExprSpinBox(parent);
    s->setRange(1000, 100'000'000);
    s->setSingleStep(1'000'000);
    s->setGroupSeparatorShown(true);
    s->setValue(value);
    s->setToolTip(QObject::tr("The search stops after this many results"));
    return s;
}

/// "Whole file" / "Selection" radio buttons; returns the selection button.
QRadioButton* scopeButtons(QWidget* parent, const SearchScope& scope, QFormLayout* form) {
    auto* box = new QWidget(parent);
    auto* row = new QHBoxLayout(box);
    row->setContentsMargins(0, 0, 0, 0);
    auto* whole = new QRadioButton(QObject::tr("Whole file"), box);
    auto* selection = new QRadioButton(
        QObject::tr("Selection (%1 bits)").arg(scope.selectionEnd - scope.selectionStart), box);
    row->addWidget(whole);
    row->addWidget(selection);
    row->addStretch();
    whole->setChecked(true);
    selection->setEnabled(scope.selectionEnd > scope.selectionStart);
    form->addRow(QObject::tr("Search in:"), box);
    return selection;
}

QCheckBox* extractCheck(QWidget* parent, bool checked) {
    auto* c = new QCheckBox(QObject::tr("Then extract the rows that contain a result into a new document"), parent);
    c->setChecked(checked);
    c->setToolTip(QObject::tr("Uses the current row (frame) width. The results panel can also extract rows later."));
    return c;
}

BitRange rangeOf(const SearchScope& scope, const QRadioButton* selectionOnly) {
    if (selectionOnly->isChecked()) {
        return {scope.selectionStart, scope.selectionEnd};
    }
    return {};
}

} // namespace

// ---- strings ------------------------------------------------------------------------------------

StringFinderDialog::StringFinderDialog(const SearchScope& scope, const BcdOptions& viewBcd, QWidget* parent)
    : QDialog(parent), m_scope(scope) {
    setWindowTitle(tr("Find Strings"));
    QSettings s;
    s.beginGroup("findStrings");

    auto* intro = new QLabel(tr("Lists every run of readable ASCII text and/or valid BCD digits in the data."), this);
    intro->setWordWrap(true);

    m_asciiBox = new QGroupBox(tr("ASCII text"), this);
    m_asciiBox->setCheckable(true);
    m_asciiBox->setChecked(s.value("ascii", true).toBool());
    m_minAscii = new ExprSpinBox(this);
    m_minAscii->setRange(1, 10000);
    m_minAscii->setValue(s.value("minAscii", 4).toInt());
    m_minAscii->setSuffix(tr(" characters"));
    m_encoding = encodingCombo(this, s.value("encoding", 0).toInt());
    m_bitOrder = bitOrderCombo(this, s.value("lsbFirst", false).toBool());
    m_whitespace = new QCheckBox(tr("Also accept TAB, CR and LF"), this);
    m_whitespace->setChecked(s.value("whitespace", false).toBool());
    auto* af = new QFormLayout(m_asciiBox);
    af->addRow(tr("Minimum length:"), m_minAscii);
    af->addRow(tr("Encoding:"), m_encoding);
    af->addRow(tr("Bit order:"), m_bitOrder);
    af->addRow(m_whitespace);

    m_bcdBox = new QGroupBox(tr("BCD digits"), this);
    m_bcdBox->setCheckable(true);
    m_bcdBox->setChecked(s.value("bcd", false).toBool());
    m_minBcd = new ExprSpinBox(this);
    m_minBcd->setRange(1, 10000);
    m_minBcd->setValue(s.value("minBcd", 6).toInt());
    m_minBcd->setSuffix(tr(" digits"));
    m_bcdCode = bcdCodeCombo(this, static_cast<BcdCode>(s.value("bcdCode", static_cast<int>(viewBcd.code)).toInt()));
    m_tbcd = new QCheckBox(tr("TBCD (low nibble first, as in IMSI / phone numbers)"), this);
    m_tbcd->setChecked(s.value("tbcd", viewBcd.swapNibbles).toBool());
    m_terminator = new QCheckBox(tr("Allow a filler F (or sign C/D) at the end"), this);
    m_terminator->setChecked(s.value("terminator", true).toBool());
    auto* bf = new QFormLayout(m_bcdBox);
    bf->addRow(tr("Minimum length:"), m_minBcd);
    bf->addRow(tr("Digit code:"), m_bcdCode);
    bf->addRow(m_tbcd);
    bf->addRow(m_terminator);

    auto* common = new QFormLayout;
    m_alignment = alignmentCombo(this, s.value("alignment", static_cast<int>(Alignment::Byte)).toInt());
    common->addRow(tr("Strings start at:"), m_alignment);
    m_selectionOnly = scopeButtons(this, scope, common);
    m_maxHits = maxHitsSpin(this, s.value("maxHits", 10'000'000).toInt());
    common->addRow(tr("Maximum results:"), m_maxHits);
    m_extract = extractCheck(this, s.value("extractRows", false).toBool());
    common->addRow(m_extract);

    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_buttons->button(QDialogButtonBox::Ok)->setText(tr("Find"));

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addWidget(m_asciiBox);
    layout->addWidget(m_bcdBox);
    layout->addLayout(common);
    layout->addWidget(m_buttons);

    connect(m_buttons, &QDialogButtonBox::accepted, this, [this] {
        saveSettings();
        accept();
    });
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_asciiBox, &QGroupBox::toggled, this, &StringFinderDialog::updateEnabled);
    connect(m_bcdBox, &QGroupBox::toggled, this, &StringFinderDialog::updateEnabled);
    updateEnabled();
}

void StringFinderDialog::updateEnabled() {
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(m_asciiBox->isChecked() || m_bcdBox->isChecked());
}

StringFinderOptions StringFinderDialog::options() const {
    StringFinderOptions o;
    o.findAscii = m_asciiBox->isChecked();
    o.findBcd = m_bcdBox->isChecked();
    o.minAscii = static_cast<unsigned>(m_minAscii->value());
    o.minBcd = static_cast<unsigned>(m_minBcd->value());
    o.encoding = static_cast<TextEncoding>(m_encoding->currentData().toInt());
    o.lsbFirst = m_bitOrder->currentIndex() == 1;
    o.allowWhitespace = m_whitespace->isChecked();
    o.bcd.code = static_cast<BcdCode>(m_bcdCode->currentData().toInt());
    o.bcd.swapNibbles = m_tbcd->isChecked();
    o.allowBcdTerminator = m_terminator->isChecked();
    o.bcd.fillerF = m_terminator->isChecked();
    o.bcd.signCD = m_terminator->isChecked() && !o.bcd.swapNibbles;
    o.alignment = static_cast<Alignment>(m_alignment->currentData().toInt());
    o.range = rangeOf(m_scope, m_selectionOnly);
    o.maxHits = static_cast<std::uint64_t>(m_maxHits->value());
    return o;
}

QString StringFinderDialog::summary() const {
    const StringFinderOptions o = options();
    QStringList parts;
    if (o.findAscii) {
        parts << tr("ASCII ≥%1").arg(o.minAscii);
    }
    if (o.findBcd) {
        parts << tr("%1 ≥%2").arg(o.bcd.swapNibbles ? tr("TBCD") : tr("BCD")).arg(o.minBcd);
    }
    return tr("Strings: %1").arg(parts.join(", "));
}

void StringFinderDialog::saveSettings() const {
    QSettings s;
    s.beginGroup("findStrings");
    s.setValue("ascii", m_asciiBox->isChecked());
    s.setValue("minAscii", m_minAscii->value());
    s.setValue("encoding", m_encoding->currentData());
    s.setValue("lsbFirst", m_bitOrder->currentIndex() == 1);
    s.setValue("whitespace", m_whitespace->isChecked());
    s.setValue("bcd", m_bcdBox->isChecked());
    s.setValue("minBcd", m_minBcd->value());
    s.setValue("bcdCode", m_bcdCode->currentData());
    s.setValue("tbcd", m_tbcd->isChecked());
    s.setValue("terminator", m_terminator->isChecked());
    s.setValue("alignment", m_alignment->currentData());
    s.setValue("maxHits", m_maxHits->value());
    s.setValue("extractRows", m_extract->isChecked());
}

bool StringFinderDialog::extractRows() const {
    return m_extract->isChecked();
}

// ---- pattern ------------------------------------------------------------------------------------

namespace {
enum PatternType { HexPattern, BinaryPattern, TextPattern, BcdPatternType };
}

PatternSearchDialog::PatternSearchDialog(const SearchScope& scope, const BcdOptions& viewBcd, QWidget* parent)
    : QDialog(parent), m_scope(scope) {
    setWindowTitle(tr("Find Pattern"));
    QSettings s;
    s.beginGroup("findPattern");

    m_type = new QComboBox(this);
    m_type->addItem(tr("Hex"), HexPattern);
    m_type->addItem(tr("Binary"), BinaryPattern);
    m_type->addItem(tr("Text"), TextPattern);
    m_type->addItem(tr("BCD digits"), BcdPatternType);
    m_type->setCurrentIndex(m_type->findData(s.value("type", HexPattern).toInt()));
    m_pattern = new QLineEdit(this);
    m_pattern->setText(s.value("pattern").toString());
    m_pattern->setMinimumWidth(360);
    m_info = new QLabel(this);
    m_info->setWordWrap(true);

    m_textOptions = new QWidget(this);
    auto* tf = new QFormLayout(m_textOptions);
    tf->setContentsMargins(0, 0, 0, 0);
    m_caseInsensitive = new QCheckBox(tr("Ignore case"), m_textOptions);
    m_caseInsensitive->setChecked(s.value("caseInsensitive", false).toBool());
    m_encoding = encodingCombo(m_textOptions, s.value("encoding", 0).toInt());
    m_bitOrder = bitOrderCombo(m_textOptions, s.value("lsbFirst", false).toBool());
    tf->addRow(tr("Encoding:"), m_encoding);
    tf->addRow(tr("Bit order:"), m_bitOrder);
    tf->addRow(m_caseInsensitive);

    m_bcdOptions = new QWidget(this);
    auto* bf = new QFormLayout(m_bcdOptions);
    bf->setContentsMargins(0, 0, 0, 0);
    m_bcdCode = bcdCodeCombo(m_bcdOptions, static_cast<BcdCode>(s.value("bcdCode", static_cast<int>(viewBcd.code)).toInt()));
    m_tbcd = new QCheckBox(tr("TBCD (low nibble first)"), m_bcdOptions);
    m_tbcd->setChecked(s.value("tbcd", viewBcd.swapNibbles).toBool());
    bf->addRow(tr("Digit code:"), m_bcdCode);
    bf->addRow(m_tbcd);

    m_alignment = alignmentCombo(this, s.value("alignment", static_cast<int>(Alignment::AnyBit)).toInt());
    m_maxErrors = new ExprSpinBox(this);
    m_maxErrors->setRange(0, 64);
    m_maxErrors->setValue(s.value("maxErrors", 0).toInt());
    m_maxErrors->setSpecialValueText(tr("0 (exact)"));
    m_maxErrors->setToolTip(tr("Allowed number of differing bits (Hamming distance)"));
    m_inverted = new QCheckBox(tr("Also find the inverted pattern"), this);
    m_inverted->setChecked(s.value("inverted", false).toBool());
    m_maxHits = maxHitsSpin(this, s.value("maxHits", 10'000'000).toInt());

    auto* form = new QFormLayout;
    form->addRow(tr("Type:"), m_type);
    form->addRow(tr("Pattern:"), m_pattern);
    form->addRow(QString(), m_info);
    form->addRow(m_textOptions);
    form->addRow(m_bcdOptions);
    form->addRow(tr("Matches start at:"), m_alignment);
    form->addRow(tr("Bit errors allowed:"), m_maxErrors);
    form->addRow(m_inverted);
    m_selectionOnly = scopeButtons(this, scope, form);
    form->addRow(tr("Maximum results:"), m_maxHits);
    m_extract = extractCheck(this, s.value("extractRows", false).toBool());
    form->addRow(m_extract);

    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_buttons->button(QDialogButtonBox::Ok)->setText(tr("Find"));
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(m_buttons);

    connect(m_buttons, &QDialogButtonBox::accepted, this, [this] {
        saveSettings();
        accept();
    });
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_type, &QComboBox::currentIndexChanged, this, &PatternSearchDialog::validate);
    connect(m_pattern, &QLineEdit::textChanged, this, &PatternSearchDialog::validate);
    for (QComboBox* c : {m_encoding, m_bitOrder, m_bcdCode}) {
        connect(c, &QComboBox::currentIndexChanged, this, &PatternSearchDialog::validate);
    }
    for (QCheckBox* c : {m_caseInsensitive, m_tbcd}) {
        connect(c, &QCheckBox::toggled, this, &PatternSearchDialog::validate);
    }
    validate();
    m_pattern->setFocus();
    m_pattern->selectAll();
}

std::optional<BitPattern> PatternSearchDialog::buildPattern(std::string* error) const {
    const std::string text = m_pattern->text().toStdString();
    switch (m_type->currentData().toInt()) {
    case BinaryPattern:
        return parseBinaryPattern(text, error);
    case TextPattern:
        return textPattern(text, static_cast<TextEncoding>(m_encoding->currentData().toInt()),
                           m_caseInsensitive->isChecked(), m_bitOrder->currentIndex() == 1, error);
    case BcdPatternType: {
        BcdOptions bcd;
        bcd.code = static_cast<BcdCode>(m_bcdCode->currentData().toInt());
        bcd.swapNibbles = m_tbcd->isChecked();
        return bcdPattern(text, bcd, error);
    }
    default:
        return parseHexPattern(text, error);
    }
}

void PatternSearchDialog::validate() {
    const int type = m_type->currentData().toInt();
    m_textOptions->setVisible(type == TextPattern);
    m_bcdOptions->setVisible(type == BcdPatternType);
    static const char* kPlaceholders[] = {"1A CF FC 1D   (? = any nibble)", "0111 1110 xx01   (x = any bit)",
                                          "Text to find", "460001234   (? = any digit)"};
    m_pattern->setPlaceholderText(tr(kPlaceholders[type]));
    std::string error;
    const auto p = buildPattern(&error);
    if (m_pattern->text().isEmpty()) {
        m_info->setText(QString());
    } else if (!p) {
        m_info->setText(QStringLiteral("<span style='color:#c0392b'>%1</span>").arg(QString::fromStdString(error).toHtmlEscaped()));
    } else {
        std::size_t dontCare = 0;
        for (auto c : p->care) {
            dontCare += c == 0;
        }
        m_info->setText(dontCare ? tr("%1 bits, %2 of them don't care").arg(p->size()).arg(dontCare)
                                 : tr("%1 bits").arg(p->size()));
    }
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(p.has_value());
    adjustSize();
}

PatternSearchOptions PatternSearchDialog::options() const {
    PatternSearchOptions o;
    if (auto p = buildPattern(nullptr)) {
        o.pattern = std::move(*p);
    }
    o.alignment = static_cast<Alignment>(m_alignment->currentData().toInt());
    o.maxErrors = static_cast<unsigned>(m_maxErrors->value());
    o.alsoInverted = m_inverted->isChecked();
    o.range = rangeOf(m_scope, m_selectionOnly);
    o.maxHits = static_cast<std::uint64_t>(m_maxHits->value());
    return o;
}

QString PatternSearchDialog::patternText() const {
    return m_pattern->text();
}

QString PatternSearchDialog::summary() const {
    QString s = tr("%1 \"%2\"").arg(m_type->currentText(), m_pattern->text());
    if (m_maxErrors->value() > 0) {
        s += tr(", ≤%1 errors").arg(m_maxErrors->value());
    }
    if (m_inverted->isChecked()) {
        s += tr(", +inverted");
    }
    return s;
}

void PatternSearchDialog::saveSettings() const {
    QSettings s;
    s.beginGroup("findPattern");
    s.setValue("type", m_type->currentData());
    s.setValue("pattern", m_pattern->text());
    s.setValue("caseInsensitive", m_caseInsensitive->isChecked());
    s.setValue("encoding", m_encoding->currentData());
    s.setValue("lsbFirst", m_bitOrder->currentIndex() == 1);
    s.setValue("bcdCode", m_bcdCode->currentData());
    s.setValue("tbcd", m_tbcd->isChecked());
    s.setValue("alignment", m_alignment->currentData());
    s.setValue("maxErrors", m_maxErrors->value());
    s.setValue("inverted", m_inverted->isChecked());
    s.setValue("maxHits", m_maxHits->value());
    s.setValue("extractRows", m_extract->isChecked());
}

bool PatternSearchDialog::extractRows() const {
    return m_extract->isChecked();
}

FloatSearchDialog::FloatSearchDialog(const SearchScope& scope, QWidget* parent) : QDialog(parent), m_scope(scope) {
    setWindowTitle(tr("Find Floating-Point Numbers"));
    QSettings s;
    s.beginGroup("findFloats");
    m_format = new QComboBox(this);
    m_format->addItems({tr("float (32 bit) and double (64 bit)"), tr("float (32 bit)"), tr("double (64 bit)")});
    m_format->setCurrentIndex(s.value("format", 0).toInt());
    m_order = new QComboBox(this);
    m_order->addItems({tr("Big and little endian"), tr("Big endian"), tr("Little endian (x86, ARM)")});
    m_order->setCurrentIndex(s.value("order", 0).toInt());
    auto number = [this](const QString& text, const QString& tip) {
        auto* e = new QLineEdit(text, this);
        e->setToolTip(tip);
        enableMath(e, MathKind::Real);
        connect(e, &QLineEdit::textChanged, this, &FloatSearchDialog::validate);
        return e;
    };
    m_min = number(s.value("min", QStringLiteral("-1000")).toString(), tr("Smallest valid value, e.g. -90, 0, -1e6"));
    m_max = number(s.value("max", QStringLiteral("1000")).toString(), tr("Largest valid value, e.g. 90, 1e6"));
    m_minAbs = number(s.value("minAbs", QStringLiteral("0.001")).toString(),
                      tr("Numbers closer to zero than this are not valid (random bytes often decode to tiny values). 0 = no limit"));
    m_zero = new QCheckBox(tr("Zero counts as a valid number"), this);
    m_zero->setChecked(s.value("zero", false).toBool());
    m_zero->setToolTip(tr("Off by default: runs of zero bytes would be found everywhere"));
    m_count = new ExprSpinBox(this);
    m_count->setRange(1, 65535);
    m_count->setValue(s.value("count", 4).toInt());
    m_count->setToolTip(tr("How many valid numbers must follow each other to make a result"));
    m_start = new QComboBox(this);
    m_start->addItems({tr("Byte boundaries"), tr("Every 4 / 8 bytes (aligned values)"), tr("Any bit (slower)")});
    m_start->setCurrentIndex(s.value("start", 0).toInt());
    m_overlap = new QCheckBox(tr("Also report runs that overlap another result"), this);
    m_overlap->setChecked(s.value("overlap", false).toBool());
    m_overlap->setToolTip(tr("The same bytes read with another size or byte order often also look valid; normally only the "
                             "first run is reported"));
    m_maxHits = maxHitsSpin(this, s.value("maxHits", 10'000'000).toInt());
    m_info = new QLabel(this);
    m_info->setWordWrap(true);

    auto* range = new QWidget(this);
    auto* rl = new QHBoxLayout(range);
    rl->setContentsMargins(0, 0, 0, 0);
    rl->addWidget(m_min);
    rl->addWidget(new QLabel(tr("to"), range));
    rl->addWidget(m_max);
    auto* form = new QFormLayout;
    form->addRow(tr("Number type:"), m_format);
    form->addRow(tr("Byte order:"), m_order);
    form->addRow(tr("Valid range:"), range);
    form->addRow(tr("Ignore values smaller than (absolute):"), m_minAbs);
    form->addRow(m_zero);
    form->addRow(tr("Consecutive numbers:"), m_count);
    form->addRow(tr("Numbers start at:"), m_start);
    form->addRow(m_overlap);
    m_selectionOnly = scopeButtons(this, scope, form);
    form->addRow(tr("Maximum results:"), m_maxHits);
    m_extract = extractCheck(this, s.value("extractRows", false).toBool());
    form->addRow(m_extract);
    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_buttons->button(QDialogButtonBox::Ok)->setText(tr("Find"));
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(m_info);
    layout->addWidget(m_buttons);
    connect(m_buttons, &QDialogButtonBox::accepted, this, [this] {
        saveSettings();
        accept();
    });
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    validate();
}

void FloatSearchDialog::validate() {
    bool a = false, b = false, c = false;
    const double lo = [&] { const auto v = evaluateRealText(m_min->text()); a = v.has_value(); return v.value_or(0); }();
    const double hi = [&] { const auto v = evaluateRealText(m_max->text()); b = v.has_value(); return v.value_or(0); }();
    const double abs = [&] { const auto v = evaluateRealText(m_minAbs->text()); c = v.has_value(); return v.value_or(0); }();
    QString error;
    if (!a || !b || !c) error = tr("Enter numbers, e.g. -1000, 0.5 or 1e6.");
    else if (lo > hi) error = tr("The smallest value is larger than the largest.");
    else if (abs < 0) error = tr("The minimum absolute value cannot be negative.");
    m_info->setText(error.isEmpty() ? QString() : QStringLiteral("<span style='color:#c0392b'>%1</span>").arg(error));
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(error.isEmpty());
}

FloatSearchOptions FloatSearchDialog::options() const {
    FloatSearchOptions o;
    o.float32 = m_format->currentIndex() != 2;
    o.float64 = m_format->currentIndex() != 1;
    o.bigEndian = m_order->currentIndex() != 2;
    o.littleEndian = m_order->currentIndex() != 1;
    o.minValue = evaluateRealText(m_min->text()).value_or(0);
    o.maxValue = evaluateRealText(m_max->text()).value_or(0);
    o.minAbs = evaluateRealText(m_minAbs->text()).value_or(0);
    o.allowZero = m_zero->isChecked();
    o.minCount = static_cast<unsigned>(m_count->value());
    o.start = static_cast<FloatSearchOptions::Start>(m_start->currentIndex());
    o.allowOverlap = m_overlap->isChecked();
    o.range = rangeOf(m_scope, m_selectionOnly);
    o.maxHits = static_cast<std::uint64_t>(m_maxHits->value());
    return o;
}

QString FloatSearchDialog::summary() const {
    return tr("%1 or more %2 in [%3, %4]").arg(m_count->value()).arg(m_format->currentText(), m_min->text(), m_max->text());
}

bool FloatSearchDialog::extractRows() const {
    return m_extract->isChecked();
}

void FloatSearchDialog::saveSettings() const {
    QSettings s;
    s.beginGroup("findFloats");
    s.setValue("format", m_format->currentIndex());
    s.setValue("order", m_order->currentIndex());
    s.setValue("min", m_min->text());
    s.setValue("max", m_max->text());
    s.setValue("minAbs", m_minAbs->text());
    s.setValue("zero", m_zero->isChecked());
    s.setValue("count", m_count->value());
    s.setValue("start", m_start->currentIndex());
    s.setValue("overlap", m_overlap->isChecked());
    s.setValue("maxHits", m_maxHits->value());
    s.setValue("extractRows", m_extract->isChecked());
}

} // namespace bd
