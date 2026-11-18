// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/MainWindow.h"

#include "core/FileSource.h"
#include "gui/BitView.h"
#include "gui/BookmarkPanel.h"
#include "gui/GotoDialog.h"
#include "gui/InspectorPanel.h"
#include "gui/ProjectFile.h"
#include "gui/ResultsPanel.h"
#include "gui/SearchDialogs.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QHBoxLayout>
#include <QCloseEvent>
#include <QComboBox>
#include <QDockWidget>
#include <QLineEdit>
#include <QRegularExpressionValidator>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLocale>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QTimer>
#include <QToolButton>
#include <QSettings>
#include <QSpinBox>
#include <QStatusBar>
#include <QToolBar>

#include <chrono>
#include <filesystem>

namespace bd {

namespace {
constexpr int kMaxRecent = 10;
constexpr int kMaxRowBits = 1 << 20;

QString settingsKey(DisplayFormat f) {
    return QString::fromLatin1(formatName(f).data(), static_cast<qsizetype>(formatName(f).size()));
}

/// Label + widget in one toolbar item, so both can be shown or hidden together.
QWidget* labeled(const QString& label, QWidget* widget, QWidget* parent) {
    auto* box = new QWidget(parent);
    auto* layout = new QHBoxLayout(box);
    layout->setContentsMargins(4, 0, 4, 0);
    layout->setSpacing(4);
    layout->addWidget(new QLabel(label, box));
    layout->addWidget(widget);
    return box;
}

QString unitName(DisplayFormat f, std::uint64_t n) {
    switch (f) {
    case DisplayFormat::Image:
        return QObject::tr("%n pixel(s)", nullptr, static_cast<int>(n));
    case DisplayFormat::Binary:
        return QObject::tr("%n bit(s)", nullptr, static_cast<int>(n));
    case DisplayFormat::Hex:
        return QObject::tr("%n hex digit(s)", nullptr, static_cast<int>(n));
    case DisplayFormat::Octal:
        return QObject::tr("%n octal digit(s)", nullptr, static_cast<int>(n));
    case DisplayFormat::Ascii:
        return QObject::tr("%n char(s)", nullptr, static_cast<int>(n));
    case DisplayFormat::Bcd:
        return QObject::tr("%n digit(s)", nullptr, static_cast<int>(n));
    }
    return {};
}
} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    m_formatSettings = {
        {DisplayFormat::Image, {512, 0}},
        {DisplayFormat::Binary, {64, 8}},
        {DisplayFormat::Hex, {128, 8}},
        {DisplayFormat::Octal, {96, 24}},
        {DisplayFormat::Ascii, {512, 0}},
        {DisplayFormat::Bcd, {128, 8}},
    };

    m_view = new BitView(this);
    setCentralWidget(m_view);
    setAcceptDrops(true);

    createActions();
    createToolBar();
    createStatusBar();
    createDocks();
    loadSettings();

    connect(m_view, &BitView::cursorChanged, this, &MainWindow::updateStatus);
    connect(m_view, &BitView::cursorChanged, this, &MainWindow::updateInspector);
    connect(m_view, &BitView::pixelSizeChanged, this, [this](int size) {
        const QSignalBlocker block(m_pixelSizeSpin);
        m_pixelSizeSpin->setValue(size);
    });
    const auto initial = static_cast<DisplayFormat>(
        QSettings().value("view/format", static_cast<int>(DisplayFormat::Image)).toInt());
    applyFormat(m_formatSettings.count(initial) ? initial : DisplayFormat::Image);
    setWindowTitle(tr("BitDigger"));
    updateStatus();
}

MainWindow::~MainWindow() {
    if (m_job) {
        m_job->control.cancel();
    }
    if (m_jobThread.joinable()) {
        m_jobThread.join();
    }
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
    edit->addSeparator();
    edit->addAction(tr("Add &Bookmark"), QKeySequence(tr("Ctrl+B")), this, &MainWindow::addBookmark);
    edit->addAction(tr("&Next Bookmark"), QKeySequence(Qt::Key_F2), this, [this] { jumpToBookmark(1); });
    edit->addAction(tr("&Previous Bookmark"), QKeySequence(Qt::SHIFT | Qt::Key_F2), this,
                    [this] { jumpToBookmark(-1); });

    // Search
    QMenu* search = menuBar()->addMenu(tr("&Search"));
    search->addAction(tr("Find &Pattern..."), QKeySequence::Find, this, &MainWindow::findPattern);
    search->addAction(tr("Find &Strings (ASCII / BCD)..."), QKeySequence(tr("Ctrl+Shift+F")), this,
                      &MainWindow::findStrings);
    search->addSeparator();
    search->addAction(tr("&Next Result"), QKeySequence(Qt::Key_F3), this, [this] { jumpToResult(1); });
    search->addAction(tr("P&revious Result"), QKeySequence(Qt::SHIFT | Qt::Key_F3), this,
                      [this] { jumpToResult(-1); });
    search->addSeparator();
    search->addAction(tr("&Cancel Search"), this, &MainWindow::cancelJob);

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
    m_lsbFirstAction = view->addAction(tr("&LSB First in Each Byte"));
    m_lsbFirstAction->setCheckable(true);
    m_lsbFirstAction->setShortcut(QKeySequence(tr("Ctrl+Shift+L")));
    m_lsbFirstAction->setToolTip(tr("Read the bits of each byte least-significant first (affects all formats)"));
    m_invertAction = view->addAction(tr("&Invert Bits"));
    m_invertAction->setCheckable(true);
    m_invertAction->setShortcut(QKeySequence(tr("Ctrl+Shift+I")));
    m_invertAction->setToolTip(tr("Show every bit inverted (affects all formats)"));
    auto onTransform = [this] { setTransform({m_lsbFirstAction->isChecked(), m_invertAction->isChecked()}); };
    connect(m_lsbFirstAction, &QAction::toggled, this, onTransform);
    connect(m_invertAction, &QAction::toggled, this, onTransform);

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
    m_formatCombo->setToolTip(tr("Display format (Ctrl+1 .. Ctrl+6)"));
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
    m_groupSpin = new QSpinBox(tb);
    m_groupSpin->setRange(0, kMaxRowBits);
    m_groupSpin->setSpecialValueText(tr("none"));
    m_groupSpin->setSuffix(tr(" bits"));
    m_groupSpin->setToolTip(tr("Insert a space every N bits"));
    m_groupSpin->setKeyboardTracking(false);
    m_groupTool = tb->addWidget(labeled(tr("Group:"), m_groupSpin, tb));
    connect(m_groupSpin, &QSpinBox::valueChanged, this, &MainWindow::onGroupBitsChanged);

    // Image format controls
    m_pixelBitsSpin = new QSpinBox(tb);
    m_pixelBitsSpin->setRange(1, static_cast<int>(kMaxPixelBits));
    m_pixelBitsSpin->setSuffix(tr(" bits"));
    m_pixelBitsSpin->setToolTip(tr("Bits per pixel. With N > 1 the gray level is proportional to the N-bit value "
                                   "(0 = black, all ones = white)."));
    m_imageTools << tb->addWidget(labeled(tr("Per pixel:"), m_pixelBitsSpin, tb));
    connect(m_pixelBitsSpin, &QSpinBox::valueChanged, this, [this](int bits) {
        m_view->setPixelBits(static_cast<unsigned>(bits));
        syncSpinBoxes();
    });

    m_pixelSizeSpin = new QSpinBox(tb);
    m_pixelSizeSpin->setRange(1, 64);
    m_pixelSizeSpin->setSuffix(tr(" px"));
    m_pixelSizeSpin->setToolTip(tr("Size of one pixel on screen (Ctrl+wheel or Ctrl+= / Ctrl+- to zoom)"));
    m_imageTools << tb->addWidget(labeled(tr("Zoom:"), m_pixelSizeSpin, tb));
    connect(m_pixelSizeSpin, &QSpinBox::valueChanged, this, [this](int size) { m_view->setPixelSize(size); });

    m_oneWhiteCheck = new QCheckBox(tr("1 = white"), tb);
    m_oneWhiteCheck->setToolTip(tr("Show 1 bits (high values) as white instead of black"));
    m_imageTools << tb->addWidget(m_oneWhiteCheck);
    connect(m_oneWhiteCheck, &QCheckBox::toggled, m_view, &BitView::setOneIsWhite);

    // BCD format controls
    m_bcdCodeCombo = new QComboBox(tb);
    for (BcdCode code : kAllBcdCodes) {
        m_bcdCodeCombo->addItem(QString::fromLatin1(bcdCodeName(code).data(),
                                                    static_cast<qsizetype>(bcdCodeName(code).size())),
                                static_cast<int>(code));
    }
    m_bcdCodeCombo->setToolTip(tr("BCD digit code"));
    m_bcdTools << tb->addWidget(labeled(tr("Code:"), m_bcdCodeCombo, tb));
    m_bcdCustomEdit = new QLineEdit(tb);
    m_bcdCustomEdit->setMaxLength(16);
    m_bcdCustomEdit->setFixedWidth(QFontMetrics(m_bcdCustomEdit->font()).horizontalAdvance(QString(20, 'W')));
    m_bcdCustomEdit->setToolTip(tr("Custom code: the character shown for nibble values 0..F, '.' = invalid. "
                                   "Exactly 16 characters."));
    m_bcdCustomEdit->setValidator(
        new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[\\x20-\\x7E]{0,16}")), m_bcdCustomEdit));
    m_bcdCustomTool = tb->addWidget(labeled(tr("Table:"), m_bcdCustomEdit, tb));
    m_bcdTools << m_bcdCustomTool;
    m_bcdSwapCheck = new QCheckBox(tr("TBCD"), tb);
    m_bcdSwapCheck->setToolTip(tr("Low nibble first in each byte (TBCD, as in GSM/3GPP IMSI and phone numbers). "
                                  "Pairs count from the row start; use Shift to align."));
    m_bcdTools << tb->addWidget(m_bcdSwapCheck);
    m_bcdFillerCheck = new QCheckBox(tr("F = filler"), tb);
    m_bcdFillerCheck->setToolTip(tr("Show nibble F as a filler instead of an error"));
    m_bcdTools << tb->addWidget(m_bcdFillerCheck);
    m_bcdSignCheck = new QCheckBox(tr("C/D = sign"), tb);
    m_bcdSignCheck->setToolTip(tr("Packed-decimal sign nibbles: C = +, D = -"));
    m_bcdTools << tb->addWidget(m_bcdSignCheck);
    connect(m_bcdCodeCombo, &QComboBox::activated, this, &MainWindow::applyBcdFromWidgets);
    connect(m_bcdCustomEdit, &QLineEdit::textEdited, this, &MainWindow::applyBcdFromWidgets);
    for (QCheckBox* c : {m_bcdSwapCheck, m_bcdFillerCheck, m_bcdSignCheck}) {
        connect(c, &QCheckBox::toggled, this, &MainWindow::applyBcdFromWidgets);
    }

    tb->addSeparator();
    tb->addWidget(new QLabel(tr(" Shift: "), tb));
    m_shiftSpin = new QSpinBox(tb);
    m_shiftSpin->setRange(0, 63);
    m_shiftSpin->setSuffix(tr(" bits"));
    m_shiftSpin->setToolTip(tr("Skip the first N bits so rows start at a different bit (frame alignment)"));
    m_shiftSpin->setKeyboardTracking(false);
    tb->addWidget(m_shiftSpin);
    connect(m_shiftSpin, &QSpinBox::valueChanged, this, &MainWindow::onShiftChanged);

    tb->addSeparator();
    m_lsbFirstAction->setIconText(tr("LSB first"));
    m_invertAction->setIconText(tr("Invert"));
    tb->addAction(m_lsbFirstAction);
    tb->addAction(m_invertAction);
}

void MainWindow::createDocks() {
    m_inspector = new InspectorPanel(this);
    m_inspectorDock = new QDockWidget(tr("Inspector"), this);
    m_inspectorDock->setObjectName("inspectorDock");
    m_inspectorDock->setWidget(m_inspector);
    addDockWidget(Qt::RightDockWidgetArea, m_inspectorDock);

    m_bookmarks = new BookmarkModel(this);
    m_bookmarkPanel = new BookmarkPanel(m_bookmarks, this);
    m_bookmarkDock = new QDockWidget(tr("Bookmarks"), this);
    m_bookmarkDock->setObjectName("bookmarkDock");
    m_bookmarkDock->setWidget(m_bookmarkPanel);
    addDockWidget(Qt::RightDockWidgetArea, m_bookmarkDock);

    m_results = new ResultsPanel(this);
    m_resultsDock = new QDockWidget(tr("Results"), this);
    m_resultsDock->setObjectName("resultsDock");
    m_resultsDock->setWidget(m_results);
    addDockWidget(Qt::BottomDockWidgetArea, m_resultsDock);
    m_resultsDock->hide();
    m_view->setMarkProvider([this](BitPos from, BitPos to, std::vector<BitView::Mark>& out) {
        m_results->provideMarks(from, to, out);
    });
    connect(m_results, &ResultsPanel::marksChanged, m_view, &BitView::refreshMarks);
    connect(m_results, &ResultsPanel::hitActivated, this, [this](BitPos pos, std::uint64_t bits) {
        m_view->selectRange(pos, bits);
    });
    connect(m_results, &ResultsPanel::cancelRequested, this, [this](const std::shared_ptr<ResultSet>& set) {
        set->control.cancel();
    });

    connect(m_inspectorDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (visible) {
            updateInspector();
        }
    });
    connect(m_bookmarkPanel, &BookmarkPanel::activated, this, &MainWindow::showBookmark);
    connect(m_bookmarkPanel, &BookmarkPanel::addRequested, this, &MainWindow::addBookmark);
    connect(m_bookmarks, &BookmarkModel::bookmarksChanged, this, [this] {
        updateMarks();
        if (!m_restoringProject) {
            saveProject();
        }
    });

    // Panel toggles in the View menu.
    for (QMenu* menu : menuBar()->findChildren<QMenu*>()) {
        if (menu->title() == tr("&View")) {
            menu->addSeparator();
            QAction* inspector = m_inspectorDock->toggleViewAction();
            inspector->setShortcut(QKeySequence(tr("Ctrl+I")));
            menu->addAction(inspector);
            menu->addAction(m_bookmarkDock->toggleViewAction());
            QAction* results = m_resultsDock->toggleViewAction();
            results->setShortcut(QKeySequence(tr("Ctrl+R")));
            menu->addAction(results);
        }
    }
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
    m_jobProgress = new QProgressBar(this);
    m_jobProgress->setRange(0, 1000);
    m_jobProgress->setMaximumWidth(180);
    m_jobProgress->setFormat(tr("Searching %p%"));
    m_jobCancel = new QToolButton(this);
    m_jobCancel->setText(tr("Cancel"));
    m_jobCancel->setAutoRaise(true);
    statusBar()->addPermanentWidget(m_jobProgress);
    statusBar()->addPermanentWidget(m_jobCancel);
    m_jobProgress->hide();
    m_jobCancel->hide();
    connect(m_jobCancel, &QToolButton::clicked, this, &MainWindow::cancelJob);
    m_jobTimer = new QTimer(this);
    m_jobTimer->setInterval(200);
    connect(m_jobTimer, &QTimer::timeout, this, &MainWindow::onJobTick);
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
    BcdOptions bcd;
    bcd.code = static_cast<BcdCode>(std::clamp(s.value("bcd/code", 0).toInt(), 0, 4));
    bcd.swapNibbles = s.value("bcd/swapNibbles", false).toBool();
    bcd.fillerF = s.value("bcd/fillerF", true).toBool();
    bcd.signCD = s.value("bcd/signCD", false).toBool();
    bcd.custom = s.value("bcd/custom", QString::fromStdString(bcd.custom)).toString().toStdString();
    m_view->setBcdOptions(bcd);
    syncBcdWidgets();
    m_view->setPixelBits(static_cast<unsigned>(s.value("image/pixelBits", 1).toInt()));
    m_view->setPixelSize(s.value("image/pixelSize", 2).toInt());
    m_view->setOneIsWhite(s.value("image/oneIsWhite", false).toBool());
    {
        const QSignalBlocker b1(m_pixelBitsSpin), b2(m_pixelSizeSpin), b3(m_oneWhiteCheck);
        m_pixelBitsSpin->setValue(static_cast<int>(m_view->pixelBits()));
        m_pixelSizeSpin->setValue(m_view->pixelSize());
        m_oneWhiteCheck->setChecked(m_view->oneIsWhite());
    }
    if (const int pt = s.value("view/fontSize", 0).toInt(); pt > 0) {
        QFont f = m_view->font();
        f.setPointSize(pt);
        m_view->setFont(f);
    }
    if (!restoreGeometry(s.value("window/geometry").toByteArray())) {
        resize(1300, 800);
    }
    restoreState(s.value("window/state").toByteArray());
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
    s.setValue("view/format", static_cast<int>(m_view->format()));
    s.setValue("image/pixelBits", static_cast<int>(m_view->pixelBits()));
    s.setValue("image/pixelSize", m_view->pixelSize());
    s.setValue("image/oneIsWhite", m_view->oneIsWhite());
    s.setValue("window/geometry", saveGeometry());
    s.setValue("window/state", saveState());
    const BcdOptions& bcd = m_view->bcdOptions();
    s.setValue("bcd/code", static_cast<int>(bcd.code));
    s.setValue("bcd/swapNibbles", bcd.swapNibbles);
    s.setValue("bcd/fillerF", bcd.fillerF);
    s.setValue("bcd/signCD", bcd.signCD);
    s.setValue("bcd/custom", QString::fromStdString(bcd.custom));
}

void MainWindow::closeEvent(QCloseEvent* event) {
    saveProject();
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
    const bool image = format == DisplayFormat::Image;
    m_groupTool->setVisible(!image);
    for (QAction* a : m_imageTools) {
        a->setVisible(image);
    }
    for (QAction* a : m_bcdTools) {
        a->setVisible(format == DisplayFormat::Bcd);
    }
    m_bcdCustomTool->setVisible(format == DisplayFormat::Bcd && m_view->bcdOptions().code == BcdCode::Custom);
    syncSpinBoxes();
}

void MainWindow::syncSpinBoxes() {
    const QSignalBlocker b1(m_rowSpin), b2(m_groupSpin), b3(m_shiftSpin);
    m_rowSpin->setValue(static_cast<int>(m_view->rowBits()));
    m_groupSpin->setValue(static_cast<int>(m_view->groupBits()));
    m_shiftSpin->setRange(0, static_cast<int>(m_view->rowBits()) - 1);
    m_shiftSpin->setValue(static_cast<int>(m_view->shift()));

    const DisplayFormat f = m_view->format();
    const std::uint64_t ub = m_view->viewUnitBits();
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
    std::shared_ptr<const BitSource> src = FileSource::open(fsPath, &error);
    if (!src) {
        QMessageBox::warning(this, tr("Open File"),
                             tr("Cannot open %1:\n%2").arg(QDir::toNativeSeparators(path), QString::fromStdString(error)));
        return false;
    }
    saveProject(); // the previous file's bookmarks
    m_baseSource = src;
    m_source = applyTransform(m_baseSource, m_transform);
    m_filePath = QFileInfo(path).absoluteFilePath();
    m_view->setSource(m_source);
    loadProject();
    setWindowTitle(tr("%1 — BitDigger").arg(QFileInfo(path).fileName()));
    addRecentFile(m_filePath);
    updateStatus();
    return true;
}

void MainWindow::closeFile() {
    saveProject();
    m_view->setSource(nullptr);
    m_source.reset();
    m_baseSource.reset();
    m_filePath.clear();
    m_restoringProject = true;
    m_bookmarks->clear();
    m_restoringProject = false;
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
    m_statusSelection->setText((len == 1 ? tr("Selected: %1 bit") : tr("Selected: %1 bits"))
                                   .arg(loc.toString(static_cast<qulonglong>(len))));
    if (len <= 64) {
        const std::uint64_t v = readBits(*m_source, s, static_cast<unsigned>(len));
        m_statusValue->setText(tr("Value: %1  (0x%2)")
                                   .arg(QString::number(v), QString::number(v, 16).toUpper()));
    } else {
        m_statusValue->clear();
    }
}

// ---- bit order, BCD, inspector ------------------------------------------------------------------

void MainWindow::setTransform(BitTransform transform) {
    if (transform == m_transform) {
        return;
    }
    m_transform = transform;
    {
        const QSignalBlocker b1(m_lsbFirstAction), b2(m_invertAction);
        m_lsbFirstAction->setChecked(transform.lsbFirst);
        m_invertAction->setChecked(transform.invert);
    }
    if (m_baseSource) {
        m_source = applyTransform(m_baseSource, m_transform);
        m_view->setSource(m_source, true);
    }
    QStringList active;
    if (transform.lsbFirst) {
        active << tr("LSB first");
    }
    if (transform.invert) {
        active << tr("inverted");
    }
    statusBar()->showMessage(active.isEmpty() ? tr("Bits shown as stored") : tr("Bits shown: %1").arg(active.join(", ")),
                             3000);
}

void MainWindow::syncBcdWidgets() {
    const BcdOptions& o = m_view->bcdOptions();
    const QSignalBlocker b1(m_bcdCodeCombo), b2(m_bcdSwapCheck), b3(m_bcdFillerCheck), b4(m_bcdSignCheck),
        b5(m_bcdCustomEdit);
    m_bcdCodeCombo->setCurrentIndex(m_bcdCodeCombo->findData(static_cast<int>(o.code)));
    m_bcdSwapCheck->setChecked(o.swapNibbles);
    m_bcdFillerCheck->setChecked(o.fillerF);
    m_bcdSignCheck->setChecked(o.signCD);
    m_bcdCustomEdit->setText(QString::fromStdString(o.custom));
}

void MainWindow::applyBcdFromWidgets() {
    BcdOptions o = m_view->bcdOptions();
    o.code = static_cast<BcdCode>(m_bcdCodeCombo->currentData().toInt());
    o.swapNibbles = m_bcdSwapCheck->isChecked();
    o.fillerF = m_bcdFillerCheck->isChecked();
    o.signCD = m_bcdSignCheck->isChecked();
    const std::string custom = m_bcdCustomEdit->text().toStdString();
    const bool customOk = isValidCustomBcd(custom);
    if (customOk) {
        o.custom = custom;
    }
    m_bcdCustomEdit->setStyleSheet(customOk ? QString() : QStringLiteral("color: #c0392b;"));
    m_view->setBcdOptions(o);
    m_bcdCustomTool->setVisible(m_view->format() == DisplayFormat::Bcd && o.code == BcdCode::Custom);
    updateInspector();
}

void MainWindow::updateInspector() {
    if (!m_inspector || !m_inspectorDock->isVisible()) {
        return;
    }
    const BitPos s = m_view->selectionStart();
    const BitPos e = m_view->selectionEnd();
    m_inspector->inspect(m_source.get(), s, e - s, m_view->viewUnitBits(), m_view->bcdOptions());
}

// ---- bookmarks and project file ----------------------------------------------------------------

void MainWindow::addBookmark() {
    if (!m_source || m_source->bitSize() == 0) {
        return;
    }
    Bookmark b;
    b.start = m_view->selectionStart();
    b.length = std::max<std::uint64_t>(1, m_view->selectionEnd() - b.start);
    b.color = m_bookmarks->nextColor();
    b.name = tr("Bookmark %1").arg(m_bookmarks->rowCount() + 1);
    const int row = m_bookmarks->add(b);
    m_bookmarkDock->show();
    m_bookmarkDock->raise();
    m_bookmarkPanel->selectRow(row, true);
}

void MainWindow::jumpToBookmark(int direction) {
    const auto& items = m_bookmarks->bookmarks();
    if (items.empty()) {
        statusBar()->showMessage(tr("No bookmarks (Ctrl+B adds one)"), 2000);
        return;
    }
    const BitPos cursor = m_view->selectionStart();
    int target = -1;
    if (direction > 0) {
        for (int i = 0; i < static_cast<int>(items.size()); ++i) {
            if (items[static_cast<std::size_t>(i)].start > cursor) {
                target = i;
                break;
            }
        }
        if (target < 0) {
            target = 0; // wrap around
        }
    } else {
        for (int i = static_cast<int>(items.size()) - 1; i >= 0; --i) {
            if (items[static_cast<std::size_t>(i)].start < cursor) {
                target = i;
                break;
            }
        }
        if (target < 0) {
            target = static_cast<int>(items.size()) - 1;
        }
    }
    m_bookmarkPanel->selectRow(target);
    showBookmark(items[static_cast<std::size_t>(target)]);
}

void MainWindow::showBookmark(const Bookmark& bookmark) {
    m_view->selectRange(bookmark.start, bookmark.length);
    m_view->setFocus();
}

void MainWindow::updateMarks() {
    std::vector<BitView::Mark> marks;
    for (const Bookmark& b : m_bookmarks->bookmarks()) {
        marks.push_back({b.start, b.length, b.color});
    }
    m_view->setMarks(std::move(marks));
}

QJsonObject MainWindow::viewState() const {
    const BcdOptions& bcd = m_view->bcdOptions();
    return QJsonObject{
        {"format", settingsKey(m_view->format())},
        {"rowBits", static_cast<int>(m_view->rowBits())},
        {"groupBits", static_cast<int>(m_view->groupBits())},
        {"shift", static_cast<int>(m_view->shift())},
        {"pixelBits", static_cast<int>(m_view->pixelBits())},
        {"pixelSize", m_view->pixelSize()},
        {"oneIsWhite", m_view->oneIsWhite()},
        {"lsbFirst", m_transform.lsbFirst},
        {"invert", m_transform.invert},
        {"cursor", QString::number(m_view->cursor())},
        {"bcd", QJsonObject{{"code", static_cast<int>(bcd.code)},
                            {"swapNibbles", bcd.swapNibbles},
                            {"fillerF", bcd.fillerF},
                            {"signCD", bcd.signCD},
                            {"custom", QString::fromStdString(bcd.custom)}}},
    };
}

void MainWindow::applyViewState(const QJsonObject& v) {
    if (v.isEmpty()) {
        return;
    }
    setTransform({v.value("lsbFirst").toBool(), v.value("invert").toBool()});
    const QJsonObject b = v.value("bcd").toObject();
    if (!b.isEmpty()) {
        BcdOptions bcd;
        bcd.code = static_cast<BcdCode>(std::clamp(b.value("code").toInt(), 0, 4));
        bcd.swapNibbles = b.value("swapNibbles").toBool();
        bcd.fillerF = b.value("fillerF").toBool(true);
        bcd.signCD = b.value("signCD").toBool();
        bcd.custom = b.value("custom").toString(QString::fromStdString(bcd.custom)).toStdString();
        m_view->setBcdOptions(bcd);
        syncBcdWidgets();
    }
    m_view->setPixelBits(static_cast<unsigned>(v.value("pixelBits").toInt(static_cast<int>(m_view->pixelBits()))));
    m_view->setPixelSize(v.value("pixelSize").toInt(m_view->pixelSize()));
    m_view->setOneIsWhite(v.value("oneIsWhite").toBool(m_view->oneIsWhite()));
    {
        const QSignalBlocker b1(m_pixelBitsSpin), b2(m_pixelSizeSpin), b3(m_oneWhiteCheck);
        m_pixelBitsSpin->setValue(static_cast<int>(m_view->pixelBits()));
        m_pixelSizeSpin->setValue(m_view->pixelSize());
        m_oneWhiteCheck->setChecked(m_view->oneIsWhite());
    }

    DisplayFormat format = m_view->format();
    for (DisplayFormat f : kAllDisplayFormats) {
        if (settingsKey(f) == v.value("format").toString()) {
            format = f;
        }
    }
    FormatSettings& fs = m_formatSettings[format];
    fs.rowBits = std::clamp(v.value("rowBits").toInt(fs.rowBits), 1, kMaxRowBits);
    fs.groupBits = std::clamp(v.value("groupBits").toInt(fs.groupBits), 0, kMaxRowBits);
    applyFormat(format);
    m_view->setShift(static_cast<std::uint64_t>(std::max(0, v.value("shift").toInt())));
    syncSpinBoxes();
    m_view->goTo(v.value("cursor").toString().toULongLong());
}

void MainWindow::saveProject() {
    if (m_filePath.isEmpty() || m_restoringProject) {
        return;
    }
    // Only create a project file when there is something worth keeping; keep updating an existing one.
    if (m_bookmarks->rowCount() == 0 && ProjectFile::existingPath(m_filePath).isEmpty()) {
        return;
    }
    ProjectState state{m_bookmarks->bookmarks(), viewState()};
    QString error;
    if (ProjectFile::save(m_filePath, state, &error).isEmpty()) {
        statusBar()->showMessage(tr("Could not save bookmarks: %1").arg(error), 5000);
    }
}

void MainWindow::loadProject() {
    m_restoringProject = true;
    ProjectState state;
    QString error;
    if (ProjectFile::load(m_filePath, state, &error)) {
        m_bookmarks->setBookmarks(std::move(state.bookmarks));
        applyViewState(state.view);
        statusBar()->showMessage(tr("Loaded project %1").arg(QDir::toNativeSeparators(ProjectFile::existingPath(m_filePath))),
                                 4000);
    } else {
        m_bookmarks->clear();
        if (!error.isEmpty()) {
            statusBar()->showMessage(tr("Could not read project file: %1").arg(error), 5000);
        }
    }
    m_restoringProject = false;
    updateMarks();
    updateInspector();
}

// ---- searches -----------------------------------------------------------------------------------

namespace {
SearchScope scopeOf(const BitView* view) {
    SearchScope scope;
    const BitPos s = view->selectionStart();
    const BitPos e = view->selectionEnd();
    if (e - s > view->viewUnitBits()) { // more than the cursor unit selected
        scope.selectionStart = s;
        scope.selectionEnd = e;
    }
    return scope;
}

QColor hitColor(int index) {
    static const QColor kColors[] = {QColor(255, 196, 0), QColor(0, 200, 255), QColor(255, 90, 200),
                                     QColor(120, 220, 60)};
    return kColors[index % 4];
}

QString shortTitle(const QString& s) {
    return s.size() > 32 ? s.left(30) + QStringLiteral("…") : s;
}
} // namespace

bool MainWindow::jobRunning() const {
    return m_job != nullptr;
}

void MainWindow::findStrings() {
    if (!m_source || m_source->bitSize() == 0) {
        return;
    }
    if (jobRunning()) {
        statusBar()->showMessage(tr("A search is already running"), 3000);
        return;
    }
    StringFinderDialog dialog(scopeOf(m_view), m_view->bcdOptions(), this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    auto set = std::make_shared<ResultSet>();
    set->type = ResultSet::Type::Strings;
    set->strings = dialog.options();
    set->description = dialog.summary();
    set->title = shortTitle(set->description);
    const StringFinderOptions options = set->strings;
    startJob(set, [set, options](JobControl& control) { return bd::findStrings(*set->source, options, *set->store, control); });
}

void MainWindow::findPattern() {
    if (!m_source || m_source->bitSize() == 0) {
        return;
    }
    if (jobRunning()) {
        statusBar()->showMessage(tr("A search is already running"), 3000);
        return;
    }
    PatternSearchDialog dialog(scopeOf(m_view), m_view->bcdOptions(), this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    auto set = std::make_shared<ResultSet>();
    set->type = ResultSet::Type::Pattern;
    set->description = dialog.summary();
    set->title = shortTitle(dialog.patternText());
    const PatternSearchOptions options = dialog.options();
    startJob(set, [set, options](JobControl& control) { return searchPattern(*set->source, options, *set->store, control); });
}

void MainWindow::startJob(std::shared_ptr<ResultSet> set, std::function<JobResult(JobControl&)> run) {
    if (m_jobThread.joinable()) {
        m_jobThread.join();
    }
    set->source = m_source; // searched as displayed (bit order / inversion applied)
    set->color = hitColor(m_searchCount++);
    set->running = true;
    m_job = set;
    m_results->addResultSet(set);
    m_resultsDock->show();
    m_resultsDock->raise();
    m_jobProgress->setValue(0);
    m_jobProgress->show();
    m_jobCancel->show();
    m_jobTimer->start();

    m_jobThread = std::thread([this, set, run = std::move(run)] {
        const auto t0 = std::chrono::steady_clock::now();
        JobResult result;
        try {
            result = run(set->control);
        } catch (const std::exception& e) {
            result.error = e.what();
        }
        set->seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        set->result = result;
        QMetaObject::invokeMethod(this, &MainWindow::onJobFinished, Qt::QueuedConnection);
    });
}

void MainWindow::onJobTick() {
    if (!m_job) {
        return;
    }
    m_jobProgress->setValue(static_cast<int>(m_job->control.fraction() * 1000));
    m_results->refreshRunning();
    m_view->refreshMarks();
}

void MainWindow::onJobFinished() {
    if (m_jobThread.joinable()) {
        m_jobThread.join();
    }
    m_jobTimer->stop();
    m_jobProgress->hide();
    m_jobCancel->hide();
    if (m_job) {
        m_job->running = false;
        const QLocale loc;
        const QString count = loc.toString(static_cast<qulonglong>(m_job->store->size()));
        if (!m_job->result.error.empty()) {
            QMessageBox::warning(this, tr("Search"), QString::fromStdString(m_job->result.error));
        }
        statusBar()->showMessage(m_job->result.cancelled ? tr("Search cancelled, %1 results").arg(count)
                                                         : tr("Search finished: %1 results in %2 s")
                                                               .arg(count)
                                                               .arg(m_job->seconds, 0, 'f', 1),
                                 5000);
        m_job.reset();
    }
    m_results->refreshRunning();
    m_view->refreshMarks();
}

void MainWindow::cancelJob() {
    if (m_job) {
        m_job->control.cancel();
    }
}

void MainWindow::jumpToResult(int direction) {
    const auto hit = m_results->neighbour(m_view->selectionStart(), direction);
    if (!hit) {
        statusBar()->showMessage(tr("No search results"), 2000);
        return;
    }
    m_view->selectRange(hit->pos, hit->bits);
}

} // namespace bd
