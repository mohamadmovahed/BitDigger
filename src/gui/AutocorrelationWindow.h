// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>
#include <QWidget>

#include <cstdint>
#include <memory>
#include <vector>

class QLabel;
class QTableWidget;
class QToolButton;
class QCheckBox;

namespace bd {

/// A line plot of the autocorrelation against the lag. Two tools: Zoom (drag a rectangle; wheel zooms at the
/// pointer, right-click or double-click shows everything) and Find Maximum (drag over a range of lags: its
/// largest value is marked). The middle button pans.
class CorrelationPlot : public QWidget {
    Q_OBJECT
public:
    enum class Tool { Zoom, FindMax };
    explicit CorrelationPlot(QWidget* parent = nullptr);

    void setData(std::shared_ptr<const std::vector<double>> values);
    void setTool(Tool tool);
    Tool tool() const { return m_tool; }
    /// Y axis -1 .. +1 instead of fitting the visible values.
    void setFixedScale(bool fixed);

    /// Visible lags [first, last].
    double viewFirst() const { return m_x0; }
    double viewLast() const { return m_x1; }
    void setView(double first, double last);
    void resetView();

    /// Marks the largest value among lags [from, to] (lag 0 excluded); returns its lag (-1 when empty).
    long long findMaximum(std::uint64_t from, std::uint64_t to);
    long long markedLag() const { return m_marked; }
    void markLag(long long lag);
    /// The lag at a widget x position.
    double lagAt(double x) const;
    QRectF plotRect() const;

signals:
    void hovered(bool over, std::uint64_t lag, double value);
    void maximumFound(std::uint64_t from, std::uint64_t to, std::uint64_t lag, double value);
    void viewChanged();

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void leaveEvent(QEvent* e) override;

private:
    void fitY();
    double xToPx(double lag) const;
    double yToPx(double v) const;
    double pxToY(double y) const;

    std::shared_ptr<const std::vector<double>> m_v;
    Tool m_tool = Tool::Zoom;
    bool m_fixed = false;
    double m_x0 = 0, m_x1 = 1, m_y0 = -1, m_y1 = 1;
    bool m_yZoomed = false;
    bool m_dragging = false, m_panning = false;
    QPointF m_dragStart, m_dragNow, m_panLast;
    long long m_marked = -1;
    std::uint64_t m_rangeFrom = 0, m_rangeTo = 0;
    bool m_hasRange = false;
    double m_hoverX = -1;
};

/// The autocorrelation result: the plot with its tools, the strongest peaks and "use as row width".
class AutocorrelationWindow : public QDialog {
    Q_OBJECT
public:
    AutocorrelationWindow(std::shared_ptr<const std::vector<double>> values, std::uint64_t bits, const QString& title,
                          QWidget* parent = nullptr, bool meanRemoved = false);
    CorrelationPlot* plot() const { return m_plot; }
    /// Local maxima, strongest first (lag, value).
    static std::vector<std::pair<std::uint64_t, double>> peaks(const std::vector<double>& v, std::size_t count);

signals:
    /// "Use as Row Width" for a lag.
    void rowWidthRequested(std::uint64_t bits);

private:
    void showMarked();

    std::shared_ptr<const std::vector<double>> m_v;
    CorrelationPlot* m_plot;
    QToolButton* m_zoomTool;
    QToolButton* m_maxTool;
    QCheckBox* m_fixed;
    QLabel* m_readout;
    QLabel* m_result;
    QToolButton* m_useWidth;
    QTableWidget* m_peaks;
};

} // namespace bd
