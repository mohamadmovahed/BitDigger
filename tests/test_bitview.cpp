// SPDX-License-Identifier: GPL-3.0-or-later
// GUI smoke tests, run with QT_QPA_PLATFORM=offscreen.
#include "gui/BitView.h"

#define CATCH_CONFIG_RUNNER
#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QApplication>
#include <QImage>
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

int main(int argc, char* argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    return Catch::Session().run(argc, argv);
}
