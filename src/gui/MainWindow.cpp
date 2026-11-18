// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/MainWindow.h"

#include "core/FileSource.h"
#include "gui/BitView.h"
#include "gui/GotoDialog.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLocale>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QSettings>
#include <QSpinBox>
#include <QStatusBar>
#include <QToolBar>

#include <filesystem>

namespace bd {

namespace {
constexpr int kMaxRecent = 10;
constexpr int kMaxRowBits = 1 << 20;

QString settingsKey(DisplayFormat f) {
    return QString::fromLatin1(formatName(f).data(), static_cast<qsizetype>(formatName(f).size()));
}

QString unitName(DisplayFormat f, std::uint64_t n) {
    switch (f) {
    case DisplayFormat::Binary:
        return QObject::tr("%n bit(s)", nullptr, static_cast<int>(n));
    case DisplayFormat::Hex:
        return QObject::tr("%n hex digit(s)", nullptr, static_cast<int>(n));
    case DisplayFormat::Octal:
        return QObject::tr("%n octal digit(s)", nullptr, static_cast<int>(n));
    case DisplayFormat::Ascii:
        return QObject::tr("%n char(s)", nullptr, static_cast<int>(n));
    }
    return {};
}
} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    m_formatSettings = {
        {DisplayFormat::Binary, {64, 8}},
        {DisplayFormat::Hex, {128, 8}},
        {DisplayFormat::Octal, {96, 24}},
        {DisplayFormat::Ascii, {512, 0}},
    };

    m_view = new BitView(this);
    setCentralWidget(m_view);
    setAcceptDrops(true);

    createActions();
    createToolBar();
    createStatusBar();
    loadSettings();

    connect(m_view, &BitView::cursorChanged, this, &MainWindow::updateStatus);
    applyFormat(DisplayFormat::Binary);
    setWindowTitle(tr("BitDigger"));
    updateStatus();
}

// ---- UI construction ----------------------------------------------------------------------------

void MainWindow::createActions() {
    // File
    QMenu* file = menuBar()->addMenu(tr("&File"));
    file->addAction(tr("&Open..."), QKeySequence::Open, this, &MainWindow::openDialog);
    m_recentMenu = file->addMenu(tr("Open &Recent"));
    file->addAction(tr("&Close"), QKeySequence::Close, this, &MainWindow::closeFile);
    file->addSeparator();
    file->addAction(tr("&Quit"), QKeySequence::Quit, this, &QWidget::close);

    // Edit
    QMenu* edit = menuBar()->addMenu(tr("&Edit"));
    edit->addAction(tr("&Copy"), QKeySequence::Copy, this, &MainWindow::copySelection);
    edit->addAction(tr("&Go to Offset..."), QKeySequence(tr("Ctrl+G")), this, &MainWindow::goToDialog);

    // View
    QMenu* view = menuBar()->addMenu(tr("&View"));
    m_formatActions = new QActionGroup(this);
    int index = 1;
    for (DisplayFormat f : kAllDisplayFormats) {
        QAction* a = view->addAction(settingsKey(f));
        a->setCheckable(true);
        a->setData(static_cast<int>(f));
        a->setShortcut(QKeySequence(QStringLiteral("Ctrl+%1").arg(index++)));
        m_formatActions->addAction(a);
        connect(a, &QAction::triggered, this, [this, f] { applyFormat(f); });
    }
    view->addSeparator();
    view->addAction(tr("Row Width +1 bit"), QKeySequence(tr("Ctrl+]")), this, [this] { adjustRowBits(1); });
    view->addAction(tr("Row Width -1 bit"), QKeySequence(tr("Ctrl+[")), this, [this] { adjustRowBits(-1); });
    view->addAction(tr("Row Width +8 bits"), QKeySequence(tr("Ctrl+Shift+]")), this, [this] { adjustRowBits(8); });
    view->addAction(tr("Row Width -8 bits"), QKeySequence(tr("Ctrl+Shift+[")), this,
                    [this] { adjustRowBits(-8); });
    view->addSeparator();

    QMenu* offsets = view->addMenu(tr("&Offsets"));
    m_offsetActions = new QActionGroup(this);
    const std::pair<OffsetStyle, QString> styles[] = {
        {OffsetStyle::ByteHex, tr("Byte offset (hex)")},
        {OffsetStyle::BitDecimal, tr("Bit offset (decimal)")},
        {OffsetStyle::RowNumber, tr("Row number")},
    };
    for (const auto& [style, label] : styles) {
        QAction* a = offsets->addAction(label);
        a->setCheckable(true);
        a->setData(static_cast<int>(style));
        a->setChecked(style == OffsetStyle::ByteHex);
        m_offsetActions->addAction(a);
        connect(a, &QAction::triggered, this, [this, style = style] { setOffsetStyle(style); });
    }

    view->addSeparator();
    view->addAction(tr("Zoom &In"), QKeySequence::ZoomIn, this, [this] { m_view->zoom(1); });
    view->addAction(tr("Zoom &Out"), QKeySequence::ZoomOut, this, [this] { m_view->zoom(-1); });

    // Help
    QMenu* help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("&About BitDigger"), this, &MainWindow::about);
}

void MainWindow::createToolBar() {
    QToolBar* tb = addToolBar(tr("View"));
    tb->setObjectName("viewToolBar");
    tb->setMovable(false);

    tb->addWidget(new QLabel(tr(" Format: "), tb));
    m_formatCombo = new QComboBox(tb);
    for (DisplayFormat f : kAllDisplayFormats) {
        m_formatCombo->addItem(settingsKey(f), static_cast<int>(f));
    }
    m_formatCombo->setToolTip(tr("Display format (Ctrl+1 .. Ctrl+4)"));
    tb->addWidget(m_formatCombo);
    connect(m_formatCombo, &QComboBox::activated, this,
            [this](int i) { applyFormat(static_cast<DisplayFormat>(m_formatCombo->itemData(i).toInt())); });

    tb->addSeparator();
    tb->addWidget(new QLabel(tr(" Row: "), tb));
    m_rowSpin = new QSpinBox(tb);
    m_rowSpin->setRange(1, kMaxRowBits);
    m_rowSpin->setSuffix(tr(" bits"));
    m_rowSpin->setToolTip(tr("Row (frame) width in bits — any value. Ctrl+[ / Ctrl+] to adjust."));
    m_rowSpin->setKeyboardTracking(false);
    tb->addWidget(m_rowSpin);
    m_rowUnitsLabel = new QLabel(tb);
    m_rowUnitsLabel->setMinimumWidth(110);
    tb->addWidget(m_rowUnitsLabel);
    connect(m_rowSpin, &QSpinBox::valueChanged, this, &MainWindow::onRowBitsChanged);

    tb->addSeparator();
    tb->addWidget(new QLabel(tr(" Group: "), tb));
    m_groupSpin = new QSpinBox(tb);
    m_groupSpin->setRange(0, kMaxRowBits);
    m_groupSpin->setSpecialValueText(tr("none"));
    m_groupSpin->setSuffix(tr(" bits"));
    m_groupSpin->setToolTip(tr("Insert a space every N bits"));
    m_groupSpin->setKeyboardTracking(false);
    tb->addWidget(m_groupSpin);
    connect(m_groupSpin, &QSpinBox::valueChanged, this, &MainWindow::onGroupBitsChanged);

    tb->addSeparator();
    tb->addWidget(new QLabel(tr(" Shift: "), tb));
    m_shiftSpin = new QSpinBox(tb);
    m_shiftSpin->setRange(0, 63);
    m_shiftSpin->setSuffix(tr(" bits"));
    m_shiftSpin->setToolTip(tr("Skip the first N bits so rows start at a different bit (frame alignment)"));
    m_shiftSpin->setKeyboardTracking(false);
    tb->addWidget(m_shiftSpin);
    connect(m_shiftSpin, &QSpinBox::valueChanged, this, &MainWindow::onShiftChanged);
}

void MainWindow::createStatusBar() {
    m_statusCursor = new QLabel(this);
    m_statusSelection = new QLabel(this);
    m_statusValue = new QLabel(this);
    m_statusSize = new QLabel(this);
    m_statusValue->setTextInteractionFlags(Qt::TextSelectableByMouse);
    statusBar()->addWidget(m_statusCursor);
    statusBar()->addWidget(m_statusSelection);
    statusBar()->addWidget(m_statusValue, 1);
    statusBar()->addPermanentWidget(m_statusSize);
}

// ---- settings -----------------------------------------------------------------------------------

void MainWindow::loadSettings() {
    QSettings s;
    for (auto& [format, fs] : m_formatSettings) {
        const QString key = "format/" + settingsKey(format);
        fs.rowBits = std::clamp(s.value(key + "/rowBits", fs.rowBits).toInt(), 1, kMaxRowBits);
        fs.groupBits = std::clamp(s.value(key + "/groupBits", fs.groupBits).toInt(), 0, kMaxRowBits);
    }
    m_recentFiles = s.value("recentFiles").toStringList();
    updateRecentMenu();
    const auto style = static_cast<OffsetStyle>(s.value("view/offsetStyle", 0).toInt());
    for (QAction* a : m_offsetActions->actions()) {
        a->setChecked(a->data().toInt() == static_cast<int>(style));
    }
    m_view->setOffsetStyle(style);
    if (const int pt = s.value("view/fontSize", 0).toInt(); pt > 0) {
        QFont f = m_view->font();
        f.setPointSize(pt);
        m_view->setFont(f);
    }
    if (!restoreGeometry(s.value("window/geometry").toByteArray())) {
        resize(1200, 800);
    }
}

void MainWindow::saveSettings() const {
    QSettings s;
    for (const auto& [format, fs] : m_formatSettings) {
        const QString key = "format/" + settingsKey(format);
        s.setValue(key + "/rowBits", fs.rowBits);
        s.setValue(key + "/groupBits", fs.groupBits);
    }
    s.setValue("recentFiles", m_recentFiles);
    s.setValue("view/offsetStyle", static_cast<int>(m_view->offsetStyle()));
    s.setValue("view/fontSize", m_view->font().pointSize());
    s.setValue("window/geometry", saveGeometry());
}

void MainWindow::closeEvent(QCloseEvent* event) {
    saveSettings();
    event->accept();
}

// ---- view settings ------------------------------------------------------------------------------

void MainWindow::applyFormat(DisplayFormat format) {
    const FormatSettings& fs = m_formatSettings[format];
    m_view->setFormat(format);
    m_view->setRowBits(static_cast<std::uint64_t>(fs.rowBits));
    m_view->setGroupBits(static_cast<std::uint64_t>(fs.groupBits));

    for (QAction* a : m_formatActions->actions()) {
        a->setChecked(a->data().toInt() == static_cast<int>(format));
    }
    m_formatCombo->setCurrentIndex(m_formatCombo->findData(static_cast<int>(format)));
    m_groupSpin->setSingleStep(static_cast<int>(unitBits(format)));
    syncSpinBoxes();
}

void MainWindow::syncSpinBoxes() {
    const QSignalBlocker b1(m_rowSpin), b2(m_groupSpin), b3(m_shiftSpin);
    m_rowSpin->setValue(static_cast<int>(m_view->rowBits()));
    m_groupSpin->setValue(static_cast<int>(m_view->groupBits()));
    m_shiftSpin->setRange(0, static_cast<int>(m_view->rowBits()) - 1);
    m_shiftSpin->setValue(static_cast<int>(m_view->shift()));

    const DisplayFormat f = m_view->format();
    const std::uint64_t ub = unitBits(f);
    const std::uint64_t bits = m_view->rowBits();
    QString text = QStringLiteral("= ") + unitName(f, (bits + ub - 1) / ub);
    if (ub > 1 && bits % ub) {
        text += tr(" (last %1 bits)").arg(bits % ub);
    }
    m_rowUnitsLabel->setText(text);
}

void MainWindow::onRowBitsChanged(int bits) {
    m_formatSettings[m_view->format()].rowBits = bits;
    m_view->setRowBits(static_cast<std::uint64_t>(bits));
    syncSpinBoxes();
}

void MainWindow::onGroupBitsChanged(int bits) {
    m_formatSettings[m_view->format()].groupBits = bits;
    m_view->setGroupBits(static_cast<std::uint64_t>(bits));
}

void MainWindow::onShiftChanged(int bits) {
    m_view->setShift(static_cast<std::uint64_t>(bits));
}

void MainWindow::adjustRowBits(int delta) {
    m_rowSpin->setValue(std::clamp(m_rowSpin->value() + delta, 1, kMaxRowBits));
}

void MainWindow::setOffsetStyle(OffsetStyle style) {
    m_view->setOffsetStyle(style);
}

// ---- file handling ------------------------------------------------------------------------------

void MainWindow::openDialog() {
    const QString dir = m_filePath.isEmpty() ? QString() : QFileInfo(m_filePath).absolutePath();
    const QString path = QFileDialog::getOpenFileName(this, tr("Open Binary File"), dir, tr("All files (*)"));
    if (!path.isEmpty()) {
        openFile(path);
    }
}

bool MainWindow::openFile(const QString& path) {
    std::string error;
    const std::filesystem::path fsPath(path.toStdU16String());
    std::shared_ptr<FileSource> src = FileSource::open(fsPath, &error);
    if (!src) {
        QMessageBox::warning(this, tr("Open File"),
                             tr("Cannot open %1:\n%2").arg(QDir::toNativeSeparators(path), QString::fromStdString(error)));
        return false;
    }
    m_source = src;
    m_filePath = QFileInfo(path).absoluteFilePath();
    m_view->setSource(m_source);
    setWindowTitle(tr("%1 — BitDigger").arg(QFileInfo(path).fileName()));
    addRecentFile(m_filePath);
    updateStatus();
    return true;
}

void MainWindow::closeFile() {
    m_view->setSource(nullptr);
    m_source.reset();
    m_filePath.clear();
    setWindowTitle(tr("BitDigger"));
    updateStatus();
}

void MainWindow::addRecentFile(const QString& path) {
    m_recentFiles.removeAll(path);
    m_recentFiles.prepend(path);
    while (m_recentFiles.size() > kMaxRecent) {
        m_recentFiles.removeLast();
    }
    updateRecentMenu();
}

void MainWindow::updateRecentMenu() {
    m_recentMenu->clear();
    for (const QString& path : m_recentFiles) {
        m_recentMenu->addAction(QDir::toNativeSeparators(path), this, [this, path] { openFile(path); });
    }
    if (!m_recentFiles.isEmpty()) {
        m_recentMenu->addSeparator();
        m_recentMenu->addAction(tr("Clear List"), this, [this] {
            m_recentFiles.clear();
            updateRecentMenu();
        });
    }
    m_recentMenu->setEnabled(!m_recentFiles.isEmpty());
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    }
}

void MainWindow::dropEvent(QDropEvent* event) {
    const QList<QUrl> urls = event->mimeData()->urls();
    if (!urls.isEmpty() && urls.first().isLocalFile()) {
        openFile(urls.first().toLocalFile());
    }
}

// ---- commands -----------------------------------------------------------------------------------

void MainWindow::goToDialog() {
    if (!m_source || m_source->bitSize() == 0) {
        return;
    }
    GotoDialog dialog(m_source->bitSize(), this);
    if (dialog.exec() == QDialog::Accepted) {
        if (const auto pos = dialog.position()) {
            m_view->goTo(*pos);
            m_view->setFocus();
        }
    }
}

void MainWindow::copySelection() {
    const QString text = m_view->selectionText();
    if (!text.isEmpty()) {
        QApplication::clipboard()->setText(text);
        statusBar()->showMessage(tr("Copied %1 characters").arg(text.size()), 2000);
    }
}

void MainWindow::about() {
    QMessageBox::about(this, tr("About BitDigger"),
                       tr("<h3>BitDigger %1</h3>"
                          "<p>Bit-level analyzer for large binary files.</p>"
                          "<p>Licensed under the GNU General Public License v3 or later.</p>"
                          "<p>Built with Qt %2.</p>")
                           .arg(QStringLiteral(BITDIGGER_VERSION), QString::fromLatin1(qVersion())));
}

void MainWindow::updateStatus() {
    const QLocale loc;
    if (!m_source) {
        m_statusCursor->clear();
        m_statusSelection->clear();
        m_statusValue->clear();
        m_statusSize->clear();
        return;
    }
    m_statusSize->setText(tr("%1 bytes").arg(loc.toString(static_cast<qulonglong>(m_source->byteSize()))));
    if (m_source->bitSize() == 0) {
        m_statusCursor->setText(tr("Empty file"));
        m_statusSelection->clear();
        m_statusValue->clear();
        return;
    }

    const BitPos cursor = m_view->cursor();
    const std::uint64_t rowBits = m_view->rowBits();
    const std::uint64_t shift = m_view->shift();
    const std::uint64_t row = cursor >= shift ? (cursor - shift) / rowBits : 0;
    const std::uint64_t col = cursor >= shift ? (cursor - shift) % rowBits : 0;
    m_statusCursor->setText(tr("Bit %1  |  Byte 0x%2  |  Row %3, bit %4")
                                .arg(loc.toString(static_cast<qulonglong>(cursor)),
                                     QString::fromStdString(formatByteBitHex(cursor)),
                                     loc.toString(static_cast<qulonglong>(row)), QString::number(col)));

    const BitPos s = m_view->selectionStart();
    const BitPos e = m_view->selectionEnd();
    const std::uint64_t len = e - s;
    m_statusSelection->setText(tr("Selected: %1 bits").arg(loc.toString(static_cast<qulonglong>(len))));
    if (len <= 64) {
        const std::uint64_t v = readBits(*m_source, s, static_cast<unsigned>(len));
        m_statusValue->setText(tr("Value: %1  (0x%2)")
                                   .arg(QString::number(v), QString::number(v, 16).toUpper()));
    } else {
        m_statusValue->clear();
    }
}

} // namespace bd
