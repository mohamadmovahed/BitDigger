// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/ColumnStats.h"

#include <QDialog>

#include <memory>

namespace bd {

/// Lists the fields found by column statistics (constant, counter, random, varying) and lets the user add them
/// as document fields.
class ColumnStatsDialog : public QDialog {
    Q_OBJECT
public:
    explicit ColumnStatsDialog(std::shared_ptr<const ColumnStats> stats, QWidget* parent = nullptr);

    /// Segments the user chose to add as fields (empty when the dialog was closed).
    std::vector<ColumnSegment> chosenSegments() const { return m_chosen; }

private:
    std::vector<ColumnSegment> m_segments;
    std::vector<ColumnSegment> m_chosen;
};

/// Short field name for a segment, e.g. "Constant 0x1ACF" or "Counter".
QString segmentName(const ColumnSegment& seg);

} // namespace bd
