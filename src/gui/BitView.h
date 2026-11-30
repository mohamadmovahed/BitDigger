// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"
#include "core/ColumnStats.h"
#include "core/DisplayFormat.h"
#include "core/FrameSort.h"
#include "core/Offsets.h"
#include "core/RowLayout.h"
#include "core/Selection.h"
#include "core/ScrollMapper.h"

#include <QAbstractScrollArea>
#include <QImage>
#include <QTimer>

class QPainter;

#include <functional>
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

    /// Shows `source`. With keepPosition the cursor, selection and scroll position are kept
    /// (switching bit order / inversion, or after an edit; a changed size keeps the position too).
    void setSource(std::shared_ptr<const BitSource> source, bool keepPosition = false);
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

    /// BCD format: digit code, nibble order (TBCD), filler and sign handling.
    void setBcdOptions(const BcdOptions& options);
    const BcdOptions& bcdOptions() const { return m_bcdOptions; }

    /// Colored ranges drawn over the data (bookmarks). Kept sorted by start.
    struct Mark {
        BitPos start = 0;
        std::uint64_t length = 0;
        QColor color;
        bool fill = false; ///< translucent fill (search hits) instead of an underline (bookmarks)
    };
    void setMarks(std::vector<Mark> marks);

    /// Supplies extra marks for the visible bit range [from, to), e.g. search hits from a large result set.
    using MarkProvider = std::function<void(BitPos from, BitPos to, std::vector<Mark>& out)>;
    void setMarkProvider(MarkProvider provider);
    void refreshMarks() { viewport()->update(); }
    /// Redraws data, gutter and ruler (e.g. after the index base changed).
    void refreshAll();

    /// Shows frames in a different order (sorted view); nullptr restores file order. Changing the row width,
    /// shift or source clears the order.
    void setRowOrder(std::shared_ptr<const FrameOrder> order);
    const std::shared_ptr<const FrameOrder>& rowOrder() const { return m_order; }

    /// Fields: bit ranges inside every frame, drawn as colored columns and as bands on the ruler.
    struct FieldMark {
        std::uint64_t offset = 0; ///< bit offset inside the frame
        std::uint64_t length = 1;
        QColor color;
        QString name;
        bool selected = false;
    };
    /// Per-column statistics shown as a colour strip under the ruler (nullptr hides it). Shown only while the
    /// row width and shift match the ones the statistics were computed for.
    void setColumnStats(std::shared_ptr<const ColumnStats> stats);
    const ColumnStats* columnStats() const { return m_columnStats.get(); }
    void setFields(std::vector<FieldMark> fields);

    /// Selects [start, start + length) and scrolls it into view.
    void selectRange(BitPos start, std::uint64_t length);

    /// Bits per displayed unit: a character in text formats, a pixel in Image.
    unsigned viewUnitBits() const;

    void setOffsetStyle(OffsetStyle style);
    OffsetStyle offsetStyle() const { return m_offsetStyle; }

    /// Zooms by `steps` keeping the point under the mouse fixed (the middle of the view when the mouse is
    /// elsewhere).
    void zoom(int steps);
    /// Zooms by `steps` keeping the data under `anchor` (viewport coordinates) at that point.
    void zoomAt(int steps, QPoint anchor);
    /// Zooms so the data inside `rect` (viewport coordinates) fills the view, centred.
    void zoomToRect(const QRect& rect);
    /// The bit shown at a point of the viewport.
    BitPos bitAt(const QPoint& viewportPos) const;
    /// The displayed row, the bit inside the row and the bit of the data under a point; false when the point
    /// is not over data (gutter, past the end of a row or below the last row).
    bool dataAt(const QPoint& viewportPos, std::uint64_t& row, std::uint64_t& column, BitPos& bit) const;

    /// What a left-button drag does: select bits, or move the view like grabbing a map (hand tool).
    /// Holding Space or dragging with the middle button always moves the view.
    /// Select: drag to select. Hand: drag to move. Zoom: drag a rectangle to zoom into it, click to zoom in,
    /// Alt+click or right-click to zoom out.
    enum class Interaction { Select, Hand, Zoom };
    void setInteraction(Interaction mode);
    Interaction interaction() const { return m_interaction; }

    /// Moves the cursor to `pos` (snapped to its unit) and scrolls it into view.
    void goTo(BitPos pos, bool extendSelection = false);
    /// Scrolls so that a display row is the first on screen (the cursor stays).
    void scrollToRow(std::uint64_t row) { setTopRow(row); }

    BitPos cursor() const { return m_cursor; }

    /// Linear (start to end), whole Rows, or a Columns block. Alt+drag selects columns.
    /// Selection tools: Stream = bits from start to end, Rows = whole rows, Columns = the same bits in every row,
    /// Box = the same bits in a range of rows. (Columns and Box both give SelectionMode::Columns.)
    enum class SelectTool { Stream, Rows, Columns, Box };
    void setSelectTool(SelectTool tool);
    SelectTool selectTool() const;
    /// Box for SelectionMode::Columns.
    void setSelectionMode(SelectionMode mode);
    SelectionMode selectionMode() const { return m_selectionMode; }
    /// The current selection in the current mode.
    BitSelection selection() const;
    /// Every selection: the ones kept with Ctrl (in the order made), then the current one (last).
    std::vector<BitSelection> selections() const;
    std::size_t extraSelectionCount() const { return m_extra.size(); }
    void clearExtraSelections();
    /// Drops every selection (also the ones kept with Ctrl): only the cursor remains. The next click or cursor
    /// move selects again with the current tool.
    void clearSelection();
    /// Lines at the start of every byte of the file in Image view when the pixels are at least `minPixel`
    /// screen pixels wide (0 = never).
    void setByteBoundaries(int minPixel);
    int byteBoundaries() const { return m_byteBoundaryPixel; }
    /// Image view: thin lines between the pixels (bits) and the rows from this pixel size on (0 = off).
    void setBitGrid(int minPixel);

    /// Packet lengths (bits) of the rows, by file row; nullptr = none. The view shows them in a Length column
    /// after the offsets and shades the padding past each row's length.
    void setRowLengths(std::shared_ptr<const std::vector<std::uint64_t>> lengths);
    bool hasRowLengths() const { return m_rowLengths != nullptr; }
    /// Length (bits) of a display row: the whole row when there are no lengths.
    std::uint64_t rowLength(std::uint64_t displayRow) const;
    enum class LengthFormat { BytesDecimal, BytesHex, BytesBinary, BitsDecimal };
    void setLengthFormat(LengthFormat format);
    LengthFormat lengthFormat() const { return m_lengthFormat; }
    QString lengthText(std::uint64_t bits) const;
    int bitGrid() const { return m_bitGridPixel; }
    /// Keeps the current selection (as Ctrl does) so the next one is added to it.
    void keepSelection();
    /// False for a cursor-only Stream selection (one unit).
    bool isRealSelection(const BitSelection& sel) const;
    /// The user selected something: more than the cursor. With the Row and Column tools the cursor alone is shown
    /// as its row / column, which is not a selection.
    bool hasUserSelection() const;
    void selectRows(std::uint64_t firstRow, std::uint64_t lastRow);
    /// `scroll`: bring the first row into view when it is not visible.
    void selectColumns(std::uint64_t firstRow, std::uint64_t lastRow, std::uint64_t column, std::uint64_t bits,
                       bool scroll = true);
    /// Selects the same bits in every row (whole columns).
    void selectWholeColumns(std::uint64_t column, std::uint64_t bits);
    std::uint64_t displayRowCount() const { return rowCount(); }
    /// Display row of a bit position.
    std::uint64_t displayRowOf(BitPos pos) const { return rowOfPos(pos); }
    const RowGeometry& geometry() const { return m_geometry; }
    /// Selected bit range [first, last) (always contains at least the cursor unit when data is present).
    BitPos selectionStart() const;
    BitPos selectionEnd() const;
    std::uint64_t topRow() const { return m_topRow; }
    std::uint64_t visibleRows() const;

    /// Selected units rendered in the current format, one line per row.
    /// Text of every selection, one after the other (separated by a new line).
    QString selectionText(std::size_t maxChars = 16u << 20) const;
    QString selectionText(const BitSelection& sel, std::size_t maxChars) const;

signals:
    void cursorChanged();
    void zoomChanged(int pointSize);
    void pixelSizeChanged(int size);
    void rowOrderChanged();
    void selectionModeChanged(bd::SelectionMode mode);
    /// Dragging across the ruler defines a new field (bit offset and length inside the frame).
    void fieldCreated(std::uint64_t offset, std::uint64_t length);
    /// A field's edge was dragged on the ruler.
    void fieldResized(int index, std::uint64_t offset, std::uint64_t length);
    void fieldClicked(int index);
    void contextMenuRequested(const QPoint& globalPos);
    /// The mouse pointer moved over data (`over`), or left it.
    void pointerMoved(bool over, quint64 row, quint64 column, quint64 bit);
    /// The first visible row changed (scrolling).
    void topRowChanged();
    /// Format, row width, shift, zoom or another display setting changed.
    void viewSettingsChanged();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    bool viewportEvent(QEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    RowLayout layout() const;
    std::uint64_t unitLength(BitPos unitStart) const;
    BitPos snapToUnit(BitPos pos) const;
    BitPos lastUnitStart() const;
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
    void paintSelection(QPainter& p, bool translucent, const BitSelection& sel);
    void paintCursor(QPainter& p);
    void paintMarks(QPainter& p);
    void paintMarkRow(QPainter& p, const std::vector<Mark>& marks, std::uint64_t row);
    /// Selected units [u0, u1] of a display row, in bit order; false when the row has none.
    bool selectedUnits(const BitSelection& sel, std::uint64_t row, std::uint64_t& u0, std::uint64_t& u1) const;

    // Display rows -> frames (identity unless sorted).
    std::uint64_t rowCount() const;
    std::uint64_t frameOfRow(std::uint64_t row) const;
    std::uint64_t rowOfPos(BitPos pos) const;
    BitPos rowStartOf(std::uint64_t row) const;
    std::uint64_t rowBitsOf(std::uint64_t row) const;
    void clearOrderSilently();

    /// TBCD display: units are shown swapped in pairs within a row. Maps an actual unit index to its displayed
    /// index and back (the mapping is its own inverse).
    bool swapActive() const;
    std::uint64_t swapUnit(std::uint64_t unit, std::uint64_t unitsInRow) const;
    std::uint64_t unitsInRow(std::uint64_t row) const;
    /// Displayed column (in character cells) of the unit starting at `unitStart`.
    std::uint64_t displayColumnOf(BitPos unitStart) const;
    void updateScrollBars();
    void setTopRow(std::uint64_t row);
    void scrollRows(long long delta);
    void ensureCursorVisible();
    void moveCursor(BitPos pos, bool extend);
    void onVerticalSlider(int value);
    void autoScroll();
    bool handActive() const { return m_interaction == Interaction::Hand || m_spaceHand; }
    void updateCursorShape();
    void panBy(qreal dx, qreal dy);
    void inertiaStep();
    void paintRuler(QPainter& painter, const QRect& rect);
    void paintFields(QPainter& p, bool overlay);
    int rulerHeight() const;
    bool columnStatsShown() const;
    QString rulerToolTip(const QPoint& pos) const;
    /// Column (bit inside the row) under ruler x, or -1.
    long long rulerBitAtX(int x) const;
    QColor imageBackground() const;
    /// Pixel span [x0, x1) of a field in the data area, or false when it does not fit the row.
    bool fieldSpan(std::uint64_t offset, std::uint64_t length, qreal& x0, qreal& x1) const;
    std::uint64_t unitAtX(int x) const;
    void rulerMousePress(QMouseEvent* event);
    void rulerMouseMove(QMouseEvent* event);
    void rulerMouseRelease(QMouseEvent* event);
    bool dragPreview(std::uint64_t& offset, std::uint64_t& length) const;
    void selectRulerColumns();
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
    std::shared_ptr<const ColumnStats> m_columnStats;
    std::vector<ColumnKind> m_columnKinds;

    BitPos m_cursor = 0;
    BitPos m_anchor = 0;
    bool m_dragging = false;
    QPoint m_lastMousePos;
    bool m_zoomDragging = false; ///< Zoom tool: a rectangle is being dragged
    QPoint m_zoomStart, m_zoomEnd;
    /// Point size (text) or pixel size (image) for a zoom level index, and the levels.
    void setZoomLevel(int pointOrPixelSize);
    QTimer m_autoScrollTimer;

    Interaction m_interaction = Interaction::Select;
    bool m_spaceHand = false;   ///< Space held: temporary hand
    bool m_panning = false;
    QPointF m_panLast;
    qreal m_panRowRemainder = 0; ///< fraction of a row not scrolled yet
    QPointF m_panVelocity;       ///< pixels per millisecond, for the glide after release
    qint64 m_panLastTime = 0;
    QTimer m_inertiaTimer;

    BcdOptions m_bcdOptions;
    BcdTable m_bcdTable = makeBcdTable(BcdOptions{});
    std::vector<Mark> m_marks;
    std::shared_ptr<const FrameOrder> m_order;
    SelectionMode m_selectionMode = SelectionMode::Linear;
    bool m_wholeColumns = false; ///< Columns tool: the block covers every row
    bool m_cleared = false;      ///< Clear Selection: only the cursor, whatever the tool
    int m_byteBoundaryPixel = 6; ///< draw byte boundaries from this pixel size on (0 = off)
    int m_bitGridPixel = 8;      ///< draw the bit grid from this pixel size on (0 = off)
    std::shared_ptr<const std::vector<std::uint64_t>> m_rowLengths;
    LengthFormat m_lengthFormat = LengthFormat::BytesDecimal;
    int lengthChars() const; ///< width of the Length column in characters (0 = not shown)
    void paintPadding(QPainter& p);
    void paintBitGrid(QPainter& p, std::uint64_t firstCol, std::uint64_t lastCol);
    void paintByteBoundaries(QPainter& p, std::uint64_t firstCol, std::uint64_t lastCol);
    std::vector<BitSelection> m_extra; ///< selections kept with Ctrl
    std::vector<FieldMark> m_fields;
    enum class RulerDrag { None, Create, Resize, Select };
    RulerDrag m_rulerDrag = RulerDrag::None;
    int m_dragField = -1;
    std::uint64_t m_dragAnchor = 0; ///< fixed unit while dragging
    std::uint64_t m_dragUnit = 0;   ///< unit under the mouse
    MarkProvider m_markProvider;
    std::vector<Mark> m_providedMarks;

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
