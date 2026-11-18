// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QPlainTextEdit>
#include <QWidget>

namespace bd {

/// Input box of the console: Enter runs, Shift+Enter adds a line, Up/Down browse the history.
class ConsoleInput : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit ConsoleInput(QWidget* parent = nullptr);

signals:
    void submitted(const QString& code);

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    QStringList m_history;
    int m_historyIndex = 0;
};

/// Interactive Python console.
class ConsolePanel : public QWidget {
    Q_OBJECT
public:
    explicit ConsolePanel(QWidget* parent = nullptr);

    /// Runs code as if typed, showing it and its output.
    void run(const QString& code);
    void appendOutput(const QString& text);
    void focusInput();

private:
    QPlainTextEdit* m_output;
    ConsoleInput* m_input;
};

} // namespace bd
