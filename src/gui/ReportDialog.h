// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

class QWidget;

namespace bd {

/// Shows a tool's report in a window that scrolls (reports can be long): monospaced text, Copy, Save As and Close.
/// The window is not modal, so the data stays usable while it is open.
void showReport(QWidget* parent, const QString& title, const QString& text);

} // namespace bd
