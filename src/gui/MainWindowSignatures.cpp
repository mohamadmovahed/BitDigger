// SPDX-License-Identifier: GPL-3.0-or-later
// Fields > Recognise Format / Save Layout as Format Signature / Manage Format Signatures: what BitDigger learns
// about formats, reused on new data.

#include "gui/MainWindow.h"

#include "agent/Knowledge.h"
#include "core/Signatures.h"
#include "gui/BitView.h"
#include "gui/FieldPanel.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTableWidget>
#include <QTextBrowser>
#include <QVBoxLayout>

namespace bd {

namespace {
QString qs(const std::string& s) {
    return QString::fromStdString(s);
}

QString syncText(const std::string& bits) {
    if (bits.empty()) return QObject::tr("none");
    if (bits.size() % 4) return qs(bits);
    QString hex = QStringLiteral("0x");
    for (std::size_t i = 0; i < bits.size(); i += 4) {
        int v = 0;
        for (int k = 0; k < 4; ++k) v = v * 2 + (bits[i + static_cast<std::size_t>(k)] == '1');
        hex += QString::number(v, 16).toUpper();
    }
    return hex;
}

/// Description, frame layout, fields and notes of a signature as HTML.
QString detailsHtml(const FormatSignature& s, const QString& evidence = {}) {
    QString h = QStringLiteral("<b>%1</b> <span style='color:gray'>(%2%3)</span>")
                    .arg(qs(s.name).toHtmlEscaped(), qs(s.source).toHtmlEscaped(), s.created.empty() ? QString() : QStringLiteral(", ") + qs(s.created));
    if (!s.description.empty()) h += QStringLiteral("<p>%1</p>").arg(qs(s.description).toHtmlEscaped());
    if (!evidence.isEmpty()) h += QStringLiteral("<p><i>Evidence:</i> %1</p>").arg(evidence.toHtmlEscaped());
    h += QStringLiteral("<p>%1; sync %2</p>")
             .arg(s.period ? QObject::tr("Frames of %1 bits").arg(s.period) : QObject::tr("No fixed frame length"), syncText(s.sync));
    if (!s.transform.empty()) h += QObject::tr("<p>First undo: %1</p>").arg(qs(s.transform).toHtmlEscaped());
    if (!s.fields.empty()) {
        h += QStringLiteral("<p>Fields:</p><ul>");
        for (const auto& f : s.fields)
            h += QStringLiteral("<li>%1: bits %2-%3%4</li>")
                     .arg(qs(f.name).toHtmlEscaped())
                     .arg(f.offset)
                     .arg(f.offset + f.length - 1)
                     .arg(f.note.empty() ? QString() : QStringLiteral(" - ") + qs(f.note).toHtmlEscaped());
        h += QStringLiteral("</ul>");
    }
    for (const auto& n : s.notes) h += QStringLiteral("<p>&bull; %1</p>").arg(qs(n).toHtmlEscaped());
    if (!s.recipe.empty()) h += QObject::tr("<p>Has a recipe: the tool steps that decode it.</p>");
    return h;
}

FieldType fieldTypeFromName(const std::string& name) {
    for (FieldType t : kAllFieldTypes)
        if (fieldTypeName(t) == name) return t;
    return FieldType::Unsigned;
}
} // namespace

void MainWindow::recogniseFormat() {
    if (!m_source || m_source->bitSize() == 0) return;
    if (jobRunning()) {
        statusBar()->showMessage(tr("Another task is running; cancel it first"), 3000);
        return;
    }
    BitPos begin = 0, end = m_source->bitSize();
    const auto selected = selectedRanges();
    std::uint64_t selectedBits = 0;
    for (const auto& r : selected) selectedBits += r.length;
    if (m_view->hasUserSelection() && selectedBits > 4096 && !selected.empty()) {
        begin = selected.front().start;
        end = selected.back().start + selected.back().length;
    }
    QString loadError;
    auto library = std::make_shared<std::vector<FormatSignature>>(agent::SignatureLibrary::load(&loadError).all());
    auto found = std::make_shared<std::vector<SignatureMatch>>();
    auto control = std::make_shared<JobControl>();
    auto task = std::make_shared<Task>();
    task->label = tr("Recognising the format");
    task->control = control.get();
    task->owner = control;
    task->work = [source = m_source, begin, end, library, found, control] {
        *found = matchSignatures(*source, begin, end, *library, *control);
        JobResult r;
        r.cancelled = control->cancelled();
        return r;
    };
    task->done = [this, library, found, loadError](const JobResult& r, double) {
        if (r.cancelled) return;
        if (found->empty()) {
            QMessageBox::information(this, tr("Recognise Format"),
                                     tr("None of the %1 known formats matches.%2\n\nWhen you have worked out this format, Fields > Save "
                                        "Layout as Format Signature remembers it, so it is recognised next time.")
                                         .arg(library->size())
                                         .arg(loadError.isEmpty() ? QString() : tr("\n(Your saved signatures could not be read: %1)").arg(loadError)));
            return;
        }
        QDialog d(this);
        d.setWindowTitle(tr("Recognise Format"));
        auto* table = new QTableWidget(static_cast<int>(found->size()), 3, &d);
        table->setObjectName("matches");
        table->setHorizontalHeaderLabels({tr("Format"), tr("Match"), tr("Source")});
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->verticalHeader()->hide();
        for (int i = 0; i < table->rowCount(); ++i) {
            const auto& m = (*found)[static_cast<std::size_t>(i)];
            const auto& s = (*library)[m.index];
            table->setItem(i, 0, new QTableWidgetItem(qs(s.name)));
            table->setItem(i, 1, new QTableWidgetItem(QStringLiteral("%1 %").arg(qRound(m.score * 100))));
            table->setItem(i, 2, new QTableWidgetItem(qs(s.source)));
        }
        table->resizeColumnsToContents();
        table->horizontalHeader()->setStretchLastSection(true);
        auto* details = new QTextBrowser(&d);
        connect(table, &QTableWidget::currentCellChanged, &d, [=](int row) {
            if (row < 0) return;
            const auto& m = (*found)[static_cast<std::size_t>(row)];
            details->setHtml(detailsHtml((*library)[m.index], qs(m.evidence)));
        });
        table->selectRow(0);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &d);
        auto* apply = buttons->addButton(tr("Apply"), QDialogButtonBox::AcceptRole);
        apply->setObjectName("apply");
        apply->setToolTip(tr("Lay the data out in the format's frames and add its fields"));
        connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
        auto* layout = new QVBoxLayout(&d);
        auto* split = new QSplitter(Qt::Vertical, &d);
        split->addWidget(table);
        split->addWidget(details);
        layout->addWidget(split);
        layout->addWidget(buttons);
        d.resize(720, 520);
        if (d.exec() != QDialog::Accepted) return;
        const auto& m = (*found)[static_cast<std::size_t>(std::max(0, table->currentRow()))];
        const FormatSignature& s = (*library)[m.index];
        if (s.period) {
            m_rowSpin->setValue(static_cast<int>(s.period));
            m_shiftSpin->setValue(static_cast<int>(std::min<std::uint64_t>(m.shift, static_cast<std::uint64_t>(m_shiftSpin->maximum()))));
        }
        if (!s.fields.empty()) {
            std::vector<Field> fields = m_fieldPanel->fields();
            for (const auto& f : s.fields) {
                Field x;
                x.name = qs(f.name);
                x.offset = f.offset;
                x.length = f.length;
                x.type = fieldTypeFromName(f.type);
                x.note = qs(f.note);
                const auto same = std::find_if(fields.begin(), fields.end(), [&](const Field& y) { return y.name == x.name; });
                if (same != fields.end()) {
                    x.color = same->color;
                    *same = x;
                } else {
                    x.color = m_fieldPanel->nextColor();
                    fields.push_back(x);
                    m_fieldPanel->setFields(fields);
                    fields = m_fieldPanel->fields();
                }
            }
            m_fieldPanel->setFields(fields);
        }
        statusBar()->showMessage(tr("Laid out as %1").arg(qs(s.name)), 5000);
    };
    runTask(task);
}

void MainWindow::saveFormatSignature() {
    if (!m_source || m_source->bitSize() == 0 || m_current < 0) return;
    const RowGeometry g = m_view->geometry();
    if (g.rowBits < 8) {
        QMessageBox::information(this, tr("Save Format Signature"), tr("Set the columns to the frame length first (Fields > Find Frame "
                                                                      "Structure helps), and name the fields you know."));
        return;
    }
    QDialog d(this);
    d.setWindowTitle(tr("Save Layout as Format Signature"));
    auto* name = new QLineEdit(&d);
    name->setObjectName("name");
    auto* description = new QLineEdit(&d);
    description->setObjectName("description");
    auto* transform = new QLineEdit(&d);
    transform->setObjectName("transform");
    transform->setPlaceholderText(tr("e.g. CCSDS descrambling, bit order reversed (optional)"));
    auto* notes = new QPlainTextEdit(&d);
    notes->setObjectName("notes");
    notes->setPlaceholderText(tr("What to know next time, one note per line"));
    notes->setMaximumHeight(100);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &d);
    connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    connect(name, &QLineEdit::textChanged, &d, [&] { buttons->button(QDialogButtonBox::Save)->setEnabled(!name->text().trimmed().isEmpty()); });
    buttons->button(QDialogButtonBox::Save)->setEnabled(false);
    auto* form = new QFormLayout;
    form->addRow(tr("Name:"), name);
    form->addRow(tr("Description:"), description);
    form->addRow(tr("Undo first:"), transform);
    form->addRow(tr("Notes:"), notes);
    auto* layout = new QVBoxLayout(&d);
    layout->addWidget(new QLabel(tr("Remembers this format as it is laid out now: frames of %1 bits from bit %2, the bit columns that "
                                    "are constant / counters / random, the %3 fields and how this tab was made. Fields > Recognise "
                                    "Format (and AI agents) will recognise it in other files.")
                                     .arg(g.rowBits)
                                     .arg(g.shift)
                                     .arg(m_fieldPanel->fields().size()),
                                 &d));
    layout->itemAt(0)->widget()->setProperty("wordWrap", true);
    layout->addLayout(form);
    layout->addWidget(buttons);
    d.resize(560, 320);
    if (d.exec() != QDialog::Accepted) return;
    std::vector<SignatureField> fields;
    for (const Field& f : m_fieldPanel->fields())
        fields.push_back({f.name.toStdString(), f.offset, f.length, std::string(fieldTypeName(f.type)), f.note.toStdString()});
    JobControl c;
    FormatSignature s = signatureFromLayout(*m_source, 0, m_source->bitSize(), g.rowBits, g.shift, fields, c);
    s.name = name->text().trimmed().toStdString();
    s.description = description->text().trimmed().toStdString();
    s.transform = transform->text().trimmed().toStdString();
    for (const QString& line : notes->toPlainText().split(QLatin1Char('\n'), Qt::SkipEmptyParts)) s.notes.push_back(line.trimmed().toStdString());
    const auto& recipe = m_docs[static_cast<std::size_t>(m_current)]->recipe;
    if (!recipe.isEmpty()) s.recipe = QJsonDocument(recipe).toJson(QJsonDocument::Compact).toStdString();
    QString error;
    auto lib = agent::SignatureLibrary::load(&error);
    lib.add(std::move(s));
    if (!lib.save(&error)) {
        QMessageBox::warning(this, tr("Save Format Signature"), tr("Could not save: %1").arg(error));
        return;
    }
    statusBar()->showMessage(tr("Format signature \"%1\" saved").arg(name->text().trimmed()), 5000);
}

void MainWindow::manageFormatSignatures() {
    QDialog d(this);
    d.setWindowTitle(tr("Format Signatures"));
    auto* table = new QTableWidget(0, 4, &d);
    table->setObjectName("signatures");
    table->setHorizontalHeaderLabels({tr("Format"), tr("Frame"), tr("Sync"), tr("Source")});
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->hide();
    auto* details = new QTextBrowser(&d);
    auto lib = std::make_shared<agent::SignatureLibrary>(agent::SignatureLibrary::load());
    auto all = std::make_shared<std::vector<FormatSignature>>();
    auto fill = [=] {
        *all = lib->all();
        table->setRowCount(static_cast<int>(all->size()));
        for (int i = 0; i < table->rowCount(); ++i) {
            const auto& s = (*all)[static_cast<std::size_t>(i)];
            table->setItem(i, 0, new QTableWidgetItem(qs(s.name)));
            table->setItem(i, 1, new QTableWidgetItem(s.period ? tr("%1 bits").arg(s.period) : tr("varies")));
            table->setItem(i, 2, new QTableWidgetItem(syncText(s.sync)));
            table->setItem(i, 3, new QTableWidgetItem(qs(s.source)));
        }
        table->resizeColumnsToContents();
        table->horizontalHeader()->setStretchLastSection(true);
    };
    fill();
    connect(table, &QTableWidget::currentCellChanged, &d, [=](int row) {
        if (row >= 0 && row < static_cast<int>(all->size())) details->setHtml(detailsHtml((*all)[static_cast<std::size_t>(row)]));
    });
    auto selectedIds = [=] {
        std::vector<std::string> ids;
        for (const auto& range : table->selectedRanges())
            for (int r = range.topRow(); r <= range.bottomRow(); ++r) ids.push_back((*all)[static_cast<std::size_t>(r)].id);
        return ids;
    };
    auto* remove = new QPushButton(tr("Delete"), &d);
    auto* importButton = new QPushButton(tr("Import..."), &d);
    auto* exportButton = new QPushButton(tr("Export..."), &d);
    exportButton->setToolTip(tr("Export the selected signatures (all when none is selected) to share them"));
    connect(remove, &QPushButton::clicked, &d, [=, &d] {
        int removed = 0;
        for (const auto& id : selectedIds()) removed += lib->remove(id) ? 1 : 0;
        if (!removed) {
            QMessageBox::information(&d, tr("Format Signatures"), tr("Built-in signatures cannot be deleted."));
            return;
        }
        QString error;
        if (!lib->save(&error)) QMessageBox::warning(&d, tr("Format Signatures"), error);
        fill();
    });
    connect(importButton, &QPushButton::clicked, &d, [=, &d] {
        const QString path = QFileDialog::getOpenFileName(&d, tr("Import Format Signatures"), QString(), tr("Signatures (*.json)"));
        if (path.isEmpty()) return;
        QString error;
        const int n = lib->importFile(path, &error);
        if (n < 0 || !lib->save(&error)) {
            QMessageBox::warning(&d, tr("Format Signatures"), error);
            return;
        }
        fill();
        QMessageBox::information(&d, tr("Format Signatures"), tr("Imported %n signature(s).", nullptr, n));
    });
    connect(exportButton, &QPushButton::clicked, &d, [=, &d] {
        const QString path = QFileDialog::getSaveFileName(&d, tr("Export Format Signatures"), QStringLiteral("signatures.json"), tr("Signatures (*.json)"));
        if (path.isEmpty()) return;
        QString error;
        if (!lib->exportFile(path, selectedIds(), &error)) QMessageBox::warning(&d, tr("Format Signatures"), error);
    });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &d);
    buttons->addButton(remove, QDialogButtonBox::ActionRole);
    buttons->addButton(importButton, QDialogButtonBox::ActionRole);
    buttons->addButton(exportButton, QDialogButtonBox::ActionRole);
    connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    auto* split = new QSplitter(Qt::Vertical, &d);
    split->addWidget(table);
    split->addWidget(details);
    auto* layout = new QVBoxLayout(&d);
    layout->addWidget(new QLabel(tr("Signatures in %1").arg(QDir::toNativeSeparators(agent::knowledgeFolder())), &d));
    layout->addWidget(split);
    layout->addWidget(buttons);
    d.resize(760, 560);
    d.exec();
}

} // namespace bd
