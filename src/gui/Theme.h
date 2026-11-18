// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QIcon>
#include <QString>

namespace bd {

enum class ThemeMode { System, Light, Dark };

/// Applies the Fusion style with BitDigger's light or dark palette and stylesheet to the whole application.
void applyTheme(ThemeMode mode);
ThemeMode currentThemeMode();
bool isDarkTheme();
QColor accentColor();

/// Line icon drawn in the current text color (accent when checked), sharp at any size.
/// Names: open, save, search, strings, next, previous, bookmark, field, sort, unsort, inspector, console, goto,
/// lsb, invert, zoom-in, zoom-out, tools, close, copy, select, hand.
QIcon lineIcon(const QString& name);

/// The application icon (bit grid with a search lens).
QIcon appIcon();
/// Paints the application icon into `rect`.
void paintAppIcon(class QPainter& p, const QRectF& rect);

} // namespace bd
