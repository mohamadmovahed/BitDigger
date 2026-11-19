// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"
#include "core/RowLayout.h"
#include "core/Template.h"

#include <QWidget>

#include <memory>
#include <unordered_map>

class QLabel;
class QPlainTextEdit;
class QTableView;

namespace bd {

class TemplateModel;

/// Structure template editor and a table that decodes every row with it (see core/Template.h).
class TemplatePanel : public QWidget {
    Q_OBJECT
public:
    explicit TemplatePanel(QWidget* parent = nullptr);
    ~TemplatePanel() override;

    void setData(std::shared_ptr<const BitSource> source, const RowGeometry& rows);
    /// Scrolls the table to the row containing `pos`.
    void showRowOf(BitPos pos);
    QString templateText() const;
    void setTemplateText(const QString& text);
    /// Parses and applies the template; returns false (and shows the error) if it does not parse.
    bool apply();

signals:
    void selectBits(bd::BitPos start, std::uint64_t bits);
    /// Fields at the same position in every decoded row: name, offset, length.
    void addFields(const QList<std::tuple<QString, quint64, quint64>>& fields);

private:
    void loadExample(int index);
    void openFile();
    void saveFile();
    void requestFields();

    QPlainTextEdit* m_editor;
    QTableView* m_table;
    QLabel* m_status;
    TemplateModel* m_model;
    std::shared_ptr<const BitSource> m_source;
    RowGeometry m_rows;
};

} // namespace bd
