// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"

#include <QWidget>

#include <vector>

class QLabel;

namespace bd {

class EntropyGraph;

/// Byte entropy along the whole data as a graph: 0 = constant, about 4-5 = text, near 8 = compressed or
/// encrypted. Shows the visible part of the view; clicking the graph jumps there.
class EntropyPanel : public QWidget {
    Q_OBJECT
public:
    explicit EntropyPanel(QWidget* parent = nullptr);

    /// Entropy of `blocks` equal parts of `totalBits` bits.
    void setEntropy(std::vector<float> blocks, BitPos totalBits);
    void setComputing(bool computing);
    void clear();
    /// The part of the data that is visible in the view.
    void setVisibleRange(BitPos start, BitPos end);

signals:
    void jumpTo(bd::BitPos pos);

private:
    EntropyGraph* m_graph;
    QLabel* m_status;
};

} // namespace bd
