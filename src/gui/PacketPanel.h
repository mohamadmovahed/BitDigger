// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"
#include "core/PacketDecode.h"

#include <QWidget>

class QComboBox;
class QLabel;
class QTreeWidget;

namespace bd {

/// Decodes the network packet (Ethernet, ARP, IPv4, IPv6, TCP, UDP, ICMP) that starts at the beginning of the
/// cursor's row, or at the cursor itself. Clicking a field selects its bits in the view.
class PacketPanel : public QWidget {
    Q_OBJECT
public:
    explicit PacketPanel(QWidget* parent = nullptr);

    /// `rowStart` / `rowBits`: the row containing the cursor; `cursor`: the cursor position.
    void decode(const BitSource* source, BitPos rowStart, std::uint64_t rowBits, BitPos cursor);

signals:
    void selectBits(bd::BitPos start, std::uint64_t bits);
    void settingsChanged();

private:
    QComboBox* m_start;
    QComboBox* m_from;
    QLabel* m_status;
    QTreeWidget* m_tree;
    BitPos m_base = 0;
};

} // namespace bd
