// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"
#include "core/DisplayFormat.h"
#include "core/Offsets.h"
#include "core/RowLayout.h"
#include "core/ScrollMapper.h"

#include <QAbstractScrollArea>
#include <QImage>
#include <QTimer>

class QPainter;

#include <memory>
#include <string>
#include <vector>

namespace bd {

/// Virtualized view of a bit stream: paints only the visible rows, so cost does not depend on file size.
/// Shows one DisplayFormat at a time with an arbitrary row width in bits.
class BitView : public QAbstractScrollArea {
    Q_OBJECT
public:
    explicit BitView(QWidget* parent = nullptr);

    void setSource(std::shared_ptr<const BitSource> source);
    const BitSource* source() const { return m_source.get(); }

    void setFormat(DisplayFormat format);
    DisplayFormat format() const { return m_format; }

    void setRowBits(std::uint64_t bits);
    std::uint64_t rowBits() const { return m_geometry.rowBits; }

    void setGroupBits(std::uint64_t bits);
    std::uint64_t groupBits() const { return m_groupBits; }

    /// Bits skipped at the start of the data, so rows begin at this bit (0 .. rowBits-1).
    void setShift(std::uint64_t bits);
    std::uint64_t shift() const { return m_geometry.shift; }

    /// Image format: bits per pixel (1..16); the gray level is proportional to the N-bit value.
    void setPixelBits(unsigned bits);
    unsigned pixelBits() const { return m_pixelBits; }

    /// Image format: size of one pixel on screen, in device-independent pixels.
    void setPixelSize(int size);
    int pixelSize() const { return m_pixelSize; }

    /// Image format: true shows 1 bits (high values) as white, false as black.
    void setOneIsWhite(bool white);
    bool oneIsWhite() const { return m_oneIsWhite; }

    /// Bits per displayed unit: a character in text formats, a pixel in Image.
    unsigned viewUnitBits() const;

    void setOffsetStyle(OffsetStyle style);
    OffsetStyle offsetStyle() const { return m_offsetStyle; }

    void zoom(int steps);

    /// Moves the cursor to `pos` (snapped to its unit) and scrolls it into view.
    void goTo(BitPos pos, bool extendSelection = false);

    BitPos cursor() const { return m_cursor; }
    /// Selected bit range [first, last) (always contains at least the cursor unit when data is present).
    BitPos selectionStart() const;
    BitPos selectionEnd() const;
    std::uint64_t topRow() const { return m_topRow; }
    std::uint64_t visibleRows() const;

    /// Selected units rendered in the current format, one line per row.
    QString selectionText(std::size_t maxChars = 16u << 20) const;

signals:
    void cursorChanged();
    void zoomChanged(int pointSize);
    void pixelSizeChanged(int size);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    RowLayout layout() const;
    std::uint64_t unitLength(BitPos unitStart) const;
    BitPos snapToUnit(BitPos pos) const;
    BitPos lastUnitStart() const;
    BitPos bitAt(const QPoint& viewportPos) const;
    int gutterWidth() const;
    /// Pixel x of a character column, relative to the start of the data area.
    qreal columnX(std::uint64_t column) const { return static_cast<qreal>(column) * m_charWidth; }
    int gutterChars() const;
    QString offsetText(std::uint64_t row) const;

    void updateFontMetrics();
    void updateCellMetrics();
    void paintTextRows(QPainter& p, std::uint64_t firstCol, std::uint64_t lastCol);
    void paintImageRows(QPainter& p, std::uint64_t firstCol, std::uint64_t lastCol);
    void paintGutterLabels(QPainter& p);
    void paintSelection(QPainter& p, bool translucent);
    void paintCursor(QPainter& p);
    void updateScrollBars();
    void setTopRow(std::uint64_t row);
    void scrollRows(long long delta);
    void ensureCursorVisible();
    void moveCursor(BitPos pos, bool extend);
    void onVerticalSlider(int value);
    void autoScroll();
    void paintRuler(QPainter& painter, const QRect& rect);
    template <typename Change> void relayout(Change&& change);

    friend class BitViewRuler;

    std::shared_ptr<const BitSource> m_source;
    DisplayFormat m_format = DisplayFormat::Binary;
    RowGeometry m_geometry;
    std::uint64_t m_groupBits = 8;
    OffsetStyle m_offsetStyle = OffsetStyle::ByteHex;

    ScrollMapper m_mapper;
    std::uint64_t m_topRow = 0;
    bool m_syncingSlider = false;
    int m_wheelRemainder = 0;
    QWidget* m_ruler = nullptr;

    BitPos m_cursor = 0;
    BitPos m_anchor = 0;
    bool m_dragging = false;
    QPoint m_lastMousePos;
    QTimer m_autoScrollTimer;

    unsigned m_pixelBits = 1;
    int m_pixelSize = 2;
    bool m_oneIsWhite = false;

    // Font metrics (gutter, ruler, text formats). Fractional advance, so positions match the drawn text.
    qreal m_fontCharWidth = 8;
    int m_fontLineHeight = 16;
    int m_ascent = 12;
    // Cell metrics: one unit is m_charWidth x m_lineHeight. Equal to the font metrics in text formats and to
    // the pixel size in Image.
    qreal m_charWidth = 8;
    int m_lineHeight = 16;

    // Reused buffers for painting.
    mutable std::string m_rowText;
    mutable std::string m_rowFlags;
    std::vector<std::uint8_t> m_grayBuffer;
    QImage m_image;
};

} // namespace bd
