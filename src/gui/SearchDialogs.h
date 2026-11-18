// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Search.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QRadioButton;
class QSpinBox;

namespace bd {

/// Range choice shared by both dialogs: whole file or the current selection.
struct SearchScope {
    BitPos selectionStart = 0;
    BitPos selectionEnd = 0; ///< empty selection: only "whole file" is offered
};

class StringFinderDialog : public QDialog {
    Q_OBJECT
public:
    StringFinderDialog(const SearchScope& scope, const BcdOptions& viewBcd, QWidget* parent = nullptr);

    StringFinderOptions options() const;
    QString summary() const;
    bool extractRows() const;

private:
    void updateEnabled();
    void saveSettings() const;

    SearchScope m_scope;
    QSpinBox* m_minAscii;
    QComboBox* m_encoding;
    QComboBox* m_bitOrder;
    QCheckBox* m_whitespace;
    QSpinBox* m_minBcd;
    QComboBox* m_bcdCode;
    QCheckBox* m_tbcd;
    QCheckBox* m_terminator;
    QComboBox* m_alignment;
    QRadioButton* m_selectionOnly;
    QSpinBox* m_maxHits;
    QCheckBox* m_extract;
    QDialogButtonBox* m_buttons;
    QGroupBox* m_asciiBox;
    QGroupBox* m_bcdBox;
};

class PatternSearchDialog : public QDialog {
    Q_OBJECT
public:
    PatternSearchDialog(const SearchScope& scope, const BcdOptions& viewBcd, QWidget* parent = nullptr);

    PatternSearchOptions options() const;
    QString patternText() const;
    QString summary() const;
    bool extractRows() const;

private:
    std::optional<BitPattern> buildPattern(std::string* error) const;
    void validate();
    void saveSettings() const;

    SearchScope m_scope;
    QComboBox* m_type;
    QLineEdit* m_pattern;
    QLabel* m_info;
    QCheckBox* m_caseInsensitive;
    QComboBox* m_encoding;
    QComboBox* m_bitOrder;
    QComboBox* m_bcdCode;
    QCheckBox* m_tbcd;
    QComboBox* m_alignment;
    QSpinBox* m_maxErrors;
    QCheckBox* m_inverted;
    QRadioButton* m_selectionOnly;
    QSpinBox* m_maxHits;
    QCheckBox* m_extract;
    QDialogButtonBox* m_buttons;
    QWidget* m_textOptions;
    QWidget* m_bcdOptions;
};

} // namespace bd
