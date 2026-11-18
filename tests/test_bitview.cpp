// SPDX-License-Identifier: GPL-3.0-or-later
// GUI smoke tests, run with QT_QPA_PLATFORM=offscreen.
#include "gui/BitView.h"
#include "gui/ProjectFile.h"
#include "gui/ResultsPanel.h"

#define CATCH_CONFIG_RUNNER
#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QApplication>
#include <QImage>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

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
    state.bookmarks.push_back({"sync", 9007199254740993ull, 32, QColor(Qt::red)});
    state.bookmarks.push_back({"hdr", 8, 4, QColor(Qt::green)});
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

int main(int argc, char* argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    return Catch::Session().run(argc, argv);
}
