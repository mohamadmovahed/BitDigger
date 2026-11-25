// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/TsAnalyzerWindow.h"

#include "gui/AnalysisWidgets.h"

#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace bd {

namespace {
QString q(const std::string& s) { return QString::fromStdString(s); }
QString pidText(unsigned pid) { return QStringLiteral("0x%1 (%2)").arg(pid, 4, 16, QLatin1Char('0')).arg(pid).toUpper().replace("0X", "0x"); }
QString loc(std::uint64_t v) { return QLocale().toString(static_cast<qulonglong>(v)); }

QString rate(double bps) {
    if (bps <= 0) return QObject::tr("unknown");
    if (bps >= 1e6) return QStringLiteral("%1 Mbit/s").arg(bps / 1e6, 0, 'f', 2);
    return QStringLiteral("%1 kbit/s").arg(bps / 1e3, 0, 'f', 1);
}

QTreeWidgetItem* node(QTreeWidgetItem* parent, const QString& field, const QString& value = {}) {
    auto* i = new QTreeWidgetItem(parent, {field, value});
    return i;
}

void addDescriptors(QTreeWidgetItem* parent, const std::vector<TsDescriptor>& ds) {
    for (const TsDescriptor& d : ds) {
        auto* i = node(parent, QObject::tr("%1 descriptor").arg(q(d.name())), q(d.summary()));
        i->setToolTip(0, QStringLiteral("tag 0x%1, %2 bytes").arg(d.tag, 2, 16, QLatin1Char('0')).arg(d.data.size()));
    }
}

QString caText(const TsProgram& p) {
    for (const TsDescriptor& d : p.descriptors) {
        if (d.tag == 0x09) return q(d.summary()).section(',', 0, 0);
    }
    for (const TsStream& s : p.streams) {
        for (const TsDescriptor& d : s.descriptors) {
            if (d.tag == 0x09) return q(d.summary()).section(',', 0, 0);
        }
    }
    return {};
}
} // namespace

TsAnalyzerWindow::TsAnalyzerWindow(std::shared_ptr<const TsAnalysis> analysis, const QString& title, QWidget* parent)
    : QDialog(parent), m_a(std::move(analysis)), m_title(title) {
    setWindowTitle(tr("Transport Stream — %1").arg(title));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(1000, 680);
    m_tabs = new QTabWidget(this);
    m_tabs->setDocumentMode(true);
    m_tabs->addTab(summaryPage(), tr("Summary"));
    m_tabs->addTab(servicesPage(), tr("Services (%1)").arg(m_a->programs.size()));
    m_tabs->addTab(pidsPage(), tr("PIDs (%1)").arg(m_a->pids.size()));
    m_tabs->addTab(tablesPage(), tr("Tables"));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    QPushButton* save = buttons->addButton(tr("Save as HTML..."), QDialogButtonBox::ActionRole);
    save->setAutoDefault(false);
    connect(save, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getSaveFileName(this, tr("Save Transport Stream Report"), m_title + ".html", tr("HTML (*.html)"));
        if (path.isEmpty()) return;
        QFile f(path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(html().toUtf8());
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_tabs, 1);
    layout->addWidget(buttons);
}

void TsAnalyzerWindow::setJumpHandler(std::function<void(BitPos, std::uint64_t)> jump) {
    m_jump = std::move(jump);
    if (auto* hint = findChild<QLabel*>("jumpHint")) hint->setVisible(static_cast<bool>(m_jump));
}

void TsAnalyzerWindow::jumpToPid(std::uint16_t pid) {
    const auto it = m_a->pids.find(pid);
    if (m_jump && it != m_a->pids.end() && it->second.packets > 0) m_jump(it->second.firstPos, std::uint64_t{m_a->packetSize} * 8);
}

QWidget* TsAnalyzerWindow::summaryPage() {
    auto* page = new QWidget(this);
    const TsAnalysis& a = *m_a;
    std::uint64_t cc = 0, tei = 0, scrambledPids = 0;
    for (const auto& [pid, s] : a.pids) {
        cc += s.ccErrors;
        tei += s.tei;
        scrambledPids += s.scrambled > 0;
    }
    std::uint64_t crcErrors = 0;
    for (const auto& [id, t] : a.tables) crcErrors += t.crcErrors;
    std::uint64_t tv = 0, radio = 0, other = 0;
    for (const auto& [n, p] : a.programs) {
        if (p.serviceType == 0x02 || p.serviceType == 0x0A) ++radio;
        else if (p.serviceType == 0 || p.serviceType == 0x0C) ++other;
        else ++tv;
    }
    std::vector<StatCard*> cards{
        new StatCard(tr("Packets"), loc(a.packets), tr("%1 bytes each, first at byte %2").arg(a.packetSize).arg(loc(a.firstPos / 8))),
        new StatCard(tr("Bitrate"), rate(a.bitrate), tr("from the PCRs")),
        new StatCard(tr("Services"), loc(a.programs.size()), tr("%1 TV, %2 radio, %3 other").arg(tv).arg(radio).arg(other)),
        new StatCard(tr("PIDs"), loc(a.pids.size()), tr("%1 scrambled").arg(scrambledPids)),
        new StatCard(tr("Transport stream ID"), a.havePat ? QString::number(a.tsid) : tr("no PAT"),
                     a.haveSdt ? tr("original network %1").arg(a.sdtOnid) : QString()),
        new StatCard(tr("Network"), a.haveNit ? (a.network.name.empty() ? QString::number(a.network.id) : q(a.network.name)) : tr("no NIT"),
                     a.haveNit ? tr("network ID %1, %2 transport stream(s)").arg(a.network.id).arg(a.network.transportStreams.size()) : QString()),
        new StatCard(tr("Continuity errors"), loc(cc), tr("transport errors: %1, sync losses: %2").arg(tei).arg(a.syncLosses)),
        new StatCard(tr("Table CRC errors"), loc(crcErrors), a.utcTime.empty() ? QString() : tr("stream time %1").arg(q(a.utcTime))),
    };
    cards[6]->setTone(cc + tei + a.syncLosses ? StatCard::Bad : StatCard::Good);
    cards[7]->setTone(crcErrors ? StatCard::Bad : StatCard::Good);
    auto* tables = makeTable({tr("Table"), tr("Table ID"), tr("Sections"), tr("CRC errors"), tr("Version")}, page);
    tables->setRowCount(static_cast<int>(a.tables.size()));
    int row = 0;
    for (const auto& [id, t] : a.tables) {
        tables->setItem(row, 0, new QTableWidgetItem(q(TsAnalysis::tableName(id))));
        tables->setItem(row, 1, new QTableWidgetItem(QStringLiteral("0x%1").arg(id, 2, 16, QLatin1Char('0'))));
        tables->setItem(row, 2, numberItem(static_cast<double>(t.sections), loc(t.sections)));
        auto* err = numberItem(static_cast<double>(t.crcErrors), loc(t.crcErrors));
        if (t.crcErrors) err->setForeground(QColor(0xd6, 0x45, 0x45));
        tables->setItem(row, 3, err);
        tables->setItem(row, 4, numberItem(t.version, QString::number(t.version)));
        ++row;
    }
    tables->resizeColumnsToContents();
    tables->horizontalHeader()->setStretchLastSection(false);
    tables->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    tables->setSortingEnabled(true);
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(cardGrid(cards, 4, page));
    auto* caption = new QLabel(tr("<b>Tables found</b>"), page);
    layout->addSpacing(6);
    layout->addWidget(caption);
    layout->addWidget(tables, 1);
    if (a.truncated) layout->addWidget(new QLabel(tr("Only the first %1 packets were analysed.").arg(loc(a.packets)), page));
    return page;
}

QWidget* TsAnalyzerWindow::servicesPage() {
    auto* page = new QWidget(this);
    m_services = makeTree({tr("Service / stream"), tr("Number / PID"), tr("Type"), tr("Provider / language"), tr("CA"), tr("Now / details")}, page);
    for (const auto& [num, p] : m_a->programs) {
        const QString name = p.name.empty() ? tr("Program %1").arg(num) : q(p.name);
        auto* item = new QTreeWidgetItem(m_services, {name, QString::number(num), p.inSdt ? q(TsProgram::serviceTypeName(p.serviceType)) : QString(),
                                                      q(p.provider), p.scrambled() ? tr("scrambled") : QString(),
                                                      p.presentEvent.empty() ? QString() : tr("Now: %1").arg(q(p.presentEvent))});
        QFont bold = item->font(0);
        bold.setBold(true);
        item->setFont(0, bold);
        if (!caText(p).isEmpty()) item->setText(4, caText(p));
        if (p.scrambled()) item->setForeground(4, QColor(0xd6, 0x45, 0x45));
        item->setData(1, Qt::UserRole, p.pmtPid);
        node(item, tr("PMT"), pidText(p.pmtPid))->setData(1, Qt::UserRole, p.pmtPid);
        if (p.havePmt) node(item, tr("PCR"), pidText(p.pcrPid))->setData(1, Qt::UserRole, p.pcrPid);
        for (const TsStream& s : p.streams) {
            auto* st = new QTreeWidgetItem(item, {q(s.kind()), pidText(s.pid), QStringLiteral("0x%1").arg(s.type, 2, 16, QLatin1Char('0')), q(s.language())});
            st->setData(1, Qt::UserRole, s.pid);
            const auto it = m_a->pids.find(s.pid);
            st->setText(5, it == m_a->pids.end() ? tr("no packets") : tr("%1 packets").arg(loc(it->second.packets)));
            addDescriptors(st, s.descriptors);
        }
        if (!p.presentEvent.empty() || !p.followingEvent.empty()) {
            auto* ev = node(item, tr("Events"));
            if (!p.presentEvent.empty()) node(ev, tr("Now: %1").arg(q(p.presentEvent)), q(p.presentStart));
            if (!p.followingEvent.empty()) node(ev, tr("Next: %1").arg(q(p.followingEvent)), q(p.followingStart));
        }
        if (!p.havePmt) node(item, tr("No PMT found"));
        item->setExpanded(true);
    }
    for (int c = 0; c < 5; ++c) m_services->resizeColumnToContents(c);
    connect(m_services, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
        const QVariant pid = item->data(1, Qt::UserRole);
        if (pid.isValid()) jumpToPid(static_cast<std::uint16_t>(pid.toUInt()));
    });
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(m_services);
    auto* hint = new QLabel(tr("Double-click a PID to show its first packet in the data."), page);
    hint->setObjectName("jumpHint");
    hint->hide();
    layout->addWidget(hint);
    return page;
}

QWidget* TsAnalyzerWindow::pidsPage() {
    auto* page = new QWidget(this);
    m_pids = makeTable({tr("PID"), tr("Carries"), tr("Packets"), tr("Share"), tr("CC errors"), tr("Scrambled"), tr("PCRs"), tr("PES stream")}, page);
    m_pids->setItemDelegateForColumn(3, new PercentBarDelegate(m_pids));
    m_pids->setRowCount(static_cast<int>(m_a->pids.size()));
    int row = 0;
    const double total = std::max<double>(1, static_cast<double>(m_a->packets));
    for (const auto& [pid, s] : m_a->pids) {
        auto* p = numberItem(pid, pidText(pid));
        p->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        p->setData(Qt::UserRole + 1, pid);
        m_pids->setItem(row, 0, p);
        m_pids->setItem(row, 1, new QTableWidgetItem(s.use.empty() ? tr("unknown") : q(s.use)));
        m_pids->setItem(row, 2, numberItem(static_cast<double>(s.packets), loc(s.packets)));
        const double share = static_cast<double>(s.packets) / total;
        auto* sh = numberItem(share, QStringLiteral("%1 %").arg(share * 100, 0, 'f', share < 0.01 ? 2 : 1));
        sh->setData(Qt::UserRole, share);
        m_pids->setItem(row, 3, sh);
        auto* cc = numberItem(static_cast<double>(s.ccErrors), loc(s.ccErrors));
        if (s.ccErrors) cc->setForeground(QColor(0xd6, 0x45, 0x45));
        m_pids->setItem(row, 4, cc);
        m_pids->setItem(row, 5, numberItem(static_cast<double>(s.scrambled), s.scrambled ? loc(s.scrambled) : QStringLiteral("—")));
        m_pids->setItem(row, 6, numberItem(static_cast<double>(s.pcrs), s.pcrs ? loc(s.pcrs) : QStringLiteral("—")));
        m_pids->setItem(row, 7, new QTableWidgetItem(s.pesStarts ? QStringLiteral("0x%1 (%2 starts)").arg(s.streamId, 2, 16, QLatin1Char('0')).arg(loc(s.pesStarts)) : QString()));
        ++row;
    }
    m_pids->resizeColumnsToContents();
    m_pids->setColumnWidth(3, std::max(m_pids->columnWidth(3), 140));
    m_pids->setSortingEnabled(true);
    m_pids->sortByColumn(2, Qt::DescendingOrder);
    connect(m_pids, &QTableWidget::cellDoubleClicked, this, [this](int r) {
        jumpToPid(static_cast<std::uint16_t>(m_pids->item(r, 0)->data(Qt::UserRole + 1).toUInt()));
    });
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(m_pids);
    return page;
}

QWidget* TsAnalyzerWindow::tablesPage() {
    auto* page = new QWidget(this);
    const TsAnalysis& a = *m_a;
    auto* tree = makeTree({tr("Field"), tr("Value")}, page);
    auto top = [&](const QString& name, const QString& value = {}) {
        auto* i = new QTreeWidgetItem(tree, {name, value});
        QFont f = i->font(0);
        f.setBold(true);
        i->setFont(0, f);
        return i;
    };
    if (a.havePat) {
        auto* pat = top(tr("PAT — Program Association Table"), tr("PID 0x0000"));
        node(pat, tr("Transport stream ID"), QString::number(a.tsid));
        node(pat, tr("Version"), QString::number(a.patVersion));
        node(pat, tr("Network PID"), pidText(a.nitPid));
        for (const auto& [n, p] : a.programs) {
            if (p.pmtPid) node(pat, tr("Program %1").arg(n), tr("PMT on %1").arg(pidText(p.pmtPid)));
        }
        pat->setExpanded(true);
    }
    if (a.haveCat) {
        auto* cat = top(tr("CAT — Conditional Access Table"), tr("PID 0x0001"));
        addDescriptors(cat, a.cat);
        cat->setExpanded(true);
    }
    for (const auto& [n, p] : a.programs) {
        if (!p.havePmt) continue;
        auto* pmt = top(tr("PMT — program %1%2").arg(n).arg(p.name.empty() ? QString() : QStringLiteral(" \"%1\"").arg(q(p.name))),
                        tr("PID %1").arg(pidText(p.pmtPid)));
        node(pmt, tr("Version"), QString::number(p.pmtVersion));
        node(pmt, tr("PCR PID"), pidText(p.pcrPid));
        addDescriptors(pmt, p.descriptors);
        for (const TsStream& s : p.streams) {
            auto* st = node(pmt, tr("Stream %1").arg(pidText(s.pid)), tr("%1 (type 0x%2)").arg(q(s.kind())).arg(s.type, 2, 16, QLatin1Char('0')));
            addDescriptors(st, s.descriptors);
        }
    }
    if (a.haveNit) {
        auto* nit = top(tr("NIT — Network Information Table"), tr("PID %1").arg(pidText(a.nitPid)));
        node(nit, tr("Network ID"), QStringLiteral("%1 (0x%2)").arg(a.network.id).arg(a.network.id, 4, 16, QLatin1Char('0')));
        node(nit, tr("Version"), QString::number(a.network.version));
        addDescriptors(nit, a.network.descriptors);
        for (const auto& e : a.network.transportStreams) {
            auto* t = node(nit, tr("Transport stream %1").arg(e.tsid), tr("original network %1").arg(e.onid));
            addDescriptors(t, e.descriptors);
            t->setExpanded(true);
        }
        nit->setExpanded(true);
    }
    if (a.haveSdt) {
        auto* sdt = top(tr("SDT — Service Description Table"), tr("PID 0x0011"));
        node(sdt, tr("Original network ID"), QString::number(a.sdtOnid));
        static const char* running[] = {"undefined", "not running", "starts in a few seconds", "pausing", "running", "off-air", "?", "?"};
        for (const auto& [n, p] : a.programs) {
            if (!p.inSdt) continue;
            auto* s = node(sdt, tr("Service %1").arg(n), q(p.name));
            node(s, tr("Running status"), tr(running[p.runningStatus & 7]));
            node(s, tr("Scrambled (free CA mode)"), p.freeCaMode ? tr("yes") : tr("no"));
            node(s, tr("EIT present / following"), p.eitPresentFollowing ? tr("yes") : tr("no"));
            node(s, tr("EIT schedule"), p.eitSchedule ? tr("yes") : tr("no"));
            addDescriptors(s, p.sdtDescriptors);
        }
        sdt->setExpanded(true);
    }
    bool eit = false;
    for (const auto& [n, p] : a.programs) eit = eit || !p.presentEvent.empty() || !p.followingEvent.empty();
    if (eit) {
        auto* e = top(tr("EIT — present / following events"), tr("PID 0x0012"));
        for (const auto& [n, p] : a.programs) {
            if (p.presentEvent.empty() && p.followingEvent.empty()) continue;
            auto* s = node(e, p.name.empty() ? tr("Service %1").arg(n) : q(p.name));
            if (!p.presentEvent.empty()) node(s, tr("Now: %1").arg(q(p.presentEvent)), q(p.presentStart));
            if (!p.followingEvent.empty()) node(s, tr("Next: %1").arg(q(p.followingEvent)), q(p.followingStart));
            s->setExpanded(true);
        }
        e->setExpanded(true);
    }
    if (!a.utcTime.empty()) {
        auto* t = top(tr("TDT / TOT — time"), tr("PID 0x0014"));
        node(t, tr("UTC time"), q(a.utcTime));
        addDescriptors(t, a.totDescriptors);
        t->setExpanded(true);
    }
    if (tree->topLevelItemCount() == 0) new QTreeWidgetItem(tree, {tr("No PSI / SI tables were found")});
    tree->resizeColumnToContents(0);
    tree->setColumnWidth(0, std::max(tree->columnWidth(0), 280));
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(tree);
    return page;
}

QString TsAnalyzerWindow::html() const {
    const TsAnalysis& a = *m_a;
    auto esc = [](const std::string& s) { return q(s).toHtmlEscaped(); };
    QString h;
    h += QStringLiteral("<!doctype html><html><head><meta charset=\"utf-8\"><title>%1</title><style>"
                        "body{font-family:system-ui,sans-serif;margin:24px;color:#1d2330;background:#fff}"
                        "@media(prefers-color-scheme:dark){body{color:#e4e7ee;background:#16181d}th{background:#262a33!important}td,th{border-color:#333!important}}"
                        "table{border-collapse:collapse;margin:8px 0 20px}td,th{border:1px solid #d8dbe2;padding:4px 10px;text-align:left}"
                        "th{background:#eef0f4}.n{text-align:right}h2{margin-top:28px}</style></head><body>")
             .arg(m_title.toHtmlEscaped());
    h += QStringLiteral("<h1>Transport stream: %1</h1><p>%2 packets of %3 bytes, bitrate %4, TSID %5</p>")
             .arg(m_title.toHtmlEscaped(), loc(a.packets)).arg(a.packetSize).arg(rate(a.bitrate)).arg(a.tsid);
    h += QStringLiteral("<h2>Services</h2><table><tr><th>Number</th><th>Name</th><th>Provider</th><th>Type</th><th>PMT</th><th>Streams</th></tr>");
    for (const auto& [n, p] : a.programs) {
        QStringList streams;
        for (const TsStream& s : p.streams) streams << QStringLiteral("%1 %2 %3").arg(pidText(s.pid), q(s.kind()).toHtmlEscaped(), q(s.language()));
        h += QStringLiteral("<tr><td class=n>%1</td><td>%2</td><td>%3</td><td>%4</td><td>%5</td><td>%6</td></tr>")
                 .arg(n).arg(esc(p.name), esc(p.provider), p.inSdt ? q(TsProgram::serviceTypeName(p.serviceType)) : QString(), pidText(p.pmtPid), streams.join("<br>"));
    }
    h += QStringLiteral("</table><h2>PIDs</h2><table><tr><th>PID</th><th>Carries</th><th>Packets</th><th>CC errors</th><th>Scrambled</th></tr>");
    for (const auto& [pid, s] : a.pids) {
        h += QStringLiteral("<tr><td>%1</td><td>%2</td><td class=n>%3</td><td class=n>%4</td><td class=n>%5</td></tr>")
                 .arg(pidText(pid), esc(s.use), loc(s.packets), loc(s.ccErrors), loc(s.scrambled));
    }
    h += QStringLiteral("</table><h2>Tables</h2><table><tr><th>Table</th><th>Sections</th><th>CRC errors</th></tr>");
    for (const auto& [id, t] : a.tables) {
        h += QStringLiteral("<tr><td>%1</td><td class=n>%2</td><td class=n>%3</td></tr>").arg(q(TsAnalysis::tableName(id)), loc(t.sections), loc(t.crcErrors));
    }
    h += QStringLiteral("</table></body></html>");
    return h;
}

} // namespace bd
