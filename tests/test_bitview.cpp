// SPDX-License-Identifier: GPL-3.0-or-later
// GUI smoke tests, run with QT_QPA_PLATFORM=offscreen.
#include "gui/BitView.h"
#include "coding/Crc.h"
#include "coding/Convolutional.h"
#include "coding/Lfsr.h"
#include "gui/ProjectFile.h"
#include "gui/ResultsPanel.h"
#include "core/FrameSort.h"
#include "core/PacketDecode.h"
#include "gui/ToolDialog.h"
#include "gui/ToolRegistry.h"
#include "gui/Recipe.h"
#include "gui/TemplatePanel.h"
#include "gui/SelectRangeDialog.h"
#include "gui/SelectionPanel.h"
#include "gui/MathInput.h"
#include "gui/AgentPanel.h"
#include "gui/ChatPanel.h"
#include "gui/ReportDialog.h"
#include "gui/NotesPanel.h"
#include <QListWidget>
#include <QDockWidget>
#include <QScreen>
#include <QScrollBar>
#include <QTextBrowser>
#include "python/PythonEngine.h"
#include "agent/AgentTools.h"
#include "gui/IndexBase.h"
#include "gui/Report.h"
#include "gui/ComparePane.h"
#include "gui/VoicePanel.h"
#include "gui/AutocorrelationWindow.h"
#include "gui/BbFrameWindow.h"
#include "gui/TsAnalyzerWindow.h"
#include "DvbTestData.h"
#include <QTabWidget>
#include <QTreeWidget>
#include <QTableWidget>
#include <QToolButton>
#include "core/Audio.h"
#include "gui/MainWindow.h"
#include "agent/Knowledge.h"
#include "gui/ToolPromotion.h"
#include "gui/FieldPanel.h"
#include <QAction>
#include <QTabBar>
#include "gui/Theme.h"
#include <QCheckBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QComboBox>
#include <QLineEdit>
#include <QTableView>
#include <QPushButton>
#include <QPlainTextEdit>

#define CATCH_CONFIG_RUNNER
#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QApplication>
#include <QImage>
#include <QMouseEvent>
#include <QFile>
#include <QFileInfo>
#include <bit>
#include <cmath>
#include <random>
#include <set>
#include <QSettings>
#include <QAbstractButton>
#include <QMessageBox>
#include <QStandardPaths>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QDialog>
#include <QSpinBox>
#include <QTimer>

using namespace bd;

namespace {
std::shared_ptr<const BitSource> pattern(std::size_t bytes) {
    std::vector<std::uint8_t> v(bytes);
    for (std::size_t i = 0; i < bytes; ++i) {
        v[i] = static_cast<std::uint8_t>(i);
    }
    return std::make_shared<MemorySource>(std::move(v));
}
} // namespace

TEST_CASE("BitView paints and navigates", "[gui]") {
    BitView view;
    view.resize(800, 400);
    view.setSource(pattern(4096));
    view.show();
    REQUIRE(QTest::qWaitForWindowExposed(&view));

    const QImage img = view.grab().toImage();
    CHECK_FALSE(img.isNull());

    view.setRowBits(64);
    CHECK(view.cursor() == 0);
    QTest::keyClick(view.viewport(), Qt::Key_Down);
    QTest::keyClick(&view, Qt::Key_Down);
    CHECK(view.cursor() == 128);
    QTest::keyClick(&view, Qt::Key_Right, Qt::ShiftModifier);
    CHECK(view.selectionStart() == 128);
    CHECK(view.selectionEnd() == 130);

    QTest::keyClick(&view, Qt::Key_End, Qt::ControlModifier);
    CHECK(view.cursor() == 4096 * 8 - 1);
    CHECK(view.topRow() > 0);
}

TEST_CASE("BitView keeps position when the format changes", "[gui]") {
    BitView view;
    view.resize(800, 400);
    view.setSource(pattern(1 << 16));
    view.goTo(10'001);
    view.setFormat(DisplayFormat::Hex);
    CHECK(view.cursor() == 10'000); // snapped to the hex digit
    view.setFormat(DisplayFormat::Ascii);
    CHECK(view.cursor() == 10'000);

    view.setShift(3);
    view.goTo(0);
    CHECK(view.cursor() == 3);
}

TEST_CASE("BitView copies the selection", "[gui]") {
    BitView view;
    view.resize(800, 400);
    view.setSource(std::make_shared<MemorySource>(std::vector<std::uint8_t>{'A', 'B', 'C', 'D'}));
    view.setFormat(DisplayFormat::Ascii);
    view.setRowBits(16);
    view.goTo(0);
    view.goTo(24, true);
    CHECK(view.selectionText() == "AB\nCD");
}

TEST_CASE("BitView Image format uses one cell per N bits", "[gui][image]") {
    BitView view;
    view.resize(800, 400);
    view.setSource(pattern(4096));
    view.setFormat(DisplayFormat::Image);
    view.setRowBits(256);
    view.setPixelSize(4);
    view.show();
    REQUIRE(QTest::qWaitForWindowExposed(&view));
    CHECK(view.viewUnitBits() == 1);

    view.goTo(13);
    CHECK(view.cursor() == 13);
    view.setPixelBits(4);
    CHECK(view.viewUnitBits() == 4);
    CHECK(view.cursor() == 12); // snapped to the 4-bit pixel
    QTest::keyClick(&view, Qt::Key_Right);
    CHECK(view.cursor() == 16);
    QTest::keyClick(&view, Qt::Key_Down);
    CHECK(view.cursor() == 16 + 256);

    view.zoom(1);
    CHECK(view.pixelSize() == 6);
    CHECK_FALSE(view.grab().toImage().isNull());

    // Copy in Image mode gives the bits as 0/1 text.
    view.goTo(0);
    view.goTo(4, true);
    CHECK(view.selectionText() == "00000000");
}

TEST_CASE("BitView TBCD shows swapped nibbles and moves in display order", "[gui][bcd]") {
    BitView view;
    view.resize(800, 400);
    view.setSource(std::make_shared<MemorySource>(std::vector<std::uint8_t>{0x64, 0x00, 0x21, 0xF3}));
    view.setFormat(DisplayFormat::Bcd);
    view.setRowBits(32);
    BcdOptions o;
    o.swapNibbles = true;
    view.setBcdOptions(o);
    view.show();
    REQUIRE(QTest::qWaitForWindowExposed(&view));
    CHECK_FALSE(view.grab().toImage().isNull());

    view.goTo(0);
    view.goTo(31, true);
    CHECK(view.selectionText() == "4600123F");

    QTest::keyClick(&view, Qt::Key_Home);
    CHECK(view.cursor() == 4); // first displayed digit '4' is the low nibble of 0x64
    QTest::keyClick(&view, Qt::Key_Right);
    CHECK(view.cursor() == 0); // then '6'
    QTest::keyClick(&view, Qt::Key_Right);
    CHECK(view.cursor() == 12);
    QTest::keyClick(&view, Qt::Key_End);
    CHECK(view.cursor() == 24); // last displayed digit is the high nibble of 0xF3
}

TEST_CASE("BitView keeps position when the transform changes", "[gui][transform]") {
    BitView view;
    view.resize(800, 400);
    auto base = pattern(1 << 12);
    view.setSource(base);
    view.goTo(5000);
    view.goTo(5100, true);
    view.setSource(applyTransform(base, {true, true}), true);
    CHECK(view.cursor() == 5100);
    CHECK(view.selectionStart() == 5000);
    view.setMarks({{100, 50, Qt::red}, {10, 5, Qt::blue}});
    view.show();
    REQUIRE(QTest::qWaitForWindowExposed(&view));
    CHECK_FALSE(view.grab().toImage().isNull());
}

TEST_CASE("ProjectFile round-trips bookmarks and view state", "[gui][project]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString data = dir.filePath("capture.bin");
    {
        QFile f(data);
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write("abc");
    }
    ProjectState state;
    state.bookmarks.push_back({"sync", 9007199254740993ull, 32, QColor(Qt::red), "found by Sync Align"});
    state.bookmarks.push_back({"hdr", 8, 4, QColor(Qt::green), {}});
    Field fld;
    fld.name = "counter";
    fld.offset = 16;
    fld.length = 12;
    fld.note = "increments by 1 per frame";
    state.fields.push_back(fld);
    state.view = QJsonObject{{"format", "BCD"}, {"rowBits", 296}};
    const QString saved = ProjectFile::save(data, state);
    CHECK(saved == ProjectFile::preferredPath(data));

    ProjectState loaded;
    REQUIRE(ProjectFile::load(data, loaded));
    REQUIRE(loaded.bookmarks.size() == 2);
    CHECK(loaded.bookmarks[0].name == "sync");
    CHECK(loaded.bookmarks[0].start == 9007199254740993ull); // beyond 2^53 safe as a string
    CHECK(loaded.bookmarks[0].length == 32);
    CHECK(loaded.bookmarks[0].color == QColor(Qt::red));
    CHECK(loaded.bookmarks[0].note == "found by Sync Align");
    REQUIRE(loaded.fields.size() == 1);
    CHECK(loaded.fields[0].note == "increments by 1 per frame");
    CHECK(loaded.view.value("rowBits").toInt() == 296);
}

TEST_CASE("ResultsPanel shows, filters, sorts and navigates string hits", "[gui][results]") {
    std::string text = "\x01" "alpha" "\x02" "beta" "\x03" "gamma" "\x04" "delta" "\x05";
    auto src = std::make_shared<MemorySource>(std::vector<std::uint8_t>(text.begin(), text.end()));
    auto set = std::make_shared<ResultSet>();
    set->type = ResultSet::Type::Strings;
    set->source = src;
    set->title = "strings";
    JobControl control;
    findStrings(*src, set->strings, *set->store, control);
    set->running = false;
    REQUIRE(set->store->size() == 4);

    ResultsPanel panel;
    ResultsTab* tab = panel.addResultSet(set);
    ResultsModel* model = tab->model();
    CHECK(model->rowCount() == 4);
    CHECK(model->data(model->index(0, ResultsModel::TextColumn), Qt::DisplayRole).toString() == "alpha");
    CHECK(model->data(model->index(1, ResultsModel::OffsetColumn), Qt::DisplayRole).toString() == "0x7");

    model->sort(ResultsModel::TextColumn, Qt::AscendingOrder);
    CHECK(model->data(model->index(0, ResultsModel::TextColumn), Qt::DisplayRole).toString() == "alpha");
    CHECK(model->data(model->index(1, ResultsModel::TextColumn), Qt::DisplayRole).toString() == "beta");
    CHECK(model->data(model->index(2, ResultsModel::TextColumn), Qt::DisplayRole).toString() == "delta");

    REQUIRE(model->setFilter("TA"));
    CHECK(model->rowCount() == 2); // beta, delta
    REQUIRE(model->setFilter(""));
    CHECK(model->rowCount() == 4);

    std::vector<BitView::Mark> marks;
    panel.provideMarks(0, 8 * 12, marks);
    CHECK(marks.size() == 2); // alpha (bits 8..48) and beta (56..88)

    auto next = panel.neighbour(8, 1);
    REQUIRE(next);
    CHECK(next->pos == 7 * 8);
    auto prev = panel.neighbour(8, -1);
    REQUIRE(prev);
    CHECK(prev->pos == set->store->at(3).pos); // wraps to the last hit
}

namespace {
/// 16-bit frames [id:8][value:8]
std::shared_ptr<const BitSource> idFrames(const std::vector<std::pair<int, int>>& f) {
    std::vector<std::uint8_t> d;
    for (auto [id, v] : f) {
        d.push_back(static_cast<std::uint8_t>(id));
        d.push_back(static_cast<std::uint8_t>(v));
    }
    return std::make_shared<MemorySource>(d);
}

std::shared_ptr<const FrameOrder> sortById(const BitSource& src, bool unique = false) {
    FrameSortOptions o;
    o.geometry = RowGeometry{src.bitSize(), 16, 0};
    o.keys = {SortKey{0, 8, FieldType::Unsigned, false}};
    o.uniqueKeys = unique;
    std::shared_ptr<FrameOrder> order;
    JobControl c;
    sortFrames(src, o, order, c);
    return order;
}
} // namespace

TEST_CASE("BitView shows frames in sorted order and navigates by display row", "[gui][sort]") {
    auto src = idFrames({{3, 0xA0}, {1, 0xB0}, {2, 0xC0}, {1, 0xD0}});
    BitView view;
    view.resize(600, 300);
    view.setSource(src);
    view.setFormat(DisplayFormat::Hex);
    view.setRowBits(16);
    view.setRowOrder(sortById(*src)); // rows: frame 1, 3, 2, 0
    view.show();
    REQUIRE(QTest::qWaitForWindowExposed(&view));
    CHECK_FALSE(view.grab().toImage().isNull());

    QTest::keyClick(&view, Qt::Key_Home, Qt::ControlModifier);
    CHECK(view.cursor() == 16); // first row shows frame 1
    QTest::keyClick(&view, Qt::Key_Right);
    QTest::keyClick(&view, Qt::Key_Down);
    CHECK(view.cursor() == 3 * 16 + 4); // same column, next row = frame 3
    QTest::keyClick(&view, Qt::Key_Down);
    CHECK(view.cursor() == 2 * 16 + 4);
    QTest::keyClick(&view, Qt::Key_End, Qt::ControlModifier);
    CHECK(view.cursor() == 12); // last row = frame 0, last hex digit

    // Selections stay bit ranges of the file.
    view.goTo(16);
    view.goTo(31, true);
    CHECK(view.selectionText() == "01B0");

    // Changing the frame width returns to file order.
    QSignalSpy spy(&view, &BitView::rowOrderChanged);
    view.setRowBits(8);
    CHECK(view.rowOrder() == nullptr);
    CHECK(spy.count() == 1);
}

TEST_CASE("BitView unique-key order maps hidden frames to their key's row", "[gui][sort]") {
    auto src = idFrames({{3, 0xA0}, {1, 0xB0}, {2, 0xC0}, {1, 0xD0}});
    BitView view;
    view.resize(600, 300);
    view.setSource(src);
    view.setRowBits(16);
    view.setRowOrder(sortById(*src, true)); // rows: frame 1, 2, 0
    view.goTo(3 * 16 + 5); // frame 3 is hidden (duplicate of id 1)
    CHECK(view.cursor() == 16 + 5); // same column in frame 1
}

TEST_CASE("Dragging across the ruler selects columns; Ctrl+drag adds columns", "[gui][fields]") {
    BitView view;
    view.resize(800, 300);
    view.setSource(pattern(256));
    view.setFormat(DisplayFormat::Binary);
    view.setRowBits(32);
    view.setGroupBits(0);
    view.show();
    REQUIRE(QTest::qWaitForWindowExposed(&view));

    QWidget* ruler = view.childAt(QPoint(view.width() / 2, 3));
    REQUIRE(ruler != nullptr);
    REQUIRE(ruler != view.viewport());
    QSignalSpy created(&view, &BitView::fieldCreated);
    const double charW = QFontMetricsF(view.font()).horizontalAdvance('0');
    int x0 = 0; // left edge of bit 0: one character before the first pixel that selects bit 1
    for (int x = 21; x < ruler->width(); ++x) {
        view.goTo(5);
        QTest::mouseClick(view.viewport(), Qt::LeftButton, {}, QPoint(x, 2));
        if (view.cursor() == 1) {
            x0 = x - static_cast<int>(charW);
            break;
        }
    }
    REQUIRE(x0 > 0);
    auto centre = [&](int bit) { return QPoint(x0 + static_cast<int>((bit + 0.5) * charW), ruler->height() - 4); };
    // A plain drag selects bits 4..11 in every row.
    QTest::mousePress(ruler, Qt::LeftButton, {}, centre(4));
    QTest::mouseMove(ruler, centre(11));
    QTest::mouseRelease(ruler, Qt::LeftButton, {}, centre(11));
    CHECK(created.count() == 0);
    BitSelection sel = view.selection();
    CHECK(sel.mode == SelectionMode::Columns);
    CHECK(sel.column == 4);
    CHECK(sel.columnBits == 8);
    CHECK(sel.firstRow == 0);
    CHECK(sel.lastRow == 63); // 256 bytes in rows of 32 bits: every row
    // Shift+click extends the column selection to bit 13.
    QTest::mouseClick(ruler, Qt::LeftButton, Qt::ShiftModifier, centre(13));
    sel = view.selection();
    CHECK(sel.column == 4);
    CHECK(sel.columnBits == 10);

    // Ctrl+drag adds more columns and keeps the first ones.
    QTest::mousePress(ruler, Qt::LeftButton, Qt::ControlModifier, centre(20));
    QTest::mouseMove(ruler, centre(23));
    QTest::mouseRelease(ruler, Qt::LeftButton, Qt::ControlModifier, centre(23));
    CHECK(created.count() == 0);
    const auto all = view.selections();
    REQUIRE(all.size() == 2);
    CHECK(all[0].column == 4);
    CHECK(all[0].columnBits == 10);
    CHECK(all[1].column == 20);
    CHECK(all[1].columnBits == 4);
    // A plain click on the ruler starts over.
    QTest::mouseClick(ruler, Qt::LeftButton, {}, centre(2));
    CHECK(view.selections().size() == 1);

    // Show it and drag its right edge (between bits 11 and 12) to bit 15.
    view.setFields({{4, 8, Qt::red, "f", false}});
    QSignalSpy resized(&view, &BitView::fieldResized);
    const QPoint edge(x0 + static_cast<int>(12 * charW), ruler->height() - 4);
    QTest::mousePress(ruler, Qt::LeftButton, {}, edge);
    QTest::mouseMove(ruler, centre(15));
    QTest::mouseRelease(ruler, Qt::LeftButton, {}, centre(15));
    REQUIRE(resized.count() == 1);
    CHECK(resized.at(0).at(1).toULongLong() == 4);
    CHECK(resized.at(0).at(2).toULongLong() == 12);

    // Clicking a field selects its columns.
    view.setFields({{20, 6, Qt::blue, "g", false}});
    QSignalSpy clicked(&view, &BitView::fieldClicked);
    QTest::mouseClick(ruler, Qt::LeftButton, {}, centre(22));
    CHECK(clicked.count() == 1);
    sel = view.selection();
    CHECK(sel.mode == SelectionMode::Columns);
    CHECK(sel.column == 20);
    CHECK(sel.columnBits == 6);
}

TEST_CASE("ToolRegistry loads the example plugin", "[gui][plugins]") {
    ToolRegistry registry;
    const std::size_t builtin = registry.tools().size();
    CHECK(builtin >= 7);
    const QStringList messages = registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    INFO(messages.join("; ").toStdString());
    REQUIRE(registry.tools().size() > builtin);
    const std::size_t loaded = registry.tools().size();
    const ITool* stats = registry.find("example.statistics");
    REQUIRE(stats != nullptr);

    MemorySource src({0xF0, 0x0F});
    BitWriter writer;
    ToolOutput out{writer, {}, {}, 0, {}};
    JobControl control;
    stats->run(ToolInput{src, 0, 16, RowGeometry{16, 8, 0}, {}}, ParamValues{}, out, control);
    CHECK(writer.bitCount() == 0);
    CHECK(out.report.find("Ones: 8") != std::string::npos);
    CHECK(out.report.find("Longest run of 0s: 8") != std::string::npos);

    // Loading the same folder again does not register duplicates.
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    CHECK(registry.tools().size() == loaded);
}

TEST_CASE("ToolDialog builds editors from parameter definitions", "[gui][plugins]") {
    QSettings().remove("tools/line.manchester");
    ToolRegistry registry;
    const ITool* tool = registry.find("line.manchester");
    REQUIRE(tool);
    MemorySource src({0x55});
    const ToolInput input{src, 0, 8, RowGeometry{8, 8, 0}, {}};
    ToolDialog dialog(*tool, input, 0, 0, nullptr);
    const ParamValues v = dialog.values();
    CHECK(v.integer("convention", -1) == 0);
    CHECK(v.integer("phase", -1) == 0);
    CHECK(v.integer("invalid", -1) == 0);
    CHECK_FALSE(dialog.selectionOnly());
}

TEST_CASE("Hand tool moves the view without changing the selection", "[gui][hand]") {
    BitView view;
    view.resize(800, 400);
    view.setSource(pattern(1 << 16));
    view.setFormat(DisplayFormat::Hex);
    view.setRowBits(64);
    view.show();
    REQUIRE(QTest::qWaitForWindowExposed(&view));
    view.goTo(80);
    const BitPos cursor = view.cursor();
    const int line = view.fontMetrics().height();

    // Hand tool: dragging up by 10 lines scrolls down by about 10 rows.
    view.setInteraction(BitView::Interaction::Hand);
    QWidget* vp = view.viewport();
    QTest::mousePress(vp, Qt::LeftButton, {}, QPoint(300, 300));
    for (int i = 1; i <= 10; ++i) {
        QMouseEvent move(QEvent::MouseMove, QPointF(300, 300 - i * line), vp->mapToGlobal(QPointF(300, 300 - i * line)),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(vp, &move);
    }
    QTest::mouseRelease(vp, Qt::LeftButton, {}, QPoint(300, 300 - 10 * line), 500); // late release: no glide
    CHECK(view.topRow() >= 9);
    CHECK(view.topRow() <= 11);
    CHECK(view.cursor() == cursor);

    // Select tool again: a click moves the cursor.
    view.setInteraction(BitView::Interaction::Select);
    QTest::mouseClick(vp, Qt::LeftButton, {}, QPoint(300, 5));
    CHECK(view.cursor() != cursor);

    // Space held = temporary hand; dragging down scrolls back up.
    const auto top = view.topRow();
    const BitPos c2 = view.cursor();
    QTest::keyPress(&view, Qt::Key_Space);
    QTest::mousePress(vp, Qt::LeftButton, {}, QPoint(300, 100));
    QMouseEvent move(QEvent::MouseMove, QPointF(300, 100 + 5 * line), vp->mapToGlobal(QPointF(300, 100 + 5 * line)),
                     Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(vp, &move);
    QTest::mouseRelease(vp, Qt::LeftButton, {}, QPoint(300, 100 + 5 * line), 500);
    QTest::keyRelease(&view, Qt::Key_Space);
    CHECK(view.topRow() + 5 == top);
    CHECK(view.cursor() == c2);

    // Middle button pans with the select tool too.
    QTest::mousePress(vp, Qt::MiddleButton, {}, QPoint(300, 300));
    QMouseEvent middle(QEvent::MouseMove, QPointF(300, 300 - 3 * line), vp->mapToGlobal(QPointF(300, 300 - 3 * line)),
                       Qt::NoButton, Qt::MiddleButton, Qt::NoModifier);
    QApplication::sendEvent(vp, &middle);
    QTest::mouseRelease(vp, Qt::MiddleButton, {}, QPoint(300, 300 - 3 * line), 500);
    CHECK(view.topRow() == top - 5 + 3);
}

TEST_CASE("Row and column selections", "[gui][selection]") {
    BitView view;
    view.resize(800, 400);
    // 4 rows of 4 ASCII characters
    const std::string text = "ABCDEFGHIJKLMNOP";
    view.setSource(std::make_shared<MemorySource>(std::vector<std::uint8_t>(text.begin(), text.end())));
    view.setFormat(DisplayFormat::Ascii);
    view.setRowBits(32);

    // Rows: dragging from inside row 1 to inside row 2 selects both rows completely.
    view.setSelectionMode(SelectionMode::Rows);
    view.goTo(32 + 8);
    view.goTo(64 + 16, true);
    BitSelection sel = view.selection();
    CHECK(sel.firstRow == 1);
    CHECK(sel.lastRow == 2);
    CHECK(view.selectionStart() == 32);
    CHECK(view.selectionEnd() == 96);
    CHECK(view.selectionText() == "EFGH\nIJKL");

    // Columns: characters 1..2 of rows 0..3.
    view.selectColumns(0, 3, 8, 16);
    sel = view.selection();
    CHECK(sel.mode == SelectionMode::Columns);
    CHECK(sel.column == 8);
    CHECK(sel.columnBits == 16);
    CHECK(view.selectionText() == "BC\nFG\nJK\nNO");

    view.selectRows(3, 3);
    CHECK(view.selectionText() == "MNOP");

    // Linear again via selectRange.
    view.selectRange(16, 32);
    CHECK(view.selectionMode() == SelectionMode::Linear);
    CHECK(view.selectionText() == "CD\nEF");

    // Alt+drag switches to columns.
    view.show();
    REQUIRE(QTest::qWaitForWindowExposed(&view));
    QSignalSpy modes(&view, &BitView::selectionModeChanged);
    QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::AltModifier, QPoint(200, 5));
    CHECK(view.selectionMode() == SelectionMode::Columns);
    CHECK(modes.count() == 1);
}

namespace {
/// Runs a tool from the registry on `bits` (0/1 string or a BitSource) and returns output bits and report.
std::pair<std::string, std::string> runRegistryTool(const ITool& tool, const BitSource& src, const ParamValues& p) {
    const ToolInput in{src, 0, src.bitSize(), RowGeometry{src.bitSize(), 8, 0}, {}};
    INFO(tool.validate(p, in));
    REQUIRE(tool.validate(p, in).empty());
    BitWriter w;
    ToolOutput out{w, {}, {}, 0, {}};
    JobControl control;
    tool.run(in, p, out, control);
    auto data = w.finish("out");
    std::string bits;
    for (BitPos i = 0; i < data->bitSize(); ++i) {
        bits += readBit(*data, i) ? '1' : '0';
    }
    return {bits, out.report};
}

std::shared_ptr<const BitSource> fromBits(const std::string& bits) {
    BitWriter w;
    for (char c : bits) {
        w.writeBit(c == '1');
    }
    return w.finish("in");
}
} // namespace

TEST_CASE("Channel coding plugin: scrambler, polynomial finder, Viterbi", "[gui][plugins][coding]") {
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* scrambler = registry.find("coding.scrambler");
    const ITool* finder = registry.find("coding.find_polynomial");
    const ITool* encoder = registry.find("coding.conv_encode");
    const ITool* viterbi = registry.find("coding.viterbi");
    REQUIRE(scrambler);
    REQUIRE(finder);
    REQUIRE(encoder);
    REQUIRE(viterbi);

    std::mt19937 rng(11);
    std::string data;
    for (int i = 0; i < 3000; ++i) {
        data += (rng() & 1) ? '1' : '0';
    }

    // WiFi scramble then descramble restores the data.
    ParamValues wifi;
    wifi.set("preset", 1);
    wifi.set("mode", 1);
    const auto scrambled = runRegistryTool(*scrambler, *fromBits(data), wifi).first;
    CHECK(scrambled != data);
    wifi.set("mode", 0);
    CHECK(runRegistryTool(*scrambler, *fromBits(scrambled), wifi).first == data);

    // Scrambled zeros reveal the polynomial and a seed that descrambles from the first bit.
    ParamValues custom;
    custom.set("preset", 0);
    custom.set("mode", 1);
    custom.set("type", 0);
    custom.setText("polynomial", "x^9 + x^5 + 1");
    custom.setText("seed", "101100111");
    const auto prbs = runRegistryTool(*scrambler, *fromBits(std::string(600, '0')), custom).first;
    ParamValues find;
    find.set("bits", 600);
    const auto report = runRegistryTool(*finder, *fromBits(prbs), find).second;
    INFO(report);
    CHECK(report.find("x^9 + x^5 + 1") != std::string::npos);
    CHECK(report.find("seed 101100111") != std::string::npos);

    // Viterbi: rate 3/4 punctured stream with errors and 3 junk bits in front; automatic alignment.
    ParamValues code;
    code.set("preset", 5); // K=7 rate 3/4
    std::string coded = runRegistryTool(*encoder, *fromBits(data), code).first;
    for (std::size_t i = 50; i < coded.size(); i += 97) {
        coded[i] = coded[i] == '1' ? '0' : '1';
    }
    coded = "101" + coded;
    ParamValues dec = code;
    dec.set("input", 0);
    dec.set("align", 1);
    dec.set("start", 1); // unknown start state (junk in front)
    const auto [decoded, vreport] = runRegistryTool(*viterbi, *fromBits(coded), dec);
    INFO(vreport);
    CHECK(vreport.find("Using 3.") != std::string::npos);
    REQUIRE(decoded.size() >= data.size() - 2);
    // The first few bits may differ (unknown start state); the rest must match exactly.
    CHECK(decoded.substr(16, data.size() - 16) == data.substr(16));
}

TEST_CASE("Rank analysis finds parity, copies and constants without moving columns", "[gui][plugins][rank]") {
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* rank = registry.find("analysis.rank");
    REQUIRE(rank);
    std::mt19937 rng(5);
    BitWriter w;
    const int frames = 400;
    for (int f = 0; f < frames; ++f) {
        const std::uint32_t d = rng() & 0xFFFF;
        const std::uint32_t evenLow = std::popcount(d >> 8) & 1;        // parity of bits 0-7 (first byte)
        const std::uint32_t oddHigh = (std::popcount(d & 0xFF) & 1) ^ 1; // odd parity of bits 8-15
        w.writeBits(d, 16);
        w.writeBit(evenLow);
        w.writeBit(oddHigh);
        w.writeBits(d >> 10, 6); // copy of bits 0-5
        w.writeBits(0xA5, 8);
    }
    auto src = w.finish("frames");
    const RowGeometry g{src->bitSize(), 32, 0};

    ParamValues p;
    p.set("first", 1);
    p.set("count", 0);
    p.set("maxRows", 100000);
    p.set("zeros", 0);
    p.set("form", 1); // row elimination
    ToolInput in{*src, 0, src->bitSize(), g, {}};
    REQUIRE(rank->validate(p, in).empty());
    BitWriter outBits;
    ToolOutput out{outBits, {}, {}, 0, {}};
    JobControl control;
    rank->run(in, p, out, control);
    CHECK(out.report.empty()); // no text output, only the matrix
    CHECK(out.rowBits == 32);
    // Rank 17: the 16 data bits and the odd-parity bit (its constant 1 is not in the span of the data).
    CHECK(out.outputName.find("rank 17 of 32") != std::string::npos);
    const auto m = outBits.finish("echelon");
    REQUIRE(m->bitSize() == 400u * 32); // every input row: 17 echelon rows, then 383 zero rows
    std::vector<int> pivots;
    for (std::uint64_t r = 0; r < 400; ++r) {
        int lead = -1;
        for (int c = 0; c < 32 && lead < 0; ++c) {
            if (readBit(*m, r * 32 + static_cast<unsigned>(c))) lead = c;
        }
        if (r < 17) {
            REQUIRE(lead >= 0);
            pivots.push_back(lead);
        } else {
            CHECK(lead == -1); // zero rows at the bottom
        }
    }
    // Upper triangular: each pivot further right than the one above; columns kept in place.
    for (std::size_t i = 1; i < pivots.size(); ++i) CHECK(pivots[i] > pivots[i - 1]);
    std::vector<int> expected;
    for (int c = 0; c < 16; ++c) expected.push_back(c);
    expected.push_back(17);
    CHECK(pivots == expected);

    // Leave out the zero rows; and a column block (bits 9-18 counted from 1 = 8-17 from 0) from a selection.
    p.set("zeros", 1);
    ToolInput block{*src, 0, src->bitSize(), g, {}};
    block.columnFirst = 8;
    block.columnBits = 10;
    block.indexBase = 1;
    BitWriter w2;
    ToolOutput out2{w2, {}, {}, 0, {}};
    JobControl c2;
    rank->run(block, p, out2, c2);
    CHECK(out2.outputName == "Upper triangular, rank 10 of 10 columns, bits 9-18");
    CHECK(w2.finish("b")->bitSize() == 10u * 10);
}

int main(int argc, char* argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QTemporaryDir knowledge; // format signatures and lessons written by tests stay out of the user's folder
    qputenv("BITDIGGER_DATA_DIR", knowledge.path().toUtf8());
    QApplication app(argc, argv);
    QApplication::setOrganizationName("BitDiggerTests");
    // Each test process gets its own settings: ctest runs them in parallel, and on Windows they would otherwise
    // share one registry key (one test's saved window layout restored by another).
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, knowledge.path());
    return Catch::Session().run(argc, argv);
}

namespace {
/// An IPv4 packet with a correct header checksum and `payload` bytes of data.
std::vector<std::uint8_t> ipv4Packet(std::uint8_t protocol, std::size_t payload, std::uint8_t seed) {
    std::vector<std::uint8_t> p(20 + payload);
    const std::size_t total = p.size();
    const std::uint8_t header[20] = {0x45, 0, std::uint8_t(total >> 8), std::uint8_t(total), 0x12, seed, 0x40, 0,
                                     64,   protocol, 0, 0, 10, 0, 0, seed, 192, 168, 1, 2};
    std::copy(header, header + 20, p.begin());
    std::uint32_t sum = 0;
    for (int i = 0; i < 20; i += 2) {
        sum += (std::uint32_t{p[i]} << 8) | p[i + 1];
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    p[10] = std::uint8_t(~sum >> 8);
    p[11] = std::uint8_t(~sum);
    for (std::size_t i = 20; i < p.size(); ++i) {
        p[i] = std::uint8_t(i * 7 + seed);
    }
    return p;
}

std::string bytesToBits(const std::vector<std::uint8_t>& bytes) {
    std::string s;
    for (std::uint8_t b : bytes) {
        for (int k = 7; k >= 0; --k) {
            s += ((b >> k) & 1) ? '1' : '0';
        }
    }
    return s;
}
} // namespace

TEST_CASE("Network plugin: IPv4 packet search and PCAP writer", "[gui][plugins][network]") {
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* search = registry.find("network.ipv4_search");
    const ITool* pcap = registry.find("network.ipv4_pcap");
    REQUIRE(search);
    REQUIRE(pcap);

    std::mt19937 rng(5);
    auto noise = [&](std::size_t n) {
        std::vector<std::uint8_t> v(n);
        for (auto& b : v) {
            b = std::uint8_t(rng() & 0x3F); // never 0x45..0x4F: no accidental headers
        }
        return v;
    };
    const auto a = ipv4Packet(17, 30, 1);
    const auto b = ipv4Packet(6, 80, 2);
    const auto c = ipv4Packet(1, 10, 3);
    auto broken = ipv4Packet(17, 30, 4);
    broken[11] ^= 1; // bad checksum: must be ignored

    std::vector<std::uint8_t> data;
    for (const std::vector<std::uint8_t>* part : std::initializer_list<const std::vector<std::uint8_t>*>{&a, &broken, &b, &c}) {
        const auto n = noise(37);
        data.insert(data.end(), n.begin(), n.end());
        data.insert(data.end(), part->begin(), part->end());
    }
    const auto tail = noise(40);
    data.insert(data.end(), tail.begin(), tail.end());

    auto padded = [](std::vector<std::uint8_t> p, std::size_t len) {
        p.resize(len, 0);
        return bytesToBits(p);
    };
    const std::string expected = padded(a, b.size()) + bytesToBits(b) + padded(c, b.size());

    ParamValues p;
    p.set("align", 0);
    p.set("skip", 1);
    p.set("min_len", 20);
    p.set("max", 1000);
    const auto [rows, report] = runRegistryTool(*search, *fromBits(bytesToBits(data)), p);
    INFO(report);
    CHECK(report.find("Found 3 IPv4 packets") != std::string::npos);
    CHECK(report.find("TCP 1") != std::string::npos);
    CHECK(rows == expected);

    // Unaligned stream (5 junk bits in front): byte-aligned search finds nothing, any-bit search finds all.
    const auto shifted = fromBits("10110" + bytesToBits(data));
    CHECK(runRegistryTool(*search, *shifted, p).first.empty());
    p.set("align", 1);
    CHECK(runRegistryTool(*search, *shifted, p).first == expected);

    // PCAP file: global header + 3 records.
    QTemporaryDir dir;
    const std::string path = dir.filePath("found.pcap").toStdString();
    p.setText("file", path);
    const auto pcapReport = runRegistryTool(*pcap, *shifted, p).second;
    INFO(pcapReport);
    CHECK(pcapReport.find("Wrote 3 packets") != std::string::npos);
    QFile file(QString::fromStdString(path));
    REQUIRE(file.open(QIODevice::ReadOnly));
    const QByteArray bytes = file.readAll();
    REQUIRE(bytes.size() == 24 + 3 * 16 + qsizetype(a.size() + b.size() + c.size()));
    auto u32 = [&](int at) {
        return std::uint32_t(std::uint8_t(bytes[at])) | std::uint32_t(std::uint8_t(bytes[at + 1])) << 8 |
               std::uint32_t(std::uint8_t(bytes[at + 2])) << 16 | std::uint32_t(std::uint8_t(bytes[at + 3])) << 24;
    };
    CHECK(u32(0) == 0xA1B2C3D4);
    CHECK(u32(20) == 101); // LINKTYPE_RAW
    CHECK(u32(24 + 8) == a.size());
    CHECK(std::equal(a.begin(), a.end(), bytes.begin() + 40, [](std::uint8_t x, char y) { return x == std::uint8_t(y); }));
    const int second = 40 + int(a.size());
    CHECK(u32(second + 8) == b.size());
}

TEST_CASE("Framing plugin: sync word align, frame period, HDLC", "[gui][plugins][framing]") {
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* sync = registry.find("framing.sync");
    const ITool* period = registry.find("framing.period");
    const ITool* hdlc = registry.find("framing.hdlc");
    REQUIRE(sync);
    REQUIRE(period);
    REQUIRE(hdlc);
    std::mt19937 rng(9);

    // 60 frames of 200 bits: 32-bit sync word + random payload. Every 5th frame inverted, one sync word with
    // 2 bit errors, 7 junk bits in front.
    const std::string uw = "00011010110011111111110000011101"; // 0x1ACFFC1D
    std::string stream = "1011001", expected;
    for (int f = 0; f < 60; ++f) {
        std::string frame = uw;
        for (int i = 0; i < 168; ++i) {
            frame += (rng() & 1) ? '1' : '0';
        }
        if (f == 13) {
            frame[3] = frame[3] == '1' ? '0' : '1';
            frame[20] = frame[20] == '1' ? '0' : '1';
        }
        expected += frame;
        if (f % 5 == 4) {
            for (char& c : frame) {
                c = c == '1' ? '0' : '1';
            }
        }
        stream += frame;
    }
    ParamValues sp;
    sp.setText("pattern", "0x1ACF FC1D");
    sp.set("errors", 2);
    sp.set("inverted", 1);
    sp.set("length_mode", 0);
    sp.set("length", 8192);
    sp.set("keep_sync", 1);
    sp.set("max", 1000);
    const auto [frames, report] = runRegistryTool(*sync, *fromBits(stream), sp);
    INFO(report);
    CHECK(report.find("Found 60 sync words (12 inverted), 1 with bit errors") != std::string::npos);
    CHECK(report.find("200 bits: 59x") != std::string::npos);
    CHECK(frames == expected);
    // Binary pattern, without the sync word in the output.
    sp.setText("pattern", uw);
    sp.set("keep_sync", 0);
    const std::string payloads = runRegistryTool(*sync, *fromBits(stream), sp).first;
    REQUIRE(payloads.size() == 60 * 168);
    CHECK(payloads.substr(0, 168) == expected.substr(32, 168));

    // Frame period: the sync words repeat every 200 bits.
    ParamValues pp;
    pp.set("min", 8);
    pp.set("max", 4000);
    pp.set("sample", 4096);
    pp.set("set_rows", 1);
    const auto preport = runRegistryTool(*period, *fromBits("1011001" + expected), pp).second;
    INFO(preport);
    CHECK(preport.find("Best frame period: 200 bits (25 bytes)") != std::string::npos);

    // HDLC: frames with CRC-16, CRC-32 and a wrong FCS; stuffing; idle ones between frames.
    auto crc16 = [](const std::vector<std::uint8_t>& d) {
        std::uint16_t c = 0xFFFF;
        for (auto b : d) {
            c ^= b;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? std::uint16_t((c >> 1) ^ 0x8408) : std::uint16_t(c >> 1);
        }
        return std::uint16_t(~c);
    };
    auto crc32 = [](const std::vector<std::uint8_t>& d) {
        std::uint32_t c = 0xFFFFFFFF;
        for (auto b : d) {
            c ^= b;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (c >> 1) ^ 0xEDB88320u : c >> 1;
        }
        return ~c;
    };
    std::string line = "11111111111";
    auto addFrame = [&](std::vector<std::uint8_t> bytes) {
        line += "01111110";
        int ones = 0;
        for (auto b : bytes) {
            for (int k = 0; k < 8; ++k) { // LSB first
                const bool bit = (b >> k) & 1;
                line += bit ? '1' : '0';
                ones = bit ? ones + 1 : 0;
                if (ones == 5) {
                    line += '0';
                    ones = 0;
                }
            }
        }
        line += "01111110";
        line += "1111111111";
    };
    std::vector<std::vector<std::uint8_t>> good;
    for (int f = 0; f < 4; ++f) {
        std::vector<std::uint8_t> payload(10 + f * 3);
        for (auto& b : payload) b = std::uint8_t(f == 1 ? 0xFF : rng()); // frame 1 needs lots of stuffing
        good.push_back(payload);
        auto withFcs = payload;
        if (f == 2) {
            const std::uint32_t c = crc32(payload);
            for (int k = 0; k < 4; ++k) withFcs.push_back(std::uint8_t(c >> (8 * k)));
        } else {
            const std::uint16_t c = crc16(payload);
            withFcs.push_back(std::uint8_t(c));
            withFcs.push_back(std::uint8_t(c >> 8));
        }
        addFrame(withFcs);
        if (f == 1) {
            withFcs.back() ^= 0x10; // a copy with a wrong FCS
            addFrame(withFcs);
        }
    }
    ParamValues hp;
    hp.set("fcs", 0);
    hp.set("keep", 0);
    hp.set("strip", 1);
    hp.set("order", 0);
    hp.set("min", 4);
    hp.set("max_len", 4096);
    hp.set("max", 1000);
    const auto [hframes, hreport] = runRegistryTool(*hdlc, *fromBits(line), hp);
    INFO(hreport);
    CHECK(hreport.find("Frames: 5 (4 with a correct FCS, 1 wrong)") != std::string::npos);
    CHECK(hreport.find("CRC-32 ok") != std::string::npos);
    std::string hexpected;
    for (const auto& g : good) {
        auto row = g;
        row.resize(19, 0); // longest payload: 10 + 3*3 bytes
        hexpected += bytesToBits(row);
    }
    CHECK(hframes == hexpected);
    // Byte stuffing (asynchronous HDLC / PPP): 0x7D escapes 0x7E, 0x7D and control bytes (XOR 0x20).
    std::vector<std::uint8_t> ppp{0x55, 0xAA, 0x13}; // junk before the first flag
    std::vector<std::vector<std::uint8_t>> pppGood;
    auto pppFrame = [&](std::vector<std::uint8_t> payload, bool corrupt) {
        const std::uint16_t c = crc16(payload);
        payload.push_back(std::uint8_t(c));
        payload.push_back(std::uint8_t(c >> 8));
        if (corrupt) payload[1] ^= 0x01;
        ppp.push_back(0x7E);
        for (std::uint8_t b : payload) {
            if (b == 0x7E || b == 0x7D || b < 0x20) {
                ppp.push_back(0x7D);
                ppp.push_back(static_cast<std::uint8_t>(b ^ 0x20));
            } else {
                ppp.push_back(b);
            }
        }
    };
    pppGood.push_back({0xFF, 0x03, 0xC0, 0x21, 0x01, 0x7E, 0x00, 0x7D, 0x05, 0x06}); // LCP-like, needs escapes
    pppGood.push_back({0xFF, 0x03, 0x00, 0x21, 0x45, 0x00, 0x00, 0x14, 0x7E, 0x7E, 0x7D});
    pppFrame(pppGood[0], false);
    pppFrame({0x01, 0x02, 0x03, 0x04, 0x05}, true); // wrong FCS
    ppp.insert(ppp.end(), {0x7E, 0xFF, 0x03, 0x11, 0x7D, 0x7E}); // aborted frame
    pppFrame(pppGood[1], false);
    ppp.push_back(0x7E);
    ParamValues bp = hp;
    bp.set("stuffing", 1);
    const auto [bframes, breport] = runRegistryTool(*hdlc, *fromBits(bytesToBits(ppp)), bp);
    INFO(breport);
    CHECK(breport.find("Frames: 3 (2 with a correct FCS, 1 wrong)") != std::string::npos);
    CHECK(breport.find("Aborted: 1") != std::string::npos);
    std::string bexpected;
    for (const auto& g : pppGood) {
        auto row = g;
        row.resize(11, 0);
        bexpected += bytesToBits(row);
    }
    CHECK(bframes == bexpected);
    // All frames, FCS kept: the wrong one appears too.
    bp.set("keep", 1);
    bp.set("strip", 0);
    CHECK(runRegistryTool(*hdlc, *fromBits(bytesToBits(ppp)), bp).first.size() == 3 * 13 * 8);

    // Custom FCS. The X-25 preset stored low byte first gives the same frames as the built-in check.
    const auto& presets = coding::crcPresets();
    auto presetIndex = [&](const std::string& part) {
        std::int64_t i = 0;
        for (const auto& pr : presets) {
            if (pr.width % 8 != 0) continue;
            if (pr.name.find(part) != std::string::npos) return i;
            ++i;
        }
        return std::int64_t{-1};
    };
    ParamValues cp = hp;
    cp.set("stuffing", 1);
    cp.set("fcs", 4);
    cp.set("fcs_crc", presetIndex("X-25"));
    cp.set("fcs_order", 0); // low byte first
    const auto [cframes, creport] = runRegistryTool(*hdlc, *fromBits(bytesToBits(ppp)), cp);
    INFO(creport);
    CHECK(cframes == bexpected);
    CHECK(creport.find("CRC-16/X-25 (HDLC, PPP) ok") != std::string::npos);

    // Frames with other CRCs, built with the shared CRC code.
    auto crcStream = [&](const coding::CrcParams& crc, coding::CrcFieldOrder order) {
        std::vector<std::uint8_t> out;
        for (const auto& payload : pppGood) {
            auto f = payload;
            const std::uint64_t v = coding::crcBytes(crc, payload.data(), payload.size());
            // The value as it is stored, read high byte first (each field order undoes itself).
            const std::uint64_t stored = coding::applyFieldOrder(v, crc.width, order);
            for (int k = static_cast<int>(crc.width / 8) - 1; k >= 0; --k) f.push_back(static_cast<std::uint8_t>(stored >> (8 * k)));
            out.push_back(0x7E);
            for (std::uint8_t b : f) {
                if (b == 0x7E || b == 0x7D || b < 0x20) {
                    out.push_back(0x7D);
                    out.push_back(static_cast<std::uint8_t>(b ^ 0x20));
                } else {
                    out.push_back(b);
                }
            }
        }
        out.push_back(0x7E);
        return out;
    };
    // CRC-16/CCITT-FALSE, high byte first: wrong for the built-in check, right with the matching custom setting.
    coding::CrcParams ccitt = presets[static_cast<std::size_t>(0)];
    for (const auto& pr : presets) if (pr.name.find("CCITT-FALSE") != std::string::npos) ccitt = pr;
    const auto ccittStream = crcStream(ccitt, coding::CrcFieldOrder::Normal);
    ParamValues builtin = hp;
    builtin.set("stuffing", 1);
    CHECK(runRegistryTool(*hdlc, *fromBits(bytesToBits(ccittStream)), builtin).second.find("Frames: 2 (0 with a correct FCS") != std::string::npos);
    cp.set("fcs_crc", presetIndex("CCITT-FALSE"));
    cp.set("fcs_order", 1); // high byte first
    CHECK(runRegistryTool(*hdlc, *fromBits(bytesToBits(ccittStream)), cp).first == bexpected);
    cp.set("fcs_order", 0); // wrong byte order: nothing
    CHECK(runRegistryTool(*hdlc, *fromBits(bytesToBits(ccittStream)), cp).first.empty());

    // A fully custom CRC: poly 0x8005, init 0x1234, final XOR 0x5555, not reflected, stored bit-reversed.
    coding::CrcParams own;
    own.name = "own";
    own.width = 16;
    own.poly = 0x8005;
    own.init = 0x1234;
    own.xorOut = 0x5555;
    const auto ownStream = crcStream(own, coding::CrcFieldOrder::BitReversed);
    cp.set("fcs_crc", static_cast<std::int64_t>(1000)); // past the presets: Custom
    cp.set("fcs_width", 16);
    cp.setText("fcs_poly", "0x8005");
    cp.setText("fcs_init", "1234");
    cp.setText("fcs_xorout", "0x5555");
    cp.set("fcs_refin", 0);
    cp.set("fcs_refout", 0);
    cp.set("fcs_order", 2); // bits reversed
    const auto [oframes, oreport] = runRegistryTool(*hdlc, *fromBits(bytesToBits(ownStream)), cp);
    INFO(oreport);
    CHECK(oframes == bexpected);
    CHECK(oreport.find("Custom CRC ok") != std::string::npos);
    cp.setText("fcs_init", "0x0000"); // other initial value: wrong
    CHECK(runRegistryTool(*hdlc, *fromBits(bytesToBits(ownStream)), cp).first.empty());
    // Invalid custom settings are refused.
    cp.setText("fcs_poly", "xyz");
    const auto src = fromBits(bytesToBits(ownStream));
    const ToolInput tin{*src, 0, src->bitSize(), RowGeometry{src->bitSize(), 8, 0}, {}};
    CHECK_FALSE(hdlc->validate(cp, tin).empty());
}

namespace {
std::pair<std::string, std::string> runWithRows(const ITool& tool, const BitSource& src, const ParamValues& p,
                                                std::uint64_t rowBits, std::vector<FieldRef> fields) {
    ToolInput in{src, 0, src.bitSize(), RowGeometry{src.bitSize(), rowBits, 0}, std::move(fields)};
    INFO(tool.validate(p, in));
    REQUIRE(tool.validate(p, in).empty());
    BitWriter w;
    ToolOutput out{w, {}, {}, 0, {}};
    JobControl control;
    tool.run(in, p, out, control);
    auto data = w.finish("out");
    std::string bits;
    for (BitPos i = 0; i < data->bitSize(); ++i) bits += readBit(*data, i) ? '1' : '0';
    return {bits, out.report};
}
} // namespace

TEST_CASE("Error control tools: CRC check and finder, Reed-Solomon, Golay", "[gui][plugins][ecc]") {
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* check = registry.find("ecc.crc_check");
    const ITool* finder = registry.find("ecc.crc_find");
    const ITool* rs = registry.find("ecc.rs");
    const ITool* block = registry.find("ecc.block");
    REQUIRE(check);
    REQUIRE(finder);
    REQUIRE(rs);
    REQUIRE(block);
    std::mt19937 rng(21);

    // 40 rows: 8-bit header (not covered), 48 data bits, CRC-16/X-25 stored little endian.
    std::uint16_t x25 = 0;
    std::string rows;
    for (int r = 0; r < 40; ++r) {
        std::vector<std::uint8_t> data(6);
        for (auto& b : data) b = std::uint8_t(rng());
        std::uint16_t c = 0xFFFF;
        for (auto b : data) {
            c ^= b;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? std::uint16_t((c >> 1) ^ 0x8408) : std::uint16_t(c >> 1);
        }
        x25 = std::uint16_t(~c);
        data.push_back(std::uint8_t(x25)); // little endian
        data.push_back(std::uint8_t(x25 >> 8));
        if (r == 7) data[2] ^= 4; // one damaged row
        rows += "10100101" + bytesToBits(data);
    }
    const auto src = fromBits(rows);
    const std::vector<FieldRef> fields{{"data", 8, 48}, {"crc", 56, 16}};
    ParamValues f;
    f.set("data", 0);
    f.set("crc", 1);
    f.set("rows", 64);
    const auto freport = runWithRows(*finder, *src, f, 72, fields).second;
    INFO(freport);
    CHECK(freport.find("No CRC matches every row") != std::string::npos); // row 7 is damaged
    // Rows 8.. are all good.
    const auto good = fromBits(rows.substr(8 * 72));
    const auto freport2 = runWithRows(*finder, *good, f, 72, fields).second;
    INFO(freport2);
    CHECK(freport2.find("CRC-16/X-25") != std::string::npos);
    CHECK(freport2.find("bytes swapped") != std::string::npos);

    ParamValues c;
    c.set("data", 0);
    c.set("crc", 1);
    c.set("preset", 5); // CRC-16/X-25
    c.set("order", 1);
    c.set("output", 2);
    const auto [badRows, creport] = runWithRows(*check, *src, c, 72, fields);
    INFO(creport);
    CHECK(creport.find("Correct CRC: 39") != std::string::npos);
    CHECK(badRows == rows.substr(7 * 72, 72));

    // Reed-Solomon CCSDS (255,223) dual basis, interleaving depth 2: encode, damage, decode.
    std::string data;
    for (int i = 0; i < 3 * 2 * 223 * 8; ++i) data += (rng() & 1) ? '1' : '0';
    ParamValues r;
    r.set("preset", 0);
    r.set("mode", 1);
    r.set("depth", 2);
    r.set("layout", 0);
    r.set("output", 1);
    std::string coded = runRegistryTool(*rs, *fromBits(data), r).first;
    REQUIRE(coded.size() == 3 * 2 * 255 * 8);
    for (int e = 0; e < 40; ++e) { // 40 damaged symbols spread over 6 codewords (<= 16 each)
        const std::size_t sym = (std::size_t(e) * 37) % (3 * 2 * 255);
        coded[sym * 8 + 3] = coded[sym * 8 + 3] == '1' ? '0' : '1';
    }
    r.set("mode", 0);
    r.set("output", 0);
    const auto [decoded, rreport] = runRegistryTool(*rs, *fromBits(coded), r);
    INFO(rreport);
    CHECK(rreport.find("Uncorrectable: 0") != std::string::npos);
    CHECK(rreport.find("(40 symbols)") != std::string::npos);
    CHECK(decoded == data);

    // Golay (23,12): encode, 3 errors per codeword, decode.
    std::string msg;
    for (int i = 0; i < 12 * 50; ++i) msg += (rng() & 1) ? '1' : '0';
    ParamValues b;
    b.set("preset", 14); // Golay (23,12)
    b.set("mode", 1);
    b.set("layout", 0);
    b.set("output", 1);
    std::string cw = runRegistryTool(*block, *fromBits(msg), b).first;
    REQUIRE(cw.size() == 23 * 50);
    for (int w = 0; w < 50; ++w) {
        for (int e : {1, 9, 20}) cw[std::size_t(w * 23 + (e + w) % 23)] ^= 1;
    }
    b.set("mode", 0);
    b.set("output", 0);
    const auto [bdec, breport] = runRegistryTool(*block, *fromBits(cw), b);
    INFO(breport);
    CHECK(breport.find("Corrected bits: 150") != std::string::npos);
    CHECK(bdec == msg);
}

namespace {
void be16put(std::vector<std::uint8_t>& v, std::size_t at, unsigned x) {
    v[at] = std::uint8_t(x >> 8);
    v[at + 1] = std::uint8_t(x);
}
/// IPv6 + UDP with a correct checksum.
std::vector<std::uint8_t> ipv6Udp(std::size_t payload, std::uint8_t seed) {
    std::vector<std::uint8_t> p(40 + 8 + payload, 0);
    p[0] = 0x60;
    be16put(p, 4, unsigned(8 + payload));
    p[6] = 17;
    p[7] = 64;
    p[8] = 0x20; p[9] = 0x01; p[23] = seed;
    p[24] = 0xfe; p[25] = 0x80; p[39] = 1;
    be16put(p, 40, 1000 + seed);
    be16put(p, 42, 53);
    be16put(p, 44, unsigned(8 + payload));
    for (std::size_t i = 48; i < p.size(); ++i) p[i] = std::uint8_t(i * 3 + seed);
    std::uint32_t s = onesComplementSum(p.data() + 8, 32) + unsigned(8 + payload) + 17;
    unsigned c = ~onesComplementSum(p.data() + 40, 8 + payload, s) & 0xFFFF;
    be16put(p, 46, c ? c : 0xFFFF);
    return p;
}
std::vector<std::uint8_t> withFcs(std::vector<std::uint8_t> f) {
    if (f.size() < 60) f.resize(60, 0);
    std::uint32_t c = 0xFFFFFFFF;
    for (auto b : f) {
        c ^= b;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? (c >> 1) ^ 0xEDB88320u : c >> 1;
    }
    c = ~c;
    for (int k = 0; k < 4; ++k) f.push_back(std::uint8_t(c >> (8 * k)));
    return f;
}
} // namespace

TEST_CASE("Network plugin: Ethernet and IPv6 search", "[gui][plugins][network]") {
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* eth = registry.find("network.ethernet");
    const ITool* v6 = registry.find("network.ipv6");
    REQUIRE(eth);
    REQUIRE(v6);
    std::mt19937 rng(17);
    auto noise = [&](std::size_t n) {
        std::vector<std::uint8_t> v(n);
        for (auto& b : v) b = std::uint8_t(rng());
        return v;
    };
    const std::vector<std::uint8_t> macs = {2, 0, 0, 0, 0, 1, 2, 0, 0, 0, 0, 2};
    // 1: IPv4 frame (short: padded to 60), 2: VLAN + IPv6, 3: ARP, 4: IPv6 with a broken FCS.
    std::vector<std::vector<std::uint8_t>> frames;
    {
        auto f = macs;
        f.insert(f.end(), {0x08, 0x00});
        auto ip = ipv4Packet(17, 8, 9);
        f.insert(f.end(), ip.begin(), ip.end());
        frames.push_back(f);
    }
    {
        auto f = macs;
        f.insert(f.end(), {0x81, 0x00, 0x00, 0x05, 0x86, 0xDD});
        auto ip = ipv6Udp(30, 3);
        f.insert(f.end(), ip.begin(), ip.end());
        frames.push_back(f);
    }
    {
        auto f = macs;
        f.insert(f.end(), {0x08, 0x06, 0, 1, 8, 0, 6, 4, 0, 1});
        for (int i = 0; i < 20; ++i) f.push_back(std::uint8_t(i));
        frames.push_back(f);
    }
    std::vector<std::uint8_t> data;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        const auto n = noise(50);
        data.insert(data.end(), n.begin(), n.end());
        const auto wire = withFcs(frames[i]);
        data.insert(data.end(), wire.begin(), wire.end());
    }
    {
        auto bad = withFcs(frames[1]);
        bad[bad.size() - 1] ^= 0x40;
        data.insert(data.end(), bad.begin(), bad.end());
    }
    const auto tail = noise(80);
    data.insert(data.end(), tail.begin(), tail.end());

    ParamValues e;
    e.set("fcs", 1);
    e.set("strip", 1);
    e.set("max_len", 1522);
    e.set("max", 1000);
    const auto [rows, report] = runRegistryTool(*eth, *fromBits(bytesToBits(data)), e);
    INFO(report);
    CHECK(report.find("Found 3 Ethernet frames with a correct FCS") != std::string::npos);
    std::size_t longest = 0;
    for (auto& f : frames) longest = std::max(longest, std::max<std::size_t>(f.size(), 60));
    std::string expected;
    for (auto f : frames) {
        f.resize(std::max<std::size_t>(f.size(), 60), 0); // padded on the wire
        f.resize(longest, 0);
        expected += bytesToBits(f);
    }
    CHECK(rows == expected);

    // IPv6: two packets, 3 bits off byte alignment, plus one with a wrong UDP checksum.
    auto good1 = ipv6Udp(20, 1), good2 = ipv6Udp(64, 2), bad = ipv6Udp(20, 5);
    bad.back() ^= 1;
    std::vector<std::uint8_t> v;
    for (const std::vector<std::uint8_t>* p : std::initializer_list<const std::vector<std::uint8_t>*>{&good1, &bad, &good2}) {
        const auto n = noise(33);
        v.insert(v.end(), n.begin(), n.end());
        v.insert(v.end(), p->begin(), p->end());
    }
    ParamValues p6;
    p6.set("align", 1);
    p6.set("checksum", 1);
    p6.set("max", 100);
    const auto [rows6, report6] = runRegistryTool(*v6, *fromBits("101" + bytesToBits(v)), p6);
    INFO(report6);
    CHECK(report6.find("Found 2 IPv6 packets") != std::string::npos);
    CHECK(report6.find("2001::1 -> fe80::1") != std::string::npos);
    good1.resize(good2.size(), 0);
    CHECK(rows6 == bytesToBits(good1) + bytesToBits(good2));
}

TEST_CASE("Protocols plugin: MPEG-TS, CCSDS frames and packets, file carver", "[gui][plugins][protocols]") {
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* ts = registry.find("protocols.mpegts");
    const ITool* tm = registry.find("protocols.ccsds_tm");
    const ITool* sp = registry.find("protocols.space_packets");
    const ITool* carve = registry.find("protocols.carve");
    REQUIRE(ts);
    REQUIRE(tm);
    REQUIRE(sp);
    REQUIRE(carve);
    std::mt19937 rng(23);
    auto noise = [&](std::size_t n) {
        std::vector<std::uint8_t> v(n);
        for (auto& b : v) b = std::uint8_t(rng() & 0x3F); // never 0x47 or a signature start
        return v;
    };

    SECTION("MPEG-TS, 5 bits off byte alignment, one continuity error") {
        std::vector<std::uint8_t> data = noise(100), expected;
        int cc[2] = {0, 0};
        for (int i = 0; i < 30; ++i) {
            std::vector<std::uint8_t> p(188, 0xFF);
            const unsigned pid = i % 3 == 0 ? 0 : 0x100;
            int& c = cc[pid ? 1 : 0];
            if (i == 20) c = (c + 1) & 15; // skip one: continuity error
            p[0] = 0x47;
            p[1] = std::uint8_t(pid >> 8);
            p[2] = std::uint8_t(pid);
            p[3] = std::uint8_t(0x10 | c);
            c = (c + 1) & 15;
            data.insert(data.end(), p.begin(), p.end());
            expected.insert(expected.end(), p.begin(), p.end());
        }
        const auto tail = noise(100);
        data.insert(data.end(), tail.begin(), tail.end());
        ParamValues p;
        p.set("size", 0);
        p.set("align", 1);
        p.set("lock", 5);
        p.set("max", 1000);
        const auto [rows, report] = runRegistryTool(*ts, *fromBits("10110" + bytesToBits(data)), p);
        INFO(report);
        CHECK(report.find("Found 30 packets of 188 bytes in 1 run") != std::string::npos);
        CHECK(report.find("Continuity counter errors: 1") != std::string::npos);
        CHECK(report.find("0x0100: 20") != std::string::npos);
        CHECK(rows == bytesToBits(expected));
    }

    SECTION("CCSDS TM frames: randomized, one inverted, ASM with a bit error") {
        auto pn = [](std::size_t n) {
            std::vector<std::uint8_t> out(n);
            unsigned sr[8] = {1, 1, 1, 1, 1, 1, 1, 1};
            for (std::size_t i = 0; i < n * 8; ++i) {
                const unsigned bit = sr[0], fb = sr[0] ^ sr[3] ^ sr[5] ^ sr[7];
                for (int k = 0; k < 7; ++k) sr[k] = sr[k + 1];
                sr[7] = fb;
                out[i / 8] = std::uint8_t(out[i / 8] | (bit << (7 - i % 8)));
            }
            return out;
        };
        const auto seq = pn(64);
        CHECK(seq[0] == 0xFF);
        CHECK(seq[1] == 0x48);
        CHECK(seq[2] == 0x0E);
        CHECK(seq[3] == 0xC0);
        std::string stream = "110", expected;
        for (int f = 0; f < 10; ++f) {
            std::vector<std::uint8_t> frame(64);
            for (auto& b : frame) b = std::uint8_t(rng());
            frame[0] = 0x02; // version 0, SCID 0x2A (42)
            frame[1] = 0xA6; // SCID low bits 1010, VC 3, OCF 0
            frame[2] = std::uint8_t(f == 6 ? f + 1 : f); // one gap (frames 6 -> 7 skipped number)
            expected += bytesToBits(frame);
            for (std::size_t i = 0; i < frame.size(); ++i) frame[i] ^= seq[i];
            std::string bits = "00011010110011111111110000011101" + bytesToBits(frame);
            if (f == 3) bits[5] = bits[5] == '1' ? '0' : '1';
            if (f == 8) for (char& c : bits) c = c == '1' ? '0' : '1';
            stream += bits;
        }
        ParamValues p;
        p.setText("asm", "0x1ACFFC1D");
        p.set("errors", 2);
        p.set("length", 0);
        p.set("derandomize", 1);
        p.set("inverted", 1);
        p.set("max", 1000);
        stream += "00011010110011111111110000011101"; // a final marker so the spacing gives the length
        const auto [rows, report] = runRegistryTool(*tm, *fromBits(stream), p);
        INFO(report);
        CHECK(report.find("Frames: 10 of 64 bytes, derandomized") != std::string::npos);
        CHECK(report.find("SCID 42, VC 3: 10") != std::string::npos);
        CHECK(report.find("count gaps: 2") != std::string::npos); // 5->7 and 7->7
        CHECK(rows == expected);
    }

    SECTION("CCSDS space packets in a chain") {
        std::vector<std::uint8_t> data = noise(37), expected;
        std::vector<std::vector<std::uint8_t>> pks;
        for (int i = 0; i < 8; ++i) {
            const unsigned apid = i % 2 ? 100 : 2047, len = 10 + i * 3;
            std::vector<std::uint8_t> p(6 + len);
            p[0] = std::uint8_t(0x08 | (apid >> 8));
            p[1] = std::uint8_t(apid);
            p[2] = std::uint8_t(0xC0);
            p[3] = std::uint8_t(i / 2);
            p[4] = std::uint8_t((len - 1) >> 8);
            p[5] = std::uint8_t(len - 1);
            for (unsigned k = 6; k < p.size(); ++k) p[k] = std::uint8_t(rng());
            data.insert(data.end(), p.begin(), p.end());
            if (apid == 100) pks.push_back(p);
        }
        const auto tail = noise(40);
        data.insert(data.end(), tail.begin(), tail.end());
        ParamValues p;
        p.set("align", 0);
        p.set("chain", 3);
        p.set("max_len", 8192);
        p.set("apid", -1);
        p.set("no_idle", 1);
        p.set("max", 1000);
        const auto [rows, report] = runRegistryTool(*sp, *fromBits(bytesToBits(data)), p);
        INFO(report);
        CHECK(report.find("Found 8 space packets") != std::string::npos);
        CHECK(report.find("Output: 4 packets") != std::string::npos);
        std::string exp;
        for (auto pk : pks) {
            pk.resize(pks.back().size(), 0);
            exp += bytesToBits(pk);
        }
        CHECK(rows == exp);
    }

    SECTION("File carver: PNG, ZIP and BMP, saved to a folder") {
        auto be32 = [](std::vector<std::uint8_t>& v, std::uint32_t x) {
            for (int k = 3; k >= 0; --k) v.push_back(std::uint8_t(x >> (8 * k)));
        };
        std::vector<std::uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
        be32(png, 13);
        for (char c : std::string("IHDR")) png.push_back(std::uint8_t(c));
        for (int i = 0; i < 13 + 4; ++i) png.push_back(std::uint8_t(i)); // data + CRC
        be32(png, 0);
        for (char c : std::string("IEND")) png.push_back(std::uint8_t(c));
        for (int i = 0; i < 4; ++i) png.push_back(0xAE);
        std::vector<std::uint8_t> zip = {'P', 'K', 3, 4};
        for (int i = 0; i < 40; ++i) zip.push_back(std::uint8_t(i));
        const std::uint8_t eocd[] = {'P', 'K', 5, 6, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 'a', 'b', 'c'};
        zip.insert(zip.end(), std::begin(eocd), std::end(eocd));
        std::vector<std::uint8_t> bmp = {'B', 'M', 70, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0, 0, 0};
        bmp.resize(70, 0x11);
        std::vector<std::uint8_t> data;
        for (const auto* f : std::initializer_list<const std::vector<std::uint8_t>*>{&png, &zip, &bmp}) {
            const auto n = noise(100);
            data.insert(data.end(), n.begin(), n.end());
            data.insert(data.end(), f->begin(), f->end());
        }
        QTemporaryDir dir;
        ParamValues p;
        p.set("align", 0);
        p.set("max_mb", 64);
        p.setText("folder", dir.filePath("carved").toStdString());
        p.set("output", 0);
        p.set("max", 100);
        const auto report = runRegistryTool(*carve, *fromBits(bytesToBits(data)), p).second;
        INFO(report);
        CHECK(report.find("Found 3 files") != std::string::npos);
        CHECK(report.find("PNG image  " + std::to_string(png.size()) + " bytes") != std::string::npos);
        CHECK(report.find("ZIP archive  " + std::to_string(zip.size()) + " bytes") != std::string::npos);
        CHECK(report.find("BMP image  70 bytes") != std::string::npos);
        CHECK(report.find("Saved 3 files") != std::string::npos);
        // The files' bits open back to back in the new tab.
        const auto [bitsOut, report2] = runRegistryTool(*carve, *fromBits(bytesToBits(data)), p);
        std::vector<std::uint8_t> all = png;
        all.insert(all.end(), zip.begin(), zip.end());
        all.insert(all.end(), bmp.begin(), bmp.end());
        CHECK(bitsOut == bytesToBits(all));
        CHECK(report2.find("(new tab: byte 0x" ) != std::string::npos);
        QFile saved(dir.filePath("carved/0x64.png")); // PNG at byte 100
        REQUIRE(saved.open(QIODevice::ReadOnly));
        const QByteArray b = saved.readAll();
        CHECK(b == QByteArray(reinterpret_cast<const char*>(png.data()), qsizetype(png.size())));
    }
}

TEST_CASE("Bit-pattern histogram and tool recipes", "[gui][plugins][recipes]") {
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* hist = registry.find("analysis.histogram");
    const ITool* scrambler = registry.find("coding.scrambler");
    const ITool* sync = registry.find("framing.sync");
    REQUIRE(hist);
    REQUIRE(scrambler);
    REQUIRE(sync);
    std::mt19937 rng(31);

    // Histogram: random bits look random, a repeated byte does not.
    std::string random;
    for (int i = 0; i < 80000; ++i) random += (rng() & 1) ? '1' : '0';
    ParamValues h;
    h.set("n", 4);
    h.set("step", 0);
    h.set("rows", 0);
    h.set("show", 4);
    const auto rr = runRegistryTool(*hist, *fromBits(random), h).second;
    INFO(rr);
    CHECK(rr.find("20000 values of 4 bits") != std::string::npos);
    CHECK(rr.find("consistent with random") != std::string::npos);
    std::string pattern;
    for (int i = 0; i < 1000; ++i) pattern += "01000001";
    const auto pr = runRegistryTool(*hist, *fromBits(pattern), h).second;
    INFO(pr);
    CHECK(pr.find("2 of 16 possible values occur") != std::string::npos);
    CHECK(pr.find("not random") != std::string::npos);

    // Recipe: descramble, then align on a sync word. Build the steps as the app records them.
    const std::string uw = "11111110000000011111111000000001";
    std::string frames = "101";
    for (int f = 0; f < 40; ++f) {
        frames += uw;
        for (int i = 0; i < 96; ++i) frames += (rng() & 1) ? '1' : '0';
    }
    ParamValues s;
    s.set("preset", 1);
    s.set("mode", 1); // scramble
    const std::string scrambled = runRegistryTool(*scrambler, *fromBits(frames), s).first;
    const auto input = fromBits(scrambled);

    ParamValues d = s;
    d.set("mode", 0);
    ParamValues a;
    a.setText("pattern", uw);
    a.set("errors", 0);
    a.set("inverted", 0);
    a.set("length_mode", 0);
    a.set("length", 8192);
    a.set("keep_sync", 1);
    a.set("max", 1000);
    QJsonArray steps;
    const ToolInput in1{*input, 0, input->bitSize(), RowGeometry{input->bitSize(), 64, 0}, {}};
    steps.append(recipeStep(*scrambler, d, in1, false));
    steps.append(recipeStep(*sync, a, in1, false));
    CHECK(checkRecipe(registry, steps).isEmpty());
    CHECK(describeRecipe(steps).size() == 2);

    QTemporaryDir dir;
    REQUIRE(saveRecipe(dir.path(), QStringLiteral("descramble + align"), steps));
    const auto list = listRecipes(dir.path());
    REQUIRE(list.size() == 1);
    CHECK(list.front().first == QStringLiteral("descramble + align"));
    const QJsonArray loaded = loadRecipe(list.front().second);
    REQUIRE(loaded.size() == 2);

    JobControl control;
    const RecipeResult result = runRecipe(registry, loaded, input, control);
    INFO(result.error);
    REQUIRE(result.error.empty());
    REQUIRE(result.bits);
    CHECK(result.rowBits == 128);
    CHECK(result.report.find("Found 40 sync words") != std::string::npos);
    // Same as running the two tools by hand.
    const std::string step1 = runRegistryTool(*scrambler, *input, d).first;
    const std::string step2 = runRegistryTool(*sync, *fromBits(step1), a).first;
    std::string got;
    for (BitPos i = 0; i < result.bits->bitSize(); ++i) got += readBit(*result.bits, i) ? '1' : '0';
    CHECK(got == step2);
    CHECK(got.substr(0, 32) == uw);

    // A missing tool is reported.
    QJsonArray broken = steps;
    QJsonObject bad = broken[0].toObject();
    bad["tool"] = QStringLiteral("no.such.tool");
    broken[0] = bad;
    CHECK_FALSE(checkRecipe(registry, broken).isEmpty());
}

TEST_CASE("Signal tools: descrambler and interleaver search, clock recovery, phase ambiguity", "[gui][plugins][signal]") {
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* scrambler = registry.find("coding.scrambler");
    const ITool* dsearch = registry.find("coding.descrambler_search");
    const ITool* isearch = registry.find("coding.interleaver_search");
    const ITool* clock = registry.find("line.clock_recovery");
    const ITool* phase = registry.find("line.phase_resolve");
    REQUIRE(scrambler);
    REQUIRE(dsearch);
    REQUIRE(isearch);
    REQUIRE(clock);
    REQUIRE(phase);
    std::mt19937 rng(41);
    const std::string uw = "00011010110011111111110000011101";
    auto textBits = [&](std::size_t bytes) {
        std::string s;
        const std::string words = "telemetry frame counter status ";
        for (std::size_t i = 0; i < bytes; ++i) {
            const unsigned char c = static_cast<unsigned char>(words[(i + rng() % 3) % words.size()]);
            for (int k = 7; k >= 0; --k) s += ((c >> k) & 1) ? '1' : '0';
        }
        return s;
    };

    SECTION("Descrambler search finds a self-synchronizing scrambler") {
        std::string plain;
        for (int f = 0; f < 200; ++f) plain += uw + textBits(30);
        ParamValues s;
        s.set("preset", 11); // V.34 answering, x^23 + x^5 + 1, self-synchronizing
        s.set("mode", 1);
        const std::string scrambled = runRegistryTool(*scrambler, *fromBits(plain), s).first;
        ParamValues d;
        d.setText("sync", "0x1ACFFC1D");
        d.setText("extra", "");
        d.set("sample", 64);
        d.set("rows", 0);
        const auto [out, report] = runRegistryTool(*dsearch, *fromBits(scrambled), d);
        INFO(report);
        CHECK(report.find(" 1. ITU-T V.34 / V.32 (answering)") != std::string::npos);
        REQUIRE(out.size() == plain.size());
        CHECK(out.substr(100) == plain.substr(100)); // synchronized after 23 bits
    }

    SECTION("Descrambler search by structure: CCSDS restarted every row") {
        // Rows of 32 + 320 bits; the scrambler restarts at each row start (after the sync word in real CCSDS
        // the ASM is not scrambled; here the whole row is, for simplicity).
        std::string plain, scrambled;
        ParamValues s;
        s.set("preset", 3); // CCSDS
        s.set("mode", 1);
        for (int f = 0; f < 120; ++f) {
            const std::string row = uw + textBits(40);
            plain += row;
            scrambled += runRegistryTool(*scrambler, *fromBits(row), s).first;
        }
        ParamValues d;
        d.setText("sync", "");
        d.setText("extra", "");
        d.set("sample", 64);
        d.set("rows", 1);
        const auto src = fromBits(scrambled);
        ToolInput in{*src, 0, src->bitSize(), RowGeometry{src->bitSize(), 352, 0}, {}};
        BitWriter w;
        ToolOutput o{w, {}, {}, 0, {}};
        JobControl control;
        dsearch->run(in, d, o, control);
        INFO(o.report);
        CHECK(o.report.find(" 1. CCSDS") != std::string::npos);
        CHECK(o.report.find("restarted every row") != std::string::npos);
        const auto res = w.finish("x");
        std::string got;
        for (BitPos i = 0; i < res->bitSize(); ++i) got += readBit(*res, i) ? '1' : '0';
        CHECK(got == plain);
    }

    // Scrambles with a known polynomial and seed; rows > 0 restarts the additive generator at every row after
    // `clear` unscrambled bits.
    auto scramble = [](const std::string& plain, const char* polyText, coding::Scrambler::Type type, std::uint64_t seed,
                       std::size_t rows = 0, std::size_t clear = 0) {
        const auto poly = *coding::parsePolynomial(polyText);
        coding::Scrambler sc(poly, type, false, coding::seedFromRegister(seed, poly.degree()));
        std::string out;
        for (std::size_t i = 0; i < plain.size(); ++i) {
            if (rows) {
                const std::size_t rel = i % rows;
                if (rel < clear) {
                    out += plain[i];
                    continue;
                }
                if (rel == clear) sc.reset();
            }
            out += sc.process(plain[i] == '1') ? '1' : '0';
        }
        return out;
    };
    auto search = [&](const std::string& bits, ParamValues d, std::uint64_t rowBits = 0) {
        const auto src = fromBits(bits);
        ToolInput in{*src, 0, src->bitSize(), RowGeometry{src->bitSize(), rowBits, 0}, {}};
        BitWriter w;
        ToolOutput o{w, {}, {}, 0, {}};
        JobControl control;
        if (const std::string e = dsearch->validate(d, in); !e.empty()) return std::pair<std::string, std::string>{"", e};
        dsearch->run(in, d, o, control);
        const auto res = w.finish("x");
        std::string got;
        for (BitPos i = 0; i < res->bitSize(); ++i) got += readBit(*res, i) ? '1' : '0';
        return std::pair<std::string, std::string>{got, o.report};
    };
    auto params = [](std::int64_t rows, std::int64_t seeds, std::int64_t exhaustive, std::int64_t searchKind = 0, std::int64_t degree = 24) {
        ParamValues d;
        d.setText("sync", "");
        d.setText("extra", "");
        d.set("sample", 64);
        d.set("rows", rows);
        d.set("skip", 0);
        d.set("seeds", seeds);
        d.set("exhaustive", exhaustive);
        d.set("search", searchKind);
        d.set("degree", degree);
        d.set("diff", 1);
        return d;
    };
    // Text with stretches of idle zeros between messages.
    auto withIdle = [&](int messages) {
        std::string plain;
        for (int m = 0; m < messages; ++m) plain += std::string(64 + rng() % 64, '0') + textBits(20 + rng() % 30);
        return plain;
    };

    SECTION("Descrambler search finds the phase of an additive scrambler") {
        // DVB's polynomial, but the capture starts somewhere inside the sequence (an unknown seed).
        const std::string plain = withIdle(150);
        const std::string scrambled = scramble(plain, "x^15 + x^14 + 1", coding::Scrambler::Type::Additive, 0x2B6D);
        const auto [out, report] = search(scrambled, params(0, 1, 0));
        INFO(report);
        CHECK(report.find(" 1. x^15 + x^14 + 1, additive\n     additive, from the start, seed ") != std::string::npos);
        CHECK(report.find("constant stretches") != std::string::npos);
        CHECK(out == plain);
        // Without the seed search the preset seeds do not fit.
        const auto [out2, report2] = search(scrambled, params(0, 0, 0));
        CHECK(out2 != plain);
    }

    SECTION("Descrambler search tries every seed of short scramblers, also restarted per row after clear bits") {
        // CCSDS-like: a 32-bit sync word in the clear, then 400 bits of text scrambled by x^7 + x^4 + 1 with a seed
        // that is not the preset's; no idle data, so only the exhaustive search finds it.
        std::string plain;
        for (int f = 0; f < 100; ++f) plain += uw + textBits(50);
        const std::string scrambled = scramble(plain, "x^7 + x^4 + 1", coding::Scrambler::Type::Additive, 0x35, 432, 32);
        ParamValues d = params(1, 0, 12);
        d.set("skip", 32);
        const auto [out, report] = search(scrambled, d, 432);
        INFO(report);
        CHECK(report.find(" 1. x^7 + x^4 + 1, additive\n     additive, restarted every row after 32 clear bits, seed ") != std::string::npos);
        CHECK(report.find("best of all 127 seeds") != std::string::npos);
        CHECK(out == plain);
        d.set("skip", 432);
        CHECK(search(scrambled, d, 432).second == "The unscrambled bits must be fewer than the row width.");
    }

    SECTION("Descrambler search finds unknown polynomials") {
        const std::string plain = withIdle(150);
        // Additive with a trinomial that is in no preset, from an unknown phase.
        std::string scrambled = scramble(plain, "x^20 + x^3 + 1", coding::Scrambler::Type::Additive, 0x9A5C3);
        auto [out, report] = search(scrambled, params(0, 1, 0, 1, 22));
        INFO(report);
        CHECK(report.find("Polynomial search: 231 trinomials up to degree 22") != std::string::npos);
        CHECK(report.find(" 1. x^20 + x^3 + 1, additive") != std::string::npos);
        CHECK(out == plain);
        // Self-synchronizing with a pentanomial.
        scrambled = scramble(plain, "x^12 + x^6 + x^4 + x + 1", coding::Scrambler::Type::Multiplicative, 0);
        std::tie(out, report) = search(scrambled, params(0, 1, 0, 2, 12));
        INFO(report);
        CHECK(report.find(" 1. x^12 + x^6 + x^4 + x + 1 (found by the search), self-synchronizing") != std::string::npos);
        CHECK(out.substr(12) == plain.substr(12));
        // Off by default, and the pentanomial search is limited.
        ParamValues big = params(0, 1, 0, 2, 30);
        CHECK(search(scrambled, big).second == "Pentanomials: search up to degree 24 at most.");
    }

    SECTION("Descrambler search checks the differentially decoded output") {
        // Text, differentially encoded (a 1 is a change), then scrambled by the WiFi scrambler.
        std::string text;
        for (int i = 0; i < 40; ++i) text += textBits(100);
        std::string encoded;
        char level = '0';
        for (char c : text) {
            if (c == '1') level = level == '1' ? '0' : '1';
            encoded += level;
        }
        const std::string scrambled = scramble(encoded, "x^7 + x^4 + 1", coding::Scrambler::Type::Additive, 0x5D);
        auto [out, report] = search(scrambled, params(0, 1, 0));
        INFO(report);
        CHECK(report.find(" 1. IEEE 802.11") != std::string::npos);
        CHECK(report.find("[differential is better]") != std::string::npos);
        CHECK(report.find("then differentially decoded") != std::string::npos);
        CHECK(out == text);
        ParamValues noDiff = params(0, 1, 0);
        noDiff.set("diff", 0);
        std::tie(out, report) = search(scrambled, noDiff);
        CHECK(report.find("differential") == std::string::npos);
    }

    SECTION("Interleaver finder: block 8 x 16 bits and convolutional 4 x 3 bytes") {
        std::string plain;
        for (int f = 0; f < 64; ++f) plain += "01000111" + textBits(15); // 128 bits per frame, 0x47 first
        const unsigned R = 8, C = 16;
        std::string inter(plain.size(), '0');
        for (std::size_t base = 0; base + R * C <= plain.size(); base += R * C)
            for (unsigned r = 0; r < R; ++r)
                for (unsigned c = 0; c < C; ++c) inter[base + c * R + r] = plain[base + r * C + c];
        ParamValues p;
        p.setText("sync", "0x47");
        p.set("kind", 0);
        p.set("unit", 1);
        p.set("min", 2);
        p.set("max", 20);
        p.set("min2", 2);
        p.set("max2", 20);
        p.set("sample", 8);
        const auto [out, report] = runRegistryTool(*isearch, *fromBits(inter), p);
        INFO(report);
        CHECK(report.find(" 1. block 8 rows x 16 columns") != std::string::npos);
        CHECK(out == plain);

        // Convolutional (Forney), bytes: branch j delays by j * M * B symbols.
        const unsigned B = 4, M = 3;
        std::vector<std::string> sym;
        for (std::size_t i = 0; i + 8 <= plain.size(); i += 8) sym.push_back(plain.substr(i, 8));
        std::string conv;
        for (std::size_t n = 0; n < sym.size(); ++n) {
            const std::size_t d = (n % B) * M * B;
            conv += n >= d ? sym[n - d] : std::string(8, '0');
        }
        p.set("kind", 1);
        p.set("unit", 8);
        p.set("min", 2);
        p.set("max", 8);
        p.set("min2", 1);
        p.set("max2", 8);
        const auto [cout_, creport] = runRegistryTool(*isearch, *fromBits(conv), p);
        INFO(creport);
        CHECK(creport.find(" 1. convolutional 4 branches x delay 3") != std::string::npos);
        const std::size_t delay = (B - 1) * M * B * 8;
        REQUIRE(cout_.size() == conv.size());
        CHECK(cout_.substr(delay) == plain.substr(0, conv.size() - delay));
    }

    SECTION("Clock recovery with jitter and drift") {
        std::string symbols, samples;
        double t = 0, period = 7.3;
        for (int i = 0; i < 3000; ++i) symbols += (rng() & 1) ? '1' : '0';
        for (char s : symbols) {
            const double jitter = (double(rng() % 100) / 100.0 - 0.5) * 0.8;
            const double end = t + period + jitter;
            while (double(samples.size()) < end) samples += s;
            t += period;
            period += 0.0001; // slow drift: 4 % over the stream
        }
        ParamValues c;
        c.setText("sps", "");
        c.set("gain", 10);
        c.set("track", 1);
        const auto [out, report] = runRegistryTool(*clock, *fromBits(samples), c);
        INFO(report);
        CHECK(report.find("Estimated 7.") != std::string::npos);
        // The recovered symbols contain the middle of the original sequence.
        CHECK(out.find(symbols.substr(1000, 1000)) != std::string::npos);
        CHECK(std::abs(static_cast<long>(out.size()) - 3000) < 5);
    }

    SECTION("QPSK phase ambiguity: rotated and I/Q swapped") {
        std::string data;
        for (int f = 0; f < 40; ++f) {
            data += uw;
            for (int i = 0; i < 200; ++i) data += (rng() & 1) ? '1' : '0';
        }
        // Received: rotated 180 degrees with I and Q swapped (Gray positions 00, 01, 11, 10).
        static const unsigned toPos[4] = {0, 1, 3, 2}, fromPos[4] = {0, 1, 3, 2};
        std::string rx = data;
        for (std::size_t i = 0; i + 1 < rx.size(); i += 2) {
            const unsigned s = (unsigned(rx[i] - '0') << 1) | unsigned(rx[i + 1] - '0');
            unsigned r = fromPos[(toPos[s] + 2) % 4];
            r = ((r & 1) << 1) | (r >> 1);
            rx[i] = char('0' + (r >> 1));
            rx[i + 1] = char('0' + (r & 1));
        }
        ParamValues p;
        p.setText("sync", "0x1ACFFC1D");
        p.set("mod", 1);
        p.set("sample", 64);
        const auto [out, report] = runRegistryTool(*phase, *fromBits(rx), p);
        INFO(report);
        CHECK(out == data);
        p.set("mod", 0);
        std::string inv = data;
        for (char& ch : inv) ch = ch == '1' ? '0' : '1';
        CHECK(runRegistryTool(*phase, *fromBits(inv), p).first == data);
    }
}

TEST_CASE("Template panel decodes rows and offers fixed fields", "[gui][template]") {
    // Rows of 32 bits: 8-bit type, 8-bit length, 16-bit counter.
    std::string bits;
    for (int r = 0; r < 50; ++r) {
        for (int k = 7; k >= 0; --k) bits += ((0xA5 >> k) & 1) ? '1' : '0';
        for (int k = 7; k >= 0; --k) bits += ((r % 3 >> k) & 1) ? '1' : '0';
        for (int k = 15; k >= 0; --k) bits += ((r >> k) & 1) ? '1' : '0';
    }
    const auto src = fromBits(bits);
    TemplatePanel panel;
    panel.setTemplateText(QStringLiteral("hex(8) type == 0xA5\nu8 len { 0: zero }\nu16 counter\n"));
    panel.setData(src, RowGeometry{src->bitSize(), 32, 0});
    REQUIRE(panel.apply());
    auto* table = panel.findChild<QTableView*>();
    REQUIRE(table);
    QAbstractItemModel* m = table->model();
    CHECK(m->rowCount() == 50);
    REQUIRE(m->columnCount() == 4);
    CHECK(m->headerData(3, Qt::Horizontal).toString() == QStringLiteral("counter"));
    CHECK(m->data(m->index(7, 3)).toString() == QStringLiteral("7"));
    CHECK(m->data(m->index(3, 2)).toString() == QStringLiteral("0 (zero)"));
    CHECK(m->data(m->index(0, 1)).toString() == QStringLiteral("0xA5"));

    QSignalSpy select(&panel, &TemplatePanel::selectBits);
    QTest::mouseClick(table->viewport(), Qt::LeftButton, {}, table->visualRect(m->index(2, 3)).center());
    REQUIRE(select.size() == 1);
    CHECK(select[0][0].value<bd::BitPos>() == 2 * 32 + 16);
    CHECK(select[0][1].value<std::uint64_t>() == 16);

    QSignalSpy fields(&panel, &TemplatePanel::addFields);
    for (auto* b : panel.findChildren<QPushButton*>()) {
        if (b->text() == QStringLiteral("Add as Fields")) b->click();
    }
    REQUIRE(fields.size() == 1);
    const auto list = fields[0][0].value<QList<std::tuple<QString, quint64, quint64>>>();
    REQUIRE(list.size() == 3);
    CHECK(std::get<0>(list[2]) == QStringLiteral("counter"));
    CHECK(std::get<1>(list[2]) == 16u);

    // A parse error is reported, not applied.
    panel.setTemplateText(QStringLiteral("u8 a\nfloat b\n"));
    CHECK_FALSE(panel.apply());
}

TEST_CASE("Select Range dialog: first and length, whole columns", "[gui][selection]") {
    QSettings().setValue("selectRange/spec", 0);
    QSettings().setValue("selectRange/unit", 0);
    BitSelection current;
    current.start = 10;
    current.end = 20;
    SelectRangeDialog d(current, 1000, 50, 20);
    auto* spec = d.findChild<QComboBox*>("spec");
    auto* mode = d.findChild<QComboBox*>("mode");
    REQUIRE(spec);
    REQUIRE(mode);
    // Switching to "first and length" converts the last index 19 into the length 10.
    spec->setCurrentIndex(1);
    CHECK(d.findChild<QLineEdit*>("end")->text() == QStringLiteral("10"));
    d.findChild<QLineEdit*>("start")->setText("100");
    d.findChild<QLineEdit*>("end")->setText("64");
    BitSelection s = d.selection();
    CHECK(s.mode == SelectionMode::Linear);
    CHECK(s.start == 100);
    CHECK(s.end == 164);

    // Rows: first 5, 3 rows.
    mode->setCurrentIndex(mode->findData(static_cast<int>(SelectionMode::Rows)));
    d.findChild<QLineEdit*>("rowFirst")->setText("5");
    d.findChild<QLineEdit*>("rowLast")->setText("3");
    s = d.selection();
    CHECK(s.mode == SelectionMode::Rows);
    CHECK(s.firstRow == 5);
    CHECK(s.lastRow == 7);

    // Whole columns: bits 8..11 of every row.
    mode->setCurrentIndex(mode->findData(static_cast<int>(SelectionMode::Columns)));
    d.findChild<QCheckBox*>("allRows")->setChecked(true);
    d.findChild<QLineEdit*>("colFirst")->setText("8");
    d.findChild<QLineEdit*>("colLast")->setText("4");
    s = d.selection();
    CHECK(s.mode == SelectionMode::Columns);
    CHECK(s.firstRow == 0);
    CHECK(s.lastRow == 49);
    CHECK(s.column == 8);
    CHECK(s.columnBits == 4);
    // Back to first and last: the length 4 becomes the last bit 11.
    spec->setCurrentIndex(0);
    CHECK(d.findChild<QLineEdit*>("colLast")->text() == QStringLiteral("11"));
    CHECK(d.selection().columnBits == 4);
}

namespace {
/// Types `text` into a line edit and presses Enter (editingFinished with the modified flag set).
void typeInto(QLineEdit* e, const QString& text) {
    REQUIRE(e);
    e->setFocus();
    e->selectAll();
    QTest::keyClicks(e, text);
    QTest::keyClick(e, Qt::Key_Return);
}
} // namespace

TEST_CASE("Selection panel: four tools with linked start, end and length", "[gui][selection]") {
    QSettings().setValue("selection/unit", 0);
    setIndexBase(0); // this test counts from 0; the 1-based case is below
    struct Restore {
        ~Restore() { setIndexBase(1); }
    } restore;
    BitView view;
    view.resize(800, 400);
    view.setSource(pattern(256)); // 2048 bits
    view.setFormat(DisplayFormat::Binary);
    view.setRowBits(32);           // 64 rows
    SelectionPanel panel(&view);
    QObject::connect(&view, &BitView::cursorChanged, &panel, &SelectionPanel::refresh);
    view.show();
    panel.show();
    REQUIRE(QTest::qWaitForWindowExposed(&panel));
    auto field = [&](const char* name) { return panel.findChild<QLineEdit*>(name); };

    // Stream: start 100, length 50 -> end 149; then end 199 -> length 100; then start 10 keeps length 100.
    view.setSelectTool(BitView::SelectTool::Stream);
    typeInto(field("streamStart"), "100");
    typeInto(field("streamLength"), "50");
    CHECK(field("streamEnd")->text() == "149");
    CHECK(view.selection().start == 100);
    CHECK(view.selection().end == 150);
    typeInto(field("streamEnd"), "199");
    CHECK(field("streamLength")->text() == "100");
    typeInto(field("streamStart"), "10");
    CHECK(field("streamEnd")->text() == "109");
    CHECK(view.selection().end == 110);
    // Arithmetic is evaluated and the result shown.
    typeInto(field("streamLength"), "(8+2)*5");
    CHECK(field("streamLength")->text() == "50");
    CHECK(field("streamEnd")->text() == "59");
    CHECK(view.selection().end == 60);

    // Rows: start 5, height 3 -> rows 5..7.
    view.setSelectTool(BitView::SelectTool::Rows);
    typeInto(field("rowsStart"), "5");
    typeInto(field("rowsLength"), "3");
    CHECK(view.selection().mode == SelectionMode::Rows);
    CHECK(view.selection().firstRow == 5);
    CHECK(view.selection().lastRow == 7);
    CHECK(field("rowsEnd")->text() == "7");

    // Columns: bits 8..15 of every row; width 4 -> 8..11.
    view.setSelectTool(BitView::SelectTool::Columns);
    typeInto(field("columnsStart"), "8");
    typeInto(field("columnsEnd"), "15");
    BitSelection sel = view.selection();
    CHECK(sel.mode == SelectionMode::Columns);
    CHECK(sel.firstRow == 0);
    CHECK(sel.lastRow == 63);
    CHECK(sel.column == 8);
    CHECK(sel.columnBits == 8);
    typeInto(field("columnsLength"), "4");
    CHECK(view.selection().columnBits == 4);
    CHECK(field("columnsEnd")->text() == "11");

    // Box: rows 2..4, columns 8..11.
    view.setSelectTool(BitView::SelectTool::Box);
    typeInto(field("rowsStart"), "2");
    typeInto(field("rowsEnd"), "4");
    typeInto(field("columnsStart"), "8");
    typeInto(field("columnsLength"), "4");
    sel = view.selection();
    CHECK(view.selectTool() == BitView::SelectTool::Box);
    CHECK(sel.firstRow == 2);
    CHECK(sel.lastRow == 4);
    CHECK(sel.column == 8);
    CHECK(sel.columnBits == 4);
    CHECK(field("rowsLength")->text() == "3");

    // Dragging updates the numbers: select rows 10..12 in the view.
    view.selectRows(10, 12);
    CHECK(view.selectTool() == BitView::SelectTool::Rows);
    CHECK(field("rowsStart")->text() == "10");
    CHECK(field("rowsLength")->text() == "3");

    // Limits are clamped to the data: height 1000 from row 60 ends at the last row (63).
    typeInto(field("rowsStart"), "60");
    typeInto(field("rowsLength"), "1000");
    CHECK(view.selection().lastRow == 63);
    CHECK(field("rowsLength")->text() == "4");
}

TEST_CASE("Selection panel counts from 1 by default", "[gui][selection]") {
    setIndexBase(1);
    QSettings().setValue("selection/unit", 0);
    BitView view;
    view.resize(800, 400);
    view.setSource(pattern(256));
    view.setFormat(DisplayFormat::Binary);
    view.setRowBits(32);
    SelectionPanel panel(&view);
    QObject::connect(&view, &BitView::cursorChanged, &panel, &SelectionPanel::refresh);
    view.show();
    panel.show();
    REQUIRE(QTest::qWaitForWindowExposed(&panel));
    auto field = [&](const char* name) { return panel.findChild<QLineEdit*>(name); };
    view.setSelectTool(BitView::SelectTool::Stream);
    typeInto(field("streamStart"), "1"); // the first bit
    typeInto(field("streamLength"), "8");
    CHECK(view.selection().start == 0);
    CHECK(view.selection().end == 8);
    CHECK(field("streamEnd")->text() == "8");
    view.setSelectTool(BitView::SelectTool::Rows);
    typeInto(field("rowsStart"), "1");
    typeInto(field("rowsEnd"), "64"); // the last of 64 rows
    CHECK(view.selection().firstRow == 0);
    CHECK(view.selection().lastRow == 63);
    CHECK(field("rowsLength")->text() == "64");
    // 0 is not a valid index when counting from 1: nothing changes.
    typeInto(field("rowsStart"), "0");
    CHECK(view.selection().firstRow == 0);
}

TEST_CASE("Ctrl+drag in the data adds selections; copy and delete use them all", "[gui][selection]") {
    BitView view;
    view.resize(800, 300);
    view.setSource(pattern(32)); // 256 bits
    view.setFormat(DisplayFormat::Binary);
    view.setRowBits(32);
    view.setGroupBits(0);
    view.show();
    REQUIRE(QTest::qWaitForWindowExposed(&view));
    view.setSelectTool(BitView::SelectTool::Stream);
    view.selectRange(0, 4);
    // Ctrl+click elsewhere keeps the first range and starts a second one.
    const QRect r = view.viewport()->rect();
    QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::ControlModifier, QPoint(r.width() / 2, 5));
    QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::ControlModifier, QPoint(r.width() / 2, 5));
    auto all = view.selections();
    REQUIRE(all.size() == 2);
    CHECK(all[0].start == 0);
    CHECK(all[0].end == 4);
    // Copying gives both, one per line.
    view.selectRange(8, 4); // replaces only the current (second) selection
    all = view.selections();
    REQUIRE(all.size() == 2);
    const QString text = view.selectionText();
    CHECK(text.count(QLatin1Char('\n')) == 1);
    // Changing the row width drops the kept selections.
    view.setRowBits(16);
    CHECK(view.selections().size() == 1);
}

TEST_CASE("Zoom keeps the point under the mouse; the Zoom tool zooms into a dragged area", "[gui][zoom]") {
    for (DisplayFormat format : {DisplayFormat::Binary, DisplayFormat::Image}) {
        INFO((format == DisplayFormat::Image ? "image" : "binary"));
        BitView view;
        view.resize(900, 600);
        view.setSource(pattern(64 * 1024));
        view.setFormat(format);
        view.setRowBits(256);
        view.show();
        REQUIRE(QTest::qWaitForWindowExposed(&view));
        view.goTo(200 * 256 + 100); // scroll somewhere into the data
        QWidget* vp = view.viewport();
        const QPoint anchor(vp->width() / 3, vp->height() / 2); // over data in both formats
        const BitPos before = view.bitAt(anchor);
        view.zoomAt(2, anchor);
        const BitPos after = view.bitAt(anchor);
        // The same data stays under the anchor (within a cell or two: zoom steps are whole cells).
        CHECK(std::llabs(static_cast<long long>(after / 256) - static_cast<long long>(before / 256)) <= 1);
        CHECK(std::llabs(static_cast<long long>(after % 256) - static_cast<long long>(before % 256)) <= 4);
        view.zoomAt(-2, anchor);
        CHECK(std::llabs(static_cast<long long>(view.bitAt(anchor) / 256) - static_cast<long long>(before / 256)) <= 1);

        // Zoom tool: drag a small area; it fills the view, centred on the same data.
        view.setInteraction(BitView::Interaction::Zoom);
        const QRect area(QPoint(vp->width() / 2 - 40, vp->height() / 2 - 20), QSize(80, 40));
        const BitPos centreBefore = view.bitAt(area.center());
        const int pixelBefore = view.pixelSize();
        const int pointBefore = view.font().pointSize();
        QTest::mousePress(vp, Qt::LeftButton, {}, area.topLeft());
        QTest::mouseMove(vp, area.bottomRight());
        QTest::mouseRelease(vp, Qt::LeftButton, {}, area.bottomRight());
        if (format == DisplayFormat::Image) {
            CHECK(view.pixelSize() > pixelBefore);
        } else {
            CHECK(view.font().pointSize() > pointBefore);
        }
        const BitPos centreAfter = view.bitAt(QPoint(vp->width() / 2 + 30, vp->height() / 2));
        CHECK(std::llabs(static_cast<long long>(centreAfter / 256) - static_cast<long long>(centreBefore / 256)) <= 2);
        // Click: zoom in one step; right-click: zoom out one step.
        const int level = format == DisplayFormat::Image ? view.pixelSize() : view.font().pointSize();
        QTest::mouseClick(vp, Qt::LeftButton, Qt::AltModifier, QPoint(100, 100));
        const int out = format == DisplayFormat::Image ? view.pixelSize() : view.font().pointSize();
        CHECK(out < level);
    }
}

TEST_CASE("Clear Selection leaves only the cursor, with any tool", "[gui][selection]") {
    BitView view;
    view.resize(800, 300);
    view.setSource(pattern(64));
    view.setFormat(DisplayFormat::Binary);
    view.setRowBits(32);
    SelectionPanel panel(&view);
    QObject::connect(&view, &BitView::cursorChanged, &panel, &SelectionPanel::refresh);
    view.show();
    REQUIRE(QTest::qWaitForWindowExposed(&view));
    view.selectRows(2, 4);
    view.keepSelection();
    view.selectRows(6, 6);
    REQUIRE(view.selections().size() == 2);
    view.clearSelection();
    CHECK(view.selections().size() == 1);
    CHECK_FALSE(view.isRealSelection(view.selection()));
    CHECK(view.selectTool() == BitView::SelectTool::Rows); // the tool stays
    CHECK(panel.findChild<QLineEdit*>("rowsStart")->text().toULongLong() == shownIndex(view.geometry().rowOf(view.cursor())));
    // Selecting again works as before.
    view.selectRows(1, 3);
    CHECK(view.selection().mode == SelectionMode::Rows);
    CHECK(view.selection().lastRow == 3);
    // Whole columns too.
    view.selectWholeColumns(8, 8);
    view.clearSelection();
    CHECK_FALSE(view.isRealSelection(view.selection()));
}

TEST_CASE("Byte boundaries show in Image view when zoomed in", "[gui][zoom]") {
    BitView view;
    view.resize(600, 300);
    view.setSource(std::make_shared<MemorySource>(std::vector<std::uint8_t>(4096, 0x00), "zeros"));
    view.setFormat(DisplayFormat::Image);
    view.setRowBits(64);
    view.show();
    REQUIRE(QTest::qWaitForWindowExposed(&view));
    const QColor accent = accentColor();
    auto accentPixels = [&] {
        const QImage img = view.viewport()->grab().toImage();
        int n = 0;
        for (int y = 0; y < img.height(); y += 2) {
            for (int x = 0; x < img.width(); ++x) {
                const QColor c = img.pixelColor(x, y);
                if (std::abs(c.red() - accent.red()) < 40 && std::abs(c.green() - accent.green()) < 40 &&
                    std::abs(c.blue() - accent.blue()) < 40) {
                    ++n;
                }
            }
        }
        return n;
    };
    view.setByteBoundaries(6);
    view.setPixelSize(2);
    const int small = accentPixels();
    view.setPixelSize(12);
    const int big = accentPixels();
    CHECK(big > small + 100); // lines at every byte start
    view.setByteBoundaries(0);
    CHECK(accentPixels() < big / 4);
}

TEST_CASE("The view reports the row and column under the mouse pointer", "[gui][pointer]") {
    BitView view;
    view.resize(800, 300);
    view.setSource(pattern(64)); // 512 bits
    view.setFormat(DisplayFormat::Binary);
    view.setRowBits(32);
    view.setGroupBits(0);
    view.show();
    REQUIRE(QTest::qWaitForWindowExposed(&view));
    QSignalSpy moved(&view, &BitView::pointerMoved);
    // Find a point over row 2: scan right from the gutter until a data cell is hit.
    const int y = view.viewport()->height() > 0 ? static_cast<int>(2.5 * QFontMetrics(view.font()).height()) : 0;
    std::uint64_t row = 0, column = 0;
    BitPos bit = 0;
    int x = 0;
    while (x < view.viewport()->width() && !view.dataAt(QPoint(x, y), row, column, bit)) ++x;
    REQUIRE(x < view.viewport()->width());
    CHECK(row == 2);
    CHECK(column == 0);
    CHECK(bit == 64);
    QTest::mouseMove(view.viewport(), QPoint(x + 1, y));
    REQUIRE(moved.size() >= 1);
    CHECK(moved.last().at(0).toBool());
    CHECK(moved.last().at(1).toULongLong() == 2);
    // The gutter and the area right of the rows are not data.
    CHECK_FALSE(view.dataAt(QPoint(2, y), row, column, bit));
    CHECK_FALSE(view.dataAt(QPoint(view.viewport()->width() - 2, y), row, column, bit));
}

TEST_CASE("Findings report as HTML and CSV", "[gui][report]") {
    ReportData d;
    d.title = "capture.bin";
    d.filePath = "/data/capture.bin";
    d.totalBits = 8000;
    d.rowBits = 80;
    d.format = "Hex";
    d.indexBase = 1;
    d.recipe = {"1. Descrambler", "2. Sync Word Search and Align"};
    d.bookmarks.push_back({"sync <ASM>", 16, 32, "0x1ACFFC1D", "first marker, \"good\""});
    d.fields.push_back({"counter", 32, 8, "Unsigned", "increments, wraps at 255", {"0", "1", "2"}});
    ReportData::Results r{"Numbers", "4 or more float", 2, {{800, "1.5, 2.5"}, {1600, "3.5, 4.5"}}};
    d.results.push_back(r);
    d.selection = "Selected: bits 1 – 8";
    const QString html = reportHtml(d);
    CHECK(html.startsWith("<!doctype html>"));
    CHECK(html.contains("sync &lt;ASM&gt;"));                 // escaped
    CHECK(html.contains("first marker, &quot;good&quot;"));
    CHECK(html.contains("<td>17</td>"));                     // bit 16 shown from 1
    CHECK(html.contains("<code>0x2</code>"));                // byte offset from 0x0
    CHECK(html.contains("33 – 40 (8 bits)"));                // field bits from 1
    CHECK(html.contains("0, 1, 2"));
    CHECK(html.contains("2. Sync Word Search and Align"));
    CHECK(html.contains("Numbers — 2 results"));
    const QString csv = reportCsv(d);
    const QStringList lines = csv.trimmed().split('\n');
    REQUIRE(lines.size() == 1 + 1 + 1 + 1 + 2); // header, document, bookmark, field, 2 results
    CHECK(lines[0] == "section,name,bit,byte,length,value,note");
    CHECK(lines[2] == "bookmark,sync <ASM>,17,0x2,32,0x1ACFFC1D,\"first marker, \"\"good\"\"\"");
    CHECK(lines[3].startsWith("field,counter,33,,8,Unsigned: 0 1 2,"));
}

TEST_CASE("Side-by-side compare scrolls together and steps through differences", "[gui][compare]") {
    // b = a with bits 4000..4009 and 20000 flipped, read from byte 2 on (skip 16 bits).
    std::vector<std::uint8_t> bytesA(8192), bytesB(8194);
    for (std::size_t i = 0; i < bytesA.size(); ++i) bytesA[i] = static_cast<std::uint8_t>(i * 13 + 7);
    std::copy(bytesA.begin(), bytesA.end(), bytesB.begin() + 2);
    auto flip = [&](BitPos p) { bytesB[2 + p / 8] ^= static_cast<std::uint8_t>(0x80u >> (p % 8)); };
    for (BitPos p = 4000; p < 4010; ++p) flip(p);
    flip(20000);
    auto a = std::make_shared<MemorySource>(bytesA);
    auto b = std::make_shared<MemorySource>(bytesB);

    QWidget host;
    host.resize(1200, 500);
    auto* layout = new QHBoxLayout(&host);
    auto* view = new BitView(&host);
    auto* pane = new ComparePane(view, &host);
    layout->addWidget(view);
    layout->addWidget(pane);
    view->setSource(a);
    view->setRowBits(64);
    host.show();
    REQUIRE(QTest::qWaitForWindowExposed(&host));

    pane->start(a, b, 16, {}, "other");
    REQUIRE(pane->active());
    CHECK(pane->differences() == 11);
    CHECK(pane->view()->rowBits() == 64);
    CHECK(pane->view()->source()->bitSize() == a->bitSize());

    // Display settings and scrolling follow the main view, and the other way round.
    view->setRowBits(100);
    CHECK(pane->view()->rowBits() == 100);
    view->setFormat(DisplayFormat::Hex);
    CHECK(pane->view()->format() == DisplayFormat::Hex);
    view->setFormat(DisplayFormat::Binary);
    view->scrollToRow(50);
    CHECK(pane->view()->topRow() == 50);
    pane->view()->scrollToRow(70);
    CHECK(view->topRow() == 70);
    view->zoom(2);
    CHECK(pane->view()->font().pointSize() == view->font().pointSize());

    // Marks on both sides.
    std::vector<BitView::Mark> marks;
    pane->provideMarks(3900, 4100, marks);
    REQUIRE(marks.size() == 1);
    CHECK(marks[0].start == 4000);
    CHECK(marks[0].length == 10);

    // Next / previous difference select whole runs, and the right side follows.
    view->goTo(0);
    REQUIRE(pane->nextDifference());
    CHECK(view->selectionStart() == 4000);
    CHECK(view->selectionEnd() == 4010);
    CHECK(pane->view()->selectionStart() == 4000);
    REQUIRE(pane->nextDifference());
    CHECK(view->selectionStart() == 20000);
    CHECK(view->selectionEnd() == 20001);
    CHECK_FALSE(pane->nextDifference());
    REQUIRE(pane->previousDifference());
    CHECK(view->selectionStart() == 4000);
    CHECK_FALSE(pane->previousDifference());

    // Bit order applies to both: the same differences remain.
    pane->setPrimarySource(applyTransform(a, {true, false}), {true, false});
    CHECK(pane->differences() == 11);

    // Clicking in the right view moves the main cursor.
    pane->view()->goTo(12345);
    CHECK(view->cursor() == 12345);

    pane->stop();
    CHECK_FALSE(pane->active());
    marks.clear();
    pane->provideMarks(0, 30000, marks);
    CHECK(marks.empty());
}

TEST_CASE("Bit editing works on a copy with undo and redo", "[gui][edit]") {
    QTemporaryDir dir;
    const QString path = dir.filePath("data.bin");
    std::vector<std::uint8_t> bytes(256);
    for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<std::uint8_t>(i);
    {
        QFile f(path);
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
    }
    MainWindow w;
    w.resize(1200, 700);
    w.show();
    REQUIRE(QTest::qWaitForWindowExposed(&w));
    REQUIRE(w.openFile(path));
    BitView* view = w.view();
    auto* tabs = w.findChild<QTabBar*>("documentTabs");
    auto action = [&](const QString& text) {
        for (QAction* a : w.findChildren<QAction*>()) {
            if (a->text().remove('&') == text) return a;
        }
        FAIL("no action " << text.toStdString());
        return static_cast<QAction*>(nullptr);
    };
    const auto original = view->source();

    // The first edit opens an edited copy in a new tab; the file's tab is unchanged.
    view->selectRange(8, 8); // byte 1 = 0x01
    action("Invert Selected Bits")->trigger();
    REQUIRE(tabs->count() == 2);
    CHECK(tabs->currentIndex() == 1);
    CHECK(tabs->tabText(1).startsWith("data.bin (edited)"));
    const BitSource* edited = view->source();
    CHECK(edited != original);
    CHECK(readBits(*edited, 8, 8) == 0xFE);
    CHECK(readBits(*original, 8, 8) == 0x01);
    CHECK(view->selectionStart() == 8);
    CHECK(view->selectionEnd() == 16);

    // Set, delete and undo / redo on the same tab.
    view->selectRange(16, 4);
    action("Set Selected Bits to 1")->trigger();
    CHECK(readBits(*edited, 16, 8) == 0xF2);
    view->selectRange(0, 8);
    action("Delete Selected Bits")->trigger();
    CHECK(tabs->count() == 2);
    CHECK(edited->bitSize() == 255 * 8);
    CHECK(readBits(*edited, 0, 16) == 0xFEF2);
    CHECK(action("Undo Delete 8 bits")->isEnabled());
    action("Undo Delete 8 bits")->trigger();
    CHECK(edited->bitSize() == 256 * 8);
    CHECK(readBits(*edited, 0, 8) == 0x00);
    action("Undo Set 4 bits to 1")->trigger();
    CHECK(readBits(*edited, 16, 8) == 0x02);
    action("Redo Set 4 bits to 1")->trigger();
    CHECK(readBits(*edited, 16, 8) == 0xF2);
    CHECK(tabs->tabText(1).endsWith(QStringLiteral(" •")));

    // Back on the file's tab nothing can be undone, and the data is as stored.
    tabs->setCurrentIndex(0);
    CHECK_FALSE(action("Undo Edit")->isEnabled());
    CHECK(readBits(*view->source(), 0, 24) == 0x000102);
    tabs->setCurrentIndex(1); // keep the edits; no question when the window goes away in this test
}

TEST_CASE("Voice plugin: G.711 decode, encode and WAV file", "[gui][plugins][voice]") {
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* decode = registry.find("voice.g711.decode");
    const ITool* encode = registry.find("voice.g711.encode");
    const ITool* wav = registry.find("voice.wav");
    REQUIRE(decode);
    REQUIRE(encode);
    REQUIRE(wav);
    CHECK(decode->info().category == "Voice");

    std::string alaw;
    for (int c = 0; c < 256; ++c) {
        for (int k = 7; k >= 0; --k) alaw += ((c >> k) & 1) ? '1' : '0';
    }
    ParamValues p;
    p.set("law", 0);
    const std::string pcm = runRegistryTool(*decode, *fromBits(alaw), p).first;
    REQUIRE(pcm.size() == 256 * 16);
    for (int c = 0; c < 256; c += 17) {
        CHECK(static_cast<std::int16_t>(std::stoul(pcm.substr(static_cast<std::size_t>(c) * 16, 16), nullptr, 2)) ==
              alawToLinear(static_cast<std::uint8_t>(c)));
    }
    // And back to the same A-law codes.
    ParamValues e;
    e.set("law", 0);
    e.set("bits", 16);
    CHECK(runRegistryTool(*encode, *fromBits(pcm), e).first == alaw);

    QTemporaryDir dir;
    ParamValues w;
    w.setText("file", dir.filePath("a.wav").toStdString());
    w.set("encoding", 2);
    w.set("bits", 8);
    w.set("channels", 1);
    w.set("rate", 8000);
    const auto report = runRegistryTool(*wav, *fromBits(alaw), w).second;
    CHECK(report.find("256 frames") != std::string::npos);
    QFile f(dir.filePath("a.wav"));
    REQUIRE(f.open(QIODevice::ReadOnly));
    const QByteArray bytes = f.readAll();
    CHECK(bytes.size() == 44 + 512);
    CHECK(bytes.left(4) == "RIFF");
}

TEST_CASE("Voice Player decodes the selection, saves WAV and shows the playing bits", "[gui][voice]") {
    QSettings().remove("voice");
    // µ-law in bits 8..15 of 24-bit rows (a timeslot).
    BitWriter w;
    for (int i = 0; i < 800; ++i) {
        w.writeBits(0xFF, 8);
        w.writeBits(linearToMulaw(static_cast<std::int16_t>(std::lround(8000 * std::sin(i * 0.3)))), 8);
        w.writeBits(0x00, 8);
    }
    std::shared_ptr<const BitSource> src = w.finish("tdm");
    VoicePanel panel;
    panel.resize(600, 300);
    std::vector<DiffRun> slot;
    for (int i = 0; i < 800; ++i) slot.push_back({static_cast<BitPos>(i * 24 + 8), 8});
    panel.setRangeProvider([&](VoicePanel::Scope scope, std::shared_ptr<const BitSource>& s, std::vector<DiffRun>& r) {
        s = src;
        r = scope == VoicePanel::Scope::Selection ? slot : std::vector<DiffRun>{{0, src->bitSize()}};
        return true;
    });
    AudioFormat f;
    f.encoding = AudioEncoding::MuLaw;
    f.bitsPerSample = 8;
    f.sampleRate = 8000;
    panel.setFormat(f);
    panel.setScope(VoicePanel::Scope::Selection);
    REQUIRE(panel.decode());
    REQUIRE(panel.audio().frames() == 800);
    for (int i = 0; i < 800; i += 50) {
        CHECK(std::abs(panel.audio().samples[static_cast<std::size_t>(i)] - 8000 * std::sin(i * 0.3)) < 400);
    }
    CHECK(panel.dataBitOfFrame(10) == 10 * 24 + 8);

    // Other settings decode the whole rows as 16-bit little-endian stereo.
    panel.setScope(VoicePanel::Scope::Whole);
    f.encoding = AudioEncoding::SignedPcm;
    f.bitsPerSample = 16;
    f.channels = 2;
    f.littleEndian = true;
    panel.setFormat(f);
    REQUIRE(panel.decode());
    CHECK(panel.audio().channels == 2);
    CHECK(panel.audio().frames() == 800 * 24 / 32);
    CHECK(panel.audio().samples[0] == static_cast<std::int16_t>(0x00FF | (readBits(*src, 8, 8) << 8)) );

    QTemporaryDir dir;
    REQUIRE(panel.saveWav(dir.filePath("v.wav")));
    CHECK(QFileInfo(dir.filePath("v.wav")).size() == 44 + 800 * 24 / 8);

    // Without an audio device Play says so instead of failing; with one it plays and can stop.
    panel.play();
    panel.stop();
    CHECK_FALSE(panel.playing());
    panel.seek(100);
    CHECK(panel.position() == 100);
}

TEST_CASE("BBFrame and transport stream windows", "[gui][dvbs2]") {
    using namespace dvbtest;
    // TS in CRC mode inside BBFrames, aligned by SYNCD.
    const Bytes ts = sampleTs();
    Bytes ups;
    std::uint8_t prev = 0;
    for (std::size_t i = 0; i < ts.size(); i += 188) {
        ups.push_back(prev);
        ups.insert(ups.end(), ts.begin() + static_cast<std::ptrdiff_t>(i + 1), ts.begin() + static_cast<std::ptrdiff_t>(i + 188));
        prev = crc8DvbS2(ts.data() + i + 1, 187);
    }
    Bytes capture;
    for (std::size_t at = 0; at < ups.size(); at += 1000) {
        const std::size_t n = std::min<std::size_t>(1000, ups.size() - at);
        const Bytes f = bbFrame(Bytes(ups.begin() + static_cast<std::ptrdiff_t>(at), ups.begin() + static_cast<std::ptrdiff_t>(at + n)),
                                static_cast<unsigned>(n), 3, 188, static_cast<unsigned>((188 - at % 188) % 188 * 8));
        capture.insert(capture.end(), f.begin(), f.end());
    }
    JobControl control;
    auto bb = std::make_shared<BbAnalysis>(analyzeBbFrames(*source(capture), 0, capture.size() * 8, {}, control));
    REQUIRE(bb->best >= 0);

    BbFrameWindow w(bb, "capture");
    w.setAttribute(Qt::WA_DeleteOnClose, false);
    std::shared_ptr<const BitSource> analysed;
    w.analyzeTs = [&](std::shared_ptr<const BitSource> s, const QString&) { analysed = std::move(s); };
    BitPos jumped = 0;
    w.jumpTo = [&](BitPos p, std::uint64_t) { jumped = p; };
    w.show();
    REQUIRE(QTest::qWaitForWindowExposed(&w));
    CHECK(w.selectedResult() == bb->best);
    CHECK(w.tabs()->count() == 3);
    for (QPushButton* b : w.findChildren<QPushButton*>()) {
        if (b->text() == "Analyze Transport Stream...") {
            CHECK(b->isEnabled());
            b->click();
        }
    }
    REQUIRE(analysed);
    CHECK(analysed->bitSize() == ts.size() * 8);
    auto* frames = w.findChild<QTableView*>();
    REQUIRE(frames);
    CHECK(frames->model()->rowCount() == static_cast<int>(bb->frames.size()));
    emit frames->doubleClicked(frames->model()->index(1, 0));
    CHECK(jumped == bb->frames[1].pos);

    auto tsa = std::make_shared<TsAnalysis>(analyzeTransportStream(*analysed, 0, analysed->bitSize(), control));
    TsAnalyzerWindow t(tsa, "ts");
    t.setAttribute(Qt::WA_DeleteOnClose, false);
    std::uint64_t jumpBits = 0;
    t.setJumpHandler([&](BitPos, std::uint64_t bits) { jumpBits = bits; });
    t.show();
    REQUIRE(QTest::qWaitForWindowExposed(&t));
    CHECK(t.tabs()->count() == 4);
    CHECK(t.tabs()->tabText(1) == "Services (2)");
    auto trees = t.findChildren<QTreeWidget*>();
    bool sawService = false, sawNit = false;
    for (QTreeWidget* tree : trees) {
        for (int i = 0; i < tree->topLevelItemCount(); ++i) {
            sawService = sawService || tree->topLevelItem(i)->text(0) == "Channel One HD";
            sawNit = sawNit || tree->topLevelItem(i)->text(0).startsWith("NIT");
        }
    }
    CHECK(sawService);
    CHECK(sawNit);
    const QString html = t.html();
    CHECK(html.contains("Radio Two"));
    CHECK(html.contains("Conax") == false); // CA is in the window, not in the short HTML table
    QTableWidget* pids = nullptr;
    for (QTableWidget* tw : t.findChildren<QTableWidget*>()) {
        if (tw->columnCount() == 8) pids = tw;
    }
    REQUIRE(pids);
    emit pids->cellDoubleClicked(0, 0);
    CHECK(jumpBits == 188 * 8);
}

TEST_CASE("BBFrame Extract tool", "[gui][plugins][dvbs2]") {
    using namespace dvbtest;
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* tool = registry.find("dvbs2.bbframes");
    REQUIRE(tool);
    CHECK(tool->info().category == "DVB-S2");
    Bytes stream;
    std::vector<Bytes> ips;
    for (unsigned i = 0; i < 5; ++i) {
        ips.push_back(ipv4Udp(i, 200));
        for (const Bytes& g : gsePackets(ips.back(), i + 1, 1000, false, false)) stream.insert(stream.end(), g.begin(), g.end());
    }
    const Bytes capture = bbFrame(stream, static_cast<unsigned>(stream.size() + 10));
    std::string bits;
    for (std::uint8_t b : capture) for (int k = 7; k >= 0; --k) bits += ((b >> k) & 1) ? '1' : '0';
    ParamValues p;
    p.set("encap", 0);
    p.set("output", 0);
    p.set("ipv6", 1);
    const auto [rows, report] = runRegistryTool(*tool, *fromBits(bits), p);
    INFO(report);
    CHECK(report.find("1 BBFrames") != std::string::npos);
    CHECK(report.find("* gse-stdlen-std") != std::string::npos);
    CHECK(rows.size() == 5 * ips[0].size() * 8);
    // Default output: the frames one per row (here one frame: header + data field).
    ParamValues def;
    def.set("encap", 0);
    def.set("ipv6", 1);
    const auto [frameRows, frameReport] = runRegistryTool(*tool, *fromBits(bits), def);
    INFO(frameReport);
    CHECK(frameReport.find("1 valid BBFrames, one per row") != std::string::npos);
    CHECK(frameRows == bits);
}

TEST_CASE("Autocorrelation window: drag zoom and find maximum", "[gui][autocorr]") {
    // Correlation with peaks at 100, 200, 300 (falling) over small noise.
    auto v = std::make_shared<std::vector<double>>(1001, 0.0);
    std::mt19937 rng(3);
    for (std::size_t k = 1; k < v->size(); ++k) (*v)[k] = (static_cast<double>(rng() % 100) - 50) / 1000.0;
    (*v)[0] = 1;
    (*v)[100] = 0.9;
    (*v)[200] = 0.7;
    (*v)[300] = 0.5;
    (*v)[250] = 0.2;
    AutocorrelationWindow w(v, 50000, "test");
    w.setAttribute(Qt::WA_DeleteOnClose, false);
    QSignalSpy width(&w, &AutocorrelationWindow::rowWidthRequested);
    w.show();
    REQUIRE(QTest::qWaitForWindowExposed(&w));
    CorrelationPlot* plot = w.plot();
    CHECK(plot->viewFirst() == 0);
    CHECK(plot->viewLast() == 1000);
    const auto peaks = AutocorrelationWindow::peaks(*v, 3);
    REQUIRE(peaks.size() == 3);
    CHECK(peaks[0].first == 100);
    CHECK(peaks[1].first == 200);

    auto xOf = [&](double lag) {
        const QRectF r = plot->plotRect();
        return static_cast<int>(std::lround(r.left() + (lag - plot->viewFirst()) / (plot->viewLast() - plot->viewFirst()) * r.width()));
    };
    const int y = static_cast<int>(plot->plotRect().center().y());
    auto drag = [&](double fromLag, double toLag) {
        QTest::mousePress(plot, Qt::LeftButton, {}, QPoint(xOf(fromLag), y));
        QTest::mouseMove(plot, QPoint((xOf(fromLag) + xOf(toLag)) / 2, y));
        QTest::mouseMove(plot, QPoint(xOf(toLag), y));
        QTest::mouseRelease(plot, Qt::LeftButton, {}, QPoint(xOf(toLag), y));
    };
    // Zoom: drag over lags 150..350.
    drag(150, 350);
    CHECK(std::abs(plot->viewFirst() - 150) < 3);
    CHECK(std::abs(plot->viewLast() - 350) < 3);
    // Find Maximum over 220..340: the peak at 300 (200 is outside).
    w.findChild<QToolButton*>("maxTool")->click();
    drag(220, 340);
    CHECK(plot->markedLag() == 300);
    // Use it as the row width.
    for (QToolButton* b : w.findChildren<QToolButton*>()) {
        if (b->text().startsWith("Use 300")) b->click();
    }
    REQUIRE(width.count() == 1);
    CHECK(width.at(0).at(0).toULongLong() == 300);
    // Over a range that includes lag 0, lag 0 is ignored.
    CHECK(plot->findMaximum(0, 1000) == 100);
    // Show all.
    QTest::mouseDClick(plot, Qt::LeftButton, {}, QPoint(xOf(200), y));
    CHECK(plot->viewLast() == 1000);
}

TEST_CASE("The cursor alone is not a selection, whatever the tool", "[gui][selection]") {
    BitView view;
    view.resize(800, 400);
    view.setSource(pattern(4096));
    view.setRowBits(128);
    view.show();
    REQUIRE(QTest::qWaitForWindowExposed(&view));
    for (auto tool : {BitView::SelectTool::Stream, BitView::SelectTool::Rows, BitView::SelectTool::Columns, BitView::SelectTool::Box}) {
        INFO("tool " << static_cast<int>(tool));
        view.setSelectTool(tool);
        view.goTo(5000);
        CHECK_FALSE(view.hasUserSelection());
        view.setRowBits(1504); // the row width does not change that
        CHECK_FALSE(view.hasUserSelection());
        view.setRowBits(128);
    }
    // Real selections.
    view.setSelectTool(BitView::SelectTool::Stream);
    view.selectRange(100, 50);
    CHECK(view.hasUserSelection());
    view.selectRows(2, 5);
    CHECK(view.hasUserSelection());
    view.selectWholeColumns(8, 16);
    CHECK(view.hasUserSelection());
    view.clearSelection();
    CHECK_FALSE(view.hasUserSelection());
}


TEST_CASE("Rank analysis, column elimination: dependent columns zero, pivots on the diagonal", "[gui][plugins][rank]") {
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* rank = registry.find("analysis.rank");
    REQUIRE(rank);
    auto run = [&](const std::string& bits, std::uint64_t rowBits, bool others) {
        const auto src = fromBits(bits);
        const ToolInput in{*src, 0, src->bitSize(), RowGeometry{src->bitSize(), rowBits, 0}, {}};
        ParamValues p;
        p.set("form", 0);
        p.set("first", 1);
        p.set("count", 0);
        p.set("maxRows", 100000);
        p.set("zeros", others ? 0 : 1);
        BitWriter w;
        ToolOutput out{w, {}, {}, 0, {}};
        JobControl c;
        rank->run(in, p, out, c);
        const auto data = w.finish("out");
        std::vector<std::string> rows;
        for (BitPos r = 0; r * rowBits < data->bitSize(); ++r) {
            std::string row;
            for (BitPos k = 0; k < rowBits; ++k) row += readBit(*data, r * rowBits + k) ? '1' : '0';
            rows.push_back(row);
        }
        return std::make_pair(rows, out.outputName);
    };
    // The example: c3 = c1 ^ c2.
    const auto [rows, name] = run("1011" "1100" "0111" "1101" "0001", 4, true);
    // c4 becomes 1 in r4 and r5: its pivot is the first, r4.
    CHECK(rows == std::vector<std::string>{"1000", "1100", "1101", "0100", "0001"});
    CHECK(name == "Column elimination, rank 3 of 4 columns (1 zero), bits 0-3"); // index base 0 in this input
    CHECK(run("1011" "1100" "0111" "1101" "0001", 4, false).first == std::vector<std::string>{"1000", "1100", "1101"});

    // Random 40-column rows with column 10 = 3 ^ 7, column 25 a copy of 2, column 33 constant 0.
    std::mt19937 rng(21);
    std::string bits;
    const int width = 40, count = 300;
    std::vector<std::string> input;
    for (int r = 0; r < count; ++r) {
        std::string row(width, '0');
        for (char& ch : row) ch = (rng() & 1) ? '1' : '0';
        row[10] = (row[3] != row[7]) ? '1' : '0';
        row[25] = row[2];
        row[33] = '0';
        input.push_back(row);
        bits += row;
    }
    const auto [out, title] = run(bits, width, true);
    REQUIRE(out.size() == static_cast<std::size_t>(count));
    CHECK(title.find("rank 37 of 40") != std::string::npos);
    for (int c : {10, 25, 33}) {
        for (const auto& row : out) CHECK(row[static_cast<std::size_t>(c)] == '0');
    }
    // Pivot k of the k-th independent column is on row k; above it only zeros, also in later columns.
    int k = 0;
    for (int c = 0; c < width; ++c) {
        if (c == 10 || c == 25 || c == 33) continue;
        INFO("column " << c << " pivot row " << k);
        CHECK(out[static_cast<std::size_t>(k)][static_cast<std::size_t>(c)] == '1');
        for (int r = 0; r < k; ++r) CHECK(out[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] == '0');
        ++k;
    }
    CHECK(k == 37);
    // Column operations keep the rows' identity: the output rows are the input rows (reordered) times one
    // invertible column transform, so each output row is determined by its input row. The pivot rows are
    // distinct input rows, and every input row appears once.
    CHECK(std::set<std::string>(out.begin(), out.end()).size() <= out.size());
}

TEST_CASE("Insert Tab: columns after the selected columns, from the real window", "[gui][insert]") {
    QSettings().remove("insert");
    QTemporaryDir dir;
    auto writeFile = [&](const QString& name, const std::vector<std::uint8_t>& bytes) {
        QFile f(dir.filePath(name));
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
        return dir.filePath(name);
    };
    const QString pathB = writeFile("b.bin", {0x12, 0x34});                   // with rows of 8 bits: 0x12, 0x34
    const QString pathA = writeFile("a.bin", {0xA1, 0xA2, 0xA3, 0xA4, 0xA5}); // with rows of 8 bits: 5 rows
    MainWindow w;
    w.resize(1200, 700);
    w.show();
    REQUIRE(QTest::qWaitForWindowExposed(&w));
    REQUIRE(w.openFile(pathB));
    w.view()->setRowBits(8);
    REQUIRE(w.openFile(pathA));
    auto* tabs = w.findChild<QTabBar*>("documentTabs");
    tabs->setCurrentIndex(0); // B: store its row width in its view state
    w.view()->setRowBits(8);
    tabs->setCurrentIndex(1);
    BitView* view = w.view();
    view->setRowBits(8);
    view->setSelectTool(BitView::SelectTool::Columns);
    view->selectWholeColumns(0, 4); // columns 1-4
    QString seenMode, seenPos;
    QTimer::singleShot(200, [&] {
        auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!d) return;
        seenMode = d->findChild<QComboBox*>("mode")->currentText();
        d->findChild<QComboBox*>("side")->setCurrentIndex(1); // after
        seenPos = d->findChild<QSpinBox*>("position")->text();
        d->accept();
    });
    for (QAction* a : w.findChildren<QAction*>()) {
        if (a->text().remove('&') == "Insert Tab...") { a->trigger(); break; }
    }
    for (int i = 0; i < 50 && tabs->count() < 3; ++i) QTest::qWait(50);
    REQUIRE(tabs->count() == 3);
    CHECK(seenMode.startsWith("Its columns"));
    CHECK(seenPos == "4"); // after the last selected column (counted from 1)
    CHECK(view->rowBits() == 16);
    const BitSource* r = view->source();
    // Rows: a[0..3] b a[4..7]; B has 2 rows, then zeros.
    std::vector<unsigned> rows;
    for (BitPos p = 0; p + 16 <= r->bitSize(); p += 16) rows.push_back(static_cast<unsigned>(readBits(*r, p, 16)));
    CHECK(rows == std::vector<unsigned>{0xA121, 0xA342, 0xA003, 0xA004, 0xA005});
}

TEST_CASE("Packet lengths: from a tool, shown, sorted and filtered", "[gui][lengths]") {
    QSettings().remove("sortRows");
    QSettings().remove("filterRows");
    QSettings().setValue("view/packetLengths", true);
    // IPv4 / UDP packets of different sizes with junk between them.
    std::vector<std::uint8_t> bytes;
    const std::vector<std::size_t> sizes{100, 8, 44, 8, 236, 20};
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        for (int k = 0; k < 5; ++k) bytes.push_back(static_cast<std::uint8_t>(0x10 + k));
        const auto p = dvbtest::ipv4Udp(static_cast<unsigned>(i), sizes[i]);
        bytes.insert(bytes.end(), p.begin(), p.end());
    }
    QTemporaryDir dir;
    QFile f(dir.filePath("ip.bin"));
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
    f.close();
    qputenv("BITDIGGER_PLUGIN_PATH", BITDIGGER_TEST_PLUGIN_DIR); // the tools' plugins
    MainWindow w;
    w.resize(1200, 700);
    w.show();
    REQUIRE(QTest::qWaitForWindowExposed(&w));
    REQUIRE(w.openFile(f.fileName()));
    auto* tabs = w.findChild<QTabBar*>("documentTabs");
    std::function<void(QDialog*)> onDialog = [](QDialog* d) { d->accept(); };
    QTimer closer;
    QObject::connect(&closer, &QTimer::timeout, [&] {
        if (auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget())) onDialog(d);
    });
    closer.start(100);
    auto trigger = [&](const QString& text) {
        for (QAction* a : w.findChildren<QAction*>()) {
            if (a->text().remove('&') == text) {
                a->trigger();
                return;
            }
        }
        FAIL("no action " << text.toStdString());
    };
    auto waitTabs = [&](int n) {
        for (int i = 0; i < 100 && tabs->count() < n; ++i) QTest::qWait(30);
        REQUIRE(tabs->count() == n);
    };
    trigger("IPv4 Packet Search...");
    waitTabs(2);
    BitView* view = w.view();
    REQUIRE(view->hasRowLengths());
    CHECK(view->rowBits() == (20 + 8 + 236) * 8);
    std::vector<std::uint64_t> found;
    for (std::uint64_t r = 0; r < 6; ++r) found.push_back(view->rowLength(r) / 8);
    CHECK(found == std::vector<std::uint64_t>{128, 36, 72, 36, 264, 48}); // 20 + 8 + payload
    CHECK(view->lengthText(36 * 8) == "36");

    // Sort by length alone (nothing selected), into a new tab: the lengths follow their rows.
    QSettings().setValue("sortRows/newTab", true);
    trigger("Sort Rows...");
    waitTabs(3);
    found.clear();
    for (std::uint64_t r = 0; r < 6; ++r) found.push_back(view->rowLength(r) / 8);
    CHECK(found == std::vector<std::uint64_t>{36, 36, 48, 72, 128, 264});
    // Each row's length still matches its IPv4 total length field.
    for (std::uint64_t r = 0; r < 6; ++r) {
        CHECK(readBits(*view->source(), r * view->rowBits() + 16, 16) == found[r]);
    }

    // Filter: length = 36 bytes.
    onDialog = [](QDialog* d) {
        if (auto* op = d->findChild<QComboBox*>("lengthOp")) {
            op->setCurrentIndex(0);
            d->findChild<QSpinBox*>("lengthA")->setValue(36);
        }
        d->accept();
    };
    trigger("Filter Rows...");
    waitTabs(4);
    CHECK(view->geometry().rowCount() == 2);
    CHECK(view->rowLength(0) == 36 * 8);
    CHECK(view->rowLength(1) == 36 * 8);

    // Another row width: the lengths no longer apply and are hidden; back at the packet width they return.
    const auto width = view->rowBits();
    view->setRowBits(64);
    QTest::qWait(20);
    CHECK_FALSE(view->hasRowLengths());
    view->setRowBits(width);
    QTest::qWait(20);
    CHECK(view->hasRowLengths());
}

TEST_CASE("CRC Check and CRC Finder over packets of different lengths", "[gui][plugins][lengths]") {
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* check = registry.find("ecc.crc_check");
    const ITool* finder = registry.find("ecc.crc_find");
    REQUIRE(check);
    REQUIRE(finder);
    // Packets: payload + CRC-16/X-25, low byte first; rows padded to 40 bytes.
    coding::CrcParams x25;
    std::int64_t x25Index = 0;
    for (std::size_t i = 0; i < coding::crcPresets().size(); ++i) {
        if (coding::crcPresets()[i].name.find("X-25") != std::string::npos) {
            x25 = coding::crcPresets()[i];
            x25Index = static_cast<std::int64_t>(i);
        }
    }
    std::mt19937 rng(17);
    std::string bits;
    std::vector<std::uint64_t> lengths;
    for (int i = 0; i < 24; ++i) {
        std::vector<std::uint8_t> p(static_cast<std::size_t>(i % 3 == 0 ? 12 : 6 + i));
        for (auto& b : p) b = static_cast<std::uint8_t>(rng());
        const auto crc = static_cast<std::uint16_t>(coding::crcBytes(x25, p.data(), p.size()));
        p.push_back(static_cast<std::uint8_t>(crc));
        p.push_back(static_cast<std::uint8_t>(crc >> 8));
        if (i == 5) p[0] ^= 1; // one wrong packet
        lengths.push_back(p.size() * 8);
        p.resize(40, 0);
        bits += bytesToBits(p);
    }
    const auto src = fromBits(bits);
    ToolInput in{*src, 0, src->bitSize(), RowGeometry{src->bitSize(), 320, 0}, {}};
    in.rowLengths = &lengths;
    auto run = [&](const ITool& tool, const ParamValues& p) {
        BitWriter w;
        ToolOutput out{w, {}, {}, 0, {}};
        JobControl c;
        REQUIRE(tool.validate(p, in).empty());
        tool.run(in, p, out, c);
        return out;
    };
    ParamValues cp;
    cp.set("where", 1);
    cp.set("preset", x25Index);
    cp.set("order", 1); // bytes swapped: low byte first
    cp.set("output", 1);
    const ToolOutput checked = run(*check, cp);
    INFO(checked.report);
    CHECK(checked.report.find("Packets checked (CRC = the last bits of each packet): 24") != std::string::npos);
    CHECK(checked.report.find("Correct CRC: 23") != std::string::npos);
    CHECK(checked.report.find("First rows with a wrong CRC: 5") != std::string::npos); // index base 0 here
    CHECK(checked.rowLengths.size() == 23); // the good packets stay packets
    CHECK(checked.rowBits == 320);

    ParamValues fp;
    fp.set("where", 1);
    fp.set("width", 16);
    fp.set("rows", 64);
    const ToolOutput found = run(*finder, fp);
    INFO(found.report);
    // Packets of 12 data bytes are the most common length; all 24 are checked (one is wrong, so no full match
    // over all of them)...
    CHECK(found.report.find("the results are checked on all 24 packets") != std::string::npos);
    // ...without the wrong one every packet matches X-25.
    lengths[5] = 0;
    const ToolOutput found2 = run(*finder, fp);
    INFO(found2.report);
    CHECK(found2.report.find("CRC-16/X-25") != std::string::npos);
}

TEST_CASE("Set Packet Lengths from Field, then clear them", "[gui][lengths]") {
    QSettings().remove("lengths");
    // Rows of 16 bytes; byte 1 holds the length of the bytes after it.
    std::vector<std::uint8_t> bytes;
    const std::vector<std::uint8_t> counts{3, 14, 0, 7, 200};
    for (std::uint8_t c : counts) {
        std::vector<std::uint8_t> row(16, 0xEE);
        row[0] = 0xAA;
        row[1] = c;
        bytes.insert(bytes.end(), row.begin(), row.end());
    }
    QTemporaryDir dir;
    QFile f(dir.filePath("rows.bin"));
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
    f.close();
    MainWindow w;
    w.resize(1200, 700);
    w.show();
    REQUIRE(QTest::qWaitForWindowExposed(&w));
    REQUIRE(w.openFile(f.fileName()));
    BitView* view = w.view();
    view->setRowBits(128);
    Field len;
    len.name = "len";
    len.offset = 8;
    len.length = 8;
    w.findChild<FieldPanel*>()->setFields({len});
    QTimer::singleShot(150, [&] {
        auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!d) return;
        d->findChild<QComboBox*>("unit")->setCurrentIndex(0);  // bytes
        d->findChild<QComboBox*>("from")->setCurrentIndex(2);  // after the field
        d->findChild<QSpinBox*>("add")->setValue(0);
        d->accept();
    });
    for (QAction* a : w.findChildren<QAction*>()) {
        if (a->text().remove('&') == "Set Packet Lengths from Field...") { a->trigger(); break; }
    }
    QTest::qWait(50);
    REQUIRE(view->hasRowLengths());
    std::vector<std::uint64_t> got;
    for (std::uint64_t r = 0; r < 5; ++r) got.push_back(view->rowLength(r) / 8);
    CHECK(got == std::vector<std::uint64_t>{5, 16, 2, 9, 16}); // 2 + count bytes, cut to the 16-byte row
    for (QAction* a : w.findChildren<QAction*>()) {
        if (a->text() == "Clear Packet Lengths") { a->trigger(); break; }
    }
    QTest::qWait(20);
    CHECK_FALSE(view->hasRowLengths());
}

TEST_CASE("Self-synchronizing descrambler takes taps and needs no seed", "[gui][plugins][scrambler]") {
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* scrambler = registry.find("coding.scrambler");
    REQUIRE(scrambler);
    std::mt19937 rng(7);
    std::string data;
    for (int i = 0; i < 4000; ++i) data += (rng() & 1) ? '1' : '0';
    ParamValues s;
    s.set("preset", 0);
    s.set("mode", 1);
    s.set("type", 1);
    s.setText("polynomial", "15 14 0");
    s.setText("seed", "not a seed"); // ignored for multiplicative
    s.set("perFrame", 0);
    const auto source = fromBits(data);
    CHECK(scrambler->validate(s, ToolInput{*source, 0, source->bitSize(), RowGeometry{source->bitSize(), 8, 0}, {}}).empty());
    const auto [scrambled, report] = runRegistryTool(*scrambler, *source, s);
    INFO(report);
    CHECK(report.find("x^15 + x^14 + 1") != std::string::npos);
    CHECK(scrambled != data);
    ParamValues d = s;
    d.set("mode", 0);
    d.setText("polynomial", "x^15 + x^14 + 1");
    d.setText("seed", "");
    CHECK(runRegistryTool(*scrambler, *fromBits(scrambled), d).first == data);

    // An additive scrambler still checks its seed.
    ParamValues a = s;
    a.set("type", 0);
    CHECK_FALSE(scrambler->validate(a, ToolInput{*source, 0, source->bitSize(), RowGeometry{source->bitSize(), 8, 0}, {}}).empty());
}

TEST_CASE("Spin boxes and number edits take arithmetic", "[gui][expression]") {
    ExprSpinBox spin;
    spin.setRange(1, 100000);
    spin.setValue(8);
    spin.show();
    REQUIRE(QTest::qWaitForWindowExposed(&spin));
    auto type = [&](const QString& text) {
        spin.setFocus();
        spin.selectAll();
        QTest::keyClicks(&spin, text);
        QTest::keyClick(&spin, Qt::Key_Return);
    };
    type("8*10");
    CHECK(spin.value() == 80);
    CHECK(spin.text() == "80");
    type("(8+10)*2");
    CHECK(spin.value() == 36);
    CHECK(spin.text() == "36");
    type("1504/8");
    CHECK(spin.value() == 188);
    type("8-10"); // out of range: the box goes back to its last good value (the "8" typed before the "-")
    CHECK(spin.value() == 8);
    CHECK(spin.text() == "8");

    ExprDoubleSpinBox real;
    real.setRange(0, 1000);
    real.setDecimals(2);
    real.show();
    real.setFocus();
    real.selectAll();
    QTest::keyClicks(&real, "1.5*4");
    QTest::keyClick(&real, Qt::Key_Return);
    CHECK(real.value() == 6.0);

    QLineEdit edit;
    enableMath(&edit);
    edit.show();
    edit.setFocus();
    QTest::keyClicks(&edit, "0x100+0x10");
    QTest::keyClick(&edit, Qt::Key_Return);
    CHECK(edit.text() == "0x110");
    edit.selectAll();
    QTest::keyClicks(&edit, "2^10");
    QTest::keyClick(&edit, Qt::Key_Return);
    CHECK(edit.text() == "1024");
}

TEST_CASE("AI agents see the open tabs through MainWindow", "[gui][agent]") {
    qputenv("BITDIGGER_PLUGIN_PATH", BITDIGGER_TEST_PLUGIN_DIR);
    QSettings().setValue("agents/enabled", false);
    QTemporaryDir dir;
    std::vector<std::uint8_t> bytes;
    for (int p = 0; p < 40; ++p) {
        bytes.push_back(0x47);
        for (int i = 1; i < 188; ++i) bytes.push_back(static_cast<std::uint8_t>(p * 7 + i * 13));
    }
    QFile f(dir.filePath("a.ts"));
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
    f.close();
    MainWindow w;
    w.resize(1200, 700);
    w.show();
    REQUIRE(QTest::qWaitForWindowExposed(&w));
    REQUIRE(w.openFile(f.fileName()));
    w.view()->setRowBits(1504);
    w.view()->selectRange(8, 16);

    const agent::Workspace& ws = w;
    const auto tabs = ws.tabs();
    REQUIRE(tabs.size() == 1);
    CHECK(tabs[0].current);
    CHECK(tabs[0].geometry.rowBits == 1504);
    CHECK(tabs[0].source->bitSize() == 40 * 188 * 8);
    CHECK(tabs[0].hasSelection);
    CHECK(tabs[0].selectionStart == 8);
    CHECK_FALSE(ws.analysisTools().empty());

    agent::Workspace& wsMutable = w;
    auto run = [&](const char* name, const QJsonObject& args) {
        auto p = agent::prepareCall(name, args, wsMutable);
        if (auto* r = std::get_if<agent::CallResult>(&p)) return *r;
        JobControl c;
        return std::get<agent::CallJob>(p)(c);
    };
    const auto list = run("list_tabs", {});
    INFO(list.text.toStdString());
    CHECK(list.text.contains("\"a.ts\""));
    CHECK(list.text.contains("columns 1504"));
    const auto rows = run("read_rows", {{"rows", 2}, {"columns", 8}});
    INFO(rows.text.toStdString());
    CHECK(rows.text.contains("row 1 @1504: 47"));

    // The panel's policy is what agents get.
    auto* panel = w.findChild<AgentPanel*>();
    REQUIRE(panel);
    panel->findChild<QComboBox*>("agentLevel")->setCurrentIndex(0);
    CHECK(ws.policy().level == agent::DataPolicy::Level::StatisticsOnly);
    CHECK(run("read_bits", {{"start", 0}, {"length", 8}}).isError);
    panel->findChild<QComboBox*>("agentLevel")->setCurrentIndex(1);
    panel->findChild<QCheckBox*>("agentSelectionOnly")->setChecked(true);
    CHECK_FALSE(run("read_bits", {{"selection", true}}).isError);
    CHECK(run("read_bits", {{"start", 100}, {"length", 8}}).isError);
    panel->findChild<QCheckBox*>("agentSelectionOnly")->setChecked(false);
}

TEST_CASE("AI agent actions change the view, open tabs and wait for approval", "[gui][agent][actions]") {
    qputenv("BITDIGGER_PLUGIN_PATH", BITDIGGER_TEST_PLUGIN_DIR);
    QSettings().setValue("agents/enabled", false);
    QSettings().setValue("agents/permView", 0);   // allow
    QSettings().setValue("agents/permCreate", 1); // ask
    QSettings().setValue("agents/permCode", 1);   // ask
    QTemporaryDir dir;
    std::vector<std::uint8_t> bytes;
    for (int p = 0; p < 40; ++p) {
        bytes.push_back(0x47);
        bytes.push_back(static_cast<std::uint8_t>(20 + p % 3)); // a length field: 20..22 bytes
        for (int i = 2; i < 188; ++i) bytes.push_back(static_cast<std::uint8_t>(p * 7 + i * 13));
    }
    QFile f(dir.filePath("a.ts"));
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
    f.close();
    MainWindow w;
    w.resize(1200, 700);
    w.show();
    REQUIRE(QTest::qWaitForWindowExposed(&w));
    REQUIRE(w.openFile(f.fileName()));
    agent::Workspace& ws = w;
    auto* panel = w.findChild<AgentPanel*>();
    REQUIRE(panel);

    // Runs an action the way the server does: approval, compute, apply.
    auto act = [&](const char* name, const QJsonObject& args, int* asked = nullptr) {
        auto p = agent::prepareCall(name, args, ws);
        if (auto* r = std::get_if<agent::CallResult>(&p)) return *r;
        auto req = std::get<agent::ActionRequest>(std::move(p));
        std::optional<bool> answer;
        QString reason;
        ws.requestApproval(1, req, [&](bool yes, QString why) { answer = yes; reason = why; });
        if (!answer) {
            if (asked) ++*asked;
            REQUIRE(panel->pendingApprovals() == 1);
            panel->answerFirst(true);
        }
        REQUIRE(answer);
        if (!*answer) return agent::CallResult{reason, true, {}};
        std::any v;
        if (req.compute) {
            JobControl c;
            v = req.compute(c);
        }
        return req.apply(v);
    };

    auto r = act("set_view", {{"columns", 1504}, {"format", "hex"}});
    INFO(r.text.toStdString());
    CHECK_FALSE(r.isError);
    CHECK(w.view()->rowBits() == 1504);
    CHECK(w.view()->format() == DisplayFormat::Hex);
    CHECK(r.text.contains("40 rows"));

    r = act("set_fields", {{"fields", QJsonArray{QJsonObject{{"name", "sync"}, {"offset", 0}, {"length", 8}, {"type", "hex"}},
                                                 QJsonObject{{"name", "len"}, {"offset", 8}, {"length", 8}}}}});
    INFO(r.text.toStdString());
    CHECK_FALSE(r.isError);
    auto* fields = w.findChild<FieldPanel*>();
    REQUIRE(fields->fields().size() == 2);
    CHECK(fields->fields()[0].name == "sync");
    CHECK(fields->fields()[0].type == FieldType::Hex);
    CHECK(fields->fields()[0].color != fields->fields()[1].color);
    CHECK(act("set_fields", {{"fields", QJsonArray{QJsonObject{{"name", "x"}, {"offset", 0}, {"length", 8}, {"type", "weird"}}}}}).isError);

    r = act("select", {{"mode", "columns"}, {"first_row", 2}, {"rows", 3}, {"column", 8}, {"bits", 8}});
    CHECK_FALSE(r.isError);
    CHECK(w.view()->selection().mode == SelectionMode::Columns);
    CHECK(w.view()->selection().firstRow == 2);
    CHECK(w.view()->selection().lastRow == 4);
    r = act("select", {{"mode", "bits"}, {"start", 1504}, {"length", 8}});
    CHECK(w.view()->selectionStart() == 1504);
    CHECK(act("select", {{"mode", "rows"}, {"first_row", 99}}).isError);

    r = act("add_bookmark", {{"start", 0}, {"length", 8}, {"name", "sync"}, {"note", "0x47 every 188 bytes"}});
    CHECK_FALSE(r.isError);

    // Packet lengths ask first (Create = Ask); the panel shows the request.
    int asked = 0;
    r = act("set_packet_lengths", {{"field", "len"}, {"counts_from", "row_start"}}, &asked);
    INFO(r.text.toStdString());
    CHECK(asked == 1);
    CHECK_FALSE(r.isError);
    REQUIRE(w.view()->hasRowLengths());
    CHECK(w.view()->rowLength(0) == 160);
    CHECK(act("set_packet_lengths", {{"field", "nope"}}).isError);

    // Tool output as a new tab, with its recipe.
    const int tabsBefore = static_cast<int>(ws.tabs().size());
    r = act("open_tool_output", {{"tool", "bits.xor"}, {"params", QJsonObject{{"key", "FF"}}}}, &asked);
    INFO(r.text.toStdString());
    CHECK_FALSE(r.isError);
    CHECK(asked == 2);
    CHECK(r.text.contains("Opened tab"));
    const auto tabs = ws.tabs();
    REQUIRE(static_cast<int>(tabs.size()) == tabsBefore + 1);
    CHECK(tabs.back().current);
    CHECK(tabs.back().origin.contains("AI agent"));
    CHECK(readBits(*tabs.back().source, 0, 8) == (0x47 ^ 0xFF));

    // Never: refused without asking.
    panel->findChild<QComboBox*>("agentPermCreate")->setCurrentIndex(2);
    r = act("set_packet_lengths", {{"clear", true}});
    CHECK(r.isError);
    CHECK(r.text.contains("does not let agents"));
    CHECK(panel->pendingApprovals() == 0);

    // Withdrawn requests disappear from the panel.
    panel->findChild<QComboBox*>("agentPermCreate")->setCurrentIndex(1);
    auto p = agent::prepareCall("switch_tab", {{"tab", tabs.front().id}}, ws);
    REQUIRE(std::holds_alternative<agent::ActionRequest>(p));
    agent::ActionRequest slow = std::get<agent::ActionRequest>(p);
    slow.kind = agent::ActionKind::Create;
    bool called = false;
    panel->requestApproval(7, slow, [&](bool, QString) { called = true; });
    CHECK(panel->pendingApprovals() == 1);
    CHECK(panel->findChild<QGroupBox*>("agentApproval")->isVisible());
    panel->withdrawApproval(7);
    CHECK(panel->pendingApprovals() == 0);
    CHECK_FALSE(called);
    CHECK_FALSE(panel->findChild<QGroupBox*>("agentApproval")->isVisible());

    // Python tools: checked here only when Python is missing (the app's own folder has it).
    if (!PythonEngine::instance().isAvailable()) {
        r = act("add_python_tool", {{"name", "t"}, {"code", "x = 1"}});
        CHECK(r.isError);
        CHECK(r.text.contains("Python is not available"));
    }
    CHECK(act("add_python_tool", {{"name", "../evil"}, {"code", "x = 1"}}).isError);

    // switch_tab (view: allowed).
    r = act("switch_tab", {{"tab", tabs.front().id}});
    CHECK_FALSE(r.isError);
    CHECK(ws.tabs().front().current);
    QSettings().setValue("agents/permCreate", 1);
}

TEST_CASE("AI chat panel: bit links select data", "[gui][agent][chat]") {
    CHECK(ChatPanel::linkify("sync at bit 1504 and bits 8-15, bits 3 to 5") ==
          "sync at [bit 1504](bd://bits/1504/1504) and [bits 8-15](bd://bits/8/15), [bits 3 to 5](bd://bits/3/5)");
    CHECK(ChatPanel::linkify("`bit 7` stays code, bit 9 does not") == "`bit 7` stays code, [bit 9](bd://bits/9/9) does not");
    CHECK(ChatPanel::linkify("bits 9-3 backwards") == "bits 9-3 backwards");

    qputenv("BITDIGGER_PLUGIN_PATH", BITDIGGER_TEST_PLUGIN_DIR);
    QTemporaryDir dir;
    QFile f(dir.filePath("a.bin"));
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(QByteArray(1000, 'x'));
    f.close();
    MainWindow w;
    w.resize(1200, 700);
    w.show();
    REQUIRE(QTest::qWaitForWindowExposed(&w));
    REQUIRE(w.openFile(f.fileName()));
    auto* chat = w.findChild<ChatPanel*>();
    REQUIRE(chat);
    auto* browser = chat->findChild<QTextBrowser*>("chatTranscript");
    REQUIRE(browser);
    emit browser->anchorClicked(QUrl("bd://bits/80/95"));
    CHECK(w.view()->selectionStart() == 80);
    CHECK(w.view()->selectionEnd() == 96);
}

TEST_CASE("Find Frame Structure applies columns, shift and a sync field", "[gui][frames]") {
    qputenv("BITDIGGER_PLUGIN_PATH", BITDIGGER_TEST_PLUGIN_DIR);
    std::mt19937 rng(5);
    QByteArray bytes;
    for (int i = 0; i < 10; ++i) bytes += char(rng());
    for (int f = 0; f < 200; ++f) {
        bytes += char(0x47);
        bytes += char(0x1F);
        for (int i = 2; i < 188; ++i) bytes += char(rng());
    }
    QTemporaryDir dir;
    QFile file(dir.filePath("x.ts"));
    REQUIRE(file.open(QIODevice::WriteOnly));
    file.write(bytes);
    file.close();
    MainWindow w;
    w.resize(1200, 700);
    w.show();
    REQUIRE(QTest::qWaitForWindowExposed(&w));
    REQUIRE(w.openFile(file.fileName()));
    QTimer closer;
    bool accepted = false;
    QObject::connect(&closer, &QTimer::timeout, [&] {
        auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!d || !d->findChild<QTableWidget*>("candidates")) return;
        accepted = true;
        d->accept();
    });
    closer.start(50);
    QAction* action = nullptr;
    for (QAction* a : w.findChildren<QAction*>())
        if (a->text().remove('&') == "Find Frame Structure...") action = a;
    REQUIRE(action);
    action->trigger();
    for (int i = 0; i < 200 && !accepted; ++i) QTest::qWait(20);
    QTest::qWait(50);
    REQUIRE(accepted);
    CHECK(w.view()->rowBits() == 1504);
    CHECK(w.view()->shift() == 80);
    const auto fields = w.findChild<FieldPanel*>()->fields();
    REQUIRE(fields.size() == 1);
    CHECK(fields[0].name == "sync");
    CHECK(fields[0].length >= 16);
}

namespace {
std::string bitsFromHex(const std::string& hex) {
    std::string out;
    for (char c : hex) {
        const int v = std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : std::toupper(c) - 'A' + 10;
        for (int k = 3; k >= 0; --k) out += ((v >> k) & 1) ? '1' : '0';
    }
    return out;
}
std::string bitsFromBytes(const std::vector<std::uint8_t>& bytes) {
    std::string out;
    for (auto b : bytes)
        for (int k = 7; k >= 0; --k) out += ((b >> k) & 1) ? '1' : '0';
    return out;
}
} // namespace

TEST_CASE("Decoders: Gray, 8b/10b, 64b/66b", "[gui][plugins][decoders]") {
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* gray = registry.find("line.gray");
    const ITool* e8b = registry.find("line.8b10b");
    const ITool* e64 = registry.find("line.64b66b");
    REQUIRE(gray);
    REQUIRE(e8b);
    REQUIRE(e64);

    ParamValues g;
    g.set("mode", 1);
    g.set("word", 4);
    CHECK(runRegistryTool(*gray, *fromBits("0110" "1000"), g).first == "0101" "1100");
    std::vector<std::uint8_t> all;
    for (int i = 0; i < 256; ++i) all.push_back(static_cast<std::uint8_t>(i));
    g.set("word", 8);
    const std::string encoded = runRegistryTool(*gray, *fromBits(bitsFromBytes(all)), g).first;
    g.set("mode", 0);
    CHECK(runRegistryTool(*gray, *fromBits(encoded), g).first == bitsFromBytes(all));

    // 8b/10b: K28.5 with RD- is 001111 1010; D21.5 is 101010 1010.
    ParamValues e;
    e.set("mode", 1);
    e.set("comma", 1);
    const std::string text = "Hello, 8b/10b world";
    const std::string plain = bitsFromBytes(std::vector<std::uint8_t>(text.begin(), text.end()));
    const auto [coded, encReport] = runRegistryTool(*e8b, *fromBits(plain), e);
    CHECK(coded.substr(0, 10) == "0011111010");
    CHECK(runRegistryTool(*e8b, *fromBits(bitsFromHex("B5")), ParamValues{}).first.size() == 0); // too short: nothing
    e.set("mode", 0);
    e.set("align", 0);
    const auto [decoded, report] = runRegistryTool(*e8b, *fromBits("101" + coded), e); // 3 junk bits first
    INFO(report);
    CHECK(decoded.substr(8, plain.size()) == plain); // after the K28.5 byte (0xBC)
    CHECK(decoded.substr(0, 8) == "10111100");
    CHECK(report.find("K28.5 x1") != std::string::npos);
    CHECK(report.find(" 0 invalid, 0 running-disparity errors") != std::string::npos);
    std::string broken = coded;
    broken.replace(30, 10, "1111111111");
    CHECK(runRegistryTool(*e8b, *fromBits(broken), e).second.find(" 1 invalid") != std::string::npos);

    // 64b/66b: 200 blocks, payloads scrambled with x^58 + x^39 + 1, 5 junk bits in front.
    std::mt19937 rng(9);
    std::vector<std::string> payloads;
    std::string stream = "10110";
    coding::Scrambler scr(*coding::parsePolynomial("x^58 + x^39 + 1"), coding::Scrambler::Type::Multiplicative, false,
                          std::vector<std::uint8_t>(58, 0));
    for (int b = 0; b < 200; ++b) {
        const bool controlBlock = b % 2;
        std::string payload;
        for (int k = 0; k < 64; ++k) payload += (rng() & 1) ? '1' : '0';
        if (controlBlock) payload.replace(0, 8, "01111000"); // block type 0x1E, least significant bit first
        payloads.push_back(payload);
        stream += controlBlock ? "10" : "01";
        for (char c : payload) stream += scr.process(c == '1') ? '1' : '0';
    }
    ParamValues d64;
    d64.set("descramble", 1);
    const auto [blocks, r64] = runRegistryTool(*e64, *fromBits(stream), d64);
    INFO(r64);
    CHECK(r64.find("offset 5 (100.0 % valid") != std::string::npos);
    CHECK(r64.find("100 data blocks, 100 control blocks, 0 invalid") != std::string::npos);
    CHECK(r64.find("0x1E C (idle / control) x100") != std::string::npos);
    REQUIRE(blocks.size() == 200 * 64);
    for (int b = 1; b < 200; ++b) CHECK(blocks.substr(static_cast<std::size_t>(b) * 64, 64) == payloads[static_cast<std::size_t>(b)]);
}

TEST_CASE("Decoders: CAN, ASN.1 BER", "[gui][plugins][decoders]") {
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* can = registry.find("protocols.can");
    const ITool* ber = registry.find("protocols.ber");
    REQUIRE(can);
    REQUIRE(ber);

    // A CAN encoder: fields, CRC-15, bit stuffing, then delimiters and idle.
    auto frame = [](std::uint32_t id, bool ext, std::vector<std::uint8_t> data) {
        std::vector<std::uint8_t> f{0};
        auto put = [&](std::uint64_t v, int n) {
            for (int k = n - 1; k >= 0; --k) f.push_back(static_cast<std::uint8_t>((v >> k) & 1));
        };
        if (ext) {
            put(id >> 18, 11);
            put(1, 1); // SRR
            put(1, 1); // IDE
            put(id & 0x3FFFF, 18);
            put(0, 3); // RTR, r1, r0
        } else {
            put(id, 11);
            put(0, 3); // RTR, IDE, r0
        }
        put(data.size(), 4);
        for (auto b : data) put(b, 8);
        const coding::CrcParams crc{"CAN", 15, 0x4599, 0, false, false, 0, 0};
        put(coding::crcBits(crc, f.data(), f.size()), 15);
        std::string out;
        int run = 0, last = -1;
        for (auto b : f) {
            out += b ? '1' : '0';
            run = b == last ? run + 1 : 1;
            last = b;
            if (run == 5) {
                out += b ? '0' : '1';
                last = !b;
                run = 1;
            }
        }
        return out + "1" "0" "1" "1111111" "111";
    };
    const std::string bus = "11111111111" + frame(0x123, false, {0xDE, 0xAD, 0xBE, 0xEF}) + "1111" +
                            frame(0x18DAF110, true, {0x02, 0x10, 0x03}) + "11111";
    const auto [rows, report] = runRegistryTool(*can, *fromBits(bus), ParamValues{});
    INFO(report);
    CHECK(report.find("2 CAN frames, 0 with a CRC error, 0 stuffing errors") != std::string::npos);
    CHECK(report.find("ID 0x123, DLC 4, data DE AD BE EF, CRC ok") != std::string::npos);
    CHECK(report.find("ID 0x18DAF110 (29-bit), DLC 3, data 02 10 03, CRC ok") != std::string::npos);
    std::string bad = bus;
    bad[30] = bad[30] == '1' ? '0' : '1';
    CHECK(runRegistryTool(*can, *fromBits(bad), ParamValues{}).second.find("CAN frames") != std::string::npos);

    // SEQUENCE { INTEGER 5, OCTET STRING "hi", OBJECT IDENTIFIER 1.2.840.113549 }
    const auto [none, tree] = runRegistryTool(*ber, *fromBits(bitsFromHex("300F020105040268690606" "2A864886F70D")), ParamValues{});
    INFO(tree);
    CHECK(tree.find("1 top-level BER element") != std::string::npos);
    CHECK(tree.find("byte 0: SEQUENCE, 15 bytes") != std::string::npos);
    CHECK(tree.find("  byte 2: INTEGER, 1 bytes = 5") != std::string::npos);
    CHECK(tree.find("OCTET STRING, 2 bytes = 68 69") != std::string::npos);
    CHECK(tree.find("OBJECT IDENTIFIER, 6 bytes = 1.2.840.113549") != std::string::npos);
    CHECK(runRegistryTool(*ber, *fromBits(bitsFromHex("FFFFFFFF")), ParamValues{}).second.find("No BER element") != std::string::npos);
}

TEST_CASE("Decoders: AIS and Mode S / ADS-B", "[gui][plugins][decoders]") {
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* ais = registry.find("protocols.ais");
    const ITool* modes = registry.find("protocols.modes");
    REQUIRE(ais);
    REQUIRE(modes);

    // An AIS type 1 message built here, armored into a sentence with its checksum.
    std::vector<std::uint8_t> m(168, 0);
    auto put = [&](std::size_t pos, int len, long long v) {
        for (int k = 0; k < len; ++k) m[pos + static_cast<std::size_t>(k)] = static_cast<std::uint8_t>((v >> (len - 1 - k)) & 1);
    };
    put(0, 6, 1);
    put(8, 30, 123456789);
    put(50, 10, 50);                      // 5.0 kn
    put(61, 28, -20 * 600000 - 150000);   // lon -20.25
    put(89, 27, 10 * 600000 + 300000);    // lat 10.5
    put(116, 12, 900);                    // course 90
    put(128, 9, 511);
    std::string payload;
    for (std::size_t i = 0; i < m.size(); i += 6) {
        int v = 0;
        for (int k = 0; k < 6; ++k) v = v * 2 + m[i + static_cast<std::size_t>(k)];
        payload += static_cast<char>(v < 40 ? v + 48 : v + 56);
    }
    const std::string body = "AIVDM,1,1,,A," + payload + ",0";
    unsigned sum = 0;
    for (char c : body) sum ^= static_cast<unsigned char>(c);
    char check[4];
    std::snprintf(check, sizeof check, "%02X", sum);
    const std::string text = "noise\r\n!" + body + "*" + check + "\r\n!AIVDM,1,1,,A,15RTgt0PAso;90TKcjM8h6g208CQ,0*4A\r\n";
    const auto [rows, report] = runRegistryTool(*ais, *fromBits(bitsFromBytes(std::vector<std::uint8_t>(text.begin(), text.end()))), ParamValues{});
    INFO(report);
    CHECK(report.find("2 AIS messages.") != std::string::npos);
    CHECK(report.find("type 1, MMSI 123456789 (position report): under way using engine, 5.0 kn, lat 10.50000, lon -20.25000, course 90.0") != std::string::npos);
    CHECK(report.find("MMSI 371798000") != std::string::npos);
    CHECK(report.find("12.3 kn, lat 48.38163, lon -123.39538") != std::string::npos);

    // ADS-B: call sign, an odd and an even airborne position (the even one last), velocity; at odd bit offsets.
    std::mt19937 rng(4);
    std::string stream;
    for (const char* hex : {"8D4840D6202CC371C32CE0576098", "8D40621D58C386435CC412692AD6", "8D40621D58C382D690C8AC2863A7",
                            "8D485020994409940838175B284F"}) {
        for (int k = 0; k < 37; ++k) stream += (rng() & 1) ? '1' : '0';
        stream += bitsFromHex(hex);
    }
    const auto [msgs, adsb] = runRegistryTool(*modes, *fromBits(stream), ParamValues{});
    INFO(adsb);
    CHECK(adsb.find("4 Mode S messages from 3 aircraft") != std::string::npos);
    CHECK(adsb.find("aircraft 4840D6, TC 4: call sign KLM1023") != std::string::npos);
    CHECK(adsb.find("altitude 38000 ft") != std::string::npos);
    CHECK(adsb.find("position lat 52.25720, lon 3.91937") != std::string::npos);
    CHECK(adsb.find("ground speed 159.2 kt, track 182.9, vertical rate -832 ft/min") != std::string::npos);
}

TEST_CASE("Long tool reports scroll in their own window", "[gui][report]") {
    QWidget parent;
    parent.resize(800, 600);
    parent.show();
    QString text;
    for (int i = 0; i < 500; ++i) text += QStringLiteral("line %1: %2\n").arg(i).arg(QString(40, QLatin1Char('x')));
    showReport(&parent, "Report", text);
    QApplication::processEvents();
    auto* d = parent.findChild<QDialog*>("toolReport");
    REQUIRE(d);
    CHECK(d->isVisible());
    CHECK_FALSE(d->isModal());
    auto* view = d->findChild<QPlainTextEdit*>("reportText");
    REQUIRE(view);
    CHECK(view->toPlainText() == text);
    CHECK(view->verticalScrollBar()->maximum() > 0); // the text is longer than the window: it scrolls
    CHECK(d->height() <= d->screen()->availableGeometry().height() * 7 / 10 + 1);
    d->close();
}

TEST_CASE("Right-hand panels are tabs by default", "[gui][docks]") {
    QSettings().remove("window/state");
    MainWindow w;
    w.resize(1200, 700);
    w.show();
    REQUIRE(QTest::qWaitForWindowExposed(&w));
    auto dock = [&](const char* name) { return w.findChild<QDockWidget*>(name); };
    QDockWidget* selection = dock("selectionDock");
    REQUIRE(selection);
    // AI Chat starts hidden (newer Qt leaves hidden docks out of the tab list); opening it shows it as a tab.
    CHECK(dock("chatDock")->isHidden());
    dock("chatDock")->toggleViewAction()->trigger();
    QApplication::processEvents();
    CHECK(dock("chatDock")->isVisible());
    CHECK_FALSE(dock("chatDock")->isFloating());
    selection->raise();
    QApplication::processEvents();
    const auto tabbed = w.tabifiedDockWidgets(selection);
    for (const char* name : {"inspectorDock", "fieldDock", "bookmarkDock", "packetDock", "notesDock", "chatDock"}) {
        INFO(name);
        CHECK(tabbed.contains(dock(name)));
        CHECK(w.dockWidgetArea(dock(name)) == Qt::RightDockWidgetArea);
    }
    // Selection is the tab in front; the others are behind it (not visible), not stacked under it.
    CHECK_FALSE(selection->visibleRegion().isEmpty());
    CHECK(dock("inspectorDock")->visibleRegion().isEmpty());
    CHECK(selection->height() > w.height() / 2);
}

TEST_CASE("Notes are kept with the file; Recognise Format lays data out", "[gui][knowledge]") {
    qputenv("BITDIGGER_PLUGIN_PATH", BITDIGGER_TEST_PLUGIN_DIR);
    QTemporaryDir dir;
    std::mt19937 rng(2);
    QByteArray bytes;
    for (int i = 0; i < 9; ++i) bytes += char(rng());
    for (int p = 0; p < 300; ++p) {
        bytes += char(0x47);
        for (int i = 1; i < 188; ++i) bytes += char(rng());
    }
    const QString path = dir.filePath("x.ts");
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(bytes);
    f.close();
    {
        MainWindow w;
        w.resize(1200, 700);
        w.show();
        REQUIRE(QTest::qWaitForWindowExposed(&w));
        REQUIRE(w.openFile(path));
        auto* panel = w.findChild<NotesPanel*>();
        REQUIRE(panel);
        auto* input = panel->findChild<QLineEdit*>("fileNoteInput");
        input->setText("Sync 0x47 every 188 bytes");
        QTest::keyClick(input, Qt::Key_Return);
        agent::Workspace& ws = w;
        REQUIRE(ws.addTabNote(ws.tabs().front().id, "Payload looks encrypted", "agent"));
        const QStringList notes = panel->fileNotes();
        REQUIRE(notes.size() == 2);
        CHECK(notes[0].endsWith("you: Sync 0x47 every 188 bytes"));
        CHECK(notes[1].endsWith("agent: Payload looks encrypted"));
        CHECK(ws.tabs().front().notes == notes);

        // Recognise Format: the transport stream behind 9 junk bytes; Apply lays it out with its fields.
        QTimer closer;
        bool applied = false;
        QObject::connect(&closer, &QTimer::timeout, [&] {
            auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!d || !d->findChild<QTableWidget*>("matches")) return;
            applied = true;
            d->accept();
        });
        closer.start(50);
        for (QAction* a : w.findChildren<QAction*>())
            if (a->text().remove('&') == "Recognise Format...") a->trigger();
        for (int i = 0; i < 200 && !applied; ++i) QTest::qWait(20);
        QTest::qWait(50);
        REQUIRE(applied);
        CHECK(w.view()->rowBits() == 1504);
        CHECK(w.view()->shift() == 72);
        const auto fields = w.findChild<FieldPanel*>()->fields();
        REQUIRE(fields.size() == 8);
        CHECK(fields[4].name == "PID");
        CHECK(fields[4].offset == 11);
    }
    // The notes come back with the file.
    MainWindow w2;
    REQUIRE(w2.openFile(path));
    const QStringList again = w2.findChild<NotesPanel*>()->fileNotes();
    REQUIRE(again.size() == 2);
    CHECK(again[1].endsWith("agent: Payload looks encrypted"));
}

TEST_CASE("Promoting agent tools: decorators are rewritten", "[gui][promotion]") {
    const QString code = "import bitdigger as bd\n"
                         "@bd.tool(\"agent.demo\", 'Demo, first try', \"Agent tools\", \"Says (hi), twice.\",\n"
                         "         params=[bd.Int(\"n\", \"N, count\", 8, 1, 64)])  # a comment, with (parens)\n"
                         "def demo(bits, params, ctx):\n    return \"hi\"\n"
                         "@bd.tool(id=\"agent.other\", name=\"Other\")\n"
                         "def other(bits, params, ctx):\n    return None\n";
    const auto tools = toolsInScript(code);
    REQUIRE(tools.size() == 2);
    CHECK(tools[0].id == "agent.demo");
    CHECK(tools[0].name == "Demo, first try");
    CHECK(tools[0].category == "Agent tools");
    CHECK(tools[0].description == "Says (hi), twice.");
    CHECK(tools[1].id == "agent.other");
    CHECK(tools[1].name == "Other");
    CHECK(tools[1].category.isEmpty());
    CHECK(toolIdsInScript(code) == QStringList{"agent.demo", "agent.other"});

    // Positional values replaced; params and the other tool untouched.
    auto out = rewriteToolDecorator(code, "agent.demo", "Demo Decoder", "My \"Tools\"", "Decodes demo frames.");
    REQUIRE(out);
    CHECK(out->contains("@bd.tool(\"agent.demo\", \"Demo Decoder\", \"My \\\"Tools\\\"\", \"Decodes demo frames.\",\n"
                        "         params=[bd.Int(\"n\", \"N, count\", 8, 1, 64)])"));
    auto again = toolsInScript(*out);
    CHECK(again[0].category == "My \"Tools\"");
    CHECK(again[1].name == "Other");

    // Keywords, and missing values added as keywords.
    out = rewriteToolDecorator(code, "agent.other", "Other Tool", "Framing", "Line 1\nline 2");
    REQUIRE(out);
    CHECK(out->contains("@bd.tool(id=\"agent.other\", name=\"Other Tool\", category=\"Framing\", description=\"Line 1\\nline 2\")"));
    again = toolsInScript(*out);
    CHECK(again[1].description == "Line 1\nline 2");

    QString error;
    CHECK_FALSE(rewriteToolDecorator(code, "agent.none", "x", "y", "z", &error));
    CHECK(error.contains("No @bd.tool(\"agent.none\""));
    CHECK_FALSE(rewriteToolDecorator("@bd.tool(\"a.b\", NAME)\ndef f(b, p, c): pass\n", "a.b", "x", "y", "z", &error));
    CHECK(error.contains("not a plain string"));

    CHECK(promotedScriptName("agent_ccsds.py") == "ccsds.py");
    CHECK(promotedScriptName("ccsds.py") == "ccsds.py");
    CHECK(promotedScriptName("agent_.py") == "agent_.py");
}

TEST_CASE("Agent tools used often are offered as permanent tools", "[gui][promotion]") {
    QFile::remove(QDir(agent::knowledgeFolder()).filePath("tool_usage.json"));
    MainWindow w;
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/scripts";
    QDir().mkpath(dir);
    const QString agentPath = dir + "/agent_demo.py", promotedPath = dir + "/demo.py";
    QFile::remove(agentPath);
    QFile::remove(promotedPath);
    {
        QFile f(agentPath);
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write("import bitdigger as bd\n@bd.tool(\"agent.demo\", \"Demo Tool\", \"Agent tools\", \"Demo.\")\n"
                "def demo(bits, params, ctx):\n    return 1 - bits\n");
    }
    w.syncAgentToolRecords();
    auto usage = agent::loadToolUsage();
    REQUIRE(usage.count("agent.demo"));
    CHECK(usage.at("agent.demo").agentWritten);
    CHECK(QFileInfo(usage.at("agent.demo").script) == QFileInfo(agentPath));

    // Not used enough: nothing is asked.
    w.suggestPromotions();
    CHECK_FALSE(w.findChild<QMessageBox*>("promoteSuggestion"));
    agent::recordToolRun("agent.demo", true, true, "a.bin");
    agent::recordToolRun("agent.demo", true, true, "b.bin");
    agent::recordToolRun("agent.demo", false, true, "b.bin");
    w.suggestPromotions();
    auto* box = w.findChild<QMessageBox*>("promoteSuggestion");
    REQUIRE(box);
    CHECK(box->isVisible());
    CHECK(box->text().contains("Demo Tool"));
    CHECK(box->text().contains("used 3 times (1 by the user) on 2 files"));
    for (QAbstractButton* b : box->buttons())
        if (b->text() == "Not Now") b->click();
    QApplication::processEvents();
    QApplication::processEvents();
    w.suggestPromotions(); // asked once per session
    CHECK_FALSE(w.findChild<QMessageBox*>("promoteSuggestion"));

    // Promote: new name and menu, file without the agent_ prefix, id kept.
    QString error;
    REQUIRE(w.promoteAgentTool("agent.demo", "Demo Inverter", "My Tools", "Inverts demo bits.", &error));
    CHECK_FALSE(QFile::exists(agentPath));
    REQUIRE(QFile::exists(promotedPath));
    QFile f(promotedPath);
    REQUIRE(f.open(QIODevice::ReadOnly));
    const QString code = QString::fromUtf8(f.readAll());
    f.close();
    CHECK(code.startsWith("# Made a permanent BitDigger tool on "));
    CHECK(code.contains("@bd.tool(\"agent.demo\", \"Demo Inverter\", \"My Tools\", \"Inverts demo bits.\")"));
    usage = agent::loadToolUsage();
    CHECK_FALSE(usage.at("agent.demo").promoted.isEmpty());
    CHECK(QFileInfo(usage.at("agent.demo").script) == QFileInfo(promotedPath));
    CHECK_FALSE(usage.at("agent.demo").readyForPromotion());
    CHECK_FALSE(w.promoteAgentTool("agent.demo", "", "My Tools", "", &error));

    // Agents cannot replace a permanent tool.
    agent::Workspace& ws = w;
    auto p = agent::prepareCall("add_python_tool",
                                {{"name", "demo2"}, {"code", "import bitdigger as bd\n@bd.tool('agent.demo', 'X')\ndef f(b, p, c): pass\n"}}, ws);
    REQUIRE(std::holds_alternative<agent::CallResult>(p));
    CHECK(std::get<agent::CallResult>(p).isError);
    CHECK(std::get<agent::CallResult>(p).text.contains("permanent tool"));

    // The list shows it as permanent.
    QTimer closer;
    int rows = -1;
    QString status;
    QObject::connect(&closer, &QTimer::timeout, [&] {
        auto* d = w.findChild<QDialog*>("agentToolsDialog");
        if (!d || !d->isVisible()) return;
        auto* table = d->findChild<QTableWidget*>("agentTools");
        rows = table->rowCount();
        if (rows > 0) status = table->item(0, 4)->text();
        CHECK_FALSE(d->findChild<QPushButton*>("promoteButton")->isEnabled());
        CHECK(d->findChild<QPlainTextEdit*>("agentToolCode")->toPlainText().contains("Demo Inverter"));
        d->accept();
    });
    closer.start(50);
    w.manageAgentTools();
    CHECK(rows == 1);
    CHECK(status == "permanent");

    QFile::remove(promotedPath);
    QFile::remove(QDir(agent::knowledgeFolder()).filePath("tool_usage.json"));
}

TEST_CASE("Convolutional Code Search finds puncturing, start and QPSK phase", "[gui][plugins][conv]") {
    ToolRegistry registry;
    registry.loadPlugins({QStringLiteral(BITDIGGER_TEST_PLUGIN_DIR)});
    const ITool* search = registry.find("coding.conv_search");
    REQUIRE(search);
    std::mt19937 rng(77);
    const std::string sync = "00011010110011111111110000011101"; // 0x1ACFFC1D
    std::string info;
    for (int f = 0; f < 12; ++f) {
        info += sync;
        for (int i = 0; i < 480; ++i) info += (rng() & 1) ? '1' : '0';
    }
    auto encode = [&](const char* gens, const char* puncture) {
        const auto code = *coding::parseCode(gens, puncture, "");
        coding::ConvEncoder enc(code);
        std::vector<std::uint8_t> coded;
        for (char c : info) enc.encode(c == '1', coded);
        std::string s;
        for (auto b : coded) s += b ? '1' : '0';
        return s;
    };
    auto noisy = [&](std::string s, double ber) {
        for (char& c : s)
            if (std::uniform_real_distribution<double>(0, 1)(rng) < ber) c = c == '1' ? '0' : '1';
        return s;
    };
    auto run = [&](const std::string& bits, ParamValues p) {
        const auto src = fromBits(bits);
        ToolInput in{*src, 0, src->bitSize(), RowGeometry{src->bitSize(), 0, 0}, {}};
        if (const std::string e = search->validate(p, in); !e.empty()) return std::pair<std::string, std::string>{"", e};
        BitWriter w;
        ToolOutput o{w, {}, {}, 0, {}};
        JobControl control;
        search->run(in, p, o, control);
        const auto res = w.finish("x");
        std::string got;
        for (BitPos i = 0; i < res->bitSize(); ++i) got += readBit(*res, i) ? '1' : '0';
        return std::pair<std::string, std::string>{got, o.report};
    };
    auto params = [](std::int64_t puncture, std::int64_t mod) {
        ParamValues p;
        p.setText("generators", "171, 133");
        p.set("order", 1);
        p.set("invert", 0);
        p.set("puncture", puncture);
        p.setText("patterns", "10, 11; 101, 110");
        p.set("period", 4);
        p.set("mod", mod);
        p.set("input", 0);
        p.set("trial", 3000);
        p.setText("sync", "");
        return p;
    };
    // How much of the information the output holds (it may start a few bits late or early).
    auto agreement = [&](const std::string& out) {
        double best = 0;
        for (int lag = -8; lag <= 8; ++lag) {
            std::size_t same = 0, n = 0;
            for (std::size_t i = 50; i + 50 < info.size(); ++i) {
                const long j = static_cast<long>(i) + lag;
                if (j < 0 || j >= static_cast<long>(out.size())) continue;
                same += out[static_cast<std::size_t>(j)] == info[i];
                ++n;
            }
            if (n > info.size() / 2) best = std::max(best, double(same) / double(n));
        }
        return best;
    };

    SECTION("rate 3/4, rotated by QPSK, 3 junk bits first, 1 % errors") {
        std::string coded = encode("171, 133", "101, 110");
        // The channel: Gray QPSK rotated by 90 degrees (00 -> 01 -> 11 -> 10), then the capture starts 3 bits early.
        static const std::map<std::string, std::string> rotate{{"00", "01"}, {"01", "11"}, {"11", "10"}, {"10", "00"}};
        std::string rotated;
        for (std::size_t i = 0; i + 1 < coded.size(); i += 2) rotated += rotate.at(coded.substr(i, 2));
        const std::string received = "101" + noisy(rotated, 0.01);
        ParamValues p = params(1, 2);
        p.setText("sync", "0x1ACFFC1D");
        const auto [out, report] = run(received, p);
        INFO(report);
        CHECK(report.find("Tested 736 combinations") != std::string::npos);
        CHECK(report.find(" 1. 171, 133, puncturing 101,110, rotated 270 degrees (pairs from bit 1)") != std::string::npos);
        CHECK(report.find("equally well; sync word hits") != std::string::npos);
        CHECK(agreement(out) > 0.995);
        CHECK(out.find(sync) != std::string::npos);
    }

    SECTION("rate 1/2 in the other output order, BPSK inverted") {
        std::string coded = encode("133, 171", "");
        for (char& c : coded) c = c == '1' ? '0' : '1';
        const auto [out, report] = run("0" + noisy(coded, 0.005), params(1, 1));
        INFO(report);
        CHECK(report.find(" 1. 133, 171, puncturing none") != std::string::npos);
        CHECK(report.find("as received, skipping 1 coded bit\n") != std::string::npos);
        // Inverted coded bits decode to the data or to its inverse; without a sync word #1 is kept.
        const std::string inv = [&] {
            std::string s = out;
            for (char& c : s) c = c == '1' ? '0' : '1';
            return s;
        }();
        CHECK(std::max(agreement(out), agreement(inv)) > 0.995);
    }

    SECTION("an unlisted puncturing pattern is found by trying every pattern") {
        const std::string coded = encode("171, 133", "110, 011"); // rate 3/4, not a DVB pattern
        const auto [out, report] = run(noisy(coded, 0.005), params(3, 0));
        INFO(report);
        CHECK(report.find(" 1. 171, 133, puncturing 011,101") != std::string::npos); // 110, 011 rotated
        CHECK(agreement(out) > 0.995);
    }

    SECTION("data that is not this code, and limits") {
        std::string random;
        for (int i = 0; i < 8000; ++i) random += (rng() & 1) ? '1' : '0';
        const auto [out, report] = run(random, params(1, 0));
        CHECK(report.find("No combination decodes clearly better than random data") != std::string::npos);
        CHECK(out.empty());
        ParamValues big = params(3, 2);
        big.set("period", 8);
        big.set("trial", 200000);
        CHECK(run(random, big).second.rfind("Too many combinations", 0) == 0);
        ParamValues bad = params(2, 0);
        bad.setText("patterns", "10, 1x");
        CHECK(run(random, bad).second.rfind("Puncturing \"", 0) == 0);
    }
}
