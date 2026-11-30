// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDoubleSpinBox>
#include <QSpinBox>

#include <algorithm>
#include <optional>

class QLineEdit;

namespace bd {

/// A spin box that also takes simple arithmetic ("8*188", "(8+10)*2", "0x100-1"). The result is used as the value
/// and replaces the expression in the box when editing finishes.
class ExprSpinBox : public QSpinBox {
public:
    using QSpinBox::QSpinBox;

protected:
    QValidator::State validate(QString& text, int& pos) const override;
    int valueFromText(const QString& text) const override;
    void fixup(QString& text) const override;

private:
    QString body(const QString& text) const;
};

/// The real-number counterpart of ExprSpinBox ("1.5*4", "48000/2").
class ExprDoubleSpinBox : public QDoubleSpinBox {
public:
    using QDoubleSpinBox::QDoubleSpinBox;

protected:
    QValidator::State validate(QString& text, int& pos) const override;
    double valueFromText(const QString& text) const override;
    void fixup(QString& text) const override;

private:
    QString body(const QString& text) const;
};

enum class MathKind { Integer, Real };

/// Lets a number line edit take arithmetic: when editing finishes, an expression is replaced by its result
/// (in hex when the expression used hex). Keeps the edit's modified flag so editingFinished handlers still see
/// the change. Returns the edit.
QLineEdit* enableMath(QLineEdit* edit, MathKind kind = MathKind::Integer);

/// Evaluates a number box's text: a plain number or an expression. Real numbers use the C locale.
std::optional<double> evaluateRealText(const QString& text);

} // namespace bd
