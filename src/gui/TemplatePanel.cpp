// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/IndexBase.h"
#include "gui/TemplatePanel.h"

#include <QAbstractTableModel>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QSplitter>
#include <QTableView>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <map>

namespace bd {

namespace {
struct Example {
    const char* name;
    const char* text;
};
const Example kExamples[] = {
    {"CCSDS TM transfer frame",
     "# CCSDS TM transfer frame (rows start after the sync marker)\n"
     "u2      version == 0\nu10     scid\nu3      vcid\nbool    ocf\nu8      mc_count\nu8      vc_count\n"
     "bool    sec_header\nbool    sync\nbool    packet_order\nu2      segment_id\nu11     first_header { 2047: none, 2046: idle }\n"
     "if (ocf) { bytes(remaining / 8 - 4) data  hex(32) clcw } else { bytes(remaining / 8) data }\n"},
    {"CCSDS space packet",
     "u3      version == 0\nbool    type { 0: TM, 1: TC }\nbool    sec_header\nu11     apid { 2047: idle }\n"
     "u2      seq_flags { 0: continuation, 1: first, 2: last, 3: unsegmented }\nu14     seq_count\nu16     length\n"
     "bytes(length + 1) data\n"},
    {"IPv4 header",
     "u4      version == 4\nu4      ihl\nu6      dscp\nu2      ecn\nu16     total_length\nhex(16) id\nbool    reserved == 0\n"
     "bool    dont_fragment\nbool    more_fragments\nu13     fragment_offset\nu8      ttl\n"
     "u8      protocol { 1: ICMP, 6: TCP, 17: UDP, 58: ICMPv6 }\nhex(16) checksum\nu8 src_a  u8 src_b  u8 src_c  u8 src_d\n"
     "u8 dst_a  u8 dst_b  u8 dst_c  u8 dst_d\nif (ihl > 5) { bytes((ihl - 5) * 4) options }\n"
     "if (protocol == 17) { u16 src_port  u16 dst_port  u16 udp_length  hex(16) udp_checksum }\n"
     "if (protocol == 6) { u16 src_port  u16 dst_port  u32 seq  u32 ack }\n"},
    {"MPEG-TS packet header",
     "hex(8)  sync == 0x47\nbool    tei\nbool    pusi\nbool    priority\nhex(13) pid { 0: PAT, 1: CAT, 8191: null }\n"
     "u2      scrambling\nu2      adaptation { 1: payload, 2: adaptation, 3: both }\nu4      continuity\n"
     "if (adaptation >= 2) { u8 af_length  bytes(af_length) adaptation_field }\nbytes(remaining / 8) payload\n"},
    {"Example with TBCD and repeats",
     "u8      count\nrepeat (count) {\n    u4   kind\n    u12  value\n}\ntbcd(10) number\nascii(8) name\n"},
};

} // namespace

class TemplateModel : public QAbstractTableModel {
public:
    explicit TemplateModel(QObject* parent) : QAbstractTableModel(parent) {}

    void reset(std::shared_ptr<const BitSource> source, const RowGeometry& rows, std::shared_ptr<StructureTemplate> t) {
        beginResetModel();
        m_source = std::move(source);
        m_rows = rows;
        m_template = std::move(t);
        m_cache.clear();
        m_columns.clear();
        m_columnIndex.clear();
        if (m_source && m_template && !m_template->empty()) {
            // Columns: the field names of the first rows, in order of appearance.
            const std::uint64_t sample = std::min<std::uint64_t>(rowCountTotal(), 300);
            for (std::uint64_t r = 0; r < sample; ++r) {
                for (const TemplateField& f : decoded(r)) {
                    if (!m_columnIndex.count(f.name)) {
                        m_columnIndex[f.name] = static_cast<int>(m_columns.size());
                        m_columns.push_back(f.name);
                    }
                }
            }
        }
        endResetModel();
    }
    std::uint64_t rowCountTotal() const {
        if (!m_source || !m_template || m_template->empty()) return 0;
        std::uint64_t n = m_rows.rowCount();
        while (n > 0 && m_rows.bitsInRow(n - 1) < m_rows.rowBits) --n; // complete rows only
        return n;
    }
    const std::vector<TemplateField>& decoded(std::uint64_t row) const {
        auto it = m_cache.find(row);
        if (it != m_cache.end()) return it->second;
        if (m_cache.size() > 4096) m_cache.clear();
        const BitPos start = m_rows.rowStart(row);
        const BitSource& src = *m_source;
        auto fields = m_template->decode(m_rows.rowBits, [&](std::uint64_t off, unsigned n) {
            return n == 0 ? std::uint64_t{0} : readBits(src, start + off, n);
        });
        return m_cache.emplace(row, std::move(fields)).first->second;
    }
    const TemplateField* field(const QModelIndex& index) const {
        if (!index.isValid() || index.column() == 0) return nullptr;
        const std::string& name = m_columns[static_cast<std::size_t>(index.column() - 1)];
        for (const TemplateField& f : decoded(static_cast<std::uint64_t>(index.row()))) {
            if (f.name == name) return &f;
        }
        return nullptr;
    }
    BitPos rowStart(int row) const { return m_rows.rowStart(static_cast<std::uint64_t>(row)); }
    const std::vector<std::string>& columns() const { return m_columns; }

    int rowCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : static_cast<int>(std::min<std::uint64_t>(rowCountTotal(), 100'000'000));
    }
    int columnCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() || m_columns.empty() ? 0 : static_cast<int>(m_columns.size()) + 1;
    }
    QVariant headerData(int section, Qt::Orientation o, int role) const override {
        if (o != Qt::Horizontal || role != Qt::DisplayRole) return {};
        return section == 0 ? tr("Row") : QString::fromStdString(m_columns[static_cast<std::size_t>(section - 1)]);
    }
    QVariant data(const QModelIndex& index, int role) const override {
        if (!index.isValid()) return {};
        if (index.column() == 0) {
            if (role == Qt::DisplayRole) return static_cast<qulonglong>(shownIndex(static_cast<std::uint64_t>(index.row())));
            if (role == Qt::TextAlignmentRole) return int(Qt::AlignRight | Qt::AlignVCenter);
            return {};
        }
        const TemplateField* f = field(index);
        if (!f) return {};
        switch (role) {
        case Qt::DisplayRole: return QString::fromStdString(f->value);
        case Qt::ForegroundRole: return f->problem ? QVariant(QColor(0xc0, 0x39, 0x2b)) : QVariant();
        case Qt::ToolTipRole:
            return tr("%1: bits %2-%3 of the row (%4 bits)\n%5")
                .arg(QString::fromStdString(f->name))
                .arg(shownIndex(f->offset))
                .arg(shownIndex(f->offset + f->length) - 1)
                .arg(f->length)
                .arg(QString::fromStdString(f->value));
        default: return {};
        }
    }

private:
    std::shared_ptr<const BitSource> m_source;
    RowGeometry m_rows;
    std::shared_ptr<StructureTemplate> m_template;
    mutable std::unordered_map<std::uint64_t, std::vector<TemplateField>> m_cache;
    std::vector<std::string> m_columns;
    std::map<std::string, int> m_columnIndex;
};

TemplatePanel::TemplatePanel(QWidget* parent) : QWidget(parent) {
    m_editor = new QPlainTextEdit(this);
    m_editor->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_editor->setPlaceholderText(tr("u8 type\nu16 length\nbytes(length) data\n\nTypes: uN sN le16 le32 bool bits(n) hex(n) bytes(n) "
                                    "ascii(n) bcd(n) tbcd(n) skip(n) align(n) if (...) {...} repeat (n) {...}"));
    m_editor->setPlainText(QSettings().value("template/text").toString());
    m_editor->setLineWrapMode(QPlainTextEdit::NoWrap);

    auto* applyButton = new QPushButton(tr("Apply"), this);
    applyButton->setToolTip(tr("Decode every row with the template  (Ctrl+Enter)"));
    auto* examples = new QToolButton(this);
    examples->setText(tr("Examples"));
    examples->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(examples);
    for (int i = 0; i < static_cast<int>(std::size(kExamples)); ++i) {
        menu->addAction(QString::fromLatin1(kExamples[i].name), this, [this, i] { loadExample(i); });
    }
    examples->setMenu(menu);
    auto* open = new QPushButton(tr("Open..."), this);
    auto* save = new QPushButton(tr("Save..."), this);
    auto* fields = new QPushButton(tr("Add as Fields"), this);
    fields->setToolTip(tr("Define a document field for every template field that has the same position in all rows"));

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_model = new TemplateModel(this);
    m_table = new QTableView(this);
    m_table->setModel(m_model);
    m_table->setSelectionBehavior(QAbstractItemView::SelectItems);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->verticalHeader()->hide();
    m_table->verticalHeader()->setDefaultSectionSize(m_table->fontMetrics().height() + 4);
    m_table->horizontalHeader()->setDefaultSectionSize(110);

    auto* left = new QWidget(this);
    auto* lv = new QVBoxLayout(left);
    lv->setContentsMargins(0, 0, 0, 0);
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(applyButton);
    buttons->addWidget(examples);
    buttons->addWidget(open);
    buttons->addWidget(save);
    buttons->addStretch();
    lv->addLayout(buttons);
    lv->addWidget(m_editor, 1);
    lv->addWidget(m_status);
    auto* right = new QWidget(this);
    auto* rv = new QVBoxLayout(right);
    rv->setContentsMargins(0, 0, 0, 0);
    auto* rb = new QHBoxLayout;
    rb->addWidget(new QLabel(tr("Decoded rows (click a value to select its bits):"), right), 1);
    rb->addWidget(fields);
    rv->addLayout(rb);
    rv->addWidget(m_table, 1);
    auto* split = new QSplitter(Qt::Horizontal, this);
    split->addWidget(left);
    split->addWidget(right);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 3);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->addWidget(split);

    connect(applyButton, &QPushButton::clicked, this, &TemplatePanel::apply);
    connect(new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), m_editor), &QShortcut::activated, this, &TemplatePanel::apply);
    connect(open, &QPushButton::clicked, this, &TemplatePanel::openFile);
    connect(save, &QPushButton::clicked, this, &TemplatePanel::saveFile);
    connect(fields, &QPushButton::clicked, this, &TemplatePanel::requestFields);
    connect(m_table, &QTableView::clicked, this, [this](const QModelIndex& index) {
        if (const TemplateField* f = m_model->field(index); f && f->length > 0) {
            emit selectBits(m_model->rowStart(index.row()) + f->offset, f->length);
        }
    });
}

TemplatePanel::~TemplatePanel() = default;

void TemplatePanel::setData(std::shared_ptr<const BitSource> source, const RowGeometry& rows) {
    const bool same = source == m_source && rows.rowBits == m_rows.rowBits && rows.shift == m_rows.shift &&
                      rows.totalBits == m_rows.totalBits;
    m_source = std::move(source);
    m_rows = rows;
    if (!same) {
        if (m_editor->toPlainText().trimmed().isEmpty()) {
            m_model->reset(nullptr, m_rows, nullptr);
        } else {
            apply();
        }
    }
}

void TemplatePanel::showRowOf(BitPos pos) {
    if (m_model->rowCount() == 0 || m_rows.rowBits == 0) return;
    const auto row = static_cast<int>(std::min<std::uint64_t>(m_rows.rowOf(pos), static_cast<std::uint64_t>(m_model->rowCount() - 1)));
    const QModelIndex current = m_table->currentIndex();
    if (current.isValid() && current.row() == row) return;
    const QModelIndex index = m_model->index(row, std::max(0, current.column()));
    m_table->scrollTo(index);
    m_table->selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect);
}

QString TemplatePanel::templateText() const {
    return m_editor->toPlainText();
}

void TemplatePanel::setTemplateText(const QString& text) {
    m_editor->setPlainText(text);
}

bool TemplatePanel::apply() {
    const QString text = m_editor->toPlainText();
    QSettings().setValue("template/text", text);
    auto t = std::make_shared<StructureTemplate>();
    std::string error;
    if (!t->parse(text.toStdString(), &error)) {
        m_status->setText(QStringLiteral("<span style='color:#c0392b'>%1</span>").arg(QString::fromStdString(error).toHtmlEscaped()));
        return false;
    }
    if (!m_source || m_source->bitSize() == 0) {
        m_status->setText(tr("Open a file first."));
        return true;
    }
    m_model->reset(m_source, m_rows, t);
    m_table->resizeColumnsToContents();
    for (int c = 0; c < m_model->columnCount(); ++c) {
        m_table->setColumnWidth(c, std::min(m_table->columnWidth(c), 260));
    }
    m_status->setText(tr("%L1 rows of %2 bits, %3 fields.").arg(m_model->rowCountTotal()).arg(m_rows.rowBits).arg(m_model->columns().size()));
    return true;
}

void TemplatePanel::loadExample(int index) {
    m_editor->setPlainText(QString::fromLatin1(kExamples[index].text));
    apply();
}

void TemplatePanel::openFile() {
    const QString path = QFileDialog::getOpenFileName(this, tr("Open Template"), QSettings().value("template/folder").toString(),
                                                      tr("BitDigger templates (*.bdt);;All files (*)"));
    if (path.isEmpty()) return;
    QFile f(path);
    if (f.open(QIODevice::ReadOnly)) {
        QSettings().setValue("template/folder", QFileInfo(path).absolutePath());
        m_editor->setPlainText(QString::fromUtf8(f.readAll()));
        apply();
    }
}

void TemplatePanel::saveFile() {
    QString path = QFileDialog::getSaveFileName(this, tr("Save Template"), QSettings().value("template/folder").toString(),
                                                tr("BitDigger templates (*.bdt)"));
    if (path.isEmpty()) return;
    if (!path.endsWith(QStringLiteral(".bdt"))) path += QStringLiteral(".bdt");
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QSettings().setValue("template/folder", QFileInfo(path).absolutePath());
        f.write(m_editor->toPlainText().toUtf8());
    }
}

void TemplatePanel::requestFields() {
    if (m_model->rowCount() == 0 && !apply()) return;
    // Fields whose position and length are the same in every sampled row.
    const std::uint64_t sample = std::min<std::uint64_t>(m_model->rowCountTotal(), 200);
    std::map<std::string, std::pair<std::uint64_t, std::uint64_t>> pos;
    std::map<std::string, bool> varies;
    for (std::uint64_t r = 0; r < sample; ++r) {
        for (const TemplateField& f : m_model->decoded(r)) {
            if (f.length == 0) continue;
            const auto it = pos.find(f.name);
            if (it == pos.end()) pos[f.name] = {f.offset, f.length};
            else if (it->second != std::make_pair(f.offset, f.length)) varies[f.name] = true;
        }
    }
    QList<std::tuple<QString, quint64, quint64>> out;
    for (const std::string& name : m_model->columns()) {
        if (pos.count(name) && !varies[name]) {
            out.append({QString::fromStdString(name), pos[name].first, pos[name].second});
        }
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return std::get<1>(a) < std::get<1>(b); });
    if (out.isEmpty()) {
        m_status->setText(tr("No field has a fixed position in every row."));
        return;
    }
    emit addFields(out);
    m_status->setText(tr("Added %n field(s).", nullptr, static_cast<int>(out.size())));
}

} // namespace bd
