// SPDX-License-Identifier: GPL-3.0-or-later
// Python tools written by AI agents (add_python_tool): how much they are used, and promoting the ones that prove
// useful to permanent tools (Tools > Python > Agent-Written Tools, and a suggestion when one is used often).

#include "gui/MainWindow.h"

#include "agent/Knowledge.h"
#include "gui/ToolPromotion.h"
#include "gui/ToolRegistry.h"

#include <QComboBox>
#include <QDate>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QSplitter>
#include <QStatusBar>
#include <QTableWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <set>

namespace bd {

namespace {

QString readText(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

std::optional<ToolDeclaration> declarationOf(const agent::ToolUsage& u) {
    for (const ToolDeclaration& d : toolsInScript(readText(u.script)))
        if (d.id == u.id) return d;
    return std::nullopt;
}

} // namespace

void MainWindow::syncAgentToolRecords() {
    // Scripts add_python_tool saved (agent_*.py in the user's scripts folder) count as agent-written, also when they
    // predate the usage log; scripts that are gone are forgotten.
    const QDir dir(scriptFolders().value(1));
    const auto usage = agent::loadToolUsage();
    for (const QFileInfo& fi : dir.entryInfoList({QStringLiteral("agent_*.py")}, QDir::Files)) {
        for (const QString& id : toolIdsInScript(readText(fi.absoluteFilePath()))) {
            const auto it = usage.find(id);
            if (it != usage.end() && it->second.agentWritten && it->second.script == fi.absoluteFilePath()) continue;
            agent::updateToolUsage(id, [&](agent::ToolUsage& u) {
                u.agentWritten = true;
                u.script = fi.absoluteFilePath();
                if (u.written.isEmpty()) u.written = fi.lastModified().toString(Qt::ISODate);
            });
        }
    }
    for (const auto& [id, u] : usage)
        if (u.agentWritten && !u.script.isEmpty() && !QFile::exists(u.script))
            agent::updateToolUsage(id, [](agent::ToolUsage& v) { v.script.clear(); });
}

bool MainWindow::promoteAgentTool(const QString& id, const QString& name, const QString& category, const QString& description,
                                  QString* error) {
    auto fail = [&](const QString& e) {
        if (error) *error = e;
        return false;
    };
    if (name.trimmed().isEmpty() || category.trimmed().isEmpty()) return fail(tr("The tool needs a name and a menu."));
    const auto usage = agent::loadToolUsage();
    const auto it = usage.find(id);
    if (it == usage.end() || !it->second.agentWritten || it->second.script.isEmpty() || !QFile::exists(it->second.script))
        return fail(tr("No script of an agent-written tool %1.").arg(id));
    const QString oldPath = it->second.script;
    const QString code = readText(oldPath);
    QString err;
    auto rewritten = rewriteToolDecorator(code, id, name.trimmed(), category.trimmed(), description.trimmed(), &err);
    if (!rewritten) return fail(err);
    QString out = *rewritten;
    const QString header = tr("# Made a permanent BitDigger tool on %1; first written by an AI agent.\n").arg(QDate::currentDate().toString(Qt::ISODate));
    if (!out.startsWith(QStringLiteral("# Made a permanent BitDigger tool"))) out.prepend(header);

    // The file loses its agent_ prefix (agents only write agent_*.py, so they can no longer replace it).
    const QFileInfo oldInfo(oldPath);
    QString newPath = oldInfo.dir().filePath(promotedScriptName(oldInfo.fileName()));
    for (int n = 2; newPath != oldPath && QFile::exists(newPath); ++n)
        newPath = oldInfo.dir().filePath(QStringLiteral("%1_%2.py").arg(QFileInfo(promotedScriptName(oldInfo.fileName())).completeBaseName()).arg(n));
    QSaveFile f(newPath);
    if (!f.open(QIODevice::WriteOnly) || f.write(out.toUtf8()) < 0 || !f.commit())
        return fail(tr("Cannot write %1: %2").arg(QDir::toNativeSeparators(newPath), f.errorString()));
    if (newPath != oldPath) QFile::remove(oldPath);

    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    for (const QString& other : toolIdsInScript(out))
        agent::updateToolUsage(other, [&](agent::ToolUsage& u) {
            u.script = newPath;
            if (other == id) u.promoted = now;
        });
    reloadPythonTools();
    statusBar()->showMessage(tr("%1 is a permanent tool now (Tools > %2), saved as %3").arg(name, category, QDir::toNativeSeparators(newPath)), 8000);
    return true;
}

bool MainWindow::promoteAgentToolDialog(const QString& id) {
    const auto usage = agent::loadToolUsage();
    const auto it = usage.find(id);
    if (it == usage.end()) return false;
    const auto decl = declarationOf(it->second);
    QDialog d(this);
    d.setObjectName("promoteToolDialog");
    d.setWindowTitle(tr("Make a Permanent Tool"));
    auto* layout = new QVBoxLayout(&d);
    auto* intro = new QLabel(tr("<b>%1</b> (%2)<br>%3.<br><br>Choose how it appears in the Tools menu. Its id stays, so recipes "
                                "that use it keep working. Its script loses the <i>agent_</i> prefix, and agents can no "
                                "longer replace it.")
                                 .arg((decl ? decl->name : id).toHtmlEscaped(), id.toHtmlEscaped(), it->second.describe().toHtmlEscaped()),
                             &d);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto* form = new QFormLayout;
    auto* name = new QLineEdit(decl ? decl->name : id, &d);
    name->setObjectName("toolName");
    auto* category = new QComboBox(&d);
    category->setObjectName("toolCategory");
    category->setEditable(true);
    std::set<QString> categories;
    for (const auto& t : m_tools->tools()) categories.insert(QString::fromStdString(t->info().category));
    categories.insert(tr("My Tools"));
    for (const QString& c : categories) category->addItem(c);
    const QString current = decl ? decl->category : QString();
    category->setCurrentText(current.isEmpty() || current.compare(QLatin1String("Agent tools"), Qt::CaseInsensitive) == 0 ? tr("My Tools") : current);
    auto* description = new QPlainTextEdit(decl ? decl->description : QString(), &d);
    description->setObjectName("toolDescription");
    description->setMaximumHeight(90);
    form->addRow(tr("Name:"), name);
    form->addRow(tr("Menu:"), category);
    form->addRow(tr("Description:"), description);
    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Make Permanent"));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &d, [&] {
        QString error;
        if (promoteAgentTool(id, name->text(), category->currentText(), description->toPlainText(), &error)) d.accept();
        else QMessageBox::warning(&d, tr("Make a Permanent Tool"), error);
    });
    return d.exec() == QDialog::Accepted;
}

void MainWindow::manageAgentTools() {
    syncAgentToolRecords();
    QDialog d(this);
    d.setObjectName("agentToolsDialog");
    d.setWindowTitle(tr("Agent-Written Tools"));
    d.resize(900, 560);
    auto* layout = new QVBoxLayout(&d);
    auto* intro = new QLabel(tr("Python tools that AI agents saved with add_python_tool, and how often they have been used. Make the "
                                "useful ones permanent tools; delete the rest."),
                             &d);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto* split = new QSplitter(Qt::Vertical, &d);
    auto* table = new QTableWidget(0, 5, split);
    table->setObjectName("agentTools");
    table->setHorizontalHeaderLabels({tr("Tool"), tr("Menu"), tr("Script"), tr("Use"), tr("Status")});
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    table->verticalHeader()->hide();
    auto* code = new QPlainTextEdit(split);
    code->setObjectName("agentToolCode");
    code->setReadOnly(true);
    code->setLineWrapMode(QPlainTextEdit::NoWrap);
    code->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    layout->addWidget(split, 1);
    auto* row = new QHBoxLayout;
    auto* promote = new QPushButton(tr("Make &Permanent..."), &d);
    promote->setObjectName("promoteButton");
    auto* remove = new QPushButton(tr("&Delete Script"), &d);
    remove->setObjectName("deleteButton");
    auto* folder = new QPushButton(tr("Open Scripts &Folder"), &d);
    auto* close = new QPushButton(tr("Close"), &d);
    row->addWidget(promote);
    row->addWidget(remove);
    row->addWidget(folder);
    row->addStretch();
    row->addWidget(close);
    layout->addLayout(row);

    auto ids = std::make_shared<QStringList>();
    auto fill = [table, ids] {
        const QString selected = table->currentRow() >= 0 && table->currentRow() < ids->size() ? ids->at(table->currentRow()) : QString();
        ids->clear();
        table->setRowCount(0);
        for (const auto& [id, u] : agent::loadToolUsage()) {
            if (!u.agentWritten || u.script.isEmpty() || !QFile::exists(u.script)) continue;
            const auto decl = declarationOf(u);
            const int r = table->rowCount();
            table->insertRow(r);
            table->setItem(r, 0, new QTableWidgetItem(decl && !decl->name.isEmpty() ? QStringLiteral("%1  (%2)").arg(decl->name, id) : id));
            table->setItem(r, 1, new QTableWidgetItem(decl ? decl->category : QString()));
            table->setItem(r, 2, new QTableWidgetItem(QFileInfo(u.script).fileName()));
            table->item(r, 2)->setToolTip(QDir::toNativeSeparators(u.script));
            table->setItem(r, 3, new QTableWidgetItem(u.describe()));
            table->setItem(r, 4, new QTableWidgetItem(!u.promoted.isEmpty()   ? tr("permanent")
                                                      : u.readyForPromotion() ? tr("used often: worth keeping")
                                                                              : tr("agent tool")));
            ids->append(id);
        }
        table->resizeColumnsToContents();
        table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
        const qsizetype keep = ids->indexOf(selected);
        table->selectRow(keep >= 0 ? static_cast<int>(keep) : 0);
    };
    auto currentId = [table, ids] { return table->currentRow() >= 0 && table->currentRow() < ids->size() ? ids->at(table->currentRow()) : QString(); };
    auto update = [=] {
        const QString id = currentId();
        const auto usage = agent::loadToolUsage();
        const auto it = usage.find(id);
        const bool have = it != usage.end();
        code->setPlainText(have ? readText(it->second.script) : QString());
        promote->setEnabled(have && it->second.promoted.isEmpty());
        remove->setEnabled(have);
    };
    connect(table, &QTableWidget::currentCellChanged, &d, update);
    connect(promote, &QPushButton::clicked, &d, [=, this] {
        if (promoteAgentToolDialog(currentId())) fill();
        update();
    });
    connect(remove, &QPushButton::clicked, &d, [=, &d, this] {
        const QString id = currentId();
        const auto usage = agent::loadToolUsage();
        const auto it = usage.find(id);
        if (it == usage.end()) return;
        const QString path = it->second.script;
        const QStringList inFile = toolIdsInScript(readText(path));
        if (QMessageBox::question(&d, tr("Delete Script"),
                                  tr("Delete %1?%2").arg(QDir::toNativeSeparators(path),
                                                         inFile.size() > 1 ? tr(" It holds %1 tools: %2.").arg(inFile.size()).arg(inFile.join(QStringLiteral(", ")))
                                                                           : QString())) != QMessageBox::Yes)
            return;
        if (!QFile::moveToTrash(path) && !QFile::remove(path)) {
            QMessageBox::warning(&d, tr("Delete Script"), tr("Cannot delete %1.").arg(QDir::toNativeSeparators(path)));
            return;
        }
        for (const QString& other : inFile) agent::updateToolUsage(other, [](agent::ToolUsage& u) { u.script.clear(); });
        reloadPythonTools();
        fill();
        update();
    });
    connect(folder, &QPushButton::clicked, &d, [this] {
        const QString dir = scriptFolders().value(1);
        QDir().mkpath(dir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });
    connect(close, &QPushButton::clicked, &d, &QDialog::accept);
    fill();
    update();
    if (ids->isEmpty()) code->setPlainText(tr("No agent-written tools yet. When an AI agent saves a Python tool (add_python_tool), it appears here."));
    d.exec();
}

void MainWindow::suggestPromotions() {
    if (m_promotionBox) return; // one question at a time
    syncAgentToolRecords();
    for (const auto& [id, u] : agent::loadToolUsage()) {
        if (!u.readyForPromotion() || u.script.isEmpty() || !QFile::exists(u.script) || m_promotionAsked.contains(id)) continue;
        m_promotionAsked.insert(id);
        const auto decl = declarationOf(u);
        auto* box = new QMessageBox(QMessageBox::Question, tr("Keep This Tool?"),
                                    tr("<b>%1</b> is a Python tool an AI agent wrote. It has been %2.<br><br>Make it a permanent "
                                       "tool? You choose its name and menu, and agents can no longer replace it.")
                                        .arg((decl && !decl->name.isEmpty() ? decl->name : id).toHtmlEscaped(),
                                             u.describe().section(QStringLiteral("; "), 1, 1).toHtmlEscaped()),
                                    QMessageBox::NoButton, this);
        box->setObjectName("promoteSuggestion");
        box->setAttribute(Qt::WA_DeleteOnClose);
        QPushButton* yes = box->addButton(tr("Make Permanent..."), QMessageBox::AcceptRole);
        box->addButton(tr("Not Now"), QMessageBox::RejectRole);
        QPushButton* never = box->addButton(tr("Don't Ask Again"), QMessageBox::DestructiveRole);
        connect(box, &QMessageBox::buttonClicked, this, [this, id, yes, never](QAbstractButton* b) {
            if (b == yes) QTimer::singleShot(0, this, [this, id] { promoteAgentToolDialog(id); });
            else if (b == never) agent::updateToolUsage(id, [](agent::ToolUsage& v) { v.dontSuggest = true; });
        });
        m_promotionBox = box;
        box->open();
        return;
    }
}

} // namespace bd
