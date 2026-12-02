// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/ReportDialog.h"

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QTextStream>
#include <QVBoxLayout>

namespace bd {

void showReport(QWidget* parent, const QString& title, const QString& text) {
    auto* d = new QDialog(parent);
    d->setObjectName("toolReport");
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(title);
    auto* view = new QPlainTextEdit(d);
    view->setObjectName("reportText");
    view->setReadOnly(true);
    view->setLineWrapMode(QPlainTextEdit::NoWrap); // reports line up columns: scroll sideways instead of wrapping
    view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    view->setPlainText(text);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, d);
    auto* copy = buttons->addButton(QObject::tr("Copy"), QDialogButtonBox::ActionRole);
    auto* save = buttons->addButton(QObject::tr("Save As..."), QDialogButtonBox::ActionRole);
    QObject::connect(buttons, &QDialogButtonBox::rejected, d, &QDialog::close);
    QObject::connect(copy, &QPushButton::clicked, d, [view] { QApplication::clipboard()->setText(view->toPlainText()); });
    QObject::connect(save, &QPushButton::clicked, d, [d, view] {
        const QString path = QFileDialog::getSaveFileName(d, QObject::tr("Save Report"), QString(), QObject::tr("Text files (*.txt);;All files (*)"));
        if (path.isEmpty()) return;
        QFile f(path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Text)) QTextStream(&f) << view->toPlainText();
    });
    auto* layout = new QVBoxLayout(d);
    layout->addWidget(view);
    layout->addWidget(buttons);

    // As large as the text needs, within most of the screen.
    const QFontMetrics fm(view->font());
    int widest = 0, lines = 0;
    for (const QString& line : text.split(QLatin1Char('\n'))) {
        widest = std::max(widest, fm.horizontalAdvance(line));
        ++lines;
    }
    const QRect screen = (parent && parent->screen() ? parent->screen() : QGuiApplication::primaryScreen())->availableGeometry();
    const int w = std::clamp(widest + 60, 420, screen.width() * 8 / 10);
    const int h = std::clamp(lines * fm.lineSpacing() + 90, 160, screen.height() * 7 / 10);
    d->resize(w, h);
    d->show();
    d->raise();
    d->activateWindow();
}

} // namespace bd
