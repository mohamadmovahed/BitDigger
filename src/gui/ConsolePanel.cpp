// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/ConsolePanel.h"

#include "python/PythonEngine.h"

#include <QApplication>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QScrollBar>
#include <QVBoxLayout>

namespace bd {

ConsoleInput::ConsoleInput(QWidget* parent) : QPlainTextEdit(parent) {
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    setTabChangesFocus(false);
    setPlaceholderText(tr("Python — Enter runs, Shift+Enter adds a line, Up/Down for history"));
    setMaximumHeight(fontMetrics().height() * 5 + 10);
}

void ConsoleInput::keyPressEvent(QKeyEvent* event) {
    const bool plainEnter = (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
                            !(event->modifiers() & Qt::ShiftModifier);
    if (plainEnter) {
        const QString code = toPlainText();
        if (!code.trimmed().isEmpty()) {
            if (m_history.isEmpty() || m_history.last() != code) {
                m_history << code;
            }
        }
        m_historyIndex = static_cast<int>(m_history.size());
        clear();
        emit submitted(code);
        return;
    }
    const bool singleLine = !toPlainText().contains('\n');
    if (singleLine && event->key() == Qt::Key_Up && !m_history.isEmpty()) {
        m_historyIndex = std::max(0, m_historyIndex - 1);
        setPlainText(m_history[m_historyIndex]);
        moveCursor(QTextCursor::End);
        return;
    }
    if (singleLine && event->key() == Qt::Key_Down && !m_history.isEmpty()) {
        m_historyIndex = std::min(static_cast<int>(m_history.size()), m_historyIndex + 1);
        setPlainText(m_historyIndex < m_history.size() ? m_history[m_historyIndex] : QString());
        moveCursor(QTextCursor::End);
        return;
    }
    if (event->key() == Qt::Key_Tab) {
        insertPlainText(QStringLiteral("    "));
        return;
    }
    QPlainTextEdit::keyPressEvent(event);
}

ConsolePanel::ConsolePanel(QWidget* parent) : QWidget(parent) {
    m_output = new QPlainTextEdit(this);
    m_output->setReadOnly(true);
    m_output->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_output->setMaximumBlockCount(20000);
    m_input = new ConsoleInput(this);

    auto* prompt = new QLabel(QStringLiteral(">>>"), this);
    prompt->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    prompt->setAlignment(Qt::AlignTop);
    auto* inputRow = new QHBoxLayout;
    inputRow->addWidget(prompt);
    inputRow->addWidget(m_input, 1);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_output, 1);
    layout->addLayout(inputRow);

    connect(m_input, &ConsoleInput::submitted, this, &ConsolePanel::run);

    auto& engine = PythonEngine::instance();
    if (engine.isAvailable()) {
        appendOutput(tr("Python %1\n"
                        "bd = BitDigger module, np = NumPy. Try:  d = bd.data(); d.bits(0, 32)\n"
                        "help(bd) lists everything; scripts/examples.py shows how to write tools.\n")
                         .arg(QString::fromStdString(engine.version()).section(' ', 0, 0)));
    } else {
        std::string error;
        engine.initialize(&error);
        appendOutput(tr("Python is not available: %1\n").arg(QString::fromStdString(error)));
        m_input->setEnabled(false);
    }
}

void ConsolePanel::appendOutput(const QString& text) {
    m_output->moveCursor(QTextCursor::End);
    m_output->insertPlainText(text);
    m_output->verticalScrollBar()->setValue(m_output->verticalScrollBar()->maximum());
}

void ConsolePanel::run(const QString& code) {
    QString echo = code;
    echo.replace('\n', QStringLiteral("\n... "));
    appendOutput(QStringLiteral(">>> ") + echo + '\n');
    if (code.trimmed().isEmpty()) {
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const std::string out = PythonEngine::instance().execute(code.toStdString());
    QApplication::restoreOverrideCursor();
    appendOutput(QString::fromStdString(out));
}

void ConsolePanel::focusInput() {
    m_input->setFocus();
}

} // namespace bd
