// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/Theme.h"

#include <QApplication>
#include <QDir>
#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleHints>

namespace bd {

namespace {

ThemeMode g_mode = ThemeMode::System;
bool g_dark = false;

struct Colors {
    QColor window, base, alt, text, dimText, border, button, hover, accent, accentSoft, scroll, highlightText;
};

Colors colorsFor(bool dark) {
    Colors c;
    if (dark) {
        c.window = QColor("#1e1f22");
        c.base = QColor("#17181b");
        c.alt = QColor("#232428");
        c.text = QColor("#e4e6ea");
        c.dimText = QColor("#9aa0a8");
        c.border = QColor("#34363c");
        c.button = QColor("#2a2c31");
        c.hover = QColor("#30333a");
        c.accent = QColor("#4c8dff");
        c.accentSoft = QColor(76, 141, 255, 60);
        c.scroll = QColor("#4a4d55");
    } else {
        c.window = QColor("#f4f5f7");
        c.base = QColor("#ffffff");
        c.alt = QColor("#f0f2f5");
        c.text = QColor("#1f2328");
        c.dimText = QColor("#656d76");
        c.border = QColor("#d8dce1");
        c.button = QColor("#ffffff");
        c.hover = QColor("#e7eaee");
        c.accent = QColor("#2f6feb");
        c.accentSoft = QColor(47, 111, 235, 40);
        c.scroll = QColor("#c3c8cf");
    }
    c.highlightText = QColor("#ffffff");
    return c;
}

bool systemPrefersDark() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    const Qt::ColorScheme scheme = QGuiApplication::styleHints()->colorScheme();
    if (scheme != Qt::ColorScheme::Unknown) {
        return scheme == Qt::ColorScheme::Dark;
    }
#endif
    // Older Qt: look at the platform's default window color.
    return QApplication::style() && QApplication::style()->standardPalette().color(QPalette::Window).lightnessF() < 0.5;
}

/// Small images used by the stylesheet (arrows, close button), drawn in the theme's colors into a temporary
/// folder. Returns the folder with forward slashes, as stylesheets expect.
QString themeImages(const Colors& c, bool dark) {
    const QString dir = QDir::tempPath() + (dark ? "/bitdigger-theme-dark" : "/bitdigger-theme-light");
    QDir().mkpath(dir);
    auto save = [&](const QString& name, const QColor& color, auto draw) {
        QPixmap pm(32, 32); // drawn at 2x for high-DPI screens
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(color, 3.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        draw(p);
        p.end();
        pm.save(dir + "/" + name + ".png");
    };
    auto down = [](QPainter& p) { p.drawPolyline(QPolygonF({{7, 12}, {16, 21}, {25, 12}})); };
    auto up = [](QPainter& p) { p.drawPolyline(QPolygonF({{7, 20}, {16, 11}, {25, 20}})); };
    auto close = [](QPainter& p) {
        p.drawLine(QPointF(9, 9), QPointF(23, 23));
        p.drawLine(QPointF(23, 9), QPointF(9, 23));
    };
    save("down", c.dimText, down);
    save("up", c.dimText, up);
    QColor faint = c.dimText;
    faint.setAlpha(90);
    save("down-disabled", faint, down);
    save("up-disabled", faint, up);
    save("close", c.dimText, close);
    return QDir::fromNativeSeparators(dir);
}

QString styleSheet(const Colors& c, const QString& images) {
    QString qss = QStringLiteral(R"QSS(
QMainWindow::separator { background: @border; width: 1px; height: 1px; }
QMenuBar { background: @window; border: none; padding: 2px 4px; }
QMenuBar::item { padding: 4px 10px; border-radius: 6px; background: transparent; }
QMenuBar::item:selected { background: @hover; }
QMenu { background: @base; border: 1px solid @border; border-radius: 8px; padding: 5px; }
QMenu::item { padding: 6px 28px 6px 14px; border-radius: 5px; }
QMenu::item:selected { background: @accentSoft; color: @text; }
QMenu::item:disabled { color: @dimText; }
QMenu::separator { height: 1px; background: @border; margin: 5px 8px; }
QMenu::icon { padding-left: 8px; }
QToolBar { background: @window; border: none; border-bottom: 1px solid @border; padding: 4px 8px; spacing: 4px; }
QToolBar::separator { background: @border; width: 1px; margin: 6px 6px; }
QToolButton { border: 1px solid transparent; border-radius: 6px; padding: 4px 6px; color: @text; background: transparent; }
QToolButton:hover { background: @hover; }
QToolButton:pressed { background: @accentSoft; }
QToolButton:checked { background: @accentSoft; border-color: @accent; }
QToolButton[popupMode="1"] { padding-right: 18px; }
QToolButton::menu-button { border: none; width: 16px; border-top-right-radius: 6px; border-bottom-right-radius: 6px; }
QToolButton::menu-button:hover { background: @hover; }
QToolButton::menu-arrow { image: url(@img/down.png); width: 8px; height: 8px; }
QToolButton::menu-indicator { image: none; width: 0; }
QLineEdit, QSpinBox, QComboBox, QPlainTextEdit {
    background: @base; border: 1px solid @border; border-radius: 6px; padding: 3px 7px;
    selection-background-color: @accent; selection-color: #ffffff;
}
QLineEdit, QSpinBox, QComboBox { min-height: 20px; }
QLineEdit:focus, QSpinBox:focus, QComboBox:focus, QPlainTextEdit:focus { border-color: @accent; }
QLineEdit:disabled, QSpinBox:disabled, QComboBox:disabled { color: @dimText; background: @alt; }
QComboBox::drop-down { subcontrol-origin: padding; subcontrol-position: center right; width: 22px; border: none; }
QComboBox::down-arrow { image: url(@img/down.png); width: 10px; height: 10px; }
QComboBox::down-arrow:disabled { image: url(@img/down-disabled.png); }
QComboBox QAbstractItemView { background: @base; border: 1px solid @border; border-radius: 6px; padding: 4px;
                              selection-background-color: @accentSoft; selection-color: @text; outline: 0; }
QSpinBox { padding-right: 20px; }
QSpinBox::up-button { subcontrol-origin: border; subcontrol-position: top right; width: 18px; border: none;
                      background: transparent; margin: 2px 2px 0 0; }
QSpinBox::down-button { subcontrol-origin: border; subcontrol-position: bottom right; width: 18px; border: none;
                        background: transparent; margin: 0 2px 2px 0; }
QSpinBox::up-button:hover, QSpinBox::down-button:hover { background: @hover; border-radius: 4px; }
QSpinBox::up-arrow { image: url(@img/up.png); width: 8px; height: 8px; }
QSpinBox::down-arrow { image: url(@img/down.png); width: 8px; height: 8px; }
QSpinBox::up-arrow:disabled, QSpinBox::up-arrow:off { image: url(@img/up-disabled.png); }
QSpinBox::down-arrow:disabled, QSpinBox::down-arrow:off { image: url(@img/down-disabled.png); }
QPushButton { background: @button; border: 1px solid @border; border-radius: 6px; padding: 5px 14px; color: @text; }
QPushButton:hover { border-color: @accent; }
QPushButton:pressed { background: @accentSoft; }
QPushButton:default { background: @accent; border-color: @accent; color: #ffffff; }
QPushButton:disabled { color: @dimText; }
QCheckBox, QRadioButton { spacing: 6px; }
QGroupBox { border: 1px solid @border; border-radius: 8px; margin-top: 14px; padding: 10px 8px 6px 8px; }
QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 4px; color: @text; font-weight: 600; }
QDockWidget { color: @text; }
QDockWidget::title { background: @window; padding: 7px 10px; text-align: left; border-bottom: 1px solid @border; }
QTabWidget::pane { border: none; }
QTabBar { qproperty-drawBase: 0; }
QTabBar::tab { background: transparent; color: @dimText; padding: 7px 14px; border: none;
               border-bottom: 2px solid transparent; margin-right: 2px; }
QTabBar::tab:hover { color: @text; background: @hover; border-top-left-radius: 6px; border-top-right-radius: 6px; }
QTabBar::tab:selected { color: @text; border-bottom: 2px solid @accent; }
QTabBar::close-button { image: url(@img/close.png); subcontrol-position: right; margin: 2px; border-radius: 4px; }
QTabBar::close-button:hover { background: @hover; }
QHeaderView::section { background: @alt; color: @dimText; border: none; border-bottom: 1px solid @border;
                       border-right: 1px solid @border; padding: 5px 8px; font-weight: 600; }
QTableView, QTableWidget, QTreeView, QListView {
    background: @base; alternate-background-color: @alt; border: 1px solid @border; border-radius: 6px;
    gridline-color: @border; selection-background-color: @accent; selection-color: #ffffff; outline: 0;
}
QTableView::item { padding: 2px 4px; }
QStatusBar { background: @window; border-top: 1px solid @border; color: @dimText; }
QStatusBar::item { border: none; }
QStatusBar QLabel { padding: 0 6px; }
QProgressBar { background: @alt; border: 1px solid @border; border-radius: 6px; text-align: center;
               min-height: 14px; color: @text; }
QProgressBar::chunk { background: @accent; border-radius: 5px; }
QScrollBar:vertical { background: transparent; width: 11px; margin: 0; }
QScrollBar:horizontal { background: transparent; height: 11px; margin: 0; }
QScrollBar::handle:vertical { background: @scroll; border-radius: 4px; min-height: 28px; margin: 2px; }
QScrollBar::handle:horizontal { background: @scroll; border-radius: 4px; min-width: 28px; margin: 2px; }
QScrollBar::handle:hover { background: @dimText; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QToolTip { background: @base; color: @text; border: 1px solid @border; border-radius: 6px; padding: 5px 8px; }
QSplitter::handle { background: @border; }
)QSS");
    const auto rgba = [](const QColor& col) {
        return QStringLiteral("rgba(%1,%2,%3,%4)").arg(col.red()).arg(col.green()).arg(col.blue()).arg(col.alpha());
    };
    // Longer names first so "@accentSoft" is not partly replaced by "@accent".
    const std::pair<const char*, QColor> vars[] = {
        {"@accentSoft", c.accentSoft}, {"@highlightText", c.highlightText}, {"@dimText", c.dimText},
        {"@window", c.window},         {"@base", c.base},                   {"@alt", c.alt},
        {"@text", c.text},             {"@border", c.border},               {"@button", c.button},
        {"@hover", c.hover},           {"@accent", c.accent},               {"@scroll", c.scroll},
    };
    qss.replace(QLatin1String("@img"), images);
    for (const auto& [name, color] : vars) {
        qss.replace(QLatin1String(name), rgba(color));
    }
    return qss;
}

QPalette paletteFor(const Colors& c) {
    QPalette p;
    p.setColor(QPalette::Window, c.window);
    p.setColor(QPalette::WindowText, c.text);
    p.setColor(QPalette::Base, c.base);
    p.setColor(QPalette::AlternateBase, c.alt);
    p.setColor(QPalette::Text, c.text);
    p.setColor(QPalette::Button, c.button);
    p.setColor(QPalette::ButtonText, c.text);
    p.setColor(QPalette::ToolTipBase, c.base);
    p.setColor(QPalette::ToolTipText, c.text);
    p.setColor(QPalette::Highlight, c.accent);
    p.setColor(QPalette::HighlightedText, c.highlightText);
    p.setColor(QPalette::PlaceholderText, c.dimText);
    p.setColor(QPalette::Link, c.accent);
    p.setColor(QPalette::Mid, c.border);
    p.setColor(QPalette::Midlight, c.hover);
    p.setColor(QPalette::Dark, c.border.darker(130));
    p.setColor(QPalette::Light, c.base);
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) {
        p.setColor(QPalette::Disabled, role, c.dimText);
    }
    return p;
}

// ---- icons ----------------------------------------------------------------------------------------

class LineIconEngine : public QIconEngine {
public:
    explicit LineIconEngine(QString name) : m_name(std::move(name)) {}
    QIconEngine* clone() const override { return new LineIconEngine(m_name); }

    void paint(QPainter* p, const QRect& rect, QIcon::Mode mode, QIcon::State state) override {
        const QPalette pal = QApplication::palette();
        QColor color = pal.color(QPalette::WindowText);
        if (mode == QIcon::Disabled) {
            color = pal.color(QPalette::Disabled, QPalette::WindowText);
        } else if (state == QIcon::On) {
            color = accentColor();
        }
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        // Draw on a 24x24 grid scaled into rect.
        const qreal s = std::min(rect.width(), rect.height()) / 24.0;
        p->translate(rect.x() + (rect.width() - 24 * s) / 2, rect.y() + (rect.height() - 24 * s) / 2);
        p->scale(s, s);
        QPen pen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p->setPen(pen);
        p->setBrush(Qt::NoBrush);
        draw(*p, color);
        p->restore();
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        QPixmap pm(size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paint(&p, QRect(QPoint(0, 0), size), mode, state);
        return pm;
    }

private:
    void draw(QPainter& p, const QColor& color) const {
        auto text = [&](const QString& t, qreal size, const QRectF& r) {
            QFont f = QApplication::font();
            f.setPixelSize(static_cast<int>(size));
            f.setBold(true);
            p.setFont(f);
            p.drawText(r, Qt::AlignCenter, t);
        };
        auto lens = [&](qreal cx, qreal cy, qreal r) {
            p.drawEllipse(QPointF(cx, cy), r, r);
            p.drawLine(QPointF(cx + r * 0.72, cy + r * 0.72), QPointF(cx + r * 1.6, cy + r * 1.6));
        };
        const QString& n = m_name;
        if (n == "open") {
            QPainterPath path;
            path.moveTo(3, 7);
            path.lineTo(3, 18.5);
            path.lineTo(19, 18.5);
            path.lineTo(21, 10);
            path.lineTo(7, 10);
            path.lineTo(5, 18.5);
            p.drawPath(path);
            p.drawPolyline(QPolygonF({{3, 7}, {3, 5}, {9, 5}, {11, 7}, {18, 7}, {18, 10}}));
        } else if (n == "save") {
            p.drawLine(QPointF(12, 4), QPointF(12, 14));
            p.drawPolyline(QPolygonF({{8, 10.5}, {12, 14.5}, {16, 10.5}}));
            p.drawPolyline(QPolygonF({{4, 15}, {4, 19.5}, {20, 19.5}, {20, 15}}));
        } else if (n == "search") {
            lens(10.5, 10.5, 6);
        } else if (n == "strings") {
            text(QStringLiteral("Aa"), 11, QRectF(2, 3, 20, 13));
            p.drawLine(QPointF(4, 19), QPointF(20, 19));
        } else if (n == "next" || n == "previous") {
            const bool down = n == "next";
            p.drawLine(QPointF(12, 5), QPointF(12, 19));
            p.drawPolyline(down ? QPolygonF({{7, 14}, {12, 19}, {17, 14}}) : QPolygonF({{7, 10}, {12, 5}, {17, 10}}));
        } else if (n == "bookmark") {
            p.drawPolygon(QPolygonF({{7, 4}, {17, 4}, {17, 20}, {12, 16}, {7, 20}}));
        } else if (n == "field") {
            p.drawRect(QRectF(3, 6, 18, 12));
            QColor fill = color;
            fill.setAlpha(110);
            p.fillRect(QRectF(9, 6, 6, 12), fill);
            p.drawLine(QPointF(9, 6), QPointF(9, 18));
            p.drawLine(QPointF(15, 6), QPointF(15, 18));
        } else if (n == "sort" || n == "unsort") {
            p.drawLine(QPointF(4, 6), QPointF(13, 6));
            p.drawLine(QPointF(4, 12), QPointF(11, 12));
            p.drawLine(QPointF(4, 18), QPointF(9, 18));
            p.drawLine(QPointF(17.5, 5), QPointF(17.5, 19));
            p.drawPolyline(QPolygonF({{14.5, 16}, {17.5, 19}, {20.5, 16}}));
            if (n == "unsort") {
                p.drawLine(QPointF(3, 21), QPointF(21, 3));
            }
        } else if (n == "filter") { // funnel
            p.drawPolygon(QPolygonF({{4, 5}, {20, 5}, {14, 12.5}, {14, 19}, {10, 21}, {10, 12.5}}));
        } else if (n == "inspector") {
            p.drawEllipse(QPointF(12, 12), 8.5, 8.5);
            p.drawLine(QPointF(12, 11), QPointF(12, 16.5));
            p.setBrush(color);
            p.drawEllipse(QPointF(12, 7.8), 0.6, 0.6);
        } else if (n == "console") {
            p.drawRoundedRect(QRectF(3, 4.5, 18, 15), 2.5, 2.5);
            p.drawPolyline(QPolygonF({{7, 9.5}, {10, 12}, {7, 14.5}}));
            p.drawLine(QPointF(12, 15), QPointF(16.5, 15));
        } else if (n == "goto") {
            p.drawEllipse(QPointF(12, 12), 7.5, 7.5);
            p.drawEllipse(QPointF(12, 12), 2.5, 2.5);
            p.drawLine(QPointF(12, 2), QPointF(12, 5));
            p.drawLine(QPointF(12, 19), QPointF(12, 22));
            p.drawLine(QPointF(2, 12), QPointF(5, 12));
            p.drawLine(QPointF(19, 12), QPointF(22, 12));
        } else if (n == "lsb") {
            p.drawLine(QPointF(4, 9), QPointF(20, 9));
            p.drawPolyline(QPolygonF({{16, 5}, {20, 9}, {16, 13}}));
            p.drawLine(QPointF(4, 16), QPointF(20, 16));
            p.drawPolyline(QPolygonF({{8, 12}, {4, 16}, {8, 20}}));
        } else if (n == "invert") {
            p.drawEllipse(QPointF(12, 12), 8, 8);
            QPainterPath half;
            half.moveTo(12, 4);
            half.arcTo(QRectF(4, 4, 16, 16), 90, -180);
            half.closeSubpath();
            p.fillPath(half, color);
        } else if (n == "zoom-in" || n == "zoom-out" || n == "zoom-tool") {
            lens(10.5, 10.5, 6);
            if (n == "zoom-tool") {
                // Magnifier over a dashed area: drag to zoom into a rectangle.
                QPen dash = p.pen();
                dash.setStyle(Qt::DotLine);
                p.save();
                p.setPen(dash);
                p.drawRect(QRectF(7.5, 7.5, 6, 6));
                p.restore();
                return;
            }
            p.drawLine(QPointF(7.5, 10.5), QPointF(13.5, 10.5));
            if (n == "zoom-in") {
                p.drawLine(QPointF(10.5, 7.5), QPointF(10.5, 13.5));
            }
        } else if (n == "tools") {
            p.drawLine(QPointF(5, 19), QPointF(13, 11));
            p.drawEllipse(QPointF(16, 8), 4, 4);
            p.drawLine(QPointF(4, 6), QPointF(9, 6));
            p.drawLine(QPointF(6.5, 3.5), QPointF(6.5, 8.5));
        } else if (n == "copy") {
            p.drawRoundedRect(QRectF(8, 8, 12, 13), 2, 2);
            p.drawPolyline(QPolygonF({{5, 16}, {4, 16}, {4, 4}, {16, 4}, {16, 5}}));
        } else if (n == "select") {
            // Mouse pointer
            p.drawPolygon(QPolygonF({{6, 3}, {6, 18.5}, {10, 14.5}, {13, 21}, {15.5, 20}, {12.6, 13.6}, {18, 13.4}}));
        } else if (n == "hand") {
            // Open hand: four fingers, thumb and palm
            QPainterPath path;
            path.moveTo(7, 13);
            path.lineTo(7, 7.5);
            path.arcTo(QRectF(7, 6, 3, 3), 180, -180);
            path.lineTo(10, 12);
            path.lineTo(10, 5);
            path.arcTo(QRectF(10, 3.5, 3, 3), 180, -180);
            path.lineTo(13, 12);
            path.lineTo(13, 5.5);
            path.arcTo(QRectF(13, 4, 3, 3), 180, -180);
            path.lineTo(16, 12.5);
            path.lineTo(16, 8);
            path.arcTo(QRectF(16, 6.5, 3, 3), 180, -180);
            path.lineTo(19, 15);
            path.cubicTo(19, 19, 16.5, 21, 13, 21);
            path.lineTo(11.5, 21);
            path.cubicTo(9, 21, 8, 19.5, 6.5, 17.5);
            path.lineTo(3.8, 13.8);
            path.cubicTo(3, 12.6, 4.6, 11.2, 5.8, 12.2);
            path.lineTo(7, 13.5);
            p.drawPath(path);
        } else if (n == "sel-linear" || n == "sel-rows" || n == "sel-columns" || n == "sel-box") {
            QColor fill = color;
            fill.setAlpha(120);
            if (n == "sel-linear") {
                p.fillRect(QRectF(11, 5, 9, 4), fill);
                p.fillRect(QRectF(4, 10, 16, 4), fill);
                p.fillRect(QRectF(4, 15, 9, 4), fill);
            } else if (n == "sel-rows") {
                p.fillRect(QRectF(4, 10, 16, 4), fill);
                p.fillRect(QRectF(4, 15, 16, 4), fill);
            } else if (n == "sel-box") {
                p.fillRect(QRectF(10, 10, 6, 9), fill);
            } else {
                p.fillRect(QRectF(10, 5, 5, 14), fill);
            }
            p.drawRect(QRectF(4, 5, 16, 14));
            p.setPen(QPen(color, 0.8));
            p.drawLine(QPointF(4, 9.5), QPointF(20, 9.5));
            p.drawLine(QPointF(4, 14.5), QPointF(20, 14.5));
        } else if (n == "clear-selection") {
            // A selection box with a cross: clear the selection.
            QColor fill = color;
            fill.setAlpha(90);
            p.fillRect(QRectF(4, 7, 13, 10), fill);
            p.drawLine(QPointF(14, 11), QPointF(21, 18));
            p.drawLine(QPointF(21, 11), QPointF(14, 18));
        } else if (n == "sel-range") {
            p.drawPolyline(QPolygonF({{8, 4}, {5, 4}, {5, 20}, {8, 20}}));
            p.drawPolyline(QPolygonF({{16, 4}, {19, 4}, {19, 20}, {16, 20}}));
            text(QStringLiteral("#"), 11, QRectF(5, 5, 14, 14));
        } else if (n == "new-tab") {
            p.drawRoundedRect(QRectF(3, 6, 18, 14), 2, 2);
            p.drawLine(QPointF(3, 10), QPointF(11, 10));
            p.drawLine(QPointF(11, 6), QPointF(11, 10));
            p.drawLine(QPointF(15, 12), QPointF(15, 18));
            p.drawLine(QPointF(12, 15), QPointF(18, 15));
        } else if (n == "close") {
            p.drawLine(QPointF(6, 6), QPointF(18, 18));
            p.drawLine(QPointF(18, 6), QPointF(6, 18));
        }
    }

    QString m_name;
};

class AppIconEngine : public QIconEngine {
public:
    QIconEngine* clone() const override { return new AppIconEngine; }
    void paint(QPainter* p, const QRect& rect, QIcon::Mode, QIcon::State) override { paintAppIcon(*p, rect); }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        QPixmap pm(size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paint(&p, QRect(QPoint(0, 0), size), mode, state);
        return pm;
    }
};

} // namespace

void paintAppIcon(QPainter& p, const QRectF& r) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const qreal s = std::min(r.width(), r.height());
    p.translate(r.x() + (r.width() - s) / 2, r.y() + (r.height() - s) / 2);
    p.scale(s / 64.0, s / 64.0);
    // Rounded tile with a blue gradient.
    QLinearGradient bg(0, 0, 64, 64);
    bg.setColorAt(0, QColor("#3b82f6"));
    bg.setColorAt(1, QColor("#1d3fa8"));
    p.setPen(Qt::NoPen);
    p.setBrush(bg);
    p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
    // 5x5 bit grid, as in the Image view.
    static const char* kBits[] = {"10110", "01101", "11010", "00111", "10101"};
    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 5; ++x) {
            const bool one = kBits[y][x] == '1';
            p.setBrush(one ? QColor(255, 255, 255, 235) : QColor(255, 255, 255, 55));
            p.drawRoundedRect(QRectF(10 + x * 8.2, 10 + y * 8.2, 6.4, 6.4), 1.6, 1.6);
        }
    }
    // Search lens in the lower right corner.
    p.setBrush(QColor("#0f1b3d"));
    p.setPen(QPen(QColor("#ffd34d"), 4.2, Qt::SolidLine, Qt::RoundCap));
    p.drawEllipse(QPointF(42, 42), 9.5, 9.5);
    p.drawLine(QPointF(49, 49), QPointF(56.5, 56.5));
    p.restore();
}

QIcon appIcon() {
    return QIcon(new AppIconEngine);
}

QIcon lineIcon(const QString& name) {
    return QIcon(new LineIconEngine(name));
}

QColor accentColor() {
    return colorsFor(g_dark).accent;
}

bool isDarkTheme() {
    return g_dark;
}

ThemeMode currentThemeMode() {
    return g_mode;
}

void applyTheme(ThemeMode mode) {
    g_mode = mode;
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    g_dark = mode == ThemeMode::Dark || (mode == ThemeMode::System && systemPrefersDark());
    const Colors c = colorsFor(g_dark);
    QApplication::setPalette(paletteFor(c));
    qApp->setStyleSheet(styleSheet(c, themeImages(c, g_dark)));
}

} // namespace bd
