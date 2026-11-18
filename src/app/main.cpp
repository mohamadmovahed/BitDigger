// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/MainWindow.h"
#include "gui/Theme.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QSettings>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName("BitDigger");
    QApplication::setApplicationName("BitDigger");
    QApplication::setApplicationVersion(BITDIGGER_VERSION);
    QApplication::setWindowIcon(bd::appIcon());
    bd::applyTheme(static_cast<bd::ThemeMode>(QSettings().value("view/theme", 0).toInt()));

    QCommandLineParser parser;
    parser.setApplicationDescription("Bit-level analyzer for large binary files");
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument("file", "Binary file to open");
    parser.process(app);

    bd::MainWindow window;
    window.show();
    if (!parser.positionalArguments().isEmpty()) {
        window.openFile(parser.positionalArguments().first());
    }
    return QApplication::exec();
}
