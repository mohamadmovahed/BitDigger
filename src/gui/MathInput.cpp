// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/MathInput.h"

#include "core/Expression.h"

#include <QLineEdit>

#include <cmath>
#include <limits>

namespace bd {

namespace {
QString strip(const QString& text, const QString& prefix, const QString& suffix) {
    QString s = text;
    if (!prefix.isEmpty() && s.startsWith(prefix)) s.remove(0, prefix.size());
    if (!suffix.isEmpty() && s.endsWith(suffix)) s.chop(suffix.size());
    return s.trimmed();
}

bool usesHex(const QString& s) {
    return s.contains(QLatin1String("0x"), Qt::CaseInsensitive);
}

const QString kTip = QObject::tr("Arithmetic works here: + - * / %, ( ), ^ (power), << >>, e.g. (8+10)*2 or 188*8.");

void addTip(QWidget* w) {
    if (!w->toolTip().contains(kTip)) w->setToolTip(w->toolTip().isEmpty() ? kTip : w->toolTip() + QStringLiteral("\n") + kTip);
}
} // namespace

// ---- integer spin box ------------------------------------------------------------------------------

QString ExprSpinBox::body(const QString& text) const {
    return strip(text, prefix(), suffix());
}

QValidator::State ExprSpinBox::validate(QString& text, int& pos) const {
    const QString b = body(text);
    if (!isExpression(b.toStdString())) return QSpinBox::validate(text, pos);
    // An expression is applied only when editing finishes (fixup turns it into its result), so values of a
    // half-typed expression such as "8-1" on the way to "8-10" never reach the view.
    return QValidator::Intermediate;
}

int ExprSpinBox::valueFromText(const QString& text) const {
    const QString b = body(text);
    if (isExpression(b.toStdString())) {
        if (const auto v = evaluateInteger(b.toStdString())) {
            return static_cast<int>(std::clamp<std::int64_t>(*v, minimum(), maximum()));
        }
    }
    return QSpinBox::valueFromText(text);
}

void ExprSpinBox::fixup(QString& text) const {
    const QString b = body(text);
    if (isExpression(b.toStdString())) {
        const auto v = evaluateInteger(b.toStdString());
        if (v && *v >= minimum() && *v <= maximum()) text = textFromValue(static_cast<int>(*v));
        return; // an out-of-range or broken expression is left as is, so the box goes back to its last value
    }
    QSpinBox::fixup(text);
}

// ---- real spin box ---------------------------------------------------------------------------------

QString ExprDoubleSpinBox::body(const QString& text) const {
    return strip(text, prefix(), suffix());
}

QValidator::State ExprDoubleSpinBox::validate(QString& text, int& pos) const {
    const QString b = body(text);
    if (!isExpression(b.toStdString())) return QDoubleSpinBox::validate(text, pos);
    return QValidator::Intermediate; // applied when editing finishes, as in ExprSpinBox
}

double ExprDoubleSpinBox::valueFromText(const QString& text) const {
    const QString b = body(text);
    if (isExpression(b.toStdString())) {
        if (const auto v = evaluateReal(b.toStdString())) return std::clamp(*v, minimum(), maximum());
    }
    return QDoubleSpinBox::valueFromText(text);
}

void ExprDoubleSpinBox::fixup(QString& text) const {
    const QString b = body(text);
    if (isExpression(b.toStdString())) {
        const auto v = evaluateReal(b.toStdString());
        if (v && *v >= minimum() && *v <= maximum()) text = textFromValue(*v);
        return;
    }
    QDoubleSpinBox::fixup(text);
}

// ---- line edits ------------------------------------------------------------------------------------

std::optional<double> evaluateRealText(const QString& text) {
    return evaluateReal(text.trimmed().toStdString());
}

QLineEdit* enableMath(QLineEdit* edit, MathKind kind) {
    addTip(edit);
    QObject::connect(edit, &QLineEdit::editingFinished, edit, [edit, kind] {
        const QString text = edit->text().trimmed();
        if (!isExpression(text.toStdString())) return;
        QString result;
        if (kind == MathKind::Integer) {
            const auto v = evaluateInteger(text.toStdString());
            if (!v) return;
            result = usesHex(text) && *v >= 0 ? QStringLiteral("0x") + QString::number(*v, 16).toUpper()
                                                : QString::number(*v);
        } else {
            const auto v = evaluateReal(text.toStdString());
            if (!v) return;
            result = QString::number(*v, 'g', 15);
        }
        const bool modified = edit->isModified();
        edit->setText(result);
        edit->setModified(modified);
    });
    return edit;
}

} // namespace bd
