// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/BbFrameWindow.h"

#include "core/BitWriter.h"
#include "gui/AnalysisWidgets.h"
#include "gui/IndexBase.h"

#include <QAbstractTableModel>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QTabWidget>
#include <QTableView>
#include <QTableWidget>
#include <QTextBrowser>
#include <QVBoxLayout>

#include <set>

namespace bd {

namespace {
QString loc(std::uint64_t v) { return QLocale().toString(static_cast<qulonglong>(v)); }

std::shared_ptr<const BitSource> bitsOf(const std::vector<std::uint8_t>& bytes, const std::string& name) {
    BitWriter w;
    for (std::uint8_t b : bytes) w.writeBits(b, 8);
    return w.finish(name);
}

std::vector<std::uint64_t> lengthsOf(const std::vector<std::vector<std::uint8_t>>& packets) {
    std::vector<std::uint64_t> l;
    for (const auto& p : packets) l.push_back(std::uint64_t{p.size()} * 8);
    return l;
}

/// Packets one per row, padded to the longest (as the network tools do).
std::shared_ptr<const BitSource> rowsOf(const std::vector<std::vector<std::uint8_t>>& packets, std::uint64_t& rowBytes, const std::string& name) {
    rowBytes = 0;
    for (const auto& p : packets) rowBytes = std::max<std::uint64_t>(rowBytes, p.size());
    BitWriter w;
    for (const auto& p : packets) {
        for (std::uint64_t i = 0; i < rowBytes; ++i) w.writeBits(i < p.size() ? p[i] : 0, 8);
    }
    return w.finish(name);
}

QString protocolName(std::uint16_t p) {
    switch (p) {
    case 0x0001: return QStringLiteral("Bridged Ethernet frame (ULE)");
    case 0x0002: return QStringLiteral("TS-Concat");
    case 0x0003: return QStringLiteral("PDU-Concat");
    case 0x0800: return QStringLiteral("IPv4");
    case 0x0806: return QStringLiteral("ARP");
    case 0x86DD: return QStringLiteral("IPv6");
    case 0x8100: return QStringLiteral("VLAN");
    default: return p < 0x0600 ? QStringLiteral("extension header") : QStringLiteral("EtherType");
    }
}

QString ipProtocolName(std::uint8_t p) {
    switch (p) {
    case 1: return QStringLiteral("ICMP");
    case 2: return QStringLiteral("IGMP");
    case 6: return QStringLiteral("TCP");
    case 17: return QStringLiteral("UDP");
    case 41: return QStringLiteral("IPv6 in IPv4");
    case 47: return QStringLiteral("GRE");
    case 50: return QStringLiteral("ESP (IPsec)");
    case 58: return QStringLiteral("ICMPv6");
    default: return QStringLiteral("protocol %1").arg(p);
    }
}

/// The frame list (can be millions of rows).
class FrameModel : public QAbstractTableModel {
public:
    explicit FrameModel(std::shared_ptr<const BbAnalysis> a, QObject* parent) : QAbstractTableModel(parent), m_a(std::move(a)) {}
    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : static_cast<int>(std::min<std::size_t>(m_a->frames.size(), 50'000'000)); }
    int columnCount(const QModelIndex& = {}) const override { return 10; }
    QVariant headerData(int section, Qt::Orientation o, int role) const override {
        if (o != Qt::Horizontal || role != Qt::DisplayRole) return {};
        static const char* h[] = {"#", "Byte", "TS/GS", "Streams", "ISI", "CCM/ACM", "UPL", "DFL", "SYNCD", "CRC"};
        return QString::fromLatin1(h[section]);
    }
    QVariant data(const QModelIndex& idx, int role) const override {
        if (role == Qt::TextAlignmentRole) return idx.column() == 2 || idx.column() == 3 || idx.column() == 5 || idx.column() == 9 ? int(Qt::AlignLeft | Qt::AlignVCenter) : int(Qt::AlignRight | Qt::AlignVCenter);
        if (role != Qt::DisplayRole) return {};
        const BbFrame& f = m_a->frames[static_cast<std::size_t>(idx.row())];
        const BbHeader& h = f.header;
        switch (idx.column()) {
        case 0: return QString::number(shownIndex(static_cast<std::uint64_t>(idx.row())));
        case 1: return f.pos % 8 ? QStringLiteral("0x%1.%2").arg(f.pos / 8, 0, 16).arg(f.pos % 8) : QStringLiteral("0x%1").arg(f.pos / 8, 0, 16);
        case 2: return QString::fromLatin1(BbHeader::tsGsName(h.tsGs()));
        case 3: return h.singleStream() ? QStringLiteral("single") : QStringLiteral("multiple");
        case 4: return h.singleStream() ? QStringLiteral("—") : QString::number(h.isi());
        case 5: return h.ccm() ? QStringLiteral("CCM") : QStringLiteral("ACM / VCM");
        case 6: return QString::number(h.upl / 8);
        case 7: return QString::number(h.dfl / 8);
        case 8: return h.syncd == 0xFFFF ? QStringLiteral("none") : QString::number(h.syncd / 8);
        case 9: return QStringLiteral("%1%2").arg(h.highEfficiency ? QStringLiteral("HEM") : QStringLiteral("normal"), f.trailingCrc ? QStringLiteral(" + CRC-32") : QString());
        default: return {};
        }
    }

private:
    std::shared_ptr<const BbAnalysis> m_a;
};

QString htmlRow(const QString& a, const QString& b) {
    return QStringLiteral("<tr><td>%1</td><td class=n>%2</td></tr>").arg(a, b);
}
} // namespace

BbFrameWindow::BbFrameWindow(std::shared_ptr<const BbAnalysis> analysis, const QString& title, QWidget* parent)
    : QDialog(parent), m_a(std::move(analysis)), m_title(title) {
    setWindowTitle(tr("BBFrame Analysis — %1").arg(title));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(1060, 720);
    const BbAnalysis& a = *m_a;
    std::uint64_t dflMin = ~std::uint64_t{0}, dflMax = 0;
    std::set<unsigned> isis;
    for (const BbFrame& f : a.frames) {
        dflMin = std::min<std::uint64_t>(dflMin, f.header.dfl / 8);
        dflMax = std::max<std::uint64_t>(dflMax, f.header.dfl / 8);
        if (!f.header.singleStream()) isis.insert(f.header.isi());
    }
    const EncapResult* best = a.best >= 0 ? &a.results[static_cast<std::size_t>(a.best)] : nullptr;
    std::vector<StatCard*> cards{
        new StatCard(tr("BBFrames"), loc(a.frames.size()),
                     a.frames.empty() ? tr("no valid BBHEADER (CRC-8) found") : tr("data fields %1–%2 bytes").arg(dflMin).arg(dflMax)),
        new StatCard(tr("Data"), tr("%1 bytes").arg(loc(a.data.size())), tr("of %1 searched").arg(loc(a.searchedBytes))),
        new StatCard(tr("Best encapsulation"), best ? QString::fromLatin1(encapsulationId(best->kind)) : tr("none"),
                     best ? QString::fromLatin1(encapsulationName(best->kind)) : tr("no IP or TS packets were found")),
        new StatCard(tr("Found"), best ? (isTs(best->kind) || (best->ip.empty() && best->tsPackets()) ? tr("%1 TS packets").arg(loc(best->tsPackets()))
                                                                                                   : tr("%1 IP packets").arg(loc(best->ip.size())))
                                       : QStringLiteral("—"),
                     best && best->transportOk ? tr("%1 with a correct TCP / UDP checksum").arg(loc(best->transportOk)) : QString()),
        new StatCard(tr("Input streams"), isis.empty() ? tr("single") : tr("%1 (ISI)").arg(isis.size()),
                     isis.empty() ? QString() : tr("multiple input stream mode")),
        new StatCard(tr("Frames with CRC-32"), loc(a.trailingCrcFrames), tr("high efficiency mode: %1").arg(loc(a.highEfficiencyFrames))),
        new StatCard(tr("Bytes between frames"), loc(a.skippedBytes), tr("zero gaps: %1").arg(loc(a.zeroGaps))),
        new StatCard(tr("Status"), a.cancelled ? tr("cancelled") : a.truncated ? tr("first %1 frames").arg(loc(a.frames.size())) : tr("complete")),
    };
    if (best) cards[2]->setTone(StatCard::Good);
    m_tabs = new QTabWidget(this);
    m_tabs->setDocumentMode(true);
    m_tabs->addTab(encapsulationPage(), tr("Encapsulations"));
    m_tabs->addTab(streamPage(), tr("Stream (MATYPE)"));
    m_tabs->addTab(framesPage(), tr("Frames (%1)").arg(loc(a.frames.size())));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(cardGrid(cards, 4, this));
    layout->addWidget(m_tabs, 1);
    layout->addWidget(buttons);
    selectResult(a.best >= 0 ? a.best : 0);
}

QWidget* BbFrameWindow::encapsulationPage() {
    auto* page = new QWidget(this);
    const BbAnalysis& a = *m_a;
    m_results = makeTable({QString(), tr("Encapsulation"), tr("Packets"), tr("Verified"), tr("IP packets"), tr("TS packets"), tr("Explains")}, page);
    m_results->setItemDelegateForColumn(6, new PercentBarDelegate(m_results));
    m_results->setRowCount(static_cast<int>(a.results.size()));
    const double total = std::max<double>(1, static_cast<double>(a.data.size()));
    for (int i = 0; i < static_cast<int>(a.results.size()); ++i) {
        const EncapResult& r = a.results[static_cast<std::size_t>(i)];
        auto* star = new QTableWidgetItem(i == a.best ? QStringLiteral("★") : QString());
        star->setData(Qt::UserRole + 1, i);
        star->setToolTip(i == a.best ? tr("Explains the most data") : QString());
        m_results->setItem(i, 0, star);
        auto* name = new QTableWidgetItem(QString::fromLatin1(encapsulationName(r.kind)));
        name->setToolTip(QString::fromLatin1(encapsulationId(r.kind)));
        if (i == a.best) {
            QFont f = name->font();
            f.setBold(true);
            name->setFont(f);
        }
        m_results->setItem(i, 1, name);
        m_results->setItem(i, 2, numberItem(static_cast<double>(r.units), loc(r.units)));
        m_results->setItem(i, 3, numberItem(static_cast<double>(r.verified), loc(r.verified)));
        m_results->setItem(i, 4, numberItem(static_cast<double>(r.ip.size()), r.ip.empty() ? QStringLiteral("—") : loc(r.ip.size())));
        m_results->setItem(i, 5, numberItem(static_cast<double>(r.tsPackets()), r.tsPackets() ? loc(r.tsPackets()) : QStringLiteral("—")));
        const double share = std::min(1.0, static_cast<double>(r.score()) / total);
        auto* ex = numberItem(share, QStringLiteral("%1 %").arg(share * 100, 0, 'f', 1));
        ex->setData(Qt::UserRole, share);
        ex->setToolTip(tr("Bytes of the data fields in packets this encapsulation checks (IP packets weighted by their "
                          "TCP / UDP checksum, TS packets by their sync byte or CRC-8)"));
        m_results->setItem(i, 6, ex);
    }
    m_results->resizeColumnsToContents();
    m_results->setColumnWidth(6, std::max(m_results->columnWidth(6), 150));
    connect(m_results, &QTableWidget::currentCellChanged, this, [this](int r) {
        showDetails(r);
        updateButtons();
    });

    m_details = new QTextBrowser(page);
    m_details->setOpenLinks(false);

    m_openIp = new QPushButton(tr("IP Packets to New Tab"), page);
    m_savePcap = new QPushButton(tr("Save PCAP..."), page);
    m_openTs = new QPushButton(tr("TS Packets to New Tab"), page);
    m_analyzeTs = new QPushButton(tr("Analyze Transport Stream..."), page);
    m_openPdus = new QPushButton(tr("GSE PDUs to New Tab"), page);
    m_saveBlocks = new QPushButton(tr("Save Block Transfer..."), page);
    auto* dataFields = new QPushButton(tr("Data Fields to New Tab"), page);
    auto* frameRows = new QPushButton(tr("Frames to New Tab"), page);
    frameRows->setObjectName("frameRows");
    frameRows->setToolTip(tr("Every valid BBFrame (BBHEADER + data field) in its own row, padded with zeros to the longest"));
    connect(frameRows, &QPushButton::clicked, this, [this] {
        if (!openTab || !m_source || m_a->frames.empty()) return;
        BitWriter w;
        const std::uint64_t width = writeFrameRows(*m_source, m_a->frames, true, w);
        openTab(w.finish("bbframes"), tr("BBFrames of %1").arg(m_title),
                tr("%1 valid BBFrames of %2, one per row (BBHEADER + data field), padded with zeros").arg(m_a->frames.size()).arg(m_title),
                width, [this] {
                    std::vector<std::uint64_t> l;
                    for (const BbFrame& f : m_a->frames) l.push_back(80 + std::uint64_t{f.header.dfl});
                    return l;
                }());
    });
    m_savePcap->setToolTip(tr("Raw IP packets as a PCAP file for Wireshark"));
    m_saveBlocks->setToolTip(tr("The data of a TFTP-like transfer (UDP blocks of 516 / 1028 bytes: 00 03, block number, data), in block order"));
    auto current = [this]() -> const EncapResult* {
        const int i = selectedResult();
        return i >= 0 ? &m_a->results[static_cast<std::size_t>(i)] : nullptr;
    };
    connect(m_openIp, &QPushButton::clicked, this, [this, current] {
        const EncapResult* r = current();
        if (!r || !openTab) return;
        std::uint64_t rowBytes = 0;
        auto bits = rowsOf(r->ip, rowBytes, "ip");
        openTab(bits, tr("IP packets (%1) of %2").arg(QString::fromLatin1(encapsulationId(r->kind)), m_title),
                tr("%1 IP packets from BBFrames, %2; one per row, padded to the longest").arg(r->ip.size()).arg(QString::fromLatin1(encapsulationName(r->kind))), rowBytes * 8,
                lengthsOf(r->ip));
    });
    connect(m_savePcap, &QPushButton::clicked, this, [this, current] {
        const EncapResult* r = current();
        if (!r) return;
        const QString path = QFileDialog::getSaveFileName(this, tr("Save PCAP"), m_title + QStringLiteral(".%1.pcap").arg(QString::fromLatin1(encapsulationId(r->kind))),
                                                          tr("PCAP files (*.pcap)"));
        if (path.isEmpty()) return;
        const auto pcap = pcapFile(r->ip);
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(reinterpret_cast<const char*>(pcap.data()), static_cast<qint64>(pcap.size())) != static_cast<qint64>(pcap.size())) {
            QMessageBox::warning(this, tr("Save PCAP"), f.errorString());
        }
    });
    connect(m_openTs, &QPushButton::clicked, this, [this, current] {
        const EncapResult* r = current();
        if (!r || !openTab) return;
        openTab(bitsOf(r->ts, "ts"), tr("TS (%1) of %2").arg(QString::fromLatin1(encapsulationId(r->kind)), m_title),
                tr("%1 TS packets from BBFrames, %2").arg(r->tsPackets()).arg(QString::fromLatin1(encapsulationName(r->kind))), 188 * 8, {});
    });
    connect(m_analyzeTs, &QPushButton::clicked, this, [this, current] {
        const EncapResult* r = current();
        if (r && analyzeTs) analyzeTs(bitsOf(r->ts, "ts"), tr("%1 (%2)").arg(m_title, QString::fromLatin1(encapsulationId(r->kind))));
    });
    connect(m_openPdus, &QPushButton::clicked, this, [this, current] {
        const EncapResult* r = current();
        if (!r || !openTab) return;
        std::uint64_t rowBytes = 0;
        auto bits = rowsOf(r->pdus, rowBytes, "pdus");
        openTab(bits, tr("GSE PDUs (%1) of %2").arg(QString::fromLatin1(encapsulationId(r->kind)), m_title),
                tr("%1 GSE PDUs (whole and reassembled); one per row").arg(r->pdus.size()), rowBytes * 8, lengthsOf(r->pdus));
    });
    connect(m_saveBlocks, &QPushButton::clicked, this, [this, current] {
        const EncapResult* r = current();
        if (!r || r->transfers.empty()) return;
        QStringList flows;
        for (const BlockTransfer& t : r->transfers) flows << tr("%1 — %2 blocks of %3 bytes").arg(QString::fromStdString(t.flow)).arg(t.blocks).arg(t.blockSize);
        bool ok = true;
        const QString chosen = flows.size() == 1 ? flows[0] : QInputDialog::getItem(this, tr("Save Block Transfer"), tr("Transfer:"), flows, 0, false, &ok);
        if (!ok) return;
        const BlockTransfer& t = r->transfers[static_cast<std::size_t>(flows.indexOf(chosen))];
        const QString path = QFileDialog::getSaveFileName(this, tr("Save Block Transfer"), QStringLiteral("transfer.bin"));
        if (path.isEmpty()) return;
        QFile f(path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(reinterpret_cast<const char*>(t.data.data()), static_cast<qint64>(t.data.size()));
    });
    connect(dataFields, &QPushButton::clicked, this, [this] {
        if (!openTab) return;
        openTab(bitsOf(m_a->data, "dvbs2"), tr("BBFrame data fields of %1").arg(m_title),
                tr("The data fields of %1 BBFrames, one after the other").arg(m_a->frames.size()), 0, {});
    });
    for (QPushButton* b : {m_openIp, m_savePcap, m_openTs, m_analyzeTs, m_openPdus, m_saveBlocks, dataFields, frameRows}) b->setAutoDefault(false);
    auto* actions = new QHBoxLayout;
    for (QPushButton* b : {m_openIp, m_savePcap, m_openTs, m_analyzeTs, m_openPdus, m_saveBlocks}) actions->addWidget(b);
    actions->addStretch(1);
    actions->addWidget(frameRows);
    actions->addWidget(dataFields);
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(m_results, 3);
    layout->addLayout(actions);
    layout->addWidget(m_details, 2);
    return page;
}

void BbFrameWindow::selectResult(int index) {
    if (m_results && index >= 0 && index < m_results->rowCount()) {
        m_results->setCurrentCell(index, 1);
        showDetails(index);
        updateButtons();
    }
}

int BbFrameWindow::selectedResult() const {
    const int row = m_results ? m_results->currentRow() : -1;
    if (row < 0 || !m_results->item(row, 0)) return -1;
    return m_results->item(row, 0)->data(Qt::UserRole + 1).toInt();
}

void BbFrameWindow::updateButtons() {
    const int i = selectedResult();
    const EncapResult* r = i >= 0 ? &m_a->results[static_cast<std::size_t>(i)] : nullptr;
    m_openIp->setEnabled(r && !r->ip.empty());
    m_savePcap->setEnabled(r && !r->ip.empty());
    m_openTs->setEnabled(r && r->tsPackets() > 0);
    m_analyzeTs->setEnabled(r && r->tsPackets() > 0);
    m_openPdus->setVisible(r && isGse(r->kind));
    m_openPdus->setEnabled(r && !r->pdus.empty());
    m_saveBlocks->setVisible(r && !r->transfers.empty());
}

void BbFrameWindow::showDetails(int row) {
    if (row < 0 || !m_results->item(row, 0)) {
        m_details->clear();
        return;
    }
    const int index = m_results->item(row, 0)->data(Qt::UserRole + 1).toInt();
    const EncapResult& r = m_a->results[static_cast<std::size_t>(index)];
    const QColor text = palette().color(QPalette::Text), line = palette().color(QPalette::Mid), head = palette().color(QPalette::AlternateBase);
    QString h = QStringLiteral("<style>table{border-collapse:collapse;margin:2px 18px 10px 0}td,th{padding:3px 10px;border-bottom:1px solid %1}"
                               "th{background:%2;text-align:left}.n{text-align:right}h3{margin:6px 0 4px}</style>")
                    .arg(line.name(), head.name());
    h += QStringLiteral("<h3>%1</h3>").arg(QString::fromLatin1(encapsulationName(r.kind)).toHtmlEscaped());
    h += QStringLiteral("<table width=100%><tr><td valign=top>");
    h += QStringLiteral("<table><tr><th colspan=2>%1</th></tr>").arg(tr("Counts"));
    if (isGse(r.kind)) {
        h += htmlRow(tr("GSE packets"), loc(r.units));
        h += htmlRow(tr("Whole PDUs"), loc(r.gse.whole));
        h += htmlRow(tr("Start / middle / end fragments"), QStringLiteral("%1 / %2 / %3").arg(loc(r.gse.start), loc(r.gse.middle), loc(r.gse.end)));
        h += htmlRow(tr("Reassembled PDUs"), loc(r.gse.reassembled));
        h += htmlRow(tr("… with a correct CRC-32"), loc(r.gse.reassembledCrcOk));
        h += htmlRow(tr("Fragment ID collisions"), loc(r.gse.collisions));
        h += htmlRow(tr("Fragments without a start"), loc(r.gse.orphans));
        h += htmlRow(tr("Padding"), loc(r.gse.padding));
    } else if (isTs(r.kind)) {
        h += htmlRow(tr("TS packets"), loc(r.tsPackets()));
        h += htmlRow(r.kind == Encapsulation::Ts ? tr("In sync") : tr("CRC-8 correct"), loc(r.verified));
    }
    if (!isTs(r.kind)) {
        h += htmlRow(tr("IP packets"), loc(r.ip.size()));
        h += htmlRow(tr("IP bytes"), loc(r.ipBytes));
        h += htmlRow(tr("Correct TCP / UDP / ICMP checksum"), loc(r.transportOk));
        h += htmlRow(tr("Wrong transport checksum"), loc(r.transportBad));
        if (isGse(r.kind) && r.tsPackets()) h += htmlRow(tr("TS packets (TS-Concat)"), loc(r.tsPackets()));
    }
    h += htmlRow(tr("Bytes not understood"), loc(r.skipped));
    h += QStringLiteral("</table></td><td valign=top>");
    if (!r.gse.protocols.empty()) {
        h += QStringLiteral("<table><tr><th>%1</th><th>%2</th><th class=n>%3</th></tr>").arg(tr("Protocol type"), tr("Meaning"), tr("PDUs"));
        int shown = 0;
        for (const auto& [p, n] : r.gse.protocols) {
            if (++shown > 12) break;
            h += QStringLiteral("<tr><td>0x%1</td><td>%2</td><td class=n>%3</td></tr>").arg(p, 4, 16, QLatin1Char('0')).arg(protocolName(p), loc(n));
        }
        h += QStringLiteral("</table>");
        static const char* lt[] = {"6-byte label", "3-byte label", "broadcast (no label)", "label re-use"};
        h += QStringLiteral("<table><tr><th>%1</th><th class=n>%2</th></tr>").arg(tr("Label type"), tr("PDUs"));
        for (const auto& [t, n] : r.gse.labelTypes) h += htmlRow(tr(lt[t & 3]), loc(n));
        h += QStringLiteral("</table>");
    }
    h += QStringLiteral("</td><td valign=top>");
    if (!r.ipProtocols.empty()) {
        h += QStringLiteral("<table><tr><th>%1</th><th class=n>%2</th></tr>").arg(tr("IP protocol"), tr("Packets"));
        for (const auto& [p, n] : r.ipProtocols) h += htmlRow(ipProtocolName(p), loc(n));
        h += QStringLiteral("</table>");
    }
    if (!r.transfers.empty()) {
        h += QStringLiteral("<table><tr><th>%1</th><th class=n>%2</th></tr>").arg(tr("Block transfer (00 03 + block)"), tr("Blocks"));
        for (const BlockTransfer& t : r.transfers) h += htmlRow(QString::fromStdString(t.flow).toHtmlEscaped() + QStringLiteral(" · %1 B").arg(t.blockSize), loc(t.blocks));
        h += QStringLiteral("</table>");
    }
    h += QStringLiteral("</td></tr></table>");
    (void)text;
    m_details->setHtml(h);
}

QWidget* BbFrameWindow::streamPage() {
    auto* page = new QWidget(this);
    const BbAnalysis& a = *m_a;
    std::map<QString, std::map<QString, std::uint64_t>> props;
    for (const BbFrame& f : a.frames) {
        const BbHeader& h = f.header;
        ++props[tr("Input stream format (TS/GS)")][QString::fromLatin1(BbHeader::tsGsName(h.tsGs()))];
        ++props[tr("Input streams (SIS/MIS)")][h.singleStream() ? tr("single") : tr("multiple")];
        if (!h.singleStream()) ++props[tr("Input stream identifier (ISI)")][QString::number(h.isi())];
        ++props[tr("Coding and modulation")][h.ccm() ? tr("constant (CCM)") : tr("adaptive / variable (ACM / VCM)")];
        ++props[tr("Input stream sync (ISSYI)")][h.issyi() ? tr("active") : tr("not active")];
        ++props[tr("Null packet deletion (NPD)")][h.npd() ? tr("active") : tr("not active")];
        ++props[tr("Roll-off")][QString::fromLatin1(BbHeader::rollOffName(h.rollOff()))];
        ++props[tr("User packet length (UPL)")][h.upl ? tr("%1 bytes").arg(h.upl / 8) : tr("0 (continuous)")];
        ++props[tr("Data field length (DFL)")][tr("%1 bytes").arg(h.dfl / 8)];
        ++props[tr("CRC-8 mode")][h.highEfficiency ? tr("high efficiency mode (XOR 1)") : tr("normal mode")];
        if (h.tsGs() == 3 || h.upl) ++props[tr("SYNC byte")][QStringLiteral("0x%1").arg(h.sync, 2, 16, QLatin1Char('0'))];
    }
    auto* table = makeTable({tr("Property"), tr("Value"), tr("Frames"), tr("Share")}, page);
    table->setItemDelegateForColumn(3, new PercentBarDelegate(table));
    const double total = std::max<double>(1, static_cast<double>(a.frames.size()));
    for (const auto& [prop, values] : props) {
        std::vector<std::pair<QString, std::uint64_t>> list(values.begin(), values.end());
        std::sort(list.begin(), list.end(), [](auto& x, auto& y) { return x.second > y.second; });
        int shown = 0;
        for (const auto& [value, n] : list) {
            if (++shown > 16) break;
            const int r = table->rowCount();
            table->insertRow(r);
            auto* p = new QTableWidgetItem(shown == 1 ? prop : QString());
            if (shown == 1) {
                QFont f = p->font();
                f.setBold(true);
                p->setFont(f);
            }
            table->setItem(r, 0, p);
            table->setItem(r, 1, new QTableWidgetItem(value));
            table->setItem(r, 2, numberItem(static_cast<double>(n), loc(n)));
            const double share = static_cast<double>(n) / total;
            auto* s = numberItem(share, QStringLiteral("%1 %").arg(share * 100, 0, 'f', 1));
            s->setData(Qt::UserRole, share);
            table->setItem(r, 3, s);
        }
    }
    table->resizeColumnsToContents();
    table->setColumnWidth(3, std::max(table->columnWidth(3), 150));
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(table);
    return page;
}

QWidget* BbFrameWindow::framesPage() {
    auto* page = new QWidget(this);
    auto* view = new QTableView(page);
    view->setModel(new FrameModel(m_a, view));
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    view->setAlternatingRowColors(true);
    view->verticalHeader()->hide();
    view->verticalHeader()->setDefaultSectionSize(view->fontMetrics().height() + 6);
    view->horizontalHeader()->setStretchLastSection(true);
    view->resizeColumnsToContents();
    for (int c = 0; c < 10; ++c) view->setColumnWidth(c, std::max(view->columnWidth(c), view->fontMetrics().horizontalAdvance(QStringLiteral("generic packetized")) / (c == 2 ? 1 : 2)));
    connect(view, &QTableView::doubleClicked, this, [this](const QModelIndex& idx) {
        const BbFrame& f = m_a->frames[static_cast<std::size_t>(idx.row())];
        if (jumpTo) jumpTo(f.pos, 80 + std::uint64_t{f.header.dfl});
    });
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(view);
    layout->addWidget(new QLabel(tr("Double-click a frame to select it in the data."), page));
    return page;
}

} // namespace bd
