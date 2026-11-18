// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Bcd.h"
#include "core/BitSource.h"

#include <QWidget>

class QLabel;
class QTableWidget;

namespace bd {

/// Shows what the selected bits mean: integers, floats, text, BCD. With no selection (a single unit),
/// shows the common widths starting at the cursor.
class InspectorPanel : public QWidget {
    Q_OBJECT
public:
    explicit InspectorPanel(QWidget* parent = nullptr);

    /// `selectionBits` <= `unitBits` means "no real selection": inspect at the cursor instead.
    void inspect(const BitSource* source, BitPos start, std::uint64_t selectionBits, unsigned unitBits,
                 const BcdOptions& bcd);

private:
    QLabel* m_title;
    QTableWidget* m_table;
};

} // namespace bd
