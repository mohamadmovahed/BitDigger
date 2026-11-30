// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/ToolDialog.h"
#include "gui/MathInput.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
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
QString qs(const std::string& s) {
    return QString::fromStdString(s);
}

/// '0'/'1' text as "0x1ACF FC1D" when the length is a multiple of 4, else binary in groups of 4.
QString patternText(const QString& bits) {
    QString out;
    if (bits.size() % 4 == 0) {
        out = QStringLiteral("0x");
        for (qsizetype i = 0; i < bits.size(); i += 4) {
            if (i > 0 && i % 32 == 0) {
                out += QLatin1Char(' ');
            }
            out += QString::number(bits.mid(i, 4).toInt(nullptr, 2), 16).toUpper();
        }
        return out;
    }
    for (qsizetype i = 0; i < bits.size(); ++i) {
        if (i > 0 && i % 4 == 0) {
            out += QLatin1Char(' ');
        }
        out += bits[i];
    }
    return out;
}
} // namespace

ToolDialog::ToolDialog(const ITool& tool, const ToolInput& input, BitPos selectionStart, BitPos selectionEnd,
                       QWidget* parent, const QString& selectedBits)
    : QDialog(parent), m_tool(tool), m_input(input), m_params(tool.params()) {
    const ToolInfo info = tool.info();
    setWindowTitle(qs(info.name));
    QSettings settings;
    settings.beginGroup("tools/" + qs(info.id));

    auto* description = new QLabel(qs(info.description), this);
    description->setWordWrap(true);
    auto* form = new QFormLayout;

    for (const ParamDef& p : m_params) {
        const QString key = qs(p.id);
        QWidget* editor = nullptr;
        switch (p.type) {
        case ParamDef::Type::Integer: {
            auto* spin = new ExprSpinBox(this);
            spin->setRange(static_cast<int>(std::max<std::int64_t>(p.min, INT32_MIN)),
                           static_cast<int>(std::min<std::int64_t>(p.max, INT32_MAX)));
            spin->setValue(settings.value(key, static_cast<qlonglong>(p.defaultValue)).toInt());
            m_readers[p.id] = [spin, id = p.id](ParamValues& v) { v.set(id, spin->value()); };
            connect(spin, &QSpinBox::valueChanged, this, &ToolDialog::validate);
            editor = spin;
            break;
        }
        case ParamDef::Type::Boolean: {
            auto* check = new QCheckBox(qs(p.label), this);
            check->setChecked(settings.value(key, p.defaultValue != 0).toBool());
            m_readers[p.id] = [check, id = p.id](ParamValues& v) { v.set(id, check->isChecked() ? 1 : 0); };
            connect(check, &QCheckBox::toggled, this, &ToolDialog::validate);
            check->setToolTip(qs(p.tooltip));
            form->addRow(check);
            continue;
        }
        case ParamDef::Type::Choice: {
            auto* combo = new QComboBox(this);
            for (const std::string& c : p.choices) {
                combo->addItem(qs(c));
            }
            combo->setCurrentIndex(std::clamp(settings.value(key, static_cast<qlonglong>(p.defaultValue)).toInt(), 0,
                                              std::max(0, combo->count() - 1)));
            m_readers[p.id] = [combo, id = p.id](ParamValues& v) { v.set(id, combo->currentIndex()); };
            connect(combo, &QComboBox::currentIndexChanged, this, &ToolDialog::validate);
            editor = combo;
            break;
        }
        case ParamDef::Type::SaveFile: {
            auto* row = new QWidget(this);
            auto* layout = new QHBoxLayout(row);
            layout->setContentsMargins(0, 0, 0, 0);
            auto* edit = new QLineEdit(row);
            edit->setText(settings.value(key, qs(p.defaultText)).toString());
            auto* browse = new QPushButton(tr("Browse..."), row);
            layout->addWidget(edit, 1);
            layout->addWidget(browse);
            const QString filter = p.choices.empty() ? tr("All files (*)") : qs(p.choices.front());
            connect(browse, &QPushButton::clicked, this, [this, edit, filter] {
                const QString path = QFileDialog::getSaveFileName(this, tr("Save As"), edit->text(), filter);
                if (!path.isEmpty()) {
                    edit->setText(QDir::toNativeSeparators(path));
                }
            });
            m_readers[p.id] = [edit, id = p.id](ParamValues& v) {
                v.setText(id, QDir::fromNativeSeparators(edit->text().trimmed()).toStdString());
            };
            connect(edit, &QLineEdit::textChanged, this, &ToolDialog::validate);
            editor = row;
            break;
        }
        case ParamDef::Type::Pattern: {
            auto* row = new QWidget(this);
            auto* layout = new QHBoxLayout(row);
            layout->setContentsMargins(0, 0, 0, 0);
            auto* edit = new QLineEdit(row);
            edit->setText(selectedBits.isEmpty() ? settings.value(key, qs(p.defaultText)).toString()
                                                 : patternText(selectedBits));
            auto* fromSel = new QPushButton(tr("From Selection"), row);
            fromSel->setEnabled(!selectedBits.isEmpty());
            fromSel->setToolTip(selectedBits.isEmpty() ? tr("Select up to 1024 bits in the data first")
                                                       : tr("Use the %1 selected bits").arg(selectedBits.size()));
            layout->addWidget(edit, 1);
            layout->addWidget(fromSel);
            connect(fromSel, &QPushButton::clicked, this, [edit, text = patternText(selectedBits)] { edit->setText(text); });
            m_readers[p.id] = [edit, id = p.id](ParamValues& v) { v.setText(id, edit->text().trimmed().toStdString()); };
            connect(edit, &QLineEdit::textChanged, this, &ToolDialog::validate);
            editor = row;
            break;
        }
        case ParamDef::Type::Text: {
            auto* edit = new QLineEdit(this);
            edit->setText(settings.value(key, qs(p.defaultText)).toString());
            m_readers[p.id] = [edit, id = p.id](ParamValues& v) { v.setText(id, edit->text().toStdString()); };
            connect(edit, &QLineEdit::textChanged, this, &ToolDialog::validate);
            editor = edit;
            break;
        }
        case ParamDef::Type::Field: {
            auto* combo = new QComboBox(this);
            for (const FieldRef& f : input.fields) {
                combo->addItem(tr("%1 (%2 bits @ %3)").arg(qs(f.name)).arg(f.length).arg(f.offset));
            }
            if (input.fields.empty()) {
                combo->addItem(tr("(no fields defined)"));
                combo->setEnabled(false);
            }
            combo->setCurrentIndex(std::clamp(settings.value(key, 0).toInt(), 0, std::max(0, combo->count() - 1)));
            m_readers[p.id] = [combo, id = p.id, has = !input.fields.empty()](ParamValues& v) {
                v.set(id, has ? combo->currentIndex() : -1);
            };
            connect(combo, &QComboBox::currentIndexChanged, this, &ToolDialog::validate);
            editor = combo;
            break;
        }
        }
        editor->setToolTip(qs(p.tooltip));
        form->addRow(qs(p.label) + QStringLiteral(":"), editor);
    }

    // Input range
    auto* scope = new QWidget(this);
    auto* row = new QHBoxLayout(scope);
    row->setContentsMargins(0, 0, 0, 0);
    auto* whole = new QRadioButton(tr("Whole data"), scope);
    m_selection = new QRadioButton(tr("Selection (%1 bits)").arg(selectionEnd - selectionStart), scope);
    m_selection->setEnabled(selectionEnd > selectionStart);
    whole->setChecked(true);
    row->addWidget(whole);
    row->addWidget(m_selection);
    row->addStretch();
    form->addRow(tr("Input:"), scope);

    m_error = new QLabel(this);
    m_error->setStyleSheet(QStringLiteral("color: #c0392b"));
    m_error->setWordWrap(true);
    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_buttons->button(QDialogButtonBox::Ok)->setText(tr("Run"));

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(description);
    layout->addLayout(form);
    layout->addWidget(m_error);
    layout->addWidget(m_buttons);
    setMinimumWidth(420);

    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_buttons, &QDialogButtonBox::accepted, this, [this, id = qs(info.id)] {
        QSettings s;
        s.beginGroup("tools/" + id);
        const ParamValues v = values();
        for (const ParamDef& p : m_params) {
            if (p.type == ParamDef::Type::Text || p.type == ParamDef::Type::SaveFile || p.type == ParamDef::Type::Pattern) {
                s.setValue(qs(p.id), qs(v.text(p.id)));
            } else {
                s.setValue(qs(p.id), static_cast<qlonglong>(v.integer(p.id)));
            }
        }
        accept();
    });
    validate();
}

ParamValues ToolDialog::values() const {
    ParamValues v;
    for (const auto& [id, read] : m_readers) {
        read(v);
    }
    return v;
}

bool ToolDialog::selectionOnly() const {
    return m_selection->isChecked();
}

void ToolDialog::validate() {
    const std::string error = m_tool.validate(values(), m_input);
    m_error->setText(qs(error));
    m_error->setVisible(!error.empty());
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(error.empty());
}

} // namespace bd
