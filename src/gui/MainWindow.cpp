// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/MainWindow.h"

#include "agent/Knowledge.h"
#include "agent/AgentServer.h"
#include "gui/ReportDialog.h"
#include "gui/NotesPanel.h"
#include "gui/MathInput.h"

#include "core/Export.h"
#include "core/ExtractRows.h"
#include "core/FileSource.h"
#include "gui/BitView.h"
#include "gui/BookmarkPanel.h"
#include "gui/ColumnStatsDialog.h"
#include "gui/ConsolePanel.h"
#include "python/PythonEngine.h"
#include "gui/FieldPanel.h"
#include "gui/GotoDialog.h"
#include "gui/InspectorPanel.h"
#include "gui/PacketPanel.h"
#include "gui/EntropyPanel.h"
#include "gui/Recipe.h"
#include "gui/TemplatePanel.h"
#include "gui/SelectionPanel.h"
#include "gui/IndexBase.h"
#include "gui/Report.h"
#include "core/Analysis.h"
#include "core/DvbS2.h"
#include "gui/ComparePane.h"
#include "gui/VoicePanel.h"
#include "gui/ProjectFile.h"
#include "gui/ResultsPanel.h"
#include "gui/SearchDialogs.h"
#include "gui/SelectRangeDialog.h"
#include "gui/ToolDialog.h"
#include "gui/Theme.h"
#include "gui/ToolRegistry.h"

#include <QAction>
#include <QSplitter>
#include <QRegularExpression>
#include <QMouseEvent>
#include <QGridLayout>
#include <tuple>
#include <QRadioButton>
#include <climits>
#include <QPushButton>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QThread>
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
#include <QDesktopServices>
#include <QInputDialog>
#include <QMimeData>
#include <QStandardPaths>
#include <QUrl>
#include <QPlainTextEdit>
#include <QProgressDialog>
#include <QTabBar>
#include <QVBoxLayout>
#include <QMenu>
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
/// Saved dock layouts carry this; raise it when the default arrangement changes (2: right panels as tabs).
constexpr int kLayoutVersion = 2;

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
        {DisplayFormat::Image, {0}},
        {DisplayFormat::Binary, {8}},
        {DisplayFormat::Hex, {8}},
        {DisplayFormat::Octal, {24}},
        {DisplayFormat::Ascii, {0}},
        {DisplayFormat::Bcd, {8}},
    };

    m_view = new BitView(this);
    m_docTabs = new QTabBar(this);
    m_docTabs->setObjectName("documentTabs");
    m_docTabs->setTabsClosable(true);
    m_docTabs->setDocumentMode(true);
    m_docTabs->setExpanding(false);
    m_docTabs->setElideMode(Qt::ElideMiddle);
    m_docTabs->hide();
    auto* central = new QWidget(this);
    auto* centralLayout = new QVBoxLayout(central);
    centralLayout->setContentsMargins(0, 0, 0, 0);
    centralLayout->setSpacing(0);
    centralLayout->addWidget(m_docTabs);
    m_compare = new ComparePane(m_view, this);
    m_compare->hide();
    auto* split = new QSplitter(Qt::Horizontal, central);
    split->setObjectName("compareSplitter");
    split->setChildrenCollapsible(false);
    split->addWidget(m_view);
    split->addWidget(m_compare);
    centralLayout->addWidget(m_compare->bar());
    m_compare->bar()->hide();
    centralLayout->addWidget(split, 1);
    setCentralWidget(central);
    setAcceptDrops(true);
    connect(m_docTabs, &QTabBar::currentChanged, this, [this](int index) {
        if (index >= 0 && index != m_current) {
            saveProject();
            storeCurrentDocument();
            activateDocument(index);
        }
    });
    connect(m_docTabs, &QTabBar::tabCloseRequested, this, &MainWindow::closeDocument);
    m_docTabs->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_docTabs, &QTabBar::customContextMenuRequested, this, [this](const QPoint& pos) {
        const int index = m_docTabs->tabAt(pos);
        if (index >= 0) {
            showTabMenu(index, m_docTabs->mapToGlobal(pos));
        }
    });
    m_docTabs->installEventFilter(this); // middle-click closes a tab

    m_tools = std::make_unique<ToolRegistry>();
    m_tools->loadPlugins(ToolRegistry::defaultPluginFolders());
    setupPython();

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
    setWindowIcon(appIcon());
    updateStatus();
}

MainWindow::~MainWindow() {
    m_agentServer.reset(); // cancels and waits for agent calls (they use this window as their workspace)
    if (m_task) {
        m_task->control->cancel();
    }
    if (m_jobThread.joinable()) {
        m_jobThread.join();
    }
}

// ---- UI construction ----------------------------------------------------------------------------

void MainWindow::createActions() {
    // File
    QMenu* file = menuBar()->addMenu(tr("&File"));
    m_act["open"] = file->addAction(tr("&Open..."), QKeySequence::Open, this, &MainWindow::openDialog);
    m_recentMenu = file->addMenu(tr("Open &Recent"));
    m_act["save"] = file->addAction(tr("&Save Data As..."), QKeySequence::SaveAs, this, &MainWindow::saveDataAs);
    m_act["save-packets"] = file->addAction(tr("Save &Packets As..."), this, &MainWindow::savePacketsAs);
    m_act["save-packets"]->setToolTip(tr("When the rows are packets: save them without the padding, one after the other, "
                                         "or as a PCAP file (raw IP or Ethernet)"));
    m_act["report"] = file->addAction(tr("Export &Report..."), this, &MainWindow::exportReport);
    m_act["report"]->setToolTip(tr("Write the findings of this tab — bookmarks and fields with their notes, search "
                                   "results, the selection — as an HTML page or a CSV file"));
    m_act["close"] = file->addAction(tr("&Close"), QKeySequence::Close, this, &MainWindow::closeFile);
    file->addSeparator();
    file->addAction(tr("&Quit"), QKeySequence::Quit, this, &QWidget::close);

    // Edit
    QMenu* edit = menuBar()->addMenu(tr("&Edit"));
    m_act["copy"] = edit->addAction(tr("&Copy"), QKeySequence::Copy, this, &MainWindow::copySelection);
    m_act["new-tab"] = edit->addAction(tr("Copy Selection to &New Tab"), QKeySequence(tr("Ctrl+Shift+N")), this,
                                       &MainWindow::selectionToNewTab);
    m_act["new-tab"]->setToolTip(tr("Open the selected bits (linear, rows or columns) as a new document  (Ctrl+Shift+N)"));
    m_act["delete-tab"] = edit->addAction(tr("&Delete Selection to New Tab"), QKeySequence(tr("Ctrl+Shift+Del")), this,
                                          &MainWindow::deleteSelectionToNewTab);
    m_act["delete-tab"]->setToolTip(tr("Open a new tab with the data without the selected bits, rows or columns "
                                       "(the file itself is not changed)  (Ctrl+Shift+Del)"));
    m_act["insert-tab"] = edit->addAction(tr("&Insert Tab..."));
    m_act["insert-tab"]->setShortcut(QKeySequence(tr("Ctrl+Alt+N")));
    m_act["insert-tab"]->setToolTip(tr("Insert the data of another tab before or after rows or columns of this one, "
                                       "or interleaved with its rows; the result opens in a new tab  (Ctrl+Alt+N)"));
    connect(m_act["insert-tab"], &QAction::triggered, this, &MainWindow::insertTab);
    QMenu* copyAs = createCopyMenu(edit);
    copyAs->setTitle(tr("Copy &As"));
    edit->addMenu(copyAs);
    edit->addSeparator();
    m_act["undo"] = edit->addAction(tr("&Undo Edit"), QKeySequence::Undo, this, &MainWindow::editUndo);
    m_act["redo"] = edit->addAction(tr("&Redo Edit"), QKeySequence::Redo, this, &MainWindow::editRedo);
    QMenu* bits = edit->addMenu(tr("Edit &Bits"));
    bits->setToolTipsVisible(true);
    m_act["edit-invert"] = bits->addAction(tr("&Invert Selected Bits"), QKeySequence(tr("Ctrl+Alt+I")), this, &MainWindow::editInvert);
    m_act["edit-zero"] = bits->addAction(tr("Set Selected Bits to &0"), QKeySequence(tr("Ctrl+Alt+0")), this, [this] { editSet(false); });
    m_act["edit-one"] = bits->addAction(tr("Set Selected Bits to &1"), QKeySequence(tr("Ctrl+Alt+1")), this, [this] { editSet(true); });
    bits->addSeparator();
    m_act["edit-write"] = bits->addAction(tr("&Write Bits..."), QKeySequence(tr("Ctrl+Alt+W")), this, [this] { editWrite(false); });
    m_act["edit-insert"] = bits->addAction(tr("I&nsert Bits..."), QKeySequence(Qt::Key_Insert), this, [this] { editWrite(true); });
    m_act["edit-delete"] = bits->addAction(tr("&Delete Selected Bits"), QKeySequence(QKeySequence::Delete), this, &MainWindow::editDelete);
    for (const char* name : {"edit-invert", "edit-zero", "edit-one", "edit-write", "edit-insert", "edit-delete"}) {
        m_act[name]->setToolTip(tr("Changes a copy of the data: the first edit of a tab opens an edited copy in a new tab, "
                                   "and the file itself is never changed. Save it with File > Save Data As."));
    }
    // Insert and Delete only when the data has the focus (panels and tables use them too).
    for (const char* name : {"edit-insert", "edit-delete"}) {
        m_act[name]->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        m_view->addAction(m_act[name]);
    }
    edit->addSeparator();
    auto* modes = new QActionGroup(this);
    m_act["select"] = edit->addAction(tr("&Select Tool"), QKeySequence(tr("V")), this,
                                      [this] { m_view->setInteraction(BitView::Interaction::Select); });
    m_act["hand"] = edit->addAction(tr("&Hand Tool (drag to move)"), QKeySequence(tr("H")), this,
                                    [this] { m_view->setInteraction(BitView::Interaction::Hand); });
    m_act["zoom-tool"] = edit->addAction(tr("&Zoom Tool (drag an area to zoom into it)"), QKeySequence(tr("Z")), this,
                                         [this] { m_view->setInteraction(BitView::Interaction::Zoom); });
    for (const char* name : {"select", "hand", "zoom-tool"}) {
        m_act[name]->setCheckable(true);
        modes->addAction(m_act[name]);
    }
    m_act["zoom-tool"]->setToolTip(tr("Zoom tool  (Z)\nDrag an area to zoom into it, click to zoom in there, "
                                      "Alt+click or right-click to zoom out.\nCtrl+wheel zooms at the mouse with any tool."));
    // Selection modes
    QMenu* selMenu = edit->addMenu(tr("Selection &Mode"));
    auto* selModes = new QActionGroup(this);
    using Tool = BitView::SelectTool;
    const std::tuple<const char*, Tool, QString, QString> selItems[] = {
        {"sel-linear", Tool::Stream, tr("&Stream Select"), tr("Stream select: bits from a start to an end  (1)")},
        {"sel-rows", Tool::Rows, tr("&Row Select"), tr("Row select: whole rows  (2)")},
        {"sel-columns", Tool::Columns, tr("&Column Select"),
         tr("Column select: the same bits in every row  (3)\nAlso: drag across the ruler")},
        {"sel-box", Tool::Box, tr("&Box Select"), tr("Box select: the same bits in a range of rows  (4)\nAlso: Alt+drag")},
    };
    int key = 1;
    for (const auto& [name, tool, label, tip] : selItems) {
        QAction* a = selMenu->addAction(label, QKeySequence(QString::number(key++)), this, [this, tool = tool] {
            m_view->setSelectTool(tool);
            // Choosing how to select means selecting: leave the Hand or Zoom tool.
            m_view->setInteraction(BitView::Interaction::Select);
            m_act.at("select")->setChecked(true);
            if (m_selectionDock) {
                m_selectionDock->show();
            }
        });
        a->setCheckable(true);
        a->setToolTip(tip);
        a->setChecked(tool == Tool::Stream);
        selModes->addAction(a);
        m_act[name] = a;
    }
    connect(m_view, &BitView::selectionModeChanged, this, [this] {
        static const char* names[] = {"sel-linear", "sel-rows", "sel-columns", "sel-box"};
        m_act[names[static_cast<int>(m_view->selectTool())]]->setChecked(true);
        if (m_selectionPanel) {
            m_selectionPanel->refresh();
        }
    });
    m_act["sel-range"] = edit->addAction(tr("Edit Selection &Limits"), QKeySequence(tr("Ctrl+L")), this, [this] {
        m_selectionDock->show();
        m_selectionDock->raise();
        m_selectionPanel->focusFirst();
    });
    m_act["sel-range"]->setToolTip(tr("Type the start, end and length of the selection in the Selection panel  (Ctrl+L)"));
    m_act["clear-selection"] = edit->addAction(tr("C&lear Selection"), QKeySequence(Qt::Key_Escape), this,
                                               [this] { m_view->clearSelection(); });
    m_act["clear-selection"]->setToolTip(tr("Clear the selection, including the ones kept with Ctrl  (Esc)"));
    m_act["select"]->setChecked(true);
    m_act["select"]->setToolTip(tr("Select tool: drag to select bits  (V)"));
    m_act["hand"]->setToolTip(tr("Hand tool: drag to move the view  (H)\nTip: hold Space or drag with the middle button "
                                 "to move the view with any tool"));
    m_act["goto"] = edit->addAction(tr("&Go to Offset..."), QKeySequence(tr("Ctrl+G")), this, &MainWindow::goToDialog);
    edit->addSeparator();
    m_act["bookmark"] = edit->addAction(tr("Add &Bookmark"), QKeySequence(tr("Ctrl+B")), this, &MainWindow::addBookmark);
    m_act["field"] = edit->addAction(tr("Add &Field from Selection"), QKeySequence(tr("Ctrl+D")), this,
                    &MainWindow::addFieldFromSelection);
    edit->addAction(tr("&Next Bookmark"), QKeySequence(Qt::Key_F2), this, [this] { jumpToBookmark(1); });
    edit->addAction(tr("&Previous Bookmark"), QKeySequence(Qt::SHIFT | Qt::Key_F2), this,
                    [this] { jumpToBookmark(-1); });

    // Search
    QMenu* search = menuBar()->addMenu(tr("&Search"));
    m_act["search"] = search->addAction(tr("Find &Pattern..."), QKeySequence::Find, this, &MainWindow::findPattern);
    m_act["strings"] = search->addAction(tr("Find &Strings (ASCII / BCD)..."), QKeySequence(tr("Ctrl+Shift+F")), this,
                      &MainWindow::findStrings);
    m_act["floats"] = search->addAction(tr("Find &Floating-Point Numbers..."), QKeySequence(tr("Ctrl+Shift+G")), this,
                                        &MainWindow::findFloats);
    m_act["floats"]->setToolTip(tr("Find runs of consecutive float / double numbers inside a value range"));
    m_act["diff"] = search->addAction(tr("&Compare with Tab..."), QKeySequence(tr("Ctrl+Shift+D")), this,
                                      &MainWindow::compareWithTab);
    m_act["side-by-side"] = search->addAction(tr("Compare &Side by Side..."), QKeySequence(tr("Ctrl+Alt+D")), this,
                                              &MainWindow::compareSideBySide);
    m_act["next-diff"] = search->addAction(tr("Next &Difference"), QKeySequence(Qt::Key_F8), this, [this] { m_compare->nextDifference(); });
    m_act["previous-diff"] = search->addAction(tr("Previous Di&fference"), QKeySequence(Qt::SHIFT | Qt::Key_F8), this,
                                               [this] { m_compare->previousDifference(); });
    m_act["close-compare"] = search->addAction(tr("C&lose Side-by-Side Compare"), this, &MainWindow::closeCompare);
    for (const char* name : {"next-diff", "previous-diff", "close-compare"}) {
        m_act[name]->setEnabled(false);
    }
    m_act["diff"]->setToolTip(tr("Find the bits that differ from another open tab; F3 jumps to the next difference"));
    search->addSeparator();
    m_act["next"] = search->addAction(tr("&Next Result"), QKeySequence(Qt::Key_F3), this, [this] { jumpToResult(1); });
    m_act["previous"] = search->addAction(tr("P&revious Result"), QKeySequence(Qt::SHIFT | Qt::Key_F3), this,
                      [this] { jumpToResult(-1); });
    search->addSeparator();
    search->addAction(tr("&Cancel Search"), this, &MainWindow::cancelJob);

    // Frames
    // Fields: everything about fields (named bit ranges in every row)
    QMenu* frames = menuBar()->addMenu(tr("Fi&elds"));
    frames->addAction(m_act.at("field"));
    m_act.at("field")->setToolTip(tr("One field per selection (Ctrl adds selections): select columns by dragging across "
                                     "the ruler  (Ctrl+D)"));
    frames->addAction(tr("Show Fields &Panel"), this, [this] {
        m_fieldDock->show();
        m_fieldDock->raise();
    });
    frames->addSeparator();
    frames->addAction(tr("&Extract Field from Frames..."), this, [this] { runToolById("frames.extract"); });
    m_act["sort"] = frames->addAction(tr("&Sort Frames by Fields..."), QKeySequence(tr("Ctrl+Shift+S")), this, &MainWindow::sortFrames);
    m_act["unsort"] = frames->addAction(tr("Show &File Order"), QKeySequence(tr("Ctrl+Shift+U")), this, &MainWindow::showFileOrder);
    frames->addAction(tr("&CRC Check of a Field..."), this, [this] { runToolById("ecc.crc_check"); });
    frames->addAction(tr("CRC &Finder (Data and CRC Fields)..."), this, [this] { runToolById("ecc.crc_find"); });
    frames->addSeparator();
    m_act["lengths-from-field"] = frames->addAction(tr("Set Packet &Lengths from Field..."), this, &MainWindow::lengthsFromField);
    m_act["lengths-from-field"]->setToolTip(tr("Read each row's packet length from a field (e.g. IPv4 total length, a GSE "
                                               "length): the rows become packets padded to the row width"));
    frames->addAction(tr("Clear Packet Lengths"), this, &MainWindow::clearLengths);
    frames->addSeparator();
    m_act["recognise"] = frames->addAction(tr("&Recognise Format..."), QKeySequence(tr("Ctrl+Alt+K")), this, &MainWindow::recogniseFormat);
    m_act["recognise"]->setToolTip(tr("Compare the data with the built-in format signatures and the ones you saved"));
    frames->addAction(tr("Save Layout as Format &Signature..."), this, &MainWindow::saveFormatSignature);
    frames->addAction(tr("&Manage Format Signatures..."), this, &MainWindow::manageFormatSignatures);
    frames->addSeparator();
    m_act["colstats"] = frames->addAction(tr("Column &Statistics..."), QKeySequence(tr("Ctrl+Shift+T")), this,
                                          &MainWindow::columnStatistics);
    m_act["colstats"]->setToolTip(tr("Find constant, counter and random fields: statistics of every bit position in "
                                     "the rows, shown as a colour strip under the ruler  (Ctrl+Shift+T)"));
    frames->addAction(tr("&Hide Column Statistics"), this, [this] { m_view->setColumnStats(nullptr); });
    frames->addAction(tr("Structure &Template..."), this, [this] {
        m_templateDock->show();
        m_templateDock->raise();
    })->setToolTip(tr("Describe the frame layout in a small template language and decode every row into a table"));
    frames->setToolTipsVisible(true);

    // Row tools shown in Tools > Frames (see buildToolsMenu); actions of the window so their shortcuts work.
    m_act["filter"] = new QAction(lineIcon("filter"), tr("&Filter Rows..."), this);
    m_act["filter"]->setShortcut(QKeySequence(tr("Ctrl+Shift+K")));
    m_act["filter"]->setToolTip(tr("Filter rows: select bits inside a row, then keep the rows whose bits at that "
                                   "position equal (or differ from) the selection, with some bit errors allowed  "
                                   "(Ctrl+Shift+K)"));
    connect(m_act["filter"], &QAction::triggered, this, &MainWindow::filterRows);
    m_act["sort-rows"] = new QAction(lineIcon("sort"), tr("&Sort Rows..."), this);
    m_act["sort-rows"]->setShortcut(QKeySequence(tr("Ctrl+Alt+S")));
    m_act["sort-rows"]->setToolTip(tr("Sort rows by the selected columns (up to 3, Ctrl adds selections); each "
                                      "with its MSB on the left or right  (Ctrl+Alt+S)"));
    connect(m_act["sort-rows"], &QAction::triggered, this, &MainWindow::sortRowsBySelection);
    addAction(m_act["filter"]);
    addAction(m_act["sort-rows"]);


    // Tools
    m_toolsMenu = menuBar()->addMenu(tr("&Tools"));
    buildToolsMenu();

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
    offsets->addSeparator();
    QAction* fromOne = offsets->addAction(tr("Count from &1 (rows, bits, columns)"));
    fromOne->setCheckable(true);
    fromOne->setChecked(indexBase() == 1);
    fromOne->setToolTip(tr("Number rows, bits and columns from 1 (off: from 0). Hex byte addresses always start at 0x0."));
    connect(fromOne, &QAction::toggled, this, [this](bool on) {
        setIndexBase(on ? 1 : 0);
        m_view->refreshAll();
        m_fieldPanel->setFields(m_fieldPanel->fields());
        m_selectionPanel->refresh();
        updateStatus();
        updateInspector();
        updatePacketPanel();
    });

    QAction* bytes = view->addAction(tr("Show &Byte Boundaries When Zoomed In"));
    bytes->setCheckable(true);
    bytes->setChecked(QSettings().value("view/byteBoundaries", true).toBool());
    bytes->setToolTip(tr("Image view: lines where every byte of the file starts, from 6-pixel zoom on"));
    m_view->setByteBoundaries(bytes->isChecked() ? 6 : 0);
    connect(bytes, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue("view/byteBoundaries", on);
        m_view->setByteBoundaries(on ? 6 : 0);
    });
    QAction* lengths = view->addAction(tr("Show &Packet Lengths"));
    lengths->setCheckable(true);
    lengths->setChecked(QSettings().value("view/packetLengths", true).toBool());
    lengths->setToolTip(tr("When the rows are packets of different lengths (from tools such as IP search, HDLC or "
                           "BBFrame Extract): a Length column, and the padding after each packet shaded"));
    connect(lengths, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue("view/packetLengths", on);
        updateLengthDisplay();
    });
    QMenu* lengthFormat = view->addMenu(tr("Packet Length &Format"));
    auto* lengthGroup = new QActionGroup(this);
    const std::pair<QString, BitView::LengthFormat> lengthFormats[] = {
        {tr("Bytes, decimal"), BitView::LengthFormat::BytesDecimal},
        {tr("Bytes, hex"), BitView::LengthFormat::BytesHex},
        {tr("Bytes, binary"), BitView::LengthFormat::BytesBinary},
        {tr("Bits, decimal"), BitView::LengthFormat::BitsDecimal}};
    const int savedFormat = QSettings().value("view/packetLengthFormat", 0).toInt();
    for (const auto& [label, format] : lengthFormats) {
        QAction* a = lengthFormat->addAction(label);
        a->setCheckable(true);
        a->setChecked(static_cast<int>(format) == savedFormat);
        lengthGroup->addAction(a);
        connect(a, &QAction::triggered, this, [this, format = format] {
            QSettings().setValue("view/packetLengthFormat", static_cast<int>(format));
            m_view->setLengthFormat(format);
        });
    }
    m_view->setLengthFormat(static_cast<BitView::LengthFormat>(std::clamp(savedFormat, 0, 3)));
    QAction* grid = view->addAction(tr("Show Bit &Grid When Zoomed In"));
    grid->setCheckable(true);
    grid->setChecked(QSettings().value("view/bitGrid", true).toBool());
    grid->setToolTip(tr("Image view: thin lines between the bits and the rows, from 8-pixel zoom on"));
    m_view->setBitGrid(grid->isChecked() ? 8 : 0);
    connect(grid, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue("view/bitGrid", on);
        m_view->setBitGrid(on ? 8 : 0);
    });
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
    m_act["zoom-in"] = view->addAction(tr("Zoom &In"), QKeySequence::ZoomIn, this, [this] { m_view->zoom(1); });
    m_act["zoom-out"] = view->addAction(tr("Zoom &Out"), QKeySequence::ZoomOut, this, [this] { m_view->zoom(-1); });

    view->addSeparator();
    QMenu* theme = view->addMenu(tr("&Theme"));
    auto* themeGroup = new QActionGroup(this);
    const std::pair<ThemeMode, QString> themes[] = {
        {ThemeMode::System, tr("&System")}, {ThemeMode::Light, tr("&Light")}, {ThemeMode::Dark, tr("&Dark")}};
    for (const auto& [mode, label] : themes) {
        QAction* a = theme->addAction(label);
        a->setCheckable(true);
        a->setChecked(mode == currentThemeMode());
        themeGroup->addAction(a);
        connect(a, &QAction::triggered, this, [this, mode = mode] {
            applyTheme(mode);
            QSettings().setValue("view/theme", static_cast<int>(mode));
            m_view->viewport()->update();
            update();
        });
    }

    // Help
    QMenu* help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("&About BitDigger"), this, &MainWindow::about);

    for (auto& [name, action] : m_act) {
        action->setIcon(lineIcon(name == "sort-rows" ? QStringLiteral("sort") : QString(name)));
    }
    m_lsbFirstAction->setIcon(lineIcon("lsb"));
    m_invertAction->setIcon(lineIcon("invert"));
}

void MainWindow::createToolBar() {
    // Main actions as icons; tooltips show the shortcut.
    QToolBar* main = addToolBar(tr("Main"));
    main->setObjectName("mainToolBar");
    main->setMovable(false);
    main->setIconSize(QSize(20, 20));
    auto add = [&](const char* name) {
        QAction* a = m_act.at(name);
        QString tip = a->text().remove('&').remove(QStringLiteral("..."));
        if (!a->shortcut().isEmpty()) {
            tip += QStringLiteral("  (%1)").arg(a->shortcut().toString(QKeySequence::NativeText));
        }
        a->setToolTip(tip);
        main->addAction(a);
    };
    add("open");
    add("save");
    main->addSeparator();
    main->addAction(m_act.at("select"));
    main->addAction(m_act.at("hand"));
    main->addAction(m_act.at("zoom-tool"));
    main->addSeparator();
    main->addAction(m_act.at("sel-linear"));
    main->addAction(m_act.at("sel-rows"));
    main->addAction(m_act.at("sel-columns"));
    main->addAction(m_act.at("sel-box"));
    add("sel-range");
    add("clear-selection");
    main->addSeparator();
    // Copy with a dropdown of formats
    auto* copyButton = new QToolButton(main);
    copyButton->setDefaultAction(m_act.at("copy"));
    copyButton->setMenu(createCopyMenu(copyButton));
    copyButton->setPopupMode(QToolButton::MenuButtonPopup);
    copyButton->setToolTip(tr("Copy the selection as shown  (%1)\nArrow: copy as binary, hex, C array, Base64, "
                              "offset or image")
                               .arg(QKeySequence(QKeySequence::Copy).toString(QKeySequence::NativeText)));
    main->addWidget(copyButton);
    add("goto");
    add("search");
    add("strings");
    add("previous");
    add("next");
    main->addSeparator();
    add("bookmark");
    add("field");
    main->addAction(m_act.at("sort-rows")); // by the selected columns
    main->addAction(m_act.at("filter"));
    add("unsort");
    m_mainToolBar = main;
    buildToolsMenu(); // now that the toolbar exists, the Python console button can go on it
    addToolBarBreak();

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
    tb->addWidget(new QLabel(tr(" Columns: "), tb));
    m_rowSpin = new ExprSpinBox(tb);
    m_rowSpin->setRange(1, kMaxRowBits);
    m_rowSpin->setSuffix(tr(" bits"));
    m_rowSpin->setToolTip(tr("Columns: the number of bits in each row (frame width) — any value. "
                             "Ctrl+[ / Ctrl+] to adjust. Arithmetic works, e.g. 188*8 or (8+10)*2."));
    m_rowSpin->setKeyboardTracking(false);
    tb->addWidget(m_rowSpin);
    m_rowUnitsLabel = new QLabel(tb);
    m_rowUnitsLabel->setMinimumWidth(110);
    tb->addWidget(m_rowUnitsLabel);
    connect(m_rowSpin, &QSpinBox::valueChanged, this, &MainWindow::onRowBitsChanged);

    tb->addSeparator();
    m_groupSpin = new ExprSpinBox(tb);
    m_groupSpin->setRange(0, kMaxRowBits);
    m_groupSpin->setSpecialValueText(tr("none"));
    m_groupSpin->setSuffix(tr(" bits"));
    m_groupSpin->setToolTip(tr("Insert a space every N bits"));
    m_groupSpin->setKeyboardTracking(false);
    m_groupTool = tb->addWidget(labeled(tr("Group:"), m_groupSpin, tb));
    connect(m_groupSpin, &QSpinBox::valueChanged, this, &MainWindow::onGroupBitsChanged);

    // Image format controls
    m_pixelBitsSpin = new ExprSpinBox(tb);
    m_pixelBitsSpin->setRange(1, static_cast<int>(kMaxPixelBits));
    m_pixelBitsSpin->setSuffix(tr(" bits"));
    m_pixelBitsSpin->setToolTip(tr("Bits per pixel. With N > 1 the gray level is proportional to the N-bit value "
                                   "(0 = black, all ones = white)."));
    m_imageTools << tb->addWidget(labeled(tr("Per pixel:"), m_pixelBitsSpin, tb));
    connect(m_pixelBitsSpin, &QSpinBox::valueChanged, this, [this](int bits) {
        m_view->setPixelBits(static_cast<unsigned>(bits));
        syncSpinBoxes();
    });

    m_pixelSizeSpin = new ExprSpinBox(tb);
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
    m_shiftSpin = new ExprSpinBox(tb);
    m_shiftSpin->setRange(0, 63);
    m_shiftSpin->setSuffix(tr(" bits"));
    m_shiftSpin->setToolTip(tr("Skip the first N bits so rows start at a different bit (frame alignment)"));
    m_shiftSpin->setKeyboardTracking(false);
    tb->addWidget(m_shiftSpin);
    connect(m_shiftSpin, &QSpinBox::valueChanged, this, &MainWindow::onShiftChanged);

    tb->addSeparator();
    m_lsbFirstAction->setIconText(tr("LSB first"));
    m_invertAction->setIconText(tr("Invert"));
    tb->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    tb->setIconSize(QSize(16, 16));
    tb->addAction(m_lsbFirstAction);
    tb->addAction(m_invertAction);
}

void MainWindow::createDocks() {
    m_selectionPanel = new SelectionPanel(m_view, this);
    m_selectionDock = new QDockWidget(tr("Selection"), this);
    m_selectionDock->setObjectName("selectionDock");
    m_selectionDock->setWidget(m_selectionPanel);
    addDockWidget(Qt::RightDockWidgetArea, m_selectionDock);
    connect(m_view, &BitView::cursorChanged, m_selectionPanel, &SelectionPanel::refresh);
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

    m_fieldPanel = new FieldPanel(this);
    m_fieldDock = new QDockWidget(tr("Fields"), this);
    m_fieldDock->setObjectName("fieldDock");
    m_fieldDock->setWidget(m_fieldPanel);
    addDockWidget(Qt::RightDockWidgetArea, m_fieldDock);
    m_packetPanel = new PacketPanel(this);
    m_packetDock = new QDockWidget(tr("Packet"), this);
    m_packetDock->setObjectName("packetDock");
    m_packetDock->setWidget(m_packetPanel);
    addDockWidget(Qt::RightDockWidgetArea, m_packetDock);
    // The right-hand panels share one area as tabs (each gets the full height): Selection, Inspector, Fields,
    // Bookmarks, Packet (and AI Chat, MainWindowAgent.cpp).
    tabifyDockWidget(m_selectionDock, m_inspectorDock);
    tabifyDockWidget(m_inspectorDock, m_fieldDock);
    tabifyDockWidget(m_fieldDock, m_bookmarkDock);
    tabifyDockWidget(m_bookmarkDock, m_packetDock);
    m_notesPanel = new NotesPanel(this);
    m_notesDock = new QDockWidget(tr("Notes"), this);
    m_notesDock->setObjectName("notesDock");
    m_notesDock->setWidget(m_notesPanel);
    addDockWidget(Qt::RightDockWidgetArea, m_notesDock);
    tabifyDockWidget(m_selectionDock, m_notesDock); // joins the tab group (anchored on Selection) at the end
    connect(m_notesPanel, &NotesPanel::fileNotesChanged, this, [this](const QStringList& notes) {
        if (m_current < 0) return;
        m_docs[static_cast<std::size_t>(m_current)]->notes = notes;
        saveProject();
    });
    m_fieldDock->raise();
    connect(m_packetPanel, &PacketPanel::selectBits, this, [this](BitPos start, std::uint64_t bits) {
        m_view->setSelectionMode(SelectionMode::Linear);
        m_view->selectRange(start, bits);
    });
    connect(m_packetPanel, &PacketPanel::settingsChanged, this, &MainWindow::updatePacketPanel);
    connect(m_packetDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (visible) {
            updatePacketPanel();
        }
    });
    connect(m_fieldPanel, &FieldPanel::fieldsChanged, this, [this] {
        updateFieldMarks();
        if (!m_restoringProject) {
            saveProject();
        }
    });
    connect(m_fieldPanel, &FieldPanel::selectionChanged, this, &MainWindow::updateFieldMarks);
    connect(m_fieldPanel, &FieldPanel::addFromSelectionRequested, this, &MainWindow::addFieldFromSelection);
    connect(m_fieldPanel, &FieldPanel::sortRequested, this, &MainWindow::sortFrames);
    connect(m_view, &BitView::fieldCreated, this, [this](std::uint64_t offset, std::uint64_t length) { addField(offset, length); });
    connect(m_view, &BitView::fieldResized, this, [this](int i, std::uint64_t offset, std::uint64_t length) {
        m_fieldPanel->updateField(i, offset, length);
    });
    connect(m_view, &BitView::fieldClicked, this, [this](int i) {
        m_fieldDock->show();
        m_fieldPanel->selectField(i);
    });
    connect(m_view, &BitView::contextMenuRequested, this, &MainWindow::showContextMenu);
    connect(m_view, &BitView::cursorChanged, this, &MainWindow::updateFieldValues);
    connect(m_view, &BitView::cursorChanged, this, &MainWindow::updatePacketPanel);
    connect(m_view, &BitView::rowOrderChanged, this, [this] {
        syncSpinBoxes(); // a sort with unique keys shows fewer rows
        const bool sorted = m_view->rowOrder() != nullptr;
        m_sortStatus->setVisible(sorted);
        m_unsortButton->setVisible(sorted);
    });

    m_results = new ResultsPanel(this);
    m_resultsDock = new QDockWidget(tr("Results"), this);
    m_resultsDock->setObjectName("resultsDock");
    m_resultsDock->setWidget(m_results);
    addDockWidget(Qt::BottomDockWidgetArea, m_resultsDock);
    m_resultsDock->hide();

    m_console = new ConsolePanel(this);
    m_consoleDock = new QDockWidget(tr("Python Console"), this);
    m_consoleDock->setObjectName("consoleDock");
    m_consoleDock->setWidget(m_console);
    addDockWidget(Qt::BottomDockWidgetArea, m_consoleDock);
    tabifyDockWidget(m_resultsDock, m_consoleDock);
    m_consoleDock->hide();

    m_entropyPanel = new EntropyPanel(this);
    m_entropyDock = new QDockWidget(tr("Entropy"), this);
    m_entropyDock->setObjectName("entropyDock");
    m_entropyDock->setWidget(m_entropyPanel);
    addDockWidget(Qt::BottomDockWidgetArea, m_entropyDock);
    tabifyDockWidget(m_resultsDock, m_entropyDock);
    m_entropyDock->hide();
    connect(m_entropyDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (visible) {
            updateEntropy();
        }
    });
    connect(m_entropyPanel, &EntropyPanel::jumpTo, this, [this](BitPos pos) { m_view->goTo(pos); });

    createAgentPanel();

    m_voicePanel = new VoicePanel(this);
    m_voiceDock = new QDockWidget(tr("Voice Player"), this);
    m_voiceDock->setObjectName("voiceDock");
    m_voiceDock->setWidget(m_voicePanel);
    addDockWidget(Qt::BottomDockWidgetArea, m_voiceDock);
    tabifyDockWidget(m_resultsDock, m_voiceDock);
    m_voiceDock->hide();
    m_voicePanel->setRangeProvider([this](VoicePanel::Scope scope, std::shared_ptr<const BitSource>& source,
                                          std::vector<DiffRun>& ranges) {
        if (!m_source || m_source->bitSize() == 0) return false;
        source = m_source;
        const BitPos size = m_source->bitSize();
        const BitPos cursor = std::min(m_view->cursor(), size - 1);
        if (scope == VoicePanel::Scope::Selection) {
            ranges = selectedRanges();
            std::uint64_t bits = 0;
            for (const DiffRun& r : ranges) bits += r.length;
            if (m_view->hasUserSelection() && bits > m_view->viewUnitBits()) return true;
            statusBar()->showMessage(tr("Nothing selected: playing from the cursor"), 4000);
            scope = VoicePanel::Scope::FromCursor;
        }
        ranges = scope == VoicePanel::Scope::Whole ? std::vector<DiffRun>{{0, size}} : std::vector<DiffRun>{{cursor, size - cursor}};
        return true;
    });
    connect(m_voicePanel, &VoicePanel::message, this, [this](const QString& text) { statusBar()->showMessage(text, 4000); });
    connect(m_voicePanel, &VoicePanel::playbackAt, this, [this](bool on, BitPos bit, std::uint64_t bits) {
        m_playMarkOn = on;
        m_playBit = bit;
        m_playBits = bits;
        if (on && m_source && bit < m_source->bitSize()) { // keep the played bits on screen
            const std::uint64_t row = m_view->displayRowOf(bit);
            const std::uint64_t visible = std::max<std::uint64_t>(1, m_view->visibleRows());
            if (row < m_view->topRow() || row >= m_view->topRow() + visible) {
                m_view->scrollToRow(row > visible / 4 ? row - visible / 4 : 0);
            }
        }
        m_view->refreshMarks();
    });
    connect(m_view, &BitView::topRowChanged, this, &MainWindow::updateEntropyRange);

    m_templatePanel = new TemplatePanel(this);
    m_templateDock = new QDockWidget(tr("Structure Template"), this);
    m_templateDock->setObjectName("templateDock");
    m_templateDock->setWidget(m_templatePanel);
    addDockWidget(Qt::BottomDockWidgetArea, m_templateDock);
    tabifyDockWidget(m_resultsDock, m_templateDock);
    m_templateDock->hide();
    connect(m_templateDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (visible) {
            updateTemplatePanel();
        }
    });
    connect(m_templatePanel, &TemplatePanel::selectBits, this, [this](BitPos start, std::uint64_t bits) {
        m_view->setSelectionMode(SelectionMode::Linear);
        m_view->selectRange(start, bits);
    });
    connect(m_templatePanel, &TemplatePanel::addFields, this, [this](const QList<std::tuple<QString, quint64, quint64>>& fields) {
        for (const auto& [name, offset, length] : fields) {
            addField(offset, length, name);
        }
    });
    connect(m_view, &BitView::cursorChanged, this, [this] {
        if (m_templateDock->isVisible()) {
            m_templatePanel->showRowOf(m_view->cursor());
        }
    });
    m_view->setMarkProvider([this](BitPos from, BitPos to, std::vector<BitView::Mark>& out) {
        m_results->provideMarks(from, to, out, m_baseSource.get());
        m_compare->provideMarks(from, to, out);
        if (m_playMarkOn && m_playBit < to && m_playBit + m_playBits > from) {
            out.push_back({m_playBit, std::max<std::uint64_t>(1, m_playBits), QColor(40, 200, 90, 170), true});
        }
        if (const EditableSource* e = currentEditable(); e && e->revision() > 0) {
            const auto& runs = e->editedRanges();
            auto it = std::lower_bound(runs.begin(), runs.end(), from,
                                       [](const DiffRun& r, BitPos p) { return r.start + r.length <= p; });
            for (; it != runs.end() && it->start < to; ++it) {
                out.push_back({it->start, it->length, QColor(255, 150, 0), false});
            }
        }
    });
    connect(m_compare, &ComparePane::closeRequested, this, &MainWindow::closeCompare);
    // Packet lengths belong to one row width and shift: check again whenever those change.
    connect(m_view, &BitView::viewSettingsChanged, this, &MainWindow::updateLengthDisplay);
    connect(m_compare, &ComparePane::message, this, [this](const QString& text) { statusBar()->showMessage(text, 4000); });
    connect(m_results, &ResultsPanel::marksChanged, m_view, &BitView::refreshMarks);
    connect(m_results, &ResultsPanel::hitActivated, this, [this](BitPos pos, std::uint64_t bits) {
        // Results belong to the document that was searched: switch to it first.
        if (const ResultsTab* tab = m_results->currentTab(); tab && tab->resultSet()->base != m_baseSource) {
            for (std::size_t i = 0; i < m_docs.size(); ++i) {
                if (m_docs[i]->base == tab->resultSet()->base) {
                    m_docTabs->setCurrentIndex(static_cast<int>(i));
                }
            }
            if (tab->resultSet()->base != m_baseSource) {
                statusBar()->showMessage(tr("The document of these results is closed"), 3000);
                return;
            }
        }
        m_view->selectRange(pos, bits);
    });
    connect(m_results, &ResultsPanel::extractRowsRequested, this,
            [this](const std::shared_ptr<ResultSet>& set) { extractRows(set, true); });
    connect(m_results, &ResultsPanel::cancelRequested, this, [](const std::shared_ptr<ResultSet>& set) {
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
            menu->addAction(m_fieldDock->toggleViewAction());
            menu->addAction(m_packetDock->toggleViewAction());
            menu->addAction(m_notesDock->toggleViewAction());
            QAction* entropy = m_entropyDock->toggleViewAction();
            entropy->setText(tr("Entropy Graph"));
            entropy->setShortcut(QKeySequence(tr("Ctrl+Shift+E")));
            menu->addAction(entropy);
            QAction* tmpl = m_templateDock->toggleViewAction();
            tmpl->setShortcut(QKeySequence(tr("Ctrl+Shift+M")));
            menu->addAction(tmpl);
            menu->addAction(m_voiceDock->toggleViewAction());
            menu->addAction(m_agentDock->toggleViewAction());
            menu->addAction(m_chatDock->toggleViewAction());
            m_inspectorDock->toggleViewAction()->setIcon(lineIcon("inspector"));
            m_bookmarkDock->toggleViewAction()->setIcon(lineIcon("bookmark"));
            m_fieldDock->toggleViewAction()->setIcon(lineIcon("field"));
            m_inspectorDock->toggleViewAction()->setToolTip(tr("Inspector panel  (Ctrl+I)"));
            if (m_mainToolBar) {
                m_mainToolBar->addSeparator();
                m_mainToolBar->addAction(m_inspectorDock->toggleViewAction());
            }
            m_resultsDock->toggleViewAction()->setIcon(lineIcon("search"));
            QAction* results = m_resultsDock->toggleViewAction();
            results->setShortcut(QKeySequence(tr("Ctrl+R")));
            menu->addAction(results);
        }
    }
}

void MainWindow::createStatusBar() {
    m_statusCursor = new QLabel(this);
    m_statusPointer = new QLabel(this);
    m_statusPointer->setToolTip(tr("The row and column (bit in the row) under the mouse pointer"));
    m_statusSelection = new QLabel(this);
    m_statusValue = new QLabel(this);
    m_statusSize = new QLabel(this);
    m_statusValue->setTextInteractionFlags(Qt::TextSelectableByMouse);
    statusBar()->addWidget(m_statusCursor);
    statusBar()->addWidget(m_statusPointer);
    connect(m_view, &BitView::pointerMoved, this, [this](bool over, quint64 row, quint64 column, quint64 bit) {
        if (!over) {
            m_statusPointer->clear();
            return;
        }
        const QLocale loc;
        m_statusPointer->setText(tr("Pointer: row %1, column %2  (bit %3)")
                                     .arg(loc.toString(static_cast<qulonglong>(shownIndex(row))),
                                          loc.toString(static_cast<qulonglong>(shownIndex(column))),
                                          loc.toString(static_cast<qulonglong>(shownIndex(bit)))));
    });
    statusBar()->addWidget(m_statusSelection);
    statusBar()->addWidget(m_statusValue, 1);
    statusBar()->addPermanentWidget(m_statusSize);
    m_sortStatus = new QLabel(this);
    m_unsortButton = new QToolButton(this);
    m_unsortButton->setText(tr("Show file order"));
    m_unsortButton->setAutoRaise(true);
    statusBar()->addPermanentWidget(m_sortStatus);
    statusBar()->addPermanentWidget(m_unsortButton);
    m_sortStatus->hide();
    m_unsortButton->hide();
    connect(m_unsortButton, &QToolButton::clicked, this, &MainWindow::showFileOrder);
    m_jobProgress = new QProgressBar(this);
    m_jobProgress->setRange(0, 1000);
    m_jobProgress->setMaximumWidth(180);
    m_jobProgress->setFormat(tr("%p%"));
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
        fs.groupBits = std::clamp(s.value(key + "/groupBits", fs.groupBits).toInt(), 0, kMaxRowBits);
    }
    m_rowBits = std::clamp(s.value("view/rowBits", m_rowBits).toInt(), 1, kMaxRowBits);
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
    restoreState(s.value("window/state").toByteArray(), kLayoutVersion); // a layout saved by an older version is ignored
}

void MainWindow::saveSettings() const {
    QSettings s;
    for (const auto& [format, fs] : m_formatSettings) {
        const QString key = "format/" + settingsKey(format);
        s.setValue(key + "/groupBits", fs.groupBits);
    }
    s.setValue("recentFiles", m_recentFiles);
    s.setValue("view/rowBits", m_rowBits);
    s.setValue("view/offsetStyle", static_cast<int>(m_view->offsetStyle()));
    s.setValue("view/fontSize", m_view->font().pointSize());
    s.setValue("view/format", static_cast<int>(m_view->format()));
    s.setValue("image/pixelBits", static_cast<int>(m_view->pixelBits()));
    s.setValue("image/pixelSize", m_view->pixelSize());
    s.setValue("image/oneIsWhite", m_view->oneIsWhite());
    s.setValue("window/geometry", saveGeometry());
    s.setValue("window/state", saveState(kLayoutVersion));
    const BcdOptions& bcd = m_view->bcdOptions();
    s.setValue("bcd/code", static_cast<int>(bcd.code));
    s.setValue("bcd/swapNibbles", bcd.swapNibbles);
    s.setValue("bcd/fillerF", bcd.fillerF);
    s.setValue("bcd/signCD", bcd.signCD);
    s.setValue("bcd/custom", QString::fromStdString(bcd.custom));
}

void MainWindow::closeEvent(QCloseEvent* event) {
    QStringList edited;
    for (const auto& d : m_docs) {
        if (d->editable && d->editable->revision() != d->savedRevision) edited << d->title;
    }
    if (!edited.isEmpty() &&
        QMessageBox::question(this, tr("Unsaved Edits"),
                              tr("These tabs have edits that were not saved:\n\n%1\n\nQuit anyway?").arg(edited.join('\n')),
                              QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Discard) {
        event->ignore();
        return;
    }
    saveProject();
    storeCurrentDocument();
    saveSettings();
    event->accept();
}

// ---- view settings ------------------------------------------------------------------------------

void MainWindow::applyFormat(DisplayFormat format) {
    const FormatSettings& fs = m_formatSettings[format];
    m_view->setFormat(format);
    m_view->setRowBits(static_cast<std::uint64_t>(m_rowBits));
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
    // Total rows of the data at this width and shift (a sorted view may show fewer).
    const std::uint64_t rows = m_view->rowOrder() ? m_view->rowOrder()->rowCount() : m_view->geometry().rowCount();
    text += tr(",  %1 rows").arg(QLocale().toString(static_cast<qulonglong>(rows)));
    m_rowUnitsLabel->setText(text);
}

void MainWindow::onRowBitsChanged(int bits) {
    m_rowBits = bits;
    if (m_view->columnStats() && m_view->columnStats()->rowBits != static_cast<std::uint64_t>(bits)) {
        m_view->setColumnStats(nullptr); // the statistics belong to the old row width
    }
    m_view->setRowBits(static_cast<std::uint64_t>(bits));
    syncSpinBoxes();
    updateTemplatePanel();
}

void MainWindow::onGroupBitsChanged(int bits) {
    m_formatSettings[m_view->format()].groupBits = bits;
    m_view->setGroupBits(static_cast<std::uint64_t>(bits));
}

void MainWindow::onShiftChanged(int bits) {
    if (m_view->columnStats() && m_view->columnStats()->shift != static_cast<std::uint64_t>(bits)) {
        m_view->setColumnStats(nullptr);
    }
    m_view->setShift(static_cast<std::uint64_t>(bits));
    updateTemplatePanel();
    syncSpinBoxes(); // the row count depends on the shift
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
    const QString absolute = QFileInfo(path).absoluteFilePath();
    for (std::size_t i = 0; i < m_docs.size(); ++i) {
        if (m_docs[i]->filePath == absolute) {
            m_docTabs->setCurrentIndex(static_cast<int>(i)); // already open
            return true;
        }
    }
    std::string error;
    const std::filesystem::path fsPath(path.toStdU16String());
    std::shared_ptr<const BitSource> src = FileSource::open(fsPath, &error);
    if (!src) {
        QMessageBox::warning(this, tr("Open File"),
                             tr("Cannot open %1:\n%2").arg(QDir::toNativeSeparators(path), QString::fromStdString(error)));
        return false;
    }
    auto doc = std::make_unique<Document>();
    doc->title = QFileInfo(path).fileName();
    doc->filePath = absolute;
    doc->base = src;
    addDocument(std::move(doc));
    loadProject();
    addRecentFile(absolute);
    updateStatus();
    return true;
}

void MainWindow::closeFile() {
    if (m_current >= 0) {
        closeDocument(m_current);
    }
}

// ---- documents ----------------------------------------------------------------------------------

void MainWindow::storeCurrentDocument() {
    if (m_current < 0 || m_current >= static_cast<int>(m_docs.size())) {
        return;
    }
    Document& d = *m_docs[static_cast<std::size_t>(m_current)];
    d.bookmarks = m_bookmarks->bookmarks();
    d.fields = m_fieldPanel->fields();
    d.view = viewState();
}

int MainWindow::addDocument(std::unique_ptr<Document> doc) {
    saveProject();
    storeCurrentDocument();
    const QString tip = doc->filePath.isEmpty() ? doc->origin : QDir::toNativeSeparators(doc->filePath);
    const QString title = doc->title;
    doc->agentId = m_nextAgentId++;
    m_docs.push_back(std::move(doc));
    const int index = static_cast<int>(m_docs.size()) - 1;
    {
        const QSignalBlocker block(m_docTabs);
        m_docTabs->addTab(title);
        m_docTabs->setTabToolTip(index, tip);
    }
    m_docTabs->show();
    activateDocument(index);
    return index;
}

void MainWindow::activateDocument(int index) {
    m_current = index;
    m_view->setColumnStats(nullptr);
    {
        const QSignalBlocker block(m_docTabs);
        m_docTabs->setCurrentIndex(index);
    }
    Document& d = *m_docs[static_cast<std::size_t>(index)];
    m_baseSource = d.base;
    m_filePath = d.filePath;
    // Each document has its own bit order / inversion (restored from its view state below).
    m_transform = {};
    {
        const QSignalBlocker b1(m_lsbFirstAction), b2(m_invertAction);
        m_lsbFirstAction->setChecked(false);
        m_invertAction->setChecked(false);
    }
    m_source = m_baseSource;
    m_view->setSource(m_source);
    m_voicePanel->stop(); // its marks belong to the tab that was shown
    if (m_compare->active()) {
        if (d.base == m_compare->otherBase()) {
            closeCompare(); // a tab next to itself
        } else {
            m_compare->setPrimarySource(m_source, m_transform);
        }
    }
    m_restoringProject = true;
    m_bookmarks->setBookmarks(d.bookmarks);
    m_fieldPanel->setFields(d.fields);
    applyViewState(d.view);
    m_restoringProject = false;
    m_notesPanel->setFileNotes(d.notes, !d.filePath.isEmpty());
    updateMarks();
    updateFieldMarks();
    updateInspector();
    m_view->refreshMarks();
    setWindowTitle(tr("%1 — BitDigger").arg(d.title));
    updateStatus();
    updateEntropy();
    updatePacketPanel();
    updateTemplatePanel();
    syncSpinBoxes(); // the row count needs the document's data
    updateEditActions();
    updateLengthDisplay();
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_docTabs && event->type() == QEvent::MouseButtonRelease) {
        auto* e = static_cast<QMouseEvent*>(event);
        if (e->button() == Qt::MiddleButton) {
            const int index = m_docTabs->tabAt(e->position().toPoint());
            if (index >= 0) {
                closeDocument(index);
                return true;
            }
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::showTabMenu(int index, const QPoint& globalPos) {
    const int count = static_cast<int>(m_docs.size());
    QMenu menu(this);
    menu.addAction(tr("&Close"), this, [this, index] { closeDocument(index); });
    menu.addAction(tr("Close &Others"), this, [this, index] { closeTabs(index, [index](int i) { return i != index; }); })
        ->setEnabled(count > 1);
    menu.addAction(tr("Close Tabs to the &Right"), this, [this, index] { closeTabs(index, [index](int i) { return i > index; }); })
        ->setEnabled(index < count - 1);
    menu.addAction(tr("Close Tabs to the &Left"), this, [this, index] { closeTabs(index, [index](int i) { return i < index; }); })
        ->setEnabled(index > 0);
    menu.addSeparator();
    menu.addAction(tr("Close &All"), this, [this] { closeTabs(-1, [](int) { return true; }); });
    menu.exec(globalPos);
}

void MainWindow::closeTabs(int keep, const std::function<bool(int)>& close) {
    // Show the kept tab first when the current one is going away, so no other document is shown on the way.
    if (keep >= 0 && keep != m_current && close(m_current)) {
        m_docTabs->setCurrentIndex(keep);
    }
    for (int i = static_cast<int>(m_docs.size()) - 1; i >= 0; --i) { // from the end: indexes stay valid
        if (close(i)) {
            closeDocument(i);
        }
    }
}

void MainWindow::closeDocument(int index) {
    if (index < 0 || index >= static_cast<int>(m_docs.size())) {
        return;
    }
    if (!confirmDiscardEdits(index)) {
        return;
    }
    if (index == m_current) {
        saveProject();
    }
    if (m_compare->active() && (index == m_current || m_docs[static_cast<std::size_t>(index)]->base == m_compare->otherBase())) {
        closeCompare();
    }
    m_docs.erase(m_docs.begin() + index);
    {
        const QSignalBlocker block(m_docTabs);
        m_docTabs->removeTab(index);
    }
    if (m_docs.empty()) {
        m_current = -1;
        m_docTabs->hide();
        m_view->setSource(nullptr);
        m_source.reset();
        m_baseSource.reset();
        m_filePath.clear();
        m_restoringProject = true;
        m_bookmarks->clear();
        m_fieldPanel->setFields({});
        m_restoringProject = false;
        setWindowTitle(tr("BitDigger"));
        updateStatus();
        m_view->refreshMarks();
        return;
    }
    if (index == m_current) {
        m_current = -1; // nothing to store: the document is gone
        activateDocument(std::min(index, static_cast<int>(m_docs.size()) - 1));
    } else if (index < m_current) {
        --m_current;
    }
}

void MainWindow::addDerivedDocument(std::shared_ptr<const BitSource> bits, const QString& title,
                                    const QString& origin, const QJsonArray& recipe, std::shared_ptr<const PacketLengths> lengths) {
    // Start from the current view settings, but without bit order / inversion: the output is already as shown.
    QJsonObject view = viewState();
    view["lsbFirst"] = false;
    view["invert"] = false;
    view["cursor"] = QStringLiteral("0");
    view["shift"] = 0;
    auto doc = std::make_unique<Document>();
    doc->title = title;
    doc->origin = origin;
    doc->base = std::move(bits);
    doc->view = view;
    doc->recipe = recipe;
    doc->lengths = std::move(lengths);
    addDocument(std::move(doc));
}

const PacketLengths* MainWindow::currentLengths() const {
    if (m_current < 0 || m_current >= static_cast<int>(m_docs.size())) return nullptr;
    const auto& l = m_docs[static_cast<std::size_t>(m_current)]->lengths;
    return l && l->matches(m_view->geometry()) ? l.get() : nullptr;
}

void MainWindow::setCurrentLengths(std::shared_ptr<const PacketLengths> lengths) {
    if (m_current < 0) return;
    m_docs[static_cast<std::size_t>(m_current)]->lengths = std::move(lengths);
    updateLengthDisplay();
}

void MainWindow::updateLengthDisplay() {
    // Shown only while the rows are the packets (same width and shift as when the lengths were made).
    const bool show = QSettings().value("view/packetLengths", true).toBool();
    std::shared_ptr<const std::vector<std::uint64_t>> rows;
    if (show && m_current >= 0 && currentLengths()) {
        const auto& l = m_docs[static_cast<std::size_t>(m_current)]->lengths;
        rows = std::shared_ptr<const std::vector<std::uint64_t>>(l, &l->bits);
    }
    if (rows != m_shownLengths || m_view->hasRowLengths() != (rows != nullptr)) {
        m_shownLengths = rows;
        m_view->setRowLengths(rows);
    }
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

QMenu* MainWindow::createCopyMenu(QWidget* parent) {
    auto* menu = new QMenu(parent);
    const std::pair<CopyFormat, QString> items[] = {
        {CopyFormat::Displayed, tr("As Shown")},
        {CopyFormat::Binary, tr("Binary (0101...)")},
        {CopyFormat::Hex, tr("Hex Bytes")},
        {CopyFormat::CArray, tr("C Array")},
        {CopyFormat::Base64, tr("Base64")},
        {CopyFormat::Offset, tr("Cursor Offset")},
        {CopyFormat::ViewImage, tr("View as Image")},
    };
    for (const auto& [format, label] : items) {
        if (format == CopyFormat::Offset) {
            menu->addSeparator();
        }
        menu->addAction(label, this, [this, f = format] { copyAs(f); });
    }
    if (const auto it = m_act.find("new-tab"); it != m_act.end()) {
        menu->addSeparator();
        menu->addAction(it->second); // shared action, so Ctrl+Shift+N stays unambiguous
    }
    return menu;
}

void MainWindow::copyAs(CopyFormat format) {
    if (!m_source || m_source->bitSize() == 0) {
        return;
    }
    constexpr std::size_t kMaxChars = 64u << 20; // keep the clipboard reasonable
    if (format == CopyFormat::NewTab) {
        selectionToNewTab();
        return;
    }
    if (format == CopyFormat::Displayed) {
        copySelection();
        return;
    }
    // Rows / columns selections are gathered into one bit stream first.
    std::shared_ptr<const BitSource> from = m_source;
    BitPos s = m_view->selectionStart();
    std::uint64_t bits = m_view->selectionEnd() - s;
    if (m_view->selectionMode() != SelectionMode::Linear && format != CopyFormat::Offset && format != CopyFormat::ViewImage) {
        from = selectedBitsSource(std::uint64_t{kMaxChars} * 8);
        if (!from) {
            statusBar()->showMessage(tr("Selection too large to copy; use Copy to New Tab"), 4000);
            return;
        }
        s = 0;
        bits = from->bitSize();
    }
    bool truncated = false;
    std::string text;
    switch (format) {
    case CopyFormat::Displayed:
    case CopyFormat::NewTab:
        return;
    case CopyFormat::Binary:
        text = bitsAsBinary(*from, s, bits, kMaxChars, &truncated);
        break;
    case CopyFormat::Hex:
        text = bitsAsHex(*from, s, bits, kMaxChars, &truncated);
        break;
    case CopyFormat::CArray:
        text = bitsAsCArray(*from, s, bits, kMaxChars, &truncated);
        break;
    case CopyFormat::Base64:
        text = bitsAsBase64(*from, s, bits, kMaxChars, &truncated);
        break;
    case CopyFormat::Offset: {
        const BitPos c = m_view->cursor();
        QApplication::clipboard()->setText(QStringLiteral("0x") + QString::fromStdString(formatByteBitHex(c)));
        statusBar()->showMessage(tr("Copied offset 0x%1 (bit %2)").arg(QString::fromStdString(formatByteBitHex(c))).arg(c), 3000);
        return;
    }
    case CopyFormat::ViewImage:
        QApplication::clipboard()->setImage(m_view->grab().toImage());
        statusBar()->showMessage(tr("Copied the view as an image"), 3000);
        return;
    }
    QApplication::clipboard()->setText(QString::fromStdString(text));
    QString message = tr("Copied %L1 bits (%L2 characters)").arg(bits).arg(text.size());
    if (truncated) {
        message += tr(" — cut at 64 MB");
    }
    if (bits % 8 && format != CopyFormat::Binary) {
        message += tr("; the last byte is padded with zero bits");
    }
    statusBar()->showMessage(message, 5000);
}

std::shared_ptr<const BitSource> MainWindow::selectedBitsSource(std::uint64_t maxBits) const {
    const BitSelection sel = m_view->selection();
    const RowGeometry& g = m_view->geometry();
    if (selectedBits(sel, g, m_view->rowOrder().get()) > maxBits) {
        return nullptr;
    }
    BitWriter writer;
    forEachSegment(sel, g, m_view->rowOrder().get(), [&](BitPos pos, std::uint64_t bits) {
        while (bits > 0) {
            const auto n = static_cast<unsigned>(std::min<std::uint64_t>(bits, 64));
            writer.writeBits(readBits(*m_source, pos, n), n);
            pos += n;
            bits -= n;
        }
        return true;
    });
    return writer.finish("selection");
}

void MainWindow::selectionToNewTab() {
    if (!m_source || m_source->bitSize() == 0) {
        return;
    }
    std::vector<BitSelection> sels;
    for (const BitSelection& s : m_view->selections()) {
        if (m_view->extraSelectionCount() == 0 || m_view->isRealSelection(s)) sels.push_back(s);
    }
    const BitSelection sel = sels.back();
    const RowGeometry geometry = m_view->geometry();
    const std::shared_ptr<const FrameOrder> order = m_view->rowOrder();
    std::uint64_t total = 0;
    for (const BitSelection& s : sels) total += selectedBits(s, geometry, order.get());
    if (total == 0) {
        return;
    }
    const QString docTitle = m_current >= 0 ? m_docs[static_cast<std::size_t>(m_current)]->title : QString();
    QString what;
    switch (sel.mode) {
    case SelectionMode::Linear:
        what = tr("bits %L1–%L2").arg(shownIndex(sel.start)).arg(shownIndex(sel.end - 1));
        break;
    case SelectionMode::Rows:
        what = tr("rows %L1–%L2").arg(shownIndex(sel.firstRow)).arg(shownIndex(sel.lastRow));
        break;
    case SelectionMode::Columns:
        what = tr("rows %L1–%L2, bits %L3–%L4").arg(shownIndex(sel.firstRow)).arg(shownIndex(sel.lastRow)).arg(shownIndex(sel.column)).arg(shownIndex(sel.column + sel.columnBits - 1));
        break;
    }
    if (sels.size() > 1) {
        what = tr("%n selections", nullptr, static_cast<int>(sels.size()));
    }
    // A block of columns keeps its shape: its rows become rows of the new document. Several blocks over the
    // same rows are joined side by side, row by row.
    bool sameRows = true;
    std::uint64_t width = 0;
    for (const BitSelection& s : sels) {
        sameRows = sameRows && s.mode == SelectionMode::Columns && s.firstRow == sels.front().firstRow &&
                   s.lastRow == sels.front().lastRow;
        width += s.columnBits;
    }
    const std::uint64_t newRowBits = sameRows ? width : sel.mode == SelectionMode::Columns && sels.size() == 1 ? sel.columnBits
                                                                                                         : m_view->rowBits();

    auto output = std::make_shared<std::shared_ptr<const BitSource>>();
    auto control = std::make_shared<JobControl>();
    control->setTotal(total);
    auto task = std::make_shared<Task>();
    task->label = tr("Copying");
    task->control = control.get();
    task->owner = control;
    task->work = [source = m_source, sels, sameRows, geometry, order, control, output] {
        BitWriter writer;
        auto copy = [&](BitPos pos, std::uint64_t bits) {
            const std::uint64_t segment = bits;
            while (bits > 0) {
                const auto n = static_cast<unsigned>(std::min<std::uint64_t>(bits, 64));
                writer.writeBits(readBits(*source, pos, n), n);
                pos += n;
                bits -= n;
            }
            control->advance(segment);
            return !control->cancelled();
        };
        if (sameRows && sels.size() > 1) {
            // Column blocks over the same rows: for each row, the blocks in the order they were selected.
            for (std::uint64_t r = sels.front().firstRow; r <= sels.front().lastRow && !control->cancelled(); ++r) {
                const std::uint64_t frame = order ? order->frameAt(r) : r;
                for (const BitSelection& s : sels) {
                    const std::uint64_t bits = std::min<std::uint64_t>(s.columnBits, geometry.bitsInRow(frame) - std::min(s.column, geometry.bitsInRow(frame)));
                    copy(geometry.rowStart(frame) + s.column, bits);
                }
            }
        } else {
            for (const BitSelection& s : sels) {
                forEachSegment(s, geometry, order.get(), copy);
            }
        }
        JobResult r;
        r.cancelled = control->cancelled();
        if (!r.cancelled) {
            *output = writer.finish("selection");
        }
        return r;
    };
    // Packet lengths: whole rows keep theirs; one column block keeps the part of each packet inside it.
    std::shared_ptr<const PacketLengths> copiedLengths;
    if (const PacketLengths* lengths = currentLengths(); lengths && sels.size() == 1 && sel.mode != SelectionMode::Linear) {
        auto l = std::make_shared<PacketLengths>();
        l->rowBits = newRowBits;
        for (std::uint64_t r = sel.firstRow; r <= sel.lastRow; ++r) {
            const std::uint64_t frame = order ? order->frameAt(r) : r;
            if (geometry.bitsInRow(frame) == 0) break;
            const std::uint64_t len = lengths->at(frame);
            l->bits.push_back(sel.mode == SelectionMode::Rows
                                  ? len
                                  : std::min<std::uint64_t>(sel.columnBits, len > sel.column ? len - sel.column : 0));
        }
        copiedLengths = std::move(l);
    }
    task->done = [this, output, docTitle, what, newRowBits, copiedLengths](const JobResult& r, double) {
        if (!r.error.empty()) {
            QMessageBox::warning(this, tr("Copy to New Tab"), QString::fromStdString(r.error));
            return;
        }
        if (r.cancelled || !*output) {
            return;
        }
        addDerivedDocument(*output, tr("%1 of %2").arg(what, docTitle), tr("Copied %1 of %2").arg(what, docTitle), {},
                           copiedLengths);
        m_rowSpin->setValue(static_cast<int>(std::min<std::uint64_t>(newRowBits, kMaxRowBits)));
        statusBar()->showMessage(tr("Opened %1 in a new tab").arg(what), 4000);
    };
    runTask(task);
}

void MainWindow::exportReport() {
    if (!m_source || m_current < 0) {
        statusBar()->showMessage(tr("Open a file first"), 3000);
        return;
    }
    const Document& doc = *m_docs[static_cast<std::size_t>(m_current)];
    QSettings settings;
    const QString suggested = QDir(settings.value("report/folder", QDir::homePath()).toString())
                                  .filePath(QFileInfo(doc.title).completeBaseName() + QStringLiteral("-report.html"));
    QString filter;
    QString path = QFileDialog::getSaveFileName(this, tr("Export Report"), suggested,
                                                tr("HTML report (*.html);;CSV table (*.csv)"), &filter);
    if (path.isEmpty()) {
        return;
    }
    const bool csv = path.endsWith(QStringLiteral(".csv"), Qt::CaseInsensitive) || filter.contains(QStringLiteral("csv"));
    if (!csv && !path.endsWith(QStringLiteral(".html"), Qt::CaseInsensitive)) {
        path += QStringLiteral(".html");
    }
    settings.setValue("report/folder", QFileInfo(path).absolutePath());

    ReportData d;
    d.title = doc.title;
    d.filePath = doc.filePath;
    d.totalBits = m_source->bitSize();
    d.rowBits = m_view->rowBits();
    d.shift = m_view->shift();
    d.format = QString::fromLatin1(formatName(m_view->format()).data(), static_cast<qsizetype>(formatName(m_view->format()).size()));
    d.indexBase = indexBase();
    d.recipe = describeRecipe(doc.recipe);
    for (const Bookmark& b : m_bookmarks->bookmarks()) {
        d.bookmarks.push_back({b.name, b.start, b.length,
                               QString::fromStdString(bitsText(*m_source, b.start, b.length, 96)), b.note});
    }
    const RowGeometry& g = m_view->geometry();
    const std::uint64_t sampleRows = std::min<std::uint64_t>(8, g.rowCount());
    for (const Field& f : m_fieldPanel->fields()) {
        ReportData::FieldInfo info{f.name, f.offset, f.length,
                                   QString::fromLatin1(fieldTypeName(f.type).data(), static_cast<qsizetype>(fieldTypeName(f.type).size())),
                                   f.note, {}};
        for (std::uint64_t r = 0; r < sampleRows; ++r) {
            if (f.offset + f.length > g.bitsInRow(r)) break;
            info.values << QString::fromStdString(formatField(*m_source, g.rowStart(r) + f.offset, f.length, f.type,
                                                              m_view->bcdOptions(), 32));
        }
        d.fields.push_back(std::move(info));
    }
    for (const auto& set : m_results->resultSets()) {
        if (set->base != m_baseSource) continue; // results of this document only
        ReportData::Results r{set->title, set->description, set->store->size(), {}};
        for (std::uint64_t i = 0; i < set->store->size() && i < 50; ++i) {
            const Hit h = set->store->at(i);
            r.hits.emplace_back(h.pos, set->text(h, 80));
        }
        d.results.push_back(std::move(r));
    }
    if (m_view->isRealSelection(m_view->selection())) {
        QString text = selectionDescription();
        text.remove(QRegularExpression(QStringLiteral("<[^>]*>")));
        d.selection = text;
        const BitSelection sel = m_view->selection();
        if (sel.mode == SelectionMode::Linear) {
            d.selectionValue = QString::fromStdString(bitsText(*m_source, sel.start, sel.end - sel.start, 512));
        }
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, tr("Export Report"), tr("Cannot write %1: %2").arg(path, file.errorString()));
        return;
    }
    file.write((csv ? reportCsv(d) : reportHtml(d)).toUtf8());
    statusBar()->showMessage(tr("Report written to %1").arg(path), 6000);
}

void MainWindow::deleteSelectionToNewTab() {
    if (!m_source || m_source->bitSize() == 0) {
        return;
    }
    std::vector<BitSelection> sels;
    for (const BitSelection& s : m_view->selections()) {
        if (m_view->extraSelectionCount() == 0 || m_view->isRealSelection(s)) sels.push_back(s);
    }
    BitSelection sel = sels.back();
    const RowGeometry geometry = m_view->geometry();
    const std::shared_ptr<const FrameOrder> order = m_view->rowOrder();
    if (sels.size() == 1 && sel.mode == SelectionMode::Linear && sel.end - sel.start <= m_view->viewUnitBits() &&
        QMessageBox::question(this, tr("Delete Selection"),
                              tr("Only the bits under the cursor are selected. Delete them?")) != QMessageBox::Yes) {
        return;
    }
    const QString docTitle = m_current >= 0 ? m_docs[static_cast<std::size_t>(m_current)]->title : QString();
    QString what;
    bool narrower = false;
    switch (sel.mode) {
    case SelectionMode::Linear:
        what = tr("bits %L1–%L2").arg(shownIndex(sel.start)).arg(shownIndex(sel.end - 1));
        break;
    case SelectionMode::Rows:
        what = tr("rows %L1–%L2").arg(shownIndex(sel.firstRow)).arg(shownIndex(sel.lastRow));
        break;
    case SelectionMode::Columns:
        narrower = sel.firstRow == 0 && sel.lastRow + 1 >= geometry.rowCount();
        what = narrower ? tr("bits %L1–%L2 of every row").arg(shownIndex(sel.column)).arg(shownIndex(sel.column + sel.columnBits - 1))
                        : tr("rows %L1–%L2, bits %L3–%L4").arg(shownIndex(sel.firstRow)).arg(shownIndex(sel.lastRow)).arg(shownIndex(sel.column)).arg(shownIndex(sel.column + sel.columnBits - 1));
        break;
    }
    // Several selections: narrower rows when all of them are whole columns (their union is removed).
    if (sels.size() > 1) {
        what = tr("%n selections", nullptr, static_cast<int>(sels.size()));
        std::vector<bool> col(geometry.rowBits, false);
        narrower = true;
        for (const BitSelection& s : sels) {
            narrower = narrower && s.mode == SelectionMode::Columns && s.firstRow == 0 && s.lastRow + 1 >= geometry.rowCount();
            if (s.mode == SelectionMode::Columns) {
                for (std::uint64_t c = s.column; c < s.column + s.columnBits && c < geometry.rowBits; ++c) col[c] = true;
            }
        }
        if (narrower) {
            std::uint64_t removed = 0;
            for (bool b : col) removed += b;
            what += tr(" (%1 bits of every row)").arg(removed);
            sel = BitSelection{};
            sel.mode = SelectionMode::Columns;
            sel.columnBits = removed; // for the new width below
        }
    }
    // Rows keep their width (narrower when whole columns are removed) and the shift before the first row.
    const std::uint64_t newRowBits = narrower ? std::max<std::uint64_t>(1, geometry.rowBits - sel.columnBits) : geometry.rowBits;
    bool allStream = true;
    for (const BitSelection& s : sels) allStream = allStream && s.mode == SelectionMode::Linear;
    const std::uint64_t shift = allStream ? 0 : geometry.shift;
    auto output = std::make_shared<std::shared_ptr<const BitSource>>();
    auto control = std::make_shared<JobControl>();
    auto task = std::make_shared<Task>();
    task->label = tr("Deleting");
    task->control = control.get();
    task->owner = control;
    task->work = [source = m_source, sels, geometry, order, control, output] {
        BitWriter writer;
        writeWithoutSelections(*source, sels, geometry, order.get(), writer, *control);
        JobResult r;
        r.cancelled = control->cancelled();
        if (!r.cancelled && writer.bitCount() > 0) {
            *output = writer.finish("without selection");
        }
        return r;
    };
    bool anyColumns = false;
    for (const BitSelection& s : sels) anyColumns = anyColumns || s.mode == SelectionMode::Columns;
    const bool ragged = anyColumns && !narrower;
    // Packet lengths: deleted rows take theirs along; whole columns removed shorten each packet by the removed
    // bits inside it. Other deletions change the rows, so the lengths are dropped.
    std::shared_ptr<const PacketLengths> keptLengths;
    if (const PacketLengths* lengths = currentLengths(); lengths && !allStream && !ragged) {
        std::vector<bool> removedRow(geometry.rowCount(), false);
        std::vector<bool> removedCol(geometry.rowBits, false);
        for (const BitSelection& s : sels) {
            for (std::uint64_t r = s.firstRow; s.mode == SelectionMode::Rows && r <= s.lastRow; ++r) {
                const std::uint64_t frame = order ? order->frameAt(r) : r;
                if (frame < removedRow.size()) removedRow[frame] = true;
            }
            for (std::uint64_t c = s.column; s.mode == SelectionMode::Columns && c < s.column + s.columnBits && c < geometry.rowBits; ++c) {
                removedCol[c] = true;
            }
        }
        std::vector<std::uint64_t> removedBefore(geometry.rowBits + 1, 0); // removed columns before each column
        for (std::uint64_t c = 0; c < geometry.rowBits; ++c) removedBefore[c + 1] = removedBefore[c] + removedCol[c];
        auto l = std::make_shared<PacketLengths>();
        l->rowBits = newRowBits;
        l->shift = shift;
        for (std::uint64_t f = 0; f < geometry.rowCount(); ++f) {
            if (removedRow[f]) continue;
            const std::uint64_t len = std::min(lengths->at(f), geometry.rowBits);
            l->bits.push_back(len - removedBefore[len]);
        }
        keptLengths = std::move(l);
    }
    task->done = [this, output, docTitle, what, newRowBits, shift, ragged, keptLengths](const JobResult& r, double) {
        if (r.cancelled) {
            return;
        }
        if (!*output) {
            QMessageBox::information(this, tr("Delete Selection"), tr("Nothing is left after deleting the selection."));
            return;
        }
        addDerivedDocument(*output, tr("%1 without %2").arg(docTitle, what), tr("%1 with %2 deleted").arg(docTitle, what), {},
                           keptLengths);
        m_rowSpin->setValue(static_cast<int>(std::min<std::uint64_t>(newRowBits, kMaxRowBits)));
        m_shiftSpin->setValue(static_cast<int>(std::min<std::uint64_t>(shift, static_cast<std::uint64_t>(m_shiftSpin->maximum()))));
        statusBar()->showMessage(ragged ? tr("Deleted %1: those rows are shorter now, so the rows after them shift").arg(what)
                                        : tr("Deleted %1 in a new tab").arg(what),
                                 6000);
    };
    runTask(task);
}

void MainWindow::selectRangeDialog() {
    if (!m_source || m_source->bitSize() == 0) {
        return;
    }
    SelectRangeDialog dialog(m_view->selection(), m_source->bitSize(), m_view->displayRowCount(), m_view->rowBits(), this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const BitSelection s = dialog.selection();
    switch (s.mode) {
    case SelectionMode::Linear:
        m_view->selectRange(s.start, s.end - s.start);
        break;
    case SelectionMode::Rows:
        m_view->selectRows(s.firstRow, s.lastRow);
        break;
    case SelectionMode::Columns:
        m_view->selectColumns(s.firstRow, s.lastRow, s.column, s.columnBits);
        break;
    }
    m_view->setFocus();
}

void MainWindow::about() {
    QMessageBox box(this);
    box.setWindowTitle(tr("About BitDigger"));
    box.setIconPixmap(appIcon().pixmap(72, 72));
    box.setText(
                       tr("<h3>BitDigger %1</h3>"
                          "<p>Bit-level analyzer for large binary files.</p>"
                          "<p>Licensed under the GNU General Public License v3 or later.</p>"
                          "<p>Built with Qt %2.</p>")
                           .arg(QStringLiteral(BITDIGGER_VERSION), QString::fromLatin1(qVersion())));
    box.exec();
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
    QString cursorText = tr("Bit %1  |  Byte 0x%2  |  Row %3, bit %4")
                             .arg(loc.toString(static_cast<qulonglong>(shownIndex(cursor))),
                                  QString::fromStdString(formatByteBitHex(cursor)),
                                  loc.toString(static_cast<qulonglong>(shownIndex(row))), QString::number(shownIndex(col)));
    if (const PacketLengths* lengths = currentLengths()) {
        const std::uint64_t bits = lengths->at(row);
        cursorText += bits % 8 ? tr("  |  Packet %1 bits").arg(loc.toString(static_cast<qulonglong>(bits)))
                               : tr("  |  Packet %1 bytes").arg(loc.toString(static_cast<qulonglong>(bits / 8)));
        if (col >= bits) cursorText += tr(" (cursor in the padding)");
    }
    m_statusCursor->setText(cursorText);

    const BitSelection sel = m_view->selection();
    const BitPos s = sel.start;
    const BitPos e = sel.end;
    const std::uint64_t len = e - s;
    if (sel.mode == SelectionMode::Rows) {
        m_statusSelection->setText(tr("Selected: %1 rows").arg(loc.toString(static_cast<qulonglong>(sel.rowCount()))));
    } else if (sel.mode == SelectionMode::Columns) {
        m_statusSelection->setText(tr("Selected: %1 rows × %2 bits")
                                       .arg(loc.toString(static_cast<qulonglong>(sel.rowCount())))
                                       .arg(sel.columnBits));
    } else {
        m_statusSelection->setText((len == 1 ? tr("Selected: %1 bit") : tr("Selected: %1 bits"))
                                       .arg(loc.toString(static_cast<qulonglong>(len))));
    }
    if (const std::size_t extra = m_view->extraSelectionCount(); extra > 0) {
        m_statusSelection->setText(m_statusSelection->text() + tr("  (+%1 more)").arg(extra));
    }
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
        m_compare->setPrimarySource(m_source, m_transform);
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

void MainWindow::fillRecipesMenu(QMenu* menu) {
    menu->clear();
    const QJsonArray steps = m_current >= 0 ? m_docs[static_cast<std::size_t>(m_current)]->recipe : QJsonArray();
    QAction* save = menu->addAction(tr("&Save Steps of This Tab as Recipe..."), this, &MainWindow::saveRecipeOfTab);
    save->setEnabled(!steps.isEmpty());
    save->setToolTip(steps.isEmpty() ? tr("This tab was not made by tools. Run tools on a file first; every tool output "
                                          "remembers the steps that made it.")
                                     : describeRecipe(steps).join(QLatin1Char('\n')));
    menu->addSeparator();
    const auto list = listRecipes(recipesFolder());
    if (list.isEmpty()) {
        menu->addAction(tr("(no saved recipes)"))->setEnabled(false);
    }
    for (const auto& [name, path] : list) {
        QAction* a = menu->addAction(tr("Run \"%1\"").arg(name), this, [this, path] { runSavedRecipe(path); });
        a->setToolTip(describeRecipe(loadRecipe(path)).join(QLatin1Char('\n')));
    }
    menu->addSeparator();
    menu->addAction(tr("Open Recipes &Folder"), this, [] {
        QDir().mkpath(recipesFolder());
        QDesktopServices::openUrl(QUrl::fromLocalFile(recipesFolder()));
    });
}

void MainWindow::saveRecipeOfTab() {
    if (m_current < 0) {
        return;
    }
    const QJsonArray steps = m_docs[static_cast<std::size_t>(m_current)]->recipe;
    if (steps.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Save Recipe"),
                                               tr("Steps:\n%1\n\nRecipe name:").arg(describeRecipe(steps).join(QLatin1Char('\n'))),
                                               QLineEdit::Normal, QString(), &ok)
                             .trimmed();
    if (!ok || name.isEmpty()) {
        return;
    }
    QString error;
    if (!saveRecipe(recipesFolder(), name, steps, &error)) {
        QMessageBox::warning(this, tr("Save Recipe"), tr("Cannot save the recipe: %1").arg(error));
        return;
    }
    statusBar()->showMessage(tr("Saved recipe \"%1\" (%n step(s))", nullptr, static_cast<int>(steps.size())).arg(name), 4000);
}

void MainWindow::runSavedRecipe(const QString& path) {
    if (!m_source || m_source->bitSize() == 0) {
        statusBar()->showMessage(tr("Open a file first"), 3000);
        return;
    }
    if (jobRunning()) {
        statusBar()->showMessage(tr("Another task is running; cancel it first"), 3000);
        return;
    }
    QString error;
    const QJsonArray steps = loadRecipe(path, &error);
    if (error.isEmpty()) {
        error = checkRecipe(*m_tools, steps);
    }
    if (!error.isEmpty()) {
        QMessageBox::warning(this, tr("Run Recipe"), error);
        return;
    }
    QString name = QFileInfo(path).completeBaseName();
    for (const auto& [n, p] : listRecipes(QFileInfo(path).absolutePath())) {
        if (p == QFileInfo(path).absoluteFilePath()) name = n;
    }
    const QString docTitle = m_current >= 0 ? m_docs[static_cast<std::size_t>(m_current)]->title : QString();
    QJsonArray recipe = m_current >= 0 ? m_docs[static_cast<std::size_t>(m_current)]->recipe : QJsonArray();
    for (const auto& s : steps) recipe.append(s);
    auto control = std::make_shared<JobControl>();
    auto result = std::make_shared<RecipeResult>();
    auto task = std::make_shared<Task>();
    task->label = tr("Recipe %1").arg(name);
    task->control = control.get();
    task->owner = control;
    std::shared_ptr<const PacketLengths> recipeLengths;
    if (m_current >= 0 && currentLengths()) recipeLengths = m_docs[static_cast<std::size_t>(m_current)]->lengths;
    task->work = [tools = m_tools.get(), steps, source = m_source, control, result, recipeLengths] {
        *result = runRecipe(*tools, steps, source, *control, recipeLengths);
        JobResult r;
        r.cancelled = control->cancelled();
        r.error = result->error;
        return r;
    };
    task->done = [this, result, name, docTitle, recipe](const JobResult& r, double seconds) {
        if (!r.error.empty()) {
            QMessageBox::warning(this, tr("Recipe %1").arg(name), QString::fromStdString(r.error));
            return;
        }
        if (r.cancelled) {
            statusBar()->showMessage(tr("Recipe cancelled"), 3000);
            return;
        }
        if (result->bits) {
            addDerivedDocument(result->bits, tr("%1 of %2").arg(name, docTitle), tr("Recipe %1 applied to %2").arg(name, docTitle),
                               recipe, result->lengths);
            statusBar()->showMessage(tr("Recipe %1: %2 s").arg(name).arg(seconds, 0, 'f', 1), 5000);
        }
        if (result->rowBits > 0) {
            m_rowSpin->setValue(static_cast<int>(std::min<std::uint64_t>(result->rowBits, kMaxRowBits)));
        }
        if (!result->report.empty()) {
            showReport(this, tr("Recipe %1").arg(name), QString::fromStdString(result->report));
        } else if (!result->bits) {
            QMessageBox::information(this, tr("Recipe %1").arg(name), tr("The recipe produced no output."));
        }
    };
    runTask(task);
}

void MainWindow::updateTemplatePanel() {
    if (!m_templatePanel || !m_templateDock->isVisible()) {
        return;
    }
    m_templatePanel->setData(m_source, m_view->geometry());
}

void MainWindow::updateEntropy() {
    if (!m_entropyPanel || !m_entropyDock->isVisible()) {
        return;
    }
    const int generation = ++m_entropyGeneration;
    if (!m_source || m_source->bitSize() < 8) {
        m_entropyPanel->clear();
        return;
    }
    m_entropyPanel->setComputing(true);
    auto result = std::make_shared<std::vector<float>>();
    auto source = m_source;
    if (m_entropyThread) {
        m_entropyThread->wait(); // one reader at a time, so edits only have one to wait for
    }
    QThread* thread = QThread::create([source, result] {
        JobControl control;
        *result = blockEntropy(*source, 0, source->bitSize(), 1024, 64 * 1024, control);
    });
    m_entropyThread = thread;
    connect(thread, &QThread::finished, this, [this, thread, result, source, generation] {
        thread->deleteLater();
        if (m_entropyThread == thread) {
            m_entropyThread = nullptr;
        }
        if (generation == m_entropyGeneration && source == m_source) {
            m_entropyPanel->setEntropy(std::move(*result), source->bitSize());
            updateEntropyRange();
        }
    });
    thread->start();
}

void MainWindow::updateEntropyRange() {
    if (!m_entropyPanel || !m_entropyDock->isVisible() || !m_source) {
        return;
    }
    const RowGeometry& g = m_view->geometry();
    const BitPos start = g.rowStart(m_view->topRow());
    const BitPos end = std::min(m_source->bitSize(), g.rowStart(m_view->topRow() + m_view->visibleRows()));
    m_entropyPanel->setVisibleRange(std::min(start, m_source->bitSize()), end);
}

bool MainWindow::chooseOtherTab(const QString& title, const QString& okText, const QString& note, int& index, BitPos& skip) {
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    auto* combo = new QComboBox(&dialog);
    std::vector<int> indexes;
    for (int i = 0; i < static_cast<int>(m_docs.size()); ++i) {
        if (i != m_current) {
            combo->addItem(m_docs[static_cast<std::size_t>(i)]->title);
            indexes.push_back(i);
        }
    }
    auto* offset = new ExprSpinBox(&dialog);
    offset->setRange(0, INT_MAX);
    offset->setGroupSeparatorShown(true);
    offset->setToolTip(tr("The other tab is read from after this many bits, so the first bit of this tab meets bit "
                          "N + %1 of the other one").arg(indexBase()));
    auto* form = new QFormLayout;
    form->addRow(tr("Compare with:"), combo);
    form->addRow(tr("Skip at the start of the other tab:"), offset);
    offset->setSuffix(tr(" bits"));
    auto* noteLabel = new QLabel(note, &dialog);
    noteLabel->setWordWrap(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(okText);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto* layout = new QVBoxLayout(&dialog);
    layout->addLayout(form);
    layout->addWidget(noteLabel);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted || combo->currentIndex() < 0) {
        return false;
    }
    index = indexes[static_cast<std::size_t>(combo->currentIndex())];
    skip = static_cast<BitPos>(offset->value());
    return true;
}

void MainWindow::compareWithTab() {
    if (!m_source || m_source->bitSize() == 0 || m_docs.size() < 2) {
        statusBar()->showMessage(tr("Open a second tab to compare with"), 3000);
        return;
    }
    if (jobRunning()) {
        statusBar()->showMessage(tr("Another task is running; cancel it first"), 3000);
        return;
    }
    int index = -1;
    BitPos skip = 0;
    if (!chooseOtherTab(tr("Compare with Tab"), tr("Compare"),
                        tr("This tab is compared as displayed (bit order / inversion applied); the other tab as stored."), index,
                        skip)) {
        return;
    }
    const Document& other = *m_docs[static_cast<std::size_t>(index)];
    auto set = std::make_shared<ResultSet>();
    set->type = ResultSet::Type::Diff;
    set->other = other.base;
    set->otherOffset = skip;
    set->title = tr("Diff: %1").arg(other.title);
    set->description = tr("Bits that differ from %1").arg(other.title);
    const auto otherSource = other.base;
    const BitPos off = set->otherOffset;
    startJob(set, [set, otherSource, off](JobControl& control) {
        return diffSources(*set->source, *otherSource, off, *set->store, 10'000'000, control);
    });
}

void MainWindow::compareSideBySide() {
    if (!m_source || m_source->bitSize() == 0 || m_docs.size() < 2) {
        statusBar()->showMessage(tr("Open a second tab to compare with"), 3000);
        return;
    }
    int index = -1;
    BitPos skip = 0;
    if (!chooseOtherTab(tr("Compare Side by Side"), tr("Show Side by Side"),
                        tr("The other tab is shown on the right. Both scroll, zoom and move together, and the bits that "
                           "differ are highlighted. Bit order and inversion apply to both."),
                        index, skip)) {
        return;
    }
    const Document& other = *m_docs[static_cast<std::size_t>(index)];
    if (skip >= other.base->bitSize()) {
        statusBar()->showMessage(tr("The other tab has only %L1 bits").arg(other.base->bitSize()), 4000);
        return;
    }
    m_compare->start(m_source, other.base, skip, m_transform, other.title);
    for (const char* name : {"next-diff", "previous-diff", "close-compare"}) {
        m_act[name]->setEnabled(true);
    }
    statusBar()->showMessage(m_compare->differences() == 0 && m_source->bitSize() == other.base->bitSize() - skip
                                 ? tr("The two tabs are identical")
                                 : tr("F8 / Shift+F8 jump to the next / previous difference"),
                             5000);
}

void MainWindow::closeCompare() {
    m_compare->stop();
    for (const char* name : {"next-diff", "previous-diff", "close-compare"}) {
        m_act[name]->setEnabled(false);
    }
    m_view->refreshMarks();
    m_view->setFocus();
}

void MainWindow::updatePacketPanel() {
    if (!m_packetPanel || !m_packetDock->isVisible() || !m_source) {
        return;
    }
    const RowGeometry& g = m_view->geometry();
    const BitPos cursor = m_view->cursor();
    // The row containing the cursor, in file order (a sorted view shows rows in another order).
    std::uint64_t row = g.rowOf(cursor);
    // A packet: only its length, not the padding after it.
    const PacketLengths* lengths = currentLengths();
    const std::uint64_t bits = lengths ? std::min(lengths->at(row), g.bitsInRow(row)) : g.bitsInRow(row);
    m_packetPanel->decode(m_source.get(), g.rowStart(row), bits, cursor);
}

QString MainWindow::selectionDescription() const {
    if (!m_source || m_source->bitSize() == 0) {
        return {};
    }
    const QLocale loc;
    const BitSelection sel = m_view->selection();
    const RowGeometry& g = m_view->geometry();
    const std::uint64_t rows = sel.rowCount();
    auto hexByte = [](BitPos bit) { return QStringLiteral("0x") + QString::number(bit / 8, 16).toUpper(); };
    switch (sel.mode) {
    case SelectionMode::Linear: {
        const std::uint64_t bits = sel.end - sel.start;
        if (bits <= m_view->viewUnitBits()) {
            return {};
        }
        return tr("<b>Selected:</b> bits %1 – %2 (%3 bits)<br>bytes %4 – %5, rows %6 – %7")
            .arg(loc.toString(static_cast<qulonglong>(shownIndex(sel.start))), loc.toString(static_cast<qulonglong>(shownIndex(sel.end - 1))),
                 loc.toString(static_cast<qulonglong>(bits)), hexByte(sel.start), hexByte(sel.end - 1))
            .arg(loc.toString(static_cast<qulonglong>(shownIndex(g.rowOf(sel.start)))), loc.toString(static_cast<qulonglong>(shownIndex(g.rowOf(sel.end - 1)))));
    }
    case SelectionMode::Rows:
        return tr("<b>Selected:</b> rows %1 – %2 (%3 rows × %4 bits = %5 bits)")
            .arg(loc.toString(static_cast<qulonglong>(shownIndex(sel.firstRow))), loc.toString(static_cast<qulonglong>(shownIndex(sel.lastRow))),
                 loc.toString(static_cast<qulonglong>(rows)), loc.toString(static_cast<qulonglong>(g.rowBits)),
                 loc.toString(static_cast<qulonglong>(selectedBits(sel, g, m_view->rowOrder().get()))));
    case SelectionMode::Columns: {
        if (rows == 1 && sel.columnBits <= m_view->viewUnitBits()) {
            return {}; // only the cursor
        }
        const QString cols = tr("bits %1 – %2 of the row (%3 bits)")
                                 .arg(shownIndex(sel.column))
                                 .arg(shownIndex(sel.column + sel.columnBits - 1))
                                 .arg(sel.columnBits);
        if (sel.firstRow == 0 && sel.lastRow + 1 >= g.rowCount()) {
            return tr("<b>Selected:</b> whole columns, %1, in all %2 rows").arg(cols, loc.toString(static_cast<qulonglong>(rows)));
        }
        if (rows == 1) {
            return tr("<b>Selected:</b> %1 in row %2").arg(cols, loc.toString(static_cast<qulonglong>(shownIndex(sel.firstRow))));
        }
        return tr("<b>Selected:</b> %1 in rows %2 – %3 (%4 rows)")
            .arg(cols, loc.toString(static_cast<qulonglong>(shownIndex(sel.firstRow))), loc.toString(static_cast<qulonglong>(shownIndex(sel.lastRow))),
                 loc.toString(static_cast<qulonglong>(rows)));
    }
    }
    return {};
}

void MainWindow::updateInspector() {
    if (!m_inspector || !m_inspectorDock->isVisible()) {
        return;
    }
    const BitPos s = m_view->selectionStart();
    const BitPos e = m_view->selectionEnd();
    m_inspector->inspect(m_source.get(), s, e - s, m_view->viewUnitBits(), m_view->bcdOptions());
    QString range = selectionDescription();
    if (const std::size_t extra = m_view->extraSelectionCount(); extra > 0) {
        range += tr("<br><i>+ %n more selection(s), kept with Ctrl (shown: the last one)</i>", nullptr, static_cast<int>(extra));
    }
    m_inspector->setRangeText(range);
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
    m_rowBits = std::clamp(v.value("rowBits").toInt(m_rowBits), 1, kMaxRowBits);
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
    const QStringList notes = m_current >= 0 ? m_docs[static_cast<std::size_t>(m_current)]->notes : QStringList();
    if (m_bookmarks->rowCount() == 0 && m_fieldPanel->fields().empty() && notes.isEmpty() && ProjectFile::existingPath(m_filePath).isEmpty()) {
        return;
    }
    ProjectState state{m_bookmarks->bookmarks(), m_fieldPanel->fields(), viewState(), notes};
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
        m_fieldPanel->setFields(std::move(state.fields));
        applyViewState(state.view);
        if (m_current >= 0) m_docs[static_cast<std::size_t>(m_current)]->notes = state.notes;
        m_notesPanel->setFileNotes(state.notes, true);
        statusBar()->showMessage(tr("Loaded project %1").arg(QDir::toNativeSeparators(ProjectFile::existingPath(m_filePath))),
                                 4000);
    } else {
        m_bookmarks->clear();
        m_fieldPanel->setFields({});
        m_notesPanel->setFileNotes({}, true);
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
    if (view->hasUserSelection() && e - s > view->viewUnitBits()) { // more than the cursor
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
    return m_task != nullptr;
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
    set->extractRowsWhenDone = dialog.extractRows();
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
    set->extractRowsWhenDone = dialog.extractRows();
    set->description = dialog.summary();
    set->title = shortTitle(dialog.patternText());
    const PatternSearchOptions options = dialog.options();
    startJob(set, [set, options](JobControl& control) { return searchPattern(*set->source, options, *set->store, control); });
}

void MainWindow::filterRows() {
    if (!m_source || m_source->bitSize() == 0) {
        return;
    }
    if (jobRunning()) {
        statusBar()->showMessage(tr("Another task is running; cancel it first"), 3000);
        return;
    }
    const RowGeometry g = m_view->geometry();
    const PacketLengths* lengths = currentLengths();
    std::shared_ptr<const PacketLengths> lengthsShared;
    if (lengths) lengthsShared = m_docs[static_cast<std::size_t>(m_current)]->lengths;
    // The bits to compare: a selection inside one row, or a Columns block.
    const BitSelection sel = m_view->selection();
    std::uint64_t column = 0, width = 0;
    BitPos patternPos = 0;
    QString why;
    if (!m_view->hasUserSelection()) {
        why = tr("Select the bits to compare inside one row (or a Columns block) first.");
    } else if (sel.mode == SelectionMode::Columns) {
        column = sel.column;
        width = sel.columnBits;
        patternPos = g.rowStart(sel.firstRow) + column; // (file order when the view is not sorted)
    } else if (sel.mode == SelectionMode::Linear) {
        const BitPos s = m_view->selectionStart(), e = m_view->selectionEnd();
        const std::uint64_t row = g.rowOf(s);
        if (s < g.shift || e <= s || g.rowOf(e - 1) != row) {
            why = tr("Select the bits to compare inside one row (or a Columns block) first.");
        } else {
            column = s - g.rowStart(row);
            width = e - s;
            patternPos = s;
        }
    } else {
        why = tr("Select some bits inside a row (not whole rows) first.");
    }
    if (width > 1024) {
        why = tr("Select at most 1024 bits.");
        width = 0;
    }
    const bool haveBits = width > 0;
    if (!haveBits && !lengths) {
        QMessageBox::information(this, tr("Filter Rows"), why);
        return;
    }
    if (haveBits && m_view->rowOrder()) {
        patternPos = m_view->selectionStart(); // sorted view: the cursor row's data
    }
    QString patternText;
    for (std::uint64_t i = 0; i < width; ++i) {
        patternText += readBit(*m_source, patternPos + i) ? QLatin1Char('1') : QLatin1Char('0');
        if (i % 4 == 3 && i + 1 < width) patternText += QLatin1Char(' ');
    }

    QSettings settings;
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Filter Rows"));
    auto* layout = new QVBoxLayout(&dialog);
    // The bits condition.
    auto* useBits = new QCheckBox(haveBits ? tr("Bits %1 to %2 of every row (%3 bits), rows of %4 bits")
                                                 .arg(shownIndex(column))
                                                 .arg(shownIndex(column + width - 1))
                                                 .arg(width)
                                                 .arg(g.rowBits)
                                           : why,
                                  &dialog);
    useBits->setObjectName("useBits");
    useBits->setChecked(haveBits);
    useBits->setEnabled(haveBits && lengths);
    auto* pattern = new QLineEdit(patternText, &dialog);
    pattern->setObjectName("pattern");
    pattern->setToolTip(tr("Binary (x or ? = don't care) or hex with 0x (? = don't-care nibble). Taken from the selection."));
    pattern->setMinimumWidth(360);
    auto* equal = new QRadioButton(tr("Keep rows where these bits equal the pattern"), &dialog);
    auto* differ = new QRadioButton(tr("Keep rows where they differ from the pattern"), &dialog);
    (settings.value("filterRows/differ", false).toBool() ? differ : equal)->setChecked(true);
    auto* errors = new ExprSpinBox(&dialog);
    errors->setObjectName("allowedErrors");
    errors->setRange(0, static_cast<int>(std::max<std::uint64_t>(width, 1)));
    errors->setValue(std::min(settings.value("filterRows/errors", 0).toInt(), static_cast<int>(width)));
    errors->setToolTip(tr("A row still matches the pattern when at most this many of its bits differ (don't-care bits "
                          "do not count)"));
    auto* bitsBox = new QWidget(&dialog);
    auto* bitsLayout = new QVBoxLayout(bitsBox);
    bitsLayout->setContentsMargins(18, 0, 0, 0);
    auto* form = new QFormLayout;
    form->addRow(tr("Pattern:"), pattern);
    form->addRow(tr("Allowed bit errors:"), errors);
    bitsLayout->addLayout(form);
    bitsLayout->addWidget(equal);
    bitsLayout->addWidget(differ);
    bitsBox->setEnabled(haveBits);
    layout->addWidget(useBits);
    layout->addWidget(bitsBox);
    // The packet length condition (tabs whose rows are packets).
    QCheckBox* useLength = nullptr;
    QComboBox* lengthOp = nullptr;
    QSpinBox* lengthA = nullptr;
    QSpinBox* lengthB = nullptr;
    if (lengths) {
        useLength = new QCheckBox(tr("Packet length"), &dialog);
        useLength->setObjectName("useLength");
        useLength->setChecked(!haveBits || settings.value("filterRows/useLength", false).toBool());
        lengthOp = new QComboBox(&dialog);
        lengthOp->setObjectName("lengthOp");
        lengthOp->addItems({QStringLiteral("="), QStringLiteral("≠"), QStringLiteral("<"), QStringLiteral("≤"), QStringLiteral(">"),
                            QStringLiteral("≥"), tr("between")});
        lengthOp->setCurrentIndex(settings.value("filterRows/lengthOp", 0).toInt());
        const int maxBytes = static_cast<int>(std::min<std::uint64_t>((g.rowBits + 7) / 8, 1u << 30));
        lengthA = new ExprSpinBox(&dialog);
        lengthA->setObjectName("lengthA");
        lengthA->setRange(0, maxBytes);
        lengthA->setSuffix(tr(" bytes"));
        lengthA->setValue(static_cast<int>(lengths->at(g.rowOf(m_view->cursor())) / 8)); // the cursor row's packet
        lengthB = new ExprSpinBox(&dialog);
        lengthB->setObjectName("lengthB");
        lengthB->setRange(0, maxBytes);
        lengthB->setSuffix(tr(" bytes"));
        lengthB->setValue(maxBytes);
        auto* row = new QHBoxLayout;
        row->setContentsMargins(18, 0, 0, 0);
        row->addWidget(lengthOp);
        row->addWidget(lengthA, 1);
        auto* andLabel = new QLabel(tr("and"), &dialog);
        row->addWidget(andLabel);
        row->addWidget(lengthB, 1);
        auto between = [=] {
            const bool b = lengthOp->currentIndex() == 6;
            andLabel->setVisible(b);
            lengthB->setVisible(b);
        };
        connect(lengthOp, &QComboBox::currentIndexChanged, &dialog, between);
        between();
        layout->addSpacing(6);
        layout->addWidget(useLength);
        layout->addLayout(row);
        auto enableLength = [=](bool on) {
            lengthOp->setEnabled(on);
            lengthA->setEnabled(on);
            lengthB->setEnabled(on);
        };
        connect(useLength, &QCheckBox::toggled, &dialog, enableLength);
        enableLength(useLength->isChecked());
        if (haveBits) {
            layout->addWidget(new QLabel(tr("<i>With both, a row must pass both.</i>"), &dialog));
        }
    }
    auto* error = new QLabel(&dialog);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Filter"));
    auto check = [&] {
        QString msg;
        const bool bitsOn = haveBits && useBits->isChecked();
        const bool lengthOn = useLength && useLength->isChecked();
        bitsBox->setEnabled(bitsOn);
        if (bitsOn) {
            std::vector<std::uint8_t> v, c;
            if (!parseToolPattern(pattern->text().toStdString(), v, c)) msg = tr("Enter a binary or 0x hex pattern.");
            else if (v.size() != width) msg = tr("The pattern has %1 bits; the selection has %2.").arg(v.size()).arg(width);
        }
        if (!bitsOn && !lengthOn) msg = tr("Choose a condition.");
        error->setText(msg.isEmpty() ? QString() : QStringLiteral("<span style='color:#c0392b'>%1</span>").arg(msg));
        buttons->button(QDialogButtonBox::Ok)->setEnabled(msg.isEmpty());
    };
    connect(pattern, &QLineEdit::textChanged, &dialog, check);
    connect(useBits, &QCheckBox::toggled, &dialog, check);
    if (useLength) connect(useLength, &QCheckBox::toggled, &dialog, check);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(error);
    layout->addWidget(buttons);
    check();
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const bool bitsOn = haveBits && useBits->isChecked();
    const bool lengthOn = useLength && useLength->isChecked();
    std::vector<std::uint8_t> value, care;
    if (bitsOn) {
        settings.setValue("filterRows/differ", differ->isChecked());
        settings.setValue("filterRows/errors", errors->value());
        parseToolPattern(pattern->text().toStdString(), value, care);
    }
    const auto maxErrors = static_cast<unsigned>(errors->value());
    const bool keepEqual = equal->isChecked();
    std::function<bool(std::uint64_t)> lengthFilter;
    QStringList what;
    if (bitsOn) {
        QString w = tr("bits %1-%2 %3 %4").arg(shownIndex(column)).arg(shownIndex(column + width - 1))
                        .arg(keepEqual ? QStringLiteral("=") : QStringLiteral("≠"), pattern->text());
        if (maxErrors) w += maxErrors == 1 ? tr(" (≤ 1 bit error)") : tr(" (≤ %1 bit errors)").arg(maxErrors);
        what << w;
    }
    if (lengthOn) {
        const int op = lengthOp->currentIndex();
        settings.setValue("filterRows/lengthOp", op);
        settings.setValue("filterRows/useLength", true);
        const std::uint64_t a = static_cast<std::uint64_t>(lengthA->value()) * 8, b = static_cast<std::uint64_t>(lengthB->value()) * 8;
        lengthFilter = [lengthsShared, op, a, b](std::uint64_t row) {
            const std::uint64_t len = lengthsShared->at(row);
            switch (op) {
            case 0: return len / 8 == a / 8;
            case 1: return len / 8 != a / 8;
            case 2: return len < a;
            case 3: return len <= a + 7; // whole bytes: up to a bytes
            case 4: return len >= a + 8; // more than a whole bytes
            case 5: return len >= a;
            default: return len >= std::min(a, b) && len <= std::max(a, b) + 7;
            }
        };
        what << (op == 6 ? tr("length %1-%2 bytes").arg(std::min(a, b) / 8).arg(std::max(a, b) / 8)
                         : tr("length %1 %2 bytes").arg(lengthOp->currentText()).arg(a / 8));
    } else if (useLength) {
        settings.setValue("filterRows/useLength", false);
    }
    struct Output {
        std::shared_ptr<const BitSource> bits;
        std::uint64_t kept = 0, rows = 0;
        std::shared_ptr<const PacketLengths> lengths;
    };
    auto output = std::make_shared<Output>();
    auto control = std::make_shared<JobControl>();
    auto task = std::make_shared<Task>();
    task->label = tr("Filtering rows");
    task->control = control.get();
    task->owner = control;
    task->work = [source = m_source, g, column, value, care, keepEqual, maxErrors, lengthFilter, lengthsShared, control, output] {
        BitWriter writer;
        std::vector<std::uint64_t> kept;
        std::tie(output->kept, output->rows) =
            bd::filterRows(*source, g, column, value, care, keepEqual, writer, *control, maxErrors, lengthFilter, &kept);
        JobResult res;
        res.cancelled = control->cancelled();
        if (!res.cancelled && writer.bitCount() > 0) output->bits = writer.finish("filtered");
        if (lengthsShared) output->lengths = lengthsShared->select(kept, g.rowBits); // the lengths stay with their rows
        return res;
    };
    const QString docTitle = m_current >= 0 ? m_docs[static_cast<std::size_t>(m_current)]->title : QString();
    const QString whatText = what.join(tr(" and "));
    task->done = [this, output, docTitle, whatText, g](const JobResult& r, double) {
        if (r.cancelled) {
            statusBar()->showMessage(tr("Filter cancelled"), 3000);
            return;
        }
        if (!output->bits) {
            QMessageBox::information(this, tr("Filter Rows"), tr("No row matches (%1 rows checked).").arg(output->rows));
            return;
        }
        addDerivedDocument(output->bits, tr("Rows with %1 of %2").arg(whatText, docTitle), tr("Rows of %1 where %2").arg(docTitle, whatText),
                           {}, output->lengths);
        m_rowSpin->setValue(static_cast<int>(std::min<std::uint64_t>(g.rowBits, kMaxRowBits)));
        statusBar()->showMessage(tr("Kept %L1 of %L2 rows").arg(output->kept).arg(output->rows), 6000);
    };
    runTask(task);
}

void MainWindow::findFloats() {
    if (!m_source || m_source->bitSize() == 0) {
        return;
    }
    if (jobRunning()) {
        statusBar()->showMessage(tr("A search is already running"), 3000);
        return;
    }
    FloatSearchDialog dialog(scopeOf(m_view), this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    auto set = std::make_shared<ResultSet>();
    set->type = ResultSet::Type::Floats;
    set->extractRowsWhenDone = dialog.extractRows();
    set->description = dialog.summary();
    set->title = tr("Numbers");
    const FloatSearchOptions options = dialog.options();
    startJob(set, [set, options](JobControl& control) { return bd::findFloats(*set->source, options, *set->store, control); });
}

void MainWindow::startJob(std::shared_ptr<ResultSet> set, std::function<JobResult(JobControl&)> run) {
    set->source = m_source; // searched as displayed (bit order / inversion applied)
    set->base = m_baseSource;
    set->color = hitColor(m_searchCount++);
    set->running = true;

    auto task = std::make_shared<Task>();
    task->label = tr("Searching");
    task->control = &set->control;
    task->owner = set;
    task->work = [set, run = std::move(run)] { return run(set->control); };
    task->done = [this, set](const JobResult& result, double seconds) {
        set->result = result;
        set->seconds = seconds;
        set->running = false;
        const QString count = QLocale().toString(static_cast<qulonglong>(set->store->size()));
        if (!result.error.empty()) {
            QMessageBox::warning(this, tr("Search"), QString::fromStdString(result.error));
        }
        statusBar()->showMessage(result.cancelled ? tr("Search cancelled, %1 results").arg(count)
                                                  : tr("Search finished: %1 results in %2 s").arg(count).arg(seconds, 0, 'f', 1),
                                 5000);
        m_results->refreshRunning();
        m_view->refreshMarks();
        if (set->extractRowsWhenDone && !result.cancelled && result.error.empty()) {
            extractRows(set, false);
        }
    };
    if (runTask(task)) {
        m_results->addResultSet(set);
        m_resultsDock->show();
        m_resultsDock->raise();
    }
}

bool MainWindow::runTask(std::shared_ptr<Task> task) {
    if (m_task) {
        statusBar()->showMessage(tr("Another task is running; cancel it first"), 3000);
        return false;
    }
    if (m_jobThread.joinable()) {
        m_jobThread.join();
    }
    m_task = task;
    task->result = std::make_shared<JobResult>();
    m_jobProgress->setFormat(task->label + QStringLiteral(" %p%"));
    m_jobProgress->setValue(0);
    m_jobProgress->show();
    m_jobCancel->show();
    m_jobTimer->start();

    m_jobThread = std::thread([this, task] {
        const auto t0 = std::chrono::steady_clock::now();
        JobResult result;
        try {
            result = task->work();
        } catch (const std::exception& e) {
            result.error = e.what();
        }
        task->seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        *task->result = result;
        QMetaObject::invokeMethod(this, &MainWindow::onJobFinished, Qt::QueuedConnection);
    });
    return true;
}

void MainWindow::onJobTick() {
    if (!m_task) {
        return;
    }
    m_jobProgress->setValue(static_cast<int>(m_task->control->fraction() * 1000));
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
    if (auto task = std::exchange(m_task, nullptr)) {
        if (task->done) {
            task->done(*task->result, task->seconds);
        }
    }
}

void MainWindow::cancelJob() {
    if (m_task) {
        m_task->control->cancel();
    }
}

void MainWindow::extractRows(const std::shared_ptr<ResultSet>& set, bool ask) {
    if (set->running) {
        statusBar()->showMessage(tr("Wait for the search to finish"), 3000);
        return;
    }
    if (set->store->size() == 0) {
        QMessageBox::information(this, tr("Extract Rows"), tr("The search found nothing, so there are no rows to extract."));
        return;
    }
    // Rows are defined by the searched document's current frame width: switch to it first.
    if (set->base != m_baseSource) {
        for (std::size_t i = 0; i < m_docs.size(); ++i) {
            if (m_docs[i]->base == set->base) {
                m_docTabs->setCurrentIndex(static_cast<int>(i));
            }
        }
        if (set->base != m_baseSource) {
            statusBar()->showMessage(tr("The document of these results is closed"), 3000);
            return;
        }
    }
    RowExtraction mode = RowExtraction::ContainingResults;
    if (ask) {
        const QStringList choices{tr("Rows that contain a result (each row once, in file order)"),
                                  tr("One row starting at each result (lines the rows up on the match)")};
        bool ok = false;
        const QString choice = QInputDialog::getItem(
            this, tr("Extract Rows"),
            tr("Row width: %L1 bits. Which rows go into the new document?").arg(m_view->rowBits()), choices, 0, false, &ok);
        if (!ok) {
            return;
        }
        mode = choice == choices[1] ? RowExtraction::StartAtResult : RowExtraction::ContainingResults;
    }
    const RowGeometry frames{set->source->bitSize(), m_view->rowBits(), m_view->shift()};
    const QString docTitle = m_current >= 0 ? m_docs[static_cast<std::size_t>(m_current)]->title : QString();

    struct Output {
        std::shared_ptr<const BitSource> bits;
        std::uint64_t rows = 0;
    };
    auto output = std::make_shared<Output>();
    auto control = std::make_shared<JobControl>();
    auto task = std::make_shared<Task>();
    task->label = tr("Extracting rows");
    task->control = control.get();
    task->owner = control;
    task->work = [set, frames, mode, control, output] {
        BitWriter writer;
        output->rows = bd::extractRows(*set->source, *set->store, frames, mode, writer, *control);
        JobResult r;
        r.cancelled = control->cancelled();
        if (!r.cancelled && writer.bitCount() > 0) {
            output->bits = writer.finish("rows");
        }
        return r;
    };
    task->done = [this, output, set, docTitle, mode, width = frames.rowBits](const JobResult& r, double) {
        if (!r.error.empty()) {
            QMessageBox::warning(this, tr("Extract Rows"), QString::fromStdString(r.error));
            return;
        }
        if (r.cancelled || !output->bits) {
            statusBar()->showMessage(tr("No rows extracted"), 3000);
            return;
        }
        const QString what = mode == RowExtraction::StartAtResult ? tr("Rows at %1") : tr("Rows with %1");
        addDerivedDocument(output->bits, what.arg(set->title) + tr(" of ") + docTitle,
                           tr("%L1 rows of %L2 bits from the results of %3").arg(output->rows).arg(width).arg(set->description));
        statusBar()->showMessage(tr("Extracted %L1 rows").arg(output->rows), 5000);
    };
    runTask(task);
}

void MainWindow::jumpToResult(int direction) {
    const auto hit = m_results->neighbour(m_view->selectionStart(), direction, m_baseSource.get());
    if (!hit) {
        statusBar()->showMessage(tr("No search results"), 2000);
        return;
    }
    m_view->selectRange(hit->pos, hit->bits);
}

// ---- fields and frame sorting ----------------------------------------------------------------

void MainWindow::addField(std::uint64_t offset, std::uint64_t length, const QString& name) {
    Field f;
    f.offset = offset;
    f.length = std::max<std::uint64_t>(1, length);
    f.color = m_fieldPanel->nextColor();
    f.name = name.isEmpty() ? tr("Field %1").arg(m_fieldPanel->fields().size() + 1) : name;
    switch (m_view->format()) {
    case DisplayFormat::Hex:
        f.type = FieldType::Hex;
        break;
    case DisplayFormat::Ascii:
        f.type = FieldType::Ascii;
        break;
    case DisplayFormat::Bcd:
        f.type = m_view->bcdOptions().swapNibbles ? FieldType::Tbcd : FieldType::Bcd;
        break;
    case DisplayFormat::Binary:
    case DisplayFormat::Image:
        f.type = length > 64 ? FieldType::Hex : length <= 8 ? FieldType::Binary : FieldType::Unsigned;
        break;
    default:
        f.type = FieldType::Unsigned;
        break;
    }
    m_fieldDock->show();
    m_fieldDock->raise();
    m_fieldPanel->addField(f);
    updateFieldValues();
}

void MainWindow::columnStatistics() {
    if (!m_source || m_source->bitSize() == 0) {
        statusBar()->showMessage(tr("Open a file first"), 3000);
        return;
    }
    if (jobRunning()) {
        statusBar()->showMessage(tr("Another task is running; cancel it first"), 3000);
        return;
    }
    const RowGeometry rows = m_view->geometry();
    if (rows.rowCount() < 2) {
        statusBar()->showMessage(tr("Column statistics need at least two rows"), 3000);
        return;
    }
    // Rows / Columns selection: analyse the selected rows; otherwise all rows (up to 4 million).
    std::uint64_t first = 0, count = 4'000'000;
    if (const BitSelection sel = m_view->selection(); sel.mode != SelectionMode::Linear && !m_view->rowOrder() &&
                                                      sel.rowCount() >= 2) {
        first = sel.firstRow;
        count = sel.rowCount();
    }
    auto control = std::make_shared<JobControl>();
    auto stats = std::make_shared<ColumnStats>();
    auto task = std::make_shared<Task>();
    task->label = tr("Column statistics");
    task->control = control.get();
    task->owner = control;
    task->work = [source = m_source, rows, first, count, control, stats] {
        *stats = computeColumnStats(*source, rows, first, count, *control);
        JobResult r;
        r.cancelled = control->cancelled();
        return r;
    };
    task->done = [this, stats](const JobResult& r, double) {
        if (r.cancelled || stats->rows < 2) {
            return;
        }
        m_view->setColumnStats(stats);
        ColumnStatsDialog dialog(stats, this);
        if (dialog.exec() == QDialog::Accepted) {
            for (const ColumnSegment& seg : dialog.chosenSegments()) {
                addField(seg.offset, seg.length, segmentName(seg));
            }
        }
    };
    runTask(task);
}

void MainWindow::addFieldFromSelection() {
    if (!m_source || m_source->bitSize() == 0) {
        return;
    }
    const std::uint64_t rowBits = m_view->rowBits();
    const std::uint64_t shift = m_view->shift();
    // One field per selection (Ctrl adds selections): a column block is exactly a field; a stream selection
    // must lie inside one row.
    int added = 0, skipped = 0;
    for (const BitSelection& sel : m_view->selections()) {
        if (sel.mode == SelectionMode::Columns) {
            addField(sel.column, sel.columnBits);
            ++added;
            continue;
        }
        if (sel.mode == SelectionMode::Linear && sel.end > sel.start && sel.start >= shift &&
            (sel.start - shift) / rowBits == (sel.end - 1 - shift) / rowBits) {
            addField((sel.start - shift) % rowBits, sel.end - sel.start);
            ++added;
        } else {
            ++skipped;
        }
    }
    if (added == 0) {
        statusBar()->showMessage(tr("Select bits inside one row, or columns (drag across the ruler), to make a field"), 4000);
    } else if (skipped > 0) {
        statusBar()->showMessage(tr("Added %1 field(s); %2 selection(s) were not inside one row").arg(added).arg(skipped), 5000);
    }
}

void MainWindow::updateFieldMarks() {
    std::vector<BitView::FieldMark> marks;
    const int selected = m_fieldPanel->selectedField();
    int i = 0;
    for (const Field& f : m_fieldPanel->fields()) {
        marks.push_back({f.offset, f.length, f.color, f.name, i++ == selected});
    }
    m_view->setFields(std::move(marks));
    updateFieldValues();
}

void MainWindow::updateFieldValues() {
    if (!m_fieldPanel || m_fieldPanel->fields().empty()) {
        return;
    }
    const std::uint64_t rowBits = m_view->rowBits();
    const std::uint64_t shift = m_view->shift();
    const BitPos cursor = m_view->cursor();
    const BitPos frameStart = cursor >= shift ? shift + (cursor - shift) / rowBits * rowBits : shift;
    m_fieldPanel->updateValues(m_source.get(), frameStart, rowBits, m_view->bcdOptions());
}

void MainWindow::sortFrames() {
    if (!m_source || m_source->bitSize() == 0) {
        return;
    }
    std::vector<Field> fields = m_fieldPanel->fields();
    const std::size_t realFields = fields.size();
    const PacketLengths* packetLengths = currentLengths();
    if (packetLengths) {
        Field length;
        length.name = tr("Packet length");
        length.offset = 0;
        length.length = 1;
        fields.push_back(length); // the last entry: the packet length (not bits of the row)
    }
    if (fields.empty()) {
        QMessageBox::information(this, tr("Sort Frames"),
                                 tr("Define at least one field first: drag across the ruler above the data, "
                                    "or select bits in a row and press Ctrl+D."));
        return;
    }
    SortDialog dialog(fields, std::max(0, m_fieldPanel->selectedField()), this);
    if (dialog.exec() != QDialog::Accepted || dialog.keys().empty()) {
        return;
    }
    FrameSortOptions options;
    options.geometry = RowGeometry{m_source->bitSize(), m_view->rowBits(), m_view->shift()};
    options.uniqueKeys = dialog.uniqueKeys();
    QStringList names;
    for (const SortDialog::Key& k : dialog.keys()) {
        const Field& f = fields[static_cast<std::size_t>(k.field)];
        if (static_cast<std::size_t>(k.field) >= realFields) { // the packet length
            SortKey key;
            key.descending = k.descending;
            const auto& doc = m_docs[static_cast<std::size_t>(m_current)]->lengths;
            key.values = std::shared_ptr<const std::vector<std::uint64_t>>(doc, &doc->bits);
            options.keys.push_back(key);
            names << f.name + (k.descending ? QStringLiteral(" ↓") : QString());
            continue;
        }
        if (f.offset + f.length > m_view->rowBits()) {
            QMessageBox::warning(this, tr("Sort Frames"), tr("Field \"%1\" does not fit in the row width.").arg(f.name));
            return;
        }
        options.keys.push_back({f.offset, f.length, f.type, k.descending});
        names << f.name + (k.descending ? QStringLiteral(" ↓") : QString());
    }

    runFrameSort(options, names.join(", "), false);
}

void MainWindow::runFrameSort(const FrameSortOptions& options, const QString& by, bool newTab) {
    auto control = std::make_shared<JobControl>();
    auto result = std::make_shared<std::shared_ptr<FrameOrder>>();
    auto sorted = std::make_shared<std::shared_ptr<const BitSource>>();
    auto task = std::make_shared<Task>();
    task->label = tr("Sorting");
    task->control = control.get();
    task->owner = control;
    std::shared_ptr<const PacketLengths> lengths;
    if (m_current >= 0 && currentLengths()) lengths = m_docs[static_cast<std::size_t>(m_current)]->lengths;
    auto sortedLengths = std::make_shared<std::shared_ptr<const PacketLengths>>();
    task->work = [source = m_source, options, control, result, sorted, newTab, lengths, sortedLengths] {
        JobResult r = bd::sortFrames(*source, options, *result, *control);
        if (newTab && r.error.empty() && !control->cancelled() && *result) {
            // The rows in sorted order (bits before the first row and a partial last row are left out).
            const RowGeometry& g = options.geometry;
            BitWriter writer;
            const FrameOrder& order = **result;
            std::vector<std::uint64_t> frames;
            for (std::uint64_t row = 0; row < order.rowCount() && !control->cancelled(); ++row) {
                const std::uint64_t frame = order.frameAt(row);
                const std::uint64_t bits = g.bitsInRow(frame);
                if (bits < g.rowBits) continue;
                frames.push_back(frame);
                for (std::uint64_t i = 0; i < bits; i += 64) {
                    const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, bits - i));
                    writer.writeBits(readBits(*source, g.rowStart(frame) + i, n), n);
                }
            }
            if (writer.bitCount() > 0) *sorted = writer.finish("sorted");
            if (lengths) *sortedLengths = lengths->select(frames, g.rowBits); // the lengths move with their rows
        }
        r.cancelled = r.cancelled || control->cancelled();
        return r;
    };
    const bool unique = options.uniqueKeys;
    const QString docTitle = m_current >= 0 ? m_docs[static_cast<std::size_t>(m_current)]->title : QString();
    task->done = [this, result, sorted, sortedLengths, by, unique, newTab, docTitle,
                  geometry = options.geometry](const JobResult& r, double seconds) {
        if (!r.error.empty()) {
            QMessageBox::warning(this, tr("Sort"), QString::fromStdString(r.error));
            return;
        }
        if (r.cancelled || !*result) {
            statusBar()->showMessage(tr("Sort cancelled"), 3000);
            return;
        }
        const FrameOrder& order = **result;
        const QLocale loc;
        QString text = tr("Sorted by %1: %2 rows").arg(by, loc.toString(static_cast<qulonglong>(order.rowCount())));
        if (!unique) {
            text += tr(", %1 distinct keys").arg(loc.toString(static_cast<qulonglong>(order.distinctKeys())));
        } else {
            text += tr(" (one per key)");
        }
        if (newTab) {
            if (!*sorted) {
                statusBar()->showMessage(tr("No complete rows to sort"), 4000);
                return;
            }
            addDerivedDocument(*sorted, tr("%1 sorted by %2").arg(docTitle, by), text, {}, *sortedLengths);
            m_rowSpin->setValue(static_cast<int>(std::min<std::uint64_t>(geometry.rowBits, kMaxRowBits)));
            statusBar()->showMessage(text, 6000);
            return;
        }
        if (m_view->rowBits() != geometry.rowBits || m_view->shift() != geometry.shift) {
            statusBar()->showMessage(tr("Row width changed during the sort; result discarded"), 4000);
            return;
        }
        m_view->setRowOrder(*result);
        m_sortStatus->setText(text);
        statusBar()->showMessage(tr("Sorted in %1 s").arg(seconds, 0, 'f', 1), 4000);
    };
    runTask(task);
}

void MainWindow::runToolById(const char* id) {
    if (const ITool* tool = m_tools->find(id)) {
        runTool(tool);
    } else {
        QMessageBox::information(this, tr("Tools"), tr("The tool %1 is not available (is its plugin loaded?).").arg(QLatin1String(id)));
    }
}

void MainWindow::sortRowsBySelection() {
    if (!m_source || m_source->bitSize() == 0) {
        return;
    }
    if (jobRunning()) {
        statusBar()->showMessage(tr("Another task is running; cancel it first"), 3000);
        return;
    }
    // Keys: every selection that is a set of columns, or a stream selection inside one row, in selection order.
    const RowGeometry g = m_view->geometry();
    struct Key {
        std::uint64_t column, bits;
    };
    std::vector<Key> keys;
    for (const BitSelection& sel : m_view->selections()) {
        if (sel.mode == SelectionMode::Columns) {
            keys.push_back({sel.column, sel.columnBits});
        } else if (sel.mode == SelectionMode::Linear && m_view->isRealSelection(sel) && sel.start >= g.shift &&
                   g.rowOf(sel.start) == g.rowOf(sel.end - 1)) {
            keys.push_back({sel.start - g.rowStart(g.rowOf(sel.start)), sel.end - sel.start});
        }
    }
    const PacketLengths* packetLengths = currentLengths();
    if (keys.empty() && !packetLengths) {
        QMessageBox::information(this, tr("Sort Rows"),
                                 tr("Select the columns to sort by first: drag across the ruler (Ctrl+drag adds "
                                    "more columns as further keys)."));
        return;
    }
    if (keys.size() > 3) {
        QMessageBox::information(this, tr("Sort Rows"), tr("Select at most 3 column ranges (sort keys)."));
        return;
    }
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Sort Rows"));
    auto* grid = new QGridLayout;
    grid->addWidget(new QLabel(tr("<b>Key</b>"), &dialog), 0, 0);
    grid->addWidget(new QLabel(tr("<b>Bits</b>"), &dialog), 0, 1);
    grid->addWidget(new QLabel(tr("<b>Most significant bit</b>"), &dialog), 0, 2);
    grid->addWidget(new QLabel(tr("<b>Order</b>"), &dialog), 0, 3);
    QSettings settings;
    std::vector<QComboBox*> msb, order;
    for (std::size_t k = 0; k < keys.size(); ++k) {
        const int r = static_cast<int>(k) + 1;
        grid->addWidget(new QLabel(QString::number(r), &dialog), r, 0);
        grid->addWidget(new QLabel(tr("%1 – %2 (%3 bits)")
                                       .arg(shownIndex(keys[k].column))
                                       .arg(shownIndex(keys[k].column + keys[k].bits - 1))
                                       .arg(keys[k].bits),
                                   &dialog),
                        r, 1);
        auto* m = new QComboBox(&dialog);
        m->addItems({tr("Left (first bit)"), tr("Right (last bit)")});
        m->setCurrentIndex(settings.value(QStringLiteral("sortRows/msbRight%1").arg(k), 0).toInt());
        auto* o = new QComboBox(&dialog);
        o->addItems({tr("Ascending"), tr("Descending")});
        o->setCurrentIndex(settings.value(QStringLiteral("sortRows/descending%1").arg(k), 0).toInt());
        grid->addWidget(m, r, 2);
        grid->addWidget(o, r, 3);
        msb.push_back(m);
        order.push_back(o);
    }
    QComboBox* lengthUse = nullptr;
    QComboBox* lengthOrder = nullptr;
    if (packetLengths) { // the packet length as a further key
        const int r = static_cast<int>(keys.size()) + 1;
        grid->addWidget(new QLabel(tr("Packet length"), &dialog), r, 0, 1, 2);
        lengthUse = new QComboBox(&dialog);
        lengthUse->setObjectName("lengthKey");
        lengthUse->addItems({tr("Not used"), tr("First key"), tr("Last key")});
        lengthUse->setCurrentIndex(keys.empty() ? 1 : settings.value("sortRows/lengthKey", 0).toInt());
        lengthOrder = new QComboBox(&dialog);
        lengthOrder->setObjectName("lengthOrder");
        lengthOrder->addItems({tr("Ascending"), tr("Descending")});
        lengthOrder->setCurrentIndex(settings.value("sortRows/lengthDescending", 0).toInt());
        grid->addWidget(lengthUse, r, 2);
        grid->addWidget(lengthOrder, r, 3);
    }
    auto* unique = new QCheckBox(tr("Keep only the first row of each key"), &dialog);
    auto* viewOrder = new QRadioButton(tr("Show the rows sorted in this tab (Fields > Show File Order goes back)"), &dialog);
    auto* newTab = new QRadioButton(tr("Open the sorted rows in a new tab"), &dialog);
    (settings.value("sortRows/newTab", false).toBool() ? newTab : viewOrder)->setChecked(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Sort"));
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(tr("Rows are compared by key 1, then key 2, then key 3 (keys in the order you "
                                    "selected them)."),
                                 &dialog));
    layout->addLayout(grid);
    layout->addWidget(unique);
    layout->addWidget(viewOrder);
    layout->addWidget(newTab);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    FrameSortOptions options;
    options.geometry = RowGeometry{m_source->bitSize(), m_view->rowBits(), m_view->shift()};
    options.uniqueKeys = unique->isChecked();
    QStringList names;
    for (std::size_t k = 0; k < keys.size(); ++k) {
        SortKey key;
        key.offset = keys[k].column;
        key.bits = keys[k].bits;
        key.msbRight = msb[k]->currentIndex() == 1;
        key.descending = order[k]->currentIndex() == 1;
        options.keys.push_back(key);
        settings.setValue(QStringLiteral("sortRows/msbRight%1").arg(k), msb[k]->currentIndex());
        settings.setValue(QStringLiteral("sortRows/descending%1").arg(k), order[k]->currentIndex());
        names << tr("bits %1-%2").arg(shownIndex(key.offset)).arg(shownIndex(key.offset + key.bits - 1)) +
                     (key.msbRight ? tr(" (MSB right)") : QString()) + (key.descending ? QStringLiteral(" ↓") : QString());
    }
    if (lengthUse && lengthUse->currentIndex() > 0) {
        SortKey key;
        key.descending = lengthOrder->currentIndex() == 1;
        const auto& doc = m_docs[static_cast<std::size_t>(m_current)]->lengths;
        key.values = std::shared_ptr<const std::vector<std::uint64_t>>(doc, &doc->bits);
        const QString name = tr("packet length") + (key.descending ? QStringLiteral(" ↓") : QString());
        if (lengthUse->currentIndex() == 1) {
            options.keys.insert(options.keys.begin(), key);
            names.prepend(name);
        } else {
            options.keys.push_back(key);
            names << name;
        }
        if (!keys.empty()) settings.setValue("sortRows/lengthKey", lengthUse->currentIndex());
        settings.setValue("sortRows/lengthDescending", lengthOrder->currentIndex());
    }
    if (options.keys.empty()) {
        QMessageBox::information(this, tr("Sort Rows"), tr("Choose at least one key."));
        return;
    }
    settings.setValue("sortRows/newTab", newTab->isChecked());
    runFrameSort(options, names.join(", "), newTab->isChecked());
}

// ---- tools ------------------------------------------------------------------------------------------

void MainWindow::buildToolsMenu() {
    m_toolsMenu->clear();
    for (QMenu* old : m_toolsMenu->findChildren<QMenu*>(Qt::FindDirectChildrenOnly)) {
        old->deleteLater(); // submenus are children of the menu and survive clear()
    }
    std::map<QString, std::vector<const ITool*>> byCategory;
    byCategory[QStringLiteral("Voice")]; // the Voice Player, also without the voice plugin
    byCategory[QStringLiteral("DVB-S2")]; // BBFrame analysis and the transport stream analyzer
    byCategory[QStringLiteral("Framing")]; // Autocorrelation, also without the framing plugin
    for (const auto& tool : m_tools->tools()) {
        byCategory[QString::fromStdString(tool->info().category)].push_back(tool.get());
    }
    for (auto& [category, tools] : byCategory) {
        QMenu* sub = m_toolsMenu->addMenu(category);
        std::sort(tools.begin(), tools.end(), [](const ITool* a, const ITool* b) { return a->info().name < b->info().name; });
        for (const ITool* tool : tools) {
            QAction* a = sub->addAction(QString::fromStdString(tool->info().name) + QStringLiteral("..."), this,
                                        [this, tool] { runTool(tool); });
            a->setToolTip(QString::fromStdString(tool->info().description));
        }
        if (category == QStringLiteral("Bits")) {
            sub->addSeparator();
            sub->addAction(m_act.at("new-tab"));
            sub->addAction(m_act.at("delete-tab"));
        }
        if (category == QStringLiteral("DVB-S2") || category == QStringLiteral("Protocols")) {
            if (!m_act.count("bbframe")) {
                m_act["bbframe"] = new QAction(tr("&BBFrame Analysis..."), this);
                m_act["bbframe"]->setShortcut(QKeySequence(tr("Ctrl+Alt+B")));
                m_act["bbframe"]->setToolTip(tr("Find DVB-S2 baseband frames and the IP / TS / GSE encapsulation inside them"));
                connect(m_act["bbframe"], &QAction::triggered, this, &MainWindow::bbFrameAnalysis);
                m_act["ts-analyzer"] = new QAction(tr("&Transport Stream Analyzer..."), this);
                m_act["ts-analyzer"]->setShortcut(QKeySequence(tr("Ctrl+Alt+T")));
                m_act["ts-analyzer"]->setToolTip(tr("Services, PIDs and PSI / SI tables of an MPEG transport stream"));
                connect(m_act["ts-analyzer"], &QAction::triggered, this, &MainWindow::tsAnalyzer);
            }
            if (!sub->isEmpty()) sub->addSeparator();
            if (category == QStringLiteral("DVB-S2")) sub->addAction(m_act["bbframe"]);
            sub->addAction(m_act["ts-analyzer"]);
        }
        if (category == QStringLiteral("Voice")) {
            if (!m_act.count("voice")) {
                QAction* a = new QAction(tr("&Voice Player"), this);
                a->setShortcut(QKeySequence(tr("Ctrl+Shift+A")));
                a->setToolTip(tr("Play the selection as audio: linear PCM of any width, A-law or µ-law  (Ctrl+Shift+A)"));
                connect(a, &QAction::triggered, this, [this] {
                    m_voiceDock->show();
                    m_voiceDock->raise();
                });
                m_act["voice"] = a;
            }
            sub->addSeparator();
            sub->addAction(m_act["voice"]);
        }
        if (category == QStringLiteral("Framing")) {
            if (!m_act.count("autocorr")) {
                m_act["autocorr"] = new QAction(tr("&Autocorrelation..."), this);
                m_act["autocorr"]->setShortcut(QKeySequence(tr("Ctrl+Alt+R")));
                m_act["autocorr"]->setToolTip(tr("Correlation of the bits (as -1 / +1) with themselves at every lag: finds frame periods"));
                connect(m_act["autocorr"], &QAction::triggered, this, &MainWindow::autocorrelationTool);
            }
            if (!m_act.count("frame-finder")) {
                m_act["frame-finder"] = new QAction(tr("Find &Frame Structure..."), this);
                m_act["frame-finder"]->setShortcut(QKeySequence(tr("Ctrl+Alt+F")));
                m_act["frame-finder"]->setToolTip(tr("Frame length, frame start and sync word in one step"));
                connect(m_act["frame-finder"], &QAction::triggered, this, &MainWindow::findFrameStructureTool);
            }
            if (!sub->isEmpty()) sub->addSeparator();
            sub->addAction(m_act["frame-finder"]);
            sub->addAction(m_act["autocorr"]);
        }
        if (category == QStringLiteral("Frames")) {
            sub->addSeparator();
            sub->addAction(m_act.at("filter"));
            sub->addAction(m_act.at("sort-rows"));
            sub->addAction(m_act.at("insert-tab"));
        }
        sub->setToolTipsVisible(true);
    }
    m_toolsMenu->addSeparator();
    QMenu* recipes = m_toolsMenu->addMenu(tr("R&ecipes"));
    recipes->setToolTipsVisible(true);
    connect(recipes, &QMenu::aboutToShow, this, [this, recipes] { fillRecipesMenu(recipes); });
    fillRecipesMenu(recipes);
    QMenu* python = m_toolsMenu->addMenu(tr("P&ython"));
    // One console action for the window: the menu is rebuilt (e.g. after reloading Python tools), and a second
    // action with the same shortcut would make the shortcut ambiguous.
    if (!m_act.count("console")) {
        QAction* a = new QAction(tr("Python &Console"), this);
        a->setShortcut(QKeySequence(tr("Ctrl+Shift+P")));
        a->setIcon(lineIcon("console"));
        connect(a, &QAction::triggered, this, [this] {
            m_consoleDock->show();
            m_consoleDock->raise();
            m_console->focusInput();
        });
        m_act["console"] = a;
    }
    QAction* consoleAction = m_act["console"];
    python->addAction(consoleAction);
    if (m_mainToolBar && !m_consoleOnToolbar && PythonEngine::instance().isAvailable()) {
        consoleAction->setToolTip(tr("Python console  (Ctrl+Shift+P)"));
        m_mainToolBar->addAction(consoleAction);
        m_consoleOnToolbar = true;
    }
    python->addAction(tr("&Run Python Script..."), this, &MainWindow::runPythonScript);
    python->addAction(tr("Re&load Python Tools"), this, &MainWindow::reloadPythonTools);
    python->addAction(tr("&Agent-Written Tools..."), this, &MainWindow::manageAgentTools);
    python->addAction(tr("Open &Scripts Folder"), this, [this] {
        const QString dir = scriptFolders().value(1);
        QDir().mkpath(dir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });
    python->setEnabled(PythonEngine::instance().isAvailable());
    if (!PythonEngine::instance().isAvailable()) {
        std::string why;
        PythonEngine::instance().initialize(&why);
        python->setTitle(tr("Python (not available)"));
        python->setToolTip(QString::fromStdString(why));
    }
    m_toolsMenu->addAction(tr("&Plugins..."), this, &MainWindow::showPlugins);
}

void MainWindow::showPlugins() {
    QStringList lines;
    lines << tr("Plugin folders:");
    for (const QString& f : ToolRegistry::defaultPluginFolders()) {
        lines << QStringLiteral("  ") + QDir::toNativeSeparators(QDir::cleanPath(f)) +
                     (QDir(f).exists() ? QString() : tr("  (does not exist)"));
    }
    lines << QString() << tr("Plugins:");
    if (m_tools->messages().isEmpty()) {
        lines << tr("  none found");
    }
    for (const QString& m : m_tools->messages()) {
        lines << QStringLiteral("  ") + m;
    }
    lines << QString() << tr("%n tool(s) available in total.", nullptr, static_cast<int>(m_tools->tools().size()));
    QMessageBox box(QMessageBox::Information, tr("Plugins"), lines.join('\n'), QMessageBox::Ok, this);
    box.setDetailedText(tr("A plugin is a shared library exporting bitdigger_plugin_api_version() and "
                           "bitdigger_register_tools(). See src/plugin_api/BitDiggerPlugin.h and plugins/example."));
    box.exec();
}

void MainWindow::runTool(const ITool* tool) {
    if (!m_source || m_source->bitSize() == 0) {
        statusBar()->showMessage(tr("Open a file first"), 3000);
        return;
    }
    if (jobRunning()) {
        statusBar()->showMessage(tr("Another task is running; cancel it first"), 3000);
        return;
    }
    std::vector<FieldRef> fields;
    for (const Field& f : m_fieldPanel->fields()) {
        fields.push_back({f.name.toStdString(), f.offset, f.length});
    }
    const RowGeometry frames{m_source->bitSize(), m_view->rowBits(), m_view->shift()};
    // Rows / Columns selections (in file order) cover whole rows; a Columns block also passes its bits.
    SearchScope scope = scopeOf(m_view);
    std::uint64_t columnFirst = 0, columnBits = 0;
    if (const BitSelection sel = m_view->selection(); sel.mode != SelectionMode::Linear && !m_view->rowOrder() &&
                                                     m_view->hasUserSelection()) {
        const RowGeometry& g = m_view->geometry();
        scope.selectionStart = g.rowStart(sel.firstRow);
        scope.selectionEnd = g.rowStart(sel.lastRow) + g.bitsInRow(sel.lastRow);
        if (sel.mode == SelectionMode::Columns) {
            columnFirst = sel.column;
            columnBits = sel.columnBits;
        }
    }
    ToolInput preview{*m_source, 0, m_source->bitSize(), frames, fields};
    // The selected bits (up to 1024) fill Pattern parameters such as a sync word. The cursor alone (one display
    // unit) is not a selection.
    QString selectedBits;
    const bool realSelection = m_view->hasUserSelection();
    if (const auto sel = realSelection ? selectedBitsSource(1024) : nullptr; sel && sel->bitSize() > 0) {
        for (BitPos i = 0; i < sel->bitSize(); ++i) {
            selectedBits += readBit(*sel, i) ? QLatin1Char('1') : QLatin1Char('0');
        }
    }
    ToolDialog dialog(*tool, preview, scope.selectionStart, scope.selectionEnd, this, selectedBits);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const ParamValues params = dialog.values();
    const bool selectionOnly = dialog.selectionOnly();
    const BitPos begin = selectionOnly ? scope.selectionStart : 0;
    const BitPos end = selectionOnly ? scope.selectionEnd : m_source->bitSize();
    if (!selectionOnly) {
        columnFirst = columnBits = 0;
    }
    const QString toolName = QString::fromStdString(tool->info().name);
    const QString docTitle = m_current >= 0 ? m_docs[static_cast<std::size_t>(m_current)]->title : QString();
    // The output remembers how it was made: the parent's steps plus this one (Tools > Recipes).
    QJsonArray recipe = m_current >= 0 ? m_docs[static_cast<std::size_t>(m_current)]->recipe : QJsonArray();
    {
        ToolInput stepInput{*m_source, begin, end, frames, fields};
        stepInput.columnFirst = columnFirst;
        stepInput.columnBits = columnBits;
        recipe.append(recipeStep(*tool, params, stepInput, selectionOnly));
    }

    struct Output {
        std::shared_ptr<const BitSource> bits;
        std::string report;
        std::string name;
        std::uint64_t rowBits = 0;
        std::shared_ptr<const PacketLengths> lengths;
    };
    auto output = std::make_shared<Output>();
    auto control = std::make_shared<JobControl>();
    control->setTotal(end - begin);
    std::shared_ptr<const PacketLengths> inLengths;
    if (m_current >= 0 && currentLengths()) inLengths = m_docs[static_cast<std::size_t>(m_current)]->lengths;
    auto task = std::make_shared<Task>();
    task->label = toolName;
    task->control = control.get();
    task->owner = control;
    task->work = [tool, source = m_source, begin, end, frames, fields, params, control, output, columnFirst, columnBits, inLengths,
                  base = static_cast<std::uint64_t>(indexBase()),
                  name = toolName.toStdString()] {
        ToolInput input{*source, begin, end, frames, fields};
        input.columnFirst = columnFirst;
        input.columnBits = columnBits;
        input.indexBase = base;
        if (inLengths) input.rowLengths = &inLengths->bits;
        BitWriter writer;
        ToolOutput out{writer, {}, {}, 0, {}};
        tool->run(input, params, out, *control);
        JobResult r;
        r.cancelled = control->cancelled();
        if (!r.cancelled && writer.bitCount() > 0) {
            output->bits = writer.finish(out.outputName.empty() ? name : out.outputName);
        }
        output->report = out.report;
        output->name = out.outputName;
        output->rowBits = out.rowBits;
        output->lengths = makePacketLengths(out.rowBits ? out.rowBits : frames.rowBits, std::move(out.rowLengths));
        return r;
    };
    task->done = [this, output, toolName, docTitle, recipe, toolId = QString::fromStdString(tool->info().id)](const JobResult& r, double seconds) {
        // Counted, so agent-written tools that keep being used can be offered as permanent tools.
        agent::recordToolRun(toolId, false, r.error.empty() && !r.cancelled, docTitle);
        QTimer::singleShot(0, this, &MainWindow::suggestPromotions);
        if (!r.error.empty()) {
            QMessageBox::warning(this, toolName, QString::fromStdString(r.error));
            return;
        }
        if (r.cancelled) {
            statusBar()->showMessage(tr("%1 cancelled").arg(toolName), 3000);
            return;
        }
        if (output->bits) {
            const QString what = output->name.empty() ? toolName : QString::fromStdString(output->name);
            addDerivedDocument(output->bits, tr("%1 of %2").arg(what, docTitle),
                               tr("%1 applied to %2").arg(toolName, docTitle), recipe, output->lengths);
            if (output->rowBits > 0) {
                m_rowSpin->setValue(static_cast<int>(std::min<std::uint64_t>(output->rowBits, kMaxRowBits)));
            }
            statusBar()->showMessage(tr("%1: %L2 bits in %3 s").arg(toolName).arg(output->bits->bitSize()).arg(seconds, 0, 'f', 1),
                                     5000);
        }
        if (!output->bits && output->rowBits > 0) {
            // A tool without output data may suggest a row width for the current document (frame period finder).
            m_rowSpin->setValue(static_cast<int>(std::min<std::uint64_t>(output->rowBits, kMaxRowBits)));
        }
        if (!output->report.empty()) {
            showReport(this, toolName, QString::fromStdString(output->report));
        } else if (!output->bits) {
            QMessageBox::information(this, toolName, tr("The tool produced no output."));
        }
    };
    runTask(task);
}

void MainWindow::savePacketsAs() {
    const PacketLengths* lengths = currentLengths();
    if (!m_source || !lengths) {
        QMessageBox::information(this, tr("Save Packets"),
                                 tr("This tab's rows are not packets with known lengths. Tools such as IPv4 Packet Search, "
                                    "HDLC / PPP Decode or BBFrame Extract open packets, and Fields > Set Packet Lengths "
                                    "from Field marks rows as packets."));
        return;
    }
    QString filter;
    const QString raw = tr("Packets one after the other, without padding (*.bin)");
    const QString pcapIp = tr("PCAP, raw IP packets (*.pcap)");
    const QString pcapEth = tr("PCAP, Ethernet frames (*.pcap)");
    const QString title = m_current >= 0 ? m_docs[static_cast<std::size_t>(m_current)]->title : QString();
    QString path = QFileDialog::getSaveFileName(this, tr("Save Packets As"), title + QStringLiteral(".bin"),
                                                QStringList{raw, pcapIp, pcapEth}.join(QStringLiteral(";;")), &filter);
    if (path.isEmpty()) return;
    const RowGeometry& g = m_view->geometry();
    std::vector<std::vector<std::uint8_t>> packets;
    std::uint64_t partial = 0;
    for (std::uint64_t r = 0; r < g.rowCount(); ++r) {
        const std::uint64_t bits = std::min(lengths->at(r), g.bitsInRow(r));
        std::vector<std::uint8_t> p((bits + 7) / 8, 0);
        for (std::uint64_t i = 0; i < bits; i += 8) {
            const auto n = static_cast<unsigned>(std::min<std::uint64_t>(8, bits - i));
            p[i / 8] = static_cast<std::uint8_t>(readBits(*m_source, g.rowStart(r) + i, n) << (8 - n));
        }
        partial += bits % 8 != 0;
        packets.push_back(std::move(p));
    }
    QByteArray bytes;
    if (filter == raw || (!filter.startsWith(QStringLiteral("PCAP")) && !path.endsWith(QStringLiteral(".pcap"), Qt::CaseInsensitive))) {
        for (const auto& p : packets) bytes.append(reinterpret_cast<const char*>(p.data()), static_cast<qsizetype>(p.size()));
    } else {
        const auto pcap = pcapFile(packets, filter == pcapEth ? 1 : 101);
        bytes = QByteArray(reinterpret_cast<const char*>(pcap.data()), static_cast<qsizetype>(pcap.size()));
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(bytes) != bytes.size()) {
        QMessageBox::warning(this, tr("Save Packets"), file.errorString());
        return;
    }
    statusBar()->showMessage(tr("Saved %L1 packets to %2%3")
                                 .arg(packets.size())
                                 .arg(QDir::toNativeSeparators(path))
                                 .arg(partial ? tr(" (%1 not whole bytes: padded with zero bits)").arg(partial) : QString()),
                             5000);
}

void MainWindow::saveDataAs() {
    if (!m_source || m_source->bitSize() == 0) {
        return;
    }
    const QString path = QFileDialog::getSaveFileName(this, tr("Save Data As"),
                                                      m_current >= 0 ? m_docs[static_cast<std::size_t>(m_current)]->title + ".bin"
                                                                     : QString(),
                                                      tr("All files (*)"));
    if (path.isEmpty()) {
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, tr("Save Data As"), file.errorString());
        return;
    }
    // Writes the bits as displayed (bit order / inversion applied). A partial last byte is padded with zeros.
    const std::uint64_t bits = m_source->bitSize();
    const std::uint64_t bytes = (bits + 7) / 8;
    constexpr std::uint64_t kChunk = 1u << 20;
    QProgressDialog progress(tr("Saving..."), tr("Cancel"), 0, static_cast<int>(bytes / kChunk + 1), this);
    progress.setMinimumDuration(500);
    QByteArray buffer;
    for (std::uint64_t at = 0; at < bytes; at += kChunk) {
        const std::uint64_t n = std::min(kChunk, bytes - at);
        buffer.resize(static_cast<qsizetype>(n));
        for (std::uint64_t i = 0; i < n; ++i) {
            buffer[static_cast<qsizetype>(i)] = static_cast<char>(readByte(*m_source, at + i));
        }
        if (at + n == bytes && bits % 8) {
            buffer[static_cast<qsizetype>(n - 1)] =
                static_cast<char>(static_cast<std::uint8_t>(buffer[static_cast<qsizetype>(n - 1)]) & (0xFF00 >> (bits % 8)));
        }
        if (file.write(buffer) != buffer.size()) {
            QMessageBox::warning(this, tr("Save Data As"), file.errorString());
            return;
        }
        progress.setValue(static_cast<int>(at / kChunk));
        if (progress.wasCanceled()) {
            file.remove();
            return;
        }
    }
    if (EditableSource* e = currentEditable()) {
        m_docs[static_cast<std::size_t>(m_current)]->savedRevision = e->revision();
    }
    statusBar()->showMessage(tr("Saved %1").arg(QDir::toNativeSeparators(path)), 4000);
}

// ---- Python ---------------------------------------------------------------------------------------

QStringList MainWindow::scriptFolders() const {
    QStringList folders{QCoreApplication::applicationDirPath() + "/scripts",
                        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/scripts"};
    const QString env = qEnvironmentVariable("BITDIGGER_SCRIPT_PATH");
    if (!env.isEmpty()) {
        folders += env.split(QDir::listSeparator(), Qt::SkipEmptyParts);
    }
    return folders;
}

void MainWindow::setupPython() {
    PythonEngine::setModuleDirectory(QCoreApplication::applicationDirPath().toUtf8().toStdString());
    auto& engine = PythonEngine::instance();
    std::string error;
    if (!engine.initialize(&error)) {
        m_tools->addMessages({tr("Python scripting: not available (%1)").arg(QString::fromStdString(error))});
        return;
    }
    PythonEngine::Host host;
    host.currentData = [this] { return m_source; };
    host.selection = [this] { return std::pair<BitPos, BitPos>{m_view->selectionStart(), m_view->selectionEnd()}; };
    host.cursor = [this] { return m_view->cursor(); };
    host.frames = [this] {
        return RowGeometry{m_source ? m_source->bitSize() : 0, m_view->rowBits(), m_view->shift()};
    };
    host.fields = [this] {
        std::vector<FieldRef> fields;
        for (const Field& f : m_fieldPanel->fields()) {
            fields.push_back({f.name.toStdString(), f.offset, f.length});
        }
        return fields;
    };
    host.openData = [this](std::shared_ptr<const BitSource> bits, const std::string& name, std::uint64_t frameBits,
                           std::vector<std::uint64_t> packetLengths) {
        addDerivedDocument(std::move(bits), QString::fromStdString(name), tr("Created from the Python console"), {},
                           frameBits > 0 ? makePacketLengths(frameBits, std::move(packetLengths)) : nullptr);
        if (frameBits > 0) {
            m_rowSpin->setValue(static_cast<int>(std::min<std::uint64_t>(frameBits, kMaxRowBits)));
        }
    };
    host.packetLengths = [this] {
        const PacketLengths* l = currentLengths();
        return l ? l->bits : std::vector<std::uint64_t>{};
    };
    host.setFrames = [this](std::uint64_t frameBits, std::uint64_t shift) {
        if (frameBits > 0) {
            m_rowSpin->setValue(static_cast<int>(std::min<std::uint64_t>(frameBits, kMaxRowBits)));
        }
        m_shiftSpin->setValue(static_cast<int>(std::min<std::uint64_t>(shift, static_cast<std::uint64_t>(m_shiftSpin->maximum()))));
    };
    host.select = [this](BitPos start, std::uint64_t length) {
        m_view->selectRange(start, std::max<std::uint64_t>(length, 1));
    };
    engine.setHost(host);
    reloadPythonTools();
}

void MainWindow::reloadPythonTools() {
    auto& engine = PythonEngine::instance();
    if (!engine.isAvailable()) {
        return;
    }
    if (jobRunning()) {
        statusBar()->showMessage(tr("Wait for the running task before reloading Python tools"), 3000);
        return;
    }
    for (const std::string& id : m_pythonToolIds) {
        m_tools->remove(id);
    }
    m_pythonToolIds.clear();

    // Collect the new tools first to remember their ids.
    struct Collect : ToolSink {
        std::vector<std::unique_ptr<ITool>> tools;
        void add(std::unique_ptr<ITool> t) override { tools.push_back(std::move(t)); }
    } collect;
    std::vector<std::string> folders;
    for (const QString& f : scriptFolders()) {
        folders.push_back(f.toStdString());
    }
    QStringList messages;
    for (const std::string& m : engine.loadToolScripts(folders, collect)) {
        messages << QString::fromStdString(m);
    }
    for (auto& tool : collect.tools) {
        const std::string id = tool->info().id;
        const std::size_t before = m_tools->tools().size();
        m_tools->add(std::move(tool));
        if (m_tools->tools().size() > before) {
            m_pythonToolIds.push_back(id);
        }
    }
    m_tools->addMessages(messages);
    syncAgentToolRecords();
    if (m_toolsMenu) {
        buildToolsMenu();
        // Name the files, so a tool that is still there can be traced to its script.
        QStringList files;
        for (const QString& m : messages) {
            if (!m.contains(QStringLiteral(": 0 Python"))) files << m.section(QLatin1Char(':'), 0, 0);
        }
        statusBar()->showMessage(tr("Loaded %n Python tool(s)", nullptr, static_cast<int>(m_pythonToolIds.size())) +
                                     (files.isEmpty() ? QString() : tr(" from %1").arg(files.join(QStringLiteral(", ")))),
                                 8000);
        for (const QString& m : messages) {
            if (m.contains(QStringLiteral("error"))) {
                m_consoleDock->show();
                m_console->appendOutput(m + '\n');
            }
        }
    }
}

void MainWindow::runPythonScript() {
    const QString path = QFileDialog::getOpenFileName(this, tr("Run Python Script"), scriptFolders().value(1),
                                                      tr("Python scripts (*.py)"));
    if (path.isEmpty()) {
        return;
    }
    m_consoleDock->show();
    m_consoleDock->raise();
    m_console->appendOutput(tr("# running %1\n").arg(QDir::toNativeSeparators(path)));
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const std::string out = PythonEngine::instance().runFile(path.toStdString());
    QApplication::restoreOverrideCursor();
    m_console->appendOutput(QString::fromStdString(out));
}

void MainWindow::showFileOrder() {
    m_view->setRowOrder(nullptr);
}

void MainWindow::showContextMenu(const QPoint& globalPos) {
    QMenu menu(this);
    const bool data = m_source && m_source->bitSize() > 0;
    menu.addAction(lineIcon("copy"), tr("Copy"), QKeySequence::Copy, this, &MainWindow::copySelection)->setEnabled(data);
    QMenu* copyAs = createCopyMenu(&menu);
    copyAs->setTitle(tr("Copy As"));
    copyAs->setEnabled(data);
    menu.addMenu(copyAs);
    menu.addAction(m_act.at("new-tab"));
    menu.addAction(m_act.at("delete-tab"));
    menu.addAction(m_act.at("sel-range"));
    QMenu* editBits = menu.addMenu(tr("Edit Bits"));
    editBits->setEnabled(data);
    for (const char* name : {"edit-invert", "edit-zero", "edit-one", "edit-write", "edit-insert", "edit-delete"}) {
        editBits->addAction(m_act.at(name));
    }
    menu.addSeparator();
    menu.addAction(tr("Add Bookmark"), QKeySequence(tr("Ctrl+B")), this, &MainWindow::addBookmark)->setEnabled(data);
    menu.addAction(tr("Add Field from Selection"), QKeySequence(tr("Ctrl+D")), this, &MainWindow::addFieldFromSelection)
        ->setEnabled(data);
    menu.addAction(tr("Sort Frames by Fields..."), this, &MainWindow::sortFrames)->setEnabled(data);
    if (m_view->rowOrder()) {
        menu.addAction(tr("Show File Order"), this, &MainWindow::showFileOrder);
    }
    menu.addSeparator();
    menu.addAction(tr("Inspect Selection"), this, [this] {
        m_inspectorDock->show();
        m_inspectorDock->raise();
    });
    menu.exec(globalPos);
}

} // namespace bd
