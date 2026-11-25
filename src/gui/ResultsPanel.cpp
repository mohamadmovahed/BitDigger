// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/IndexBase.h"
#include "gui/ResultsPanel.h"

#include "core/Offsets.h"

#include <QApplication>
#include <QCheckBox>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QTabWidget>
#include <QTableView>
#include <QTextStream>
#include <QVBoxLayout>

#include <algorithm>
#include <numeric>

namespace bd {

// ---- model --------------------------------------------------------------------------------------

ResultsModel::ResultsModel(std::shared_ptr<ResultSet> set, QObject* parent)
    : QAbstractTableModel(parent), m_set(std::move(set)) {
    refresh();
}

int ResultsModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    const std::uint64_t n = m_index ? m_index->size() : m_rows;
    return static_cast<int>(std::min<std::uint64_t>(n, std::numeric_limits<int>::max()));
}

int ResultsModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : ColumnCount;
}

std::uint64_t ResultsModel::hitIndex(int row) const {
    return m_index ? (*m_index)[static_cast<std::size_t>(row)] : static_cast<std::uint64_t>(row);
}

int ResultsModel::rowOfHit(std::uint64_t index) const {
    if (!m_index) {
        return index < m_rows ? static_cast<int>(index) : -1;
    }
    const auto it = std::find(m_index->begin(), m_index->end(), index);
    return it == m_index->end() ? -1 : static_cast<int>(it - m_index->begin());
}

Hit ResultsModel::hit(int row) const {
    return m_set->store->at(hitIndex(row));
}

QVariant ResultsModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() >= rowCount()) {
        return {};
    }
    if (role == Qt::TextAlignmentRole && index.column() != TextColumn && index.column() != InfoColumn) {
        return QVariant(Qt::AlignRight | Qt::AlignVCenter);
    }
    if (role != Qt::DisplayRole && role != Qt::ToolTipRole) {
        return {};
    }
    const Hit h = hit(index.row());
    switch (index.column()) {
    case OffsetColumn:
        return QStringLiteral("0x") + QString::fromStdString(formatByteBitHex(h.pos));
    case BitColumn:
        return QString::number(shownIndex(h.pos));
    case LengthColumn:
        if (m_set->type == ResultSet::Type::Strings) {
            return h.kind == HitBcd ? tr("%1 digits").arg(h.count) : tr("%1 chars").arg(h.count);
        }
        return tr("%1 bits").arg(h.bits);
    case InfoColumn:
        return m_set->info(h);
    case TextColumn:
        return m_set->text(h, role == Qt::ToolTipRole ? 2000 : 200);
    default:
        return {};
    }
}

QVariant ResultsModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return {};
    }
    switch (section) {
    case OffsetColumn:
        return tr("Offset");
    case BitColumn:
        return tr("Bit");
    case LengthColumn:
        return tr("Length");
    case InfoColumn:
        return tr("Type");
    case TextColumn:
        return m_set->type == ResultSet::Type::Strings ? tr("Text") : tr("Value");
    default:
        return {};
    }
}

void ResultsModel::refresh() {
    const std::uint64_t n = m_set->store->size();
    if (m_index || n == m_rows) {
        m_rows = n;
        return;
    }
    beginInsertRows({}, static_cast<int>(m_rows), static_cast<int>(std::min<std::uint64_t>(n, INT32_MAX) - 1));
    m_rows = n;
    endInsertRows();
}

bool ResultsModel::setFilter(const QString& text) {
    m_rows = m_set->store->size();
    beginResetModel();
    m_filter = text.trimmed();
    if (m_filter.isEmpty()) {
        m_index.reset();
        endResetModel();
        return true;
    }
    if (m_rows > kMaxIndexed) {
        m_index.reset();
        endResetModel();
        return false;
    }
    QProgressDialog progress(tr("Filtering results..."), tr("Cancel"), 0, static_cast<int>(m_rows / 1000 + 1));
    progress.setMinimumDuration(500);
    std::vector<std::uint64_t> index;
    for (std::uint64_t i = 0; i < m_rows; ++i) {
        if (i % 1000 == 0) {
            progress.setValue(static_cast<int>(i / 1000));
            if (progress.wasCanceled()) {
                break;
            }
        }
        if (m_set->text(m_set->store->at(i), 4096).contains(m_filter, Qt::CaseInsensitive)) {
            index.push_back(i);
        }
    }
    m_index = std::move(index);
    endResetModel();
    return true;
}

void ResultsModel::sort(int column, Qt::SortOrder order) {
    if (m_set->running) {
        return;
    }
    const std::uint64_t n = m_index ? m_index->size() : m_set->store->size();
    if (n > kMaxIndexed) {
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    beginResetModel();
    std::vector<std::uint64_t> index;
    if (m_index) {
        index = *m_index;
    } else {
        index.resize(static_cast<std::size_t>(n));
        std::iota(index.begin(), index.end(), std::uint64_t{0});
    }
    const ResultStore& store = *m_set->store;
    auto ordered = [&](auto key) {
        using Key = decltype(key(Hit{}));
        std::vector<std::pair<Key, std::uint64_t>> keyed;
        keyed.reserve(index.size());
        for (std::uint64_t i : index) {
            keyed.emplace_back(key(store.at(i)), i);
        }
        std::stable_sort(keyed.begin(), keyed.end(), [&](const auto& a, const auto& b) {
            return order == Qt::AscendingOrder ? a.first < b.first : b.first < a.first;
        });
        for (std::size_t k = 0; k < keyed.size(); ++k) {
            index[k] = keyed[k].second;
        }
    };
    switch (column) {
    case LengthColumn:
        ordered([](const Hit& h) { return std::pair(h.count, h.bits); });
        break;
    case InfoColumn:
        ordered([](const Hit& h) { return std::tuple(h.kind, h.count, h.flags); });
        break;
    case TextColumn:
        ordered([&](const Hit& h) { return m_set->text(h, 256); });
        break;
    default: // offset
        ordered([](const Hit& h) { return h.pos; });
        break;
    }
    m_index = std::move(index);
    endResetModel();
    QApplication::restoreOverrideCursor();
}

// ---- tab ----------------------------------------------------------------------------------------

ResultsTab::ResultsTab(std::shared_ptr<ResultSet> set, QWidget* parent) : QWidget(parent) {
    m_model = new ResultsModel(std::move(set), this);
    m_table = new QTableView(this);
    m_table->setModel(m_model);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->setDefaultSectionSize(m_table->fontMetrics().height() + 4);
    m_table->verticalHeader()->hide();
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->horizontalHeader()->setSortIndicatorShown(true);
    m_table->horizontalHeader()->setSectionsClickable(true);
    m_table->setWordWrap(false);
    m_table->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    const int cw = m_table->fontMetrics().horizontalAdvance('0');
    m_table->setColumnWidth(ResultsModel::OffsetColumn, cw * 16);
    m_table->setColumnWidth(ResultsModel::BitColumn, cw * 14);
    m_table->setColumnWidth(ResultsModel::LengthColumn, cw * 12);
    m_table->setColumnWidth(ResultsModel::InfoColumn, cw * 18);

    m_status = new QLabel(this);
    m_filter = new QLineEdit(this);
    m_filter->setPlaceholderText(tr("Filter: text contains..."));
    m_filter->setClearButtonEnabled(true);
    m_filter->setMaximumWidth(260);
    m_showInView = new QCheckBox(tr("Highlight in view"), this);
    m_showInView->setChecked(true);
    auto* exportButton = new QPushButton(tr("Export CSV..."), this);
    auto* extractButton = new QPushButton(tr("Extract Rows..."), this);
    extractButton->setToolTip(tr("Open the rows (frames) that contain a result as a new document"));

    auto* bar = new QHBoxLayout;
    bar->addWidget(m_status, 1);
    bar->addWidget(m_filter);
    bar->addWidget(m_showInView);
    bar->addWidget(extractButton);
    bar->addWidget(exportButton);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(bar);
    layout->addWidget(m_table);

    connect(m_filter, &QLineEdit::returnPressed, this, &ResultsTab::applyFilter);
    connect(m_filter, &QLineEdit::textChanged, this, [this](const QString& t) {
        if (t.isEmpty()) {
            applyFilter();
        }
    });
    connect(m_showInView, &QCheckBox::toggled, this, &ResultsTab::showInViewChanged);
    connect(exportButton, &QPushButton::clicked, this, &ResultsTab::exportCsv);
    connect(extractButton, &QPushButton::clicked, this, &ResultsTab::extractRowsRequested);
    connect(m_table->horizontalHeader(), &QHeaderView::sortIndicatorChanged, this,
            [this](int column, Qt::SortOrder order) {
                if (resultSet()->running) {
                    m_status->setText(tr("Wait for the search to finish before sorting."));
                    return;
                }
                if (static_cast<std::uint64_t>(m_model->rowCount()) > ResultsModel::kMaxIndexed) {
                    QMessageBox::information(this, tr("Sort"),
                                             tr("Too many results to sort (limit %L1). Filter them first.")
                                                 .arg(ResultsModel::kMaxIndexed));
                    return;
                }
                m_model->sort(column, order);
            });
    connect(m_table->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this](const QModelIndex& current) {
                if (current.isValid()) {
                    const Hit h = m_model->hit(current.row());
                    emit hitActivated(h.pos, h.bits);
                }
            });
    refresh();
}

bool ResultsTab::showInView() const {
    return m_showInView->isChecked();
}

void ResultsTab::refresh() {
    m_model->refresh();
    const ResultSet& set = *resultSet();
    const QLocale loc;
    QString text = tr("%1 results").arg(loc.toString(static_cast<qulonglong>(set.store->size())));
    if (m_model->hasIndex()) {
        text = tr("%1 of %2").arg(loc.toString(m_model->rowCount()), text);
    }
    if (set.running) {
        text += tr(" — searching %1%").arg(qRound(set.control.fraction() * 100));
    } else if (set.result.cancelled) {
        text += tr(" — cancelled");
    } else if (set.result.limitReached) {
        text += tr(" — stopped at the result limit");
    } else if (!set.result.error.empty()) {
        text += tr(" — error: %1").arg(QString::fromStdString(set.result.error));
    } else {
        text += tr(" — done in %1 s").arg(set.seconds, 0, 'f', 1);
    }
    m_status->setText(text);
    m_status->setToolTip(set.description);
}

void ResultsTab::selectHit(std::uint64_t index) {
    const int row = m_model->rowOfHit(index);
    if (row >= 0) {
        const QSignalBlocker block(m_table->selectionModel());
        m_table->selectRow(row);
        m_table->scrollTo(m_model->index(row, 0));
    }
}

void ResultsTab::applyFilter() {
    if (resultSet()->running && !m_filter->text().isEmpty()) {
        m_status->setText(tr("Wait for the search to finish before filtering."));
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool ok = m_model->setFilter(m_filter->text());
    QApplication::restoreOverrideCursor();
    if (!ok) {
        QMessageBox::information(this, tr("Filter"),
                                 tr("Too many results to filter (limit %L1). Narrow the search instead.")
                                     .arg(ResultsModel::kMaxIndexed));
    }
    refresh();
}

void ResultsTab::exportCsv() {
    const QString path = QFileDialog::getSaveFileName(this, tr("Export Results"), resultSet()->title + ".csv",
                                                      tr("CSV files (*.csv)"));
    if (path.isEmpty()) {
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        QMessageBox::warning(this, tr("Export"), file.errorString());
        return;
    }
    QTextStream out(&file);
    out << "bit_offset,byte_offset_hex,bit_in_byte,length_bits,count,type,text\n";
    const int rows = m_model->rowCount();
    QProgressDialog progress(tr("Exporting..."), tr("Cancel"), 0, rows / 1000 + 1, this);
    progress.setMinimumDuration(500);
    for (int r = 0; r < rows; ++r) {
        if (r % 1000 == 0) {
            progress.setValue(r / 1000);
            if (progress.wasCanceled()) {
                break;
            }
        }
        const Hit h = m_model->hit(r);
        QString text = resultSet()->text(h, 100000);
        text.replace('"', QStringLiteral("\"\""));
        out << h.pos << ",0x" << QString::number(h.pos >> 3, 16).toUpper() << ',' << (h.pos & 7) << ',' << h.bits
            << ',' << h.count << ',' << resultSet()->info(h) << ",\"" << text << "\"\n";
    }
}

// ---- panel --------------------------------------------------------------------------------------

ResultsPanel::ResultsPanel(QWidget* parent) : QWidget(parent) {
    m_tabs = new QTabWidget(this);
    m_tabs->setTabsClosable(true);
    m_tabs->setDocumentMode(true);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_tabs);
    auto* empty = new QLabel(tr("No searches yet. Use Search → Find Strings (Ctrl+Shift+F) or Find Pattern (Ctrl+F)."),
                             this);
    empty->setAlignment(Qt::AlignCenter);
    empty->setObjectName("emptyLabel");
    layout->addWidget(empty);
    m_tabs->hide();

    connect(m_tabs, &QTabWidget::currentChanged, this, &ResultsPanel::marksChanged);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, [this, empty](int i) {
        auto* tab = qobject_cast<ResultsTab*>(m_tabs->widget(i));
        if (tab && tab->resultSet()->running) {
            emit cancelRequested(tab->resultSet());
        }
        m_tabs->removeTab(i);
        delete tab;
        if (m_tabs->count() == 0) {
            m_tabs->hide();
            empty->show();
        }
        emit marksChanged();
    });
}

ResultsTab* ResultsPanel::addResultSet(std::shared_ptr<ResultSet> set) {
    auto* tab = new ResultsTab(set, this);
    const int i = m_tabs->addTab(tab, set->title);
    m_tabs->setTabToolTip(i, set->description);
    m_tabs->setCurrentIndex(i);
    m_tabs->show();
    if (auto* empty = findChild<QLabel*>("emptyLabel")) {
        empty->hide();
    }
    connect(tab, &ResultsTab::hitActivated, this, &ResultsPanel::hitActivated);
    connect(tab, &ResultsTab::showInViewChanged, this, &ResultsPanel::marksChanged);
    connect(tab, &ResultsTab::extractRowsRequested, this, [this, set] { emit extractRowsRequested(set); });
    return tab;
}

std::vector<std::shared_ptr<ResultSet>> ResultsPanel::resultSets() const {
    std::vector<std::shared_ptr<ResultSet>> sets;
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto* tab = qobject_cast<ResultsTab*>(m_tabs->widget(i))) {
            sets.push_back(tab->resultSet());
        }
    }
    return sets;
}

ResultsTab* ResultsPanel::currentTab() const {
    return qobject_cast<ResultsTab*>(m_tabs->currentWidget());
}

void ResultsPanel::refreshRunning() {
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto* tab = qobject_cast<ResultsTab*>(m_tabs->widget(i))) {
            tab->refresh();
        }
    }
}

void ResultsPanel::provideMarks(BitPos from, BitPos to, std::vector<BitView::Mark>& out, const BitSource* base) const {
    const ResultsTab* tab = currentTab();
    if (!tab || !tab->showInView() || (base && tab->resultSet()->base.get() != base)) {
        return;
    }
    const ResultSet& set = *tab->resultSet();
    const ResultStore& store = *set.store;
    const std::uint32_t reach = store.maxBits();
    std::uint64_t i = store.lowerBound(from > reach ? from - reach : 0);
    const std::uint64_t n = store.size();
    for (int count = 0; i < n && count < 20000; ++i, ++count) {
        const Hit h = store.at(i);
        if (h.pos >= to) {
            break;
        }
        if (h.pos + h.bits > from) {
            out.push_back({h.pos, h.bits, set.color, true});
        }
    }
}

std::optional<Hit> ResultsPanel::neighbour(BitPos cursor, int direction, const BitSource* base) {
    ResultsTab* tab = currentTab();
    if (!tab || (base && tab->resultSet()->base.get() != base)) {
        return std::nullopt;
    }
    const ResultStore& store = *tab->resultSet()->store;
    const std::uint64_t n = store.size();
    if (n == 0) {
        return std::nullopt;
    }
    std::uint64_t i = 0;
    if (direction > 0) {
        i = store.lowerBound(cursor + 1);
        if (i >= n) {
            i = 0; // wrap
        }
    } else {
        i = store.lowerBound(cursor);
        i = i == 0 ? n - 1 : i - 1;
    }
    tab->selectHit(i);
    return store.at(i);
}

} // namespace bd
