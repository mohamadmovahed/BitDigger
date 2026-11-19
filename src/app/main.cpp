// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/MainWindow.h"
#include "gui/Theme.h"
#include "python/PythonEngine.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QSettings>

#include <cstdio>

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
    const QCommandLineOption selfTest("python-self-test", "Check that Python scripting with NumPy works, then exit");
    parser.addOption(selfTest);
    parser.process(app);

    if (parser.isSet(selfTest)) {
        bd::PythonEngine::setModuleDirectory(QCoreApplication::applicationDirPath().toUtf8().toStdString());
        std::string error;
        if (!bd::PythonEngine::instance().initialize(&error)) {
            std::fprintf(stderr, "Python is not available: %s\n", error.c_str());
            return 1;
        }
        const std::string out = bd::PythonEngine::instance().execute(
            "import sys, numpy; print('Python', sys.version.split()[0], 'NumPy', numpy.__version__, 'from', sys.prefix)");
        std::fputs(out.c_str(), stdout);
        return out.rfind("Python ", 0) == 0 ? 0 : 1;
    }

    bd::MainWindow window;
    window.show();
    if (!parser.positionalArguments().isEmpty()) {
        window.openFile(parser.positionalArguments().first());
    }
    return QApplication::exec();
}
