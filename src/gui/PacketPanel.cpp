// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/IndexBase.h"
#include "gui/PacketPanel.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace bd {

namespace {
constexpr std::uint64_t kMaxPacketBytes = 65535 + 64;
}

PacketPanel::PacketPanel(QWidget* parent) : QWidget(parent) {
    m_start = new QComboBox(this);
    m_start->addItems({tr("Auto"), tr("Ethernet"), tr("IPv4"), tr("IPv6")});
    m_start->setToolTip(tr("Protocol of the first header"));
    m_from = new QComboBox(this);
    m_from->addItems({tr("Row start"), tr("Cursor")});
    m_from->setToolTip(tr("Where the packet starts: at the beginning of the cursor's row (one packet per row) or at "
                          "the cursor"));
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_tree = new QTreeWidget(this);
    m_tree->setColumnCount(2);
    m_tree->setHeaderLabels({tr("Field"), tr("Value")});
    m_tree->setRootIsDecorated(true);
    m_tree->setUniformRowHeights(true);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);

    auto* top = new QHBoxLayout;
    top->addWidget(new QLabel(tr("Start:"), this));
    top->addWidget(m_start, 1);
    top->addWidget(new QLabel(tr("From:"), this));
    top->addWidget(m_from, 1);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->addLayout(top);
    layout->addWidget(m_status);
    layout->addWidget(m_tree, 1);

    connect(m_start, &QComboBox::currentIndexChanged, this, &PacketPanel::settingsChanged);
    connect(m_from, &QComboBox::currentIndexChanged, this, &PacketPanel::settingsChanged);
    connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
        const auto off = item->data(0, Qt::UserRole).toULongLong();
        const auto len = item->data(0, Qt::UserRole + 1).toULongLong();
        if (len > 0) {
            emit selectBits(m_base + off, len);
        }
    });
}

void PacketPanel::decode(const BitSource* source, BitPos rowStart, std::uint64_t rowBits, BitPos cursor) {
    m_tree->clear();
    if (!source || source->bitSize() == 0) {
        m_status->setText(tr("No data"));
        return;
    }
    const bool fromCursor = m_from->currentIndex() == 1;
    m_base = fromCursor ? cursor : rowStart;
    std::uint64_t bits = source->bitSize() - std::min(source->bitSize(), m_base);
    if (!fromCursor) {
        bits = std::min(bits, rowBits);
    }
    const std::size_t bytes = static_cast<std::size_t>(std::min<std::uint64_t>(bits / 8, kMaxPacketBytes));
    std::vector<std::uint8_t> data(bytes);
    for (std::size_t i = 0; i < bytes; ++i) {
        data[i] = static_cast<std::uint8_t>(readBits(*source, m_base + i * 8, 8));
    }
    const auto fields = decodePacket(data.data(), data.size(), static_cast<PacketStart>(m_start->currentIndex()));
    if (fields.empty()) {
        m_status->setText(tr("No packet header at %1 %L2. Tip: run IPv4 / IPv6 / Ethernet search first; it puts one "
                             "packet in each row.")
                              .arg(fromCursor ? tr("bit") : tr("the row starting at bit"))
                              .arg(m_base));
        return;
    }
    m_status->setText(tr("Packet at bit %L1 (byte 0x%2)").arg(shownIndex(m_base)).arg(QString::number(m_base / 8, 16).toUpper()));
    QTreeWidgetItem* layer = nullptr;
    bool anyProblem = false;
    for (const PacketField& f : fields) {
        QTreeWidgetItem* item = f.depth == 0 ? new QTreeWidgetItem(m_tree) : new QTreeWidgetItem(layer ? layer : m_tree->invisibleRootItem());
        if (f.depth == 0) {
            layer = item;
            QFont bold = item->font(0);
            bold.setBold(true);
            item->setFont(0, bold);
        }
        item->setText(0, QString::fromStdString(f.name));
        item->setText(1, QString::fromStdString(f.value));
        item->setToolTip(1, QString::fromStdString(f.value));
        item->setData(0, Qt::UserRole, static_cast<qulonglong>(f.bitOffset));
        item->setData(0, Qt::UserRole + 1, static_cast<qulonglong>(f.bitLength));
        if (f.problem) {
            item->setForeground(1, QColor(0xc0, 0x39, 0x2b));
            anyProblem = true;
        }
    }
    m_tree->expandAll();
    if (anyProblem) {
        m_status->setText(m_status->text() + tr(" — problems shown in red"));
    }
}

} // namespace bd
