// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "plugin_api/BitDiggerPlugin.h"

#include <QDialog>

#include <functional>
#include <map>

class QLabel;
class QRadioButton;
class QDialogButtonBox;

namespace bd {

/// Settings dialog generated from a tool's ParamDef list, plus the input range (whole data or selection).
class ToolDialog : public QDialog {
    Q_OBJECT
public:
    /// `input` supplies the fields and frame geometry for validation; its range is replaced by the choice here.
    /// `selectedBits` ('0'/'1' text, may be empty) fills Pattern parameters.
    ToolDialog(const ITool& tool, const ToolInput& input, BitPos selectionStart, BitPos selectionEnd,
               QWidget* parent = nullptr, const QString& selectedBits = {});

    ParamValues values() const;
    bool selectionOnly() const;

private:
    void validate();

    const ITool& m_tool;
    const ToolInput& m_input;
    std::vector<ParamDef> m_params;
    std::map<std::string, std::function<void(ParamValues&)>> m_readers;
    QRadioButton* m_selection = nullptr;
    QLabel* m_error = nullptr;
    QDialogButtonBox* m_buttons = nullptr;
};

} // namespace bd
