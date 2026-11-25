// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "gui/BitView.h"
#include "gui/ResultSet.h"

#include <QAbstractTableModel>
#include <QWidget>

#include <optional>

class QCheckBox;
class QLabel;
class QLineEdit;
class QTabWidget;
class QTableView;

namespace bd {

/// Virtual table over a ResultSet. Rows are read from the store on demand, so millions of hits are fine.
/// An optional index (filter / sort) maps rows to hits.
class ResultsModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { OffsetColumn, BitColumn, LengthColumn, InfoColumn, TextColumn, ColumnCount };

    explicit ResultsModel(std::shared_ptr<ResultSet> set, QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    void sort(int column, Qt::SortOrder order) override;

    /// Picks up hits added by a running job.
    void refresh();
    /// Shows only hits whose text contains `text` (case-insensitive); empty clears the filter.
    /// Returns false when the result set is too large to filter.
    bool setFilter(const QString& text);

    std::uint64_t hitIndex(int row) const;
    /// Row showing hit `index`, or -1 when hidden by the filter.
    int rowOfHit(std::uint64_t index) const;
    Hit hit(int row) const;
    const std::shared_ptr<ResultSet>& resultSet() const { return m_set; }
    bool hasIndex() const { return m_index.has_value(); }

    static constexpr std::uint64_t kMaxIndexed = 2'000'000;

private:
    std::shared_ptr<ResultSet> m_set;
    std::uint64_t m_rows = 0;
    std::optional<std::vector<std::uint64_t>> m_index;
    QString m_filter;
};

/// One tab: a result table with filter, "show in view" and export.
class ResultsTab : public QWidget {
    Q_OBJECT
public:
    explicit ResultsTab(std::shared_ptr<ResultSet> set, QWidget* parent = nullptr);

    ResultsModel* model() const { return m_model; }
    const std::shared_ptr<ResultSet>& resultSet() const { return m_model->resultSet(); }
    bool showInView() const;
    void refresh();
    void selectHit(std::uint64_t index);

signals:
    void hitActivated(bd::BitPos pos, std::uint64_t bits);
    void showInViewChanged();
    void extractRowsRequested();

private:
    void exportCsv();
    void applyFilter();

    ResultsModel* m_model;
    QTableView* m_table;
    QLabel* m_status;
    QLineEdit* m_filter;
    QCheckBox* m_showInView;
};

class ResultsPanel : public QWidget {
    Q_OBJECT
public:
    explicit ResultsPanel(QWidget* parent = nullptr);

    ResultsTab* addResultSet(std::shared_ptr<ResultSet> set);
    ResultsTab* currentTab() const;
    /// Every result set, in tab order.
    std::vector<std::shared_ptr<ResultSet>> resultSets() const;
    void refreshRunning();

    /// Search hits of the current tab in [from, to), for the view.
    /// With `base`, only results of that document are returned.
    void provideMarks(BitPos from, BitPos to, std::vector<BitView::Mark>& out, const BitSource* base = nullptr) const;
    /// Next (direction > 0) or previous hit of the current tab relative to `cursor`.
    std::optional<Hit> neighbour(BitPos cursor, int direction, const BitSource* base = nullptr);

signals:
    void hitActivated(bd::BitPos pos, std::uint64_t bits);
    void marksChanged();
    void cancelRequested(const std::shared_ptr<bd::ResultSet>& set);
    void extractRowsRequested(const std::shared_ptr<bd::ResultSet>& set);

private:
    QTabWidget* m_tabs;
};

} // namespace bd
