// SPDX-License-Identifier: GPL-3.0-or-later
// AI agent access (MCP): MainWindow as the agents' workspace, and the AI Agents panel.

#include "gui/MainWindow.h"
#include "agent/Knowledge.h"
#include "gui/ToolPromotion.h"

#include "agent/AgentServer.h"
#include "gui/AgentPanel.h"
#include "gui/ChatPanel.h"
#include "gui/NotesPanel.h"
#include "gui/ProjectFile.h"
#include <QJsonDocument>
#include "gui/BitView.h"
#include "gui/FieldPanel.h"
#include "gui/IndexBase.h"
#include "gui/ToolRegistry.h"
#include "gui/Recipe.h"
#include "core/Field.h"
#include "python/PythonEngine.h"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDateTime>
#include <QTimer>
#include <QFile>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTabBar>

#include <QDockWidget>
#include <QFileInfo>
#include <QLabel>
#include <QPointer>
#include <QStatusBar>

namespace bd {

std::vector<agent::TabSnapshot> MainWindow::tabs() const {
    std::vector<agent::TabSnapshot> out;
    for (std::size_t i = 0; i < m_docs.size(); ++i) {
        const Document& d = *m_docs[i];
        agent::TabSnapshot t;
        t.id = d.agentId;
        t.title = d.title;
        t.origin = d.origin;
        t.filePath = d.filePath;
        t.indexBase = indexBase();
        t.current = static_cast<int>(i) == m_current;
        t.notes = d.notes;
        if (!d.recipe.isEmpty()) t.recipe = QString::fromUtf8(QJsonDocument(d.recipe).toJson(QJsonDocument::Compact));
        if (t.current) {
            // The tab on screen: the data as displayed, the view's rows, fields and selection.
            if (!m_source) continue;
            t.source = m_source;
            t.geometry = m_view->geometry();
            for (const Field& f : m_fieldPanel->fields()) t.fields.push_back({f.name.toStdString(), f.offset, f.length});
            if (currentLengths()) t.lengths = d.lengths;
            if (m_view->hasUserSelection()) {
                const auto ranges = selectedRanges();
                if (!ranges.empty()) {
                    t.hasSelection = true;
                    t.selectionStart = ranges.front().start;
                    t.selectionEnd = ranges.back().start + ranges.back().length;
                    t.selectionText = selectionDescription();
                }
            }
        } else {
            // Another tab: its stored view state (bit order, inversion, rows).
            const std::shared_ptr<const BitSource> base = d.editable ? std::shared_ptr<const BitSource>(d.editable) : d.base;
            if (!base) continue;
            t.source = applyTransform(base, {d.view.value("lsbFirst").toBool(), d.view.value("invert").toBool()});
            t.geometry.totalBits = t.source->bitSize();
            t.geometry.rowBits = static_cast<std::uint64_t>(std::max(1, d.view.value("rowBits").toInt(8)));
            t.geometry.shift = static_cast<std::uint64_t>(std::max(0, d.view.value("shift").toInt(0)));
            for (const Field& f : d.fields) t.fields.push_back({f.name.toStdString(), f.offset, f.length});
            if (d.lengths && d.lengths->matches(t.geometry)) t.lengths = d.lengths;
        }
        out.push_back(std::move(t));
    }
    return out;
}

std::vector<const ITool*> MainWindow::analysisTools() const {
    std::vector<const ITool*> out;
    if (m_tools)
        for (const auto& t : m_tools->tools()) out.push_back(t.get());
    return out;
}

agent::DataPolicy MainWindow::policy() const {
    return m_agentPanel ? m_agentPanel->policy() : agent::DataPolicy{agent::DataPolicy::Level::StatisticsOnly};
}

bool MainWindow::agentReading() const {
    return m_agentServer && m_agentServer->runningCalls() > 0;
}

void MainWindow::createAgentPanel() {
    m_agentServer = std::make_unique<agent::AgentServer>(*this);
    m_agentPanel = new AgentPanel(m_agentServer.get(), this);
    m_agentDock = new QDockWidget(tr("AI Agents"), this);
    m_agentDock->setObjectName("agentDock");
    m_agentDock->setWidget(m_agentPanel);
    addDockWidget(Qt::BottomDockWidgetArea, m_agentDock);
    tabifyDockWidget(m_resultsDock, m_agentDock);
    m_agentDock->hide();
    m_agentDock->toggleViewAction()->setText(tr("AI Agents (MCP)"));

    m_agentStatus = new QLabel(this);
    m_agentStatus->setToolTip(tr("AI agents can read the open tabs (View > AI Agents)"));
    m_agentStatus->hide();
    statusBar()->addPermanentWidget(m_agentStatus);
    auto update = [this] {
        const bool on = m_agentServer->isListening();
        m_agentStatus->setVisible(on);
        if (!on) return;
        const int running = m_agentServer->runningCalls();
        m_agentStatus->setText(running ? tr("AI agent working...") : m_agentServer->clientCount() ? tr("AI agent connected") : tr("AI agents on"));
    };
    connect(m_agentPanel, &AgentPanel::accessChanged, this, update);
    connect(m_agentServer.get(), &agent::AgentServer::clientsChanged, this, update);
    connect(m_agentServer.get(), &agent::AgentServer::runningChanged, this, update);
    // An agent may have written a lesson.
    connect(m_agentServer.get(), &agent::AgentServer::callFinished, this, [this] {
        m_notesPanel->refreshLessons();
        QTimer::singleShot(0, this, &MainWindow::suggestPromotions); // an agent may have used an agent-written tool
    });
    connect(m_agentPanel, &AgentPanel::approvalNeeded, this, [this](const QString& title) {
        if (title.isEmpty()) {
            statusBar()->clearMessage();
            return;
        }
        m_agentDock->show();
        m_agentDock->raise();
        QApplication::alert(this);
        statusBar()->showMessage(tr("An AI agent asks: %1").arg(title), 8000);
    });
    m_agentPanel->restore();

    // View > AI Chat: the same tools, policy and permissions, with a model the user picks.
    m_chatPanel = new ChatPanel(*m_agentServer, this);
    m_chatDock = new QDockWidget(tr("AI Chat"), this);
    m_chatDock->setObjectName("chatDock");
    m_chatDock->setWidget(m_chatPanel);
    addDockWidget(Qt::RightDockWidgetArea, m_chatDock);
    tabifyDockWidget(m_selectionDock, m_chatDock); // a tab with the other right-hand panels
    m_chatDock->hide();
    m_selectionDock->raise();
    connect(m_chatPanel, &ChatPanel::selectBits, this, [this](quint64 start, quint64 length) {
        if (!m_source || start >= m_source->bitSize()) return;
        m_view->selectRange(start, std::min<std::uint64_t>(length, m_source->bitSize() - start));
        m_view->scrollToRow(m_view->displayRowOf(start));
    });
}


// ---- agent actions -------------------------------------------------------------------------------------

namespace {
constexpr std::uint64_t kAgentMaxRowBits = 1u << 20;

std::optional<std::uint64_t> uintValue(const QJsonObject& a, const char* key) {
    const QJsonValue v = a.value(QLatin1String(key));
    if (v.isDouble() && v.toDouble() >= 0) return static_cast<std::uint64_t>(std::llround(v.toDouble()));
    if (v.isString()) {
        bool ok = false;
        const qulonglong n = v.toString().trimmed().toULongLong(&ok, 0);
        if (ok) return n;
    }
    return std::nullopt;
}

agent::CallResult fail(const QString& text) {
    return {text, true, QStringLiteral("error: ") + text.section(QLatin1Char('\n'), 0, 0)};
}
agent::CallResult ok(const QString& text, const QString& summary) {
    return {text, false, summary};
}

std::optional<FieldType> fieldTypeOf(QString name) {
    name = name.trimmed().toLower().replace(QLatin1Char('-'), QLatin1Char(' ')).replace(QLatin1Char('_'), QLatin1Char(' '));
    if (name.isEmpty()) return FieldType::Unsigned;
    for (FieldType t : kAllFieldTypes) {
        const auto n = fieldTypeName(t);
        if (QString::fromLatin1(n.data(), static_cast<qsizetype>(n.size())).toLower() == name) return t;
    }
    return std::nullopt;
}
} // namespace

bool MainWindow::showAgentTab(int agentId) {
    for (std::size_t i = 0; i < m_docs.size(); ++i) {
        if (m_docs[i]->agentId == agentId) {
            if (static_cast<int>(i) != m_current) m_docTabs->setCurrentIndex(static_cast<int>(i));
            return static_cast<int>(i) == m_current;
        }
    }
    return false;
}

void MainWindow::requestApproval(int callId, const agent::ActionRequest& request, std::function<void(bool, QString)> answer) {
    m_agentPanel->requestApproval(callId, request, std::move(answer));
}

void MainWindow::withdrawApproval(int callId) {
    m_agentPanel->withdrawApproval(callId);
}

bool MainWindow::addTabNote(int tabId, const QString& text, const QString& author) {
    for (std::size_t i = 0; i < m_docs.size(); ++i) {
        Document& d = *m_docs[i];
        if (d.agentId != tabId) continue;
        d.notes << NotesPanel::stamp(author, text);
        if (static_cast<int>(i) == m_current) {
            m_notesPanel->setFileNotes(d.notes, !d.filePath.isEmpty());
            saveProject();
        } else {
            saveDocumentProject(d);
        }
        return true;
    }
    return false;
}

void MainWindow::saveDocumentProject(const Document& d) {
    if (d.filePath.isEmpty()) return;
    ProjectState state{d.bookmarks, d.fields, d.view, d.notes};
    QString error;
    ProjectFile::save(d.filePath, state, &error);
}

std::variant<agent::CallResult, agent::ActionRequest> MainWindow::prepareAction(const QString& name, const QJsonObject& args) {
    using agent::ActionKind;
    using agent::ActionRequest;
    QString err;
    auto tabOpt = agent::findTab(args, *this, &err);
    if (!tabOpt && name != QLatin1String("add_python_tool")) return fail(err);
    const int tabId = tabOpt ? tabOpt->id : 0;
    const QString tabName = tabOpt ? tr("tab %1 \"%2\"").arg(tabId).arg(tabOpt->title) : QString();
    QPointer<MainWindow> self(this);
    auto gone = [tabId] { return fail(tr("Tab %1 was closed.").arg(tabId)); };
    ActionRequest req;

    if (name == QLatin1String("switch_tab")) {
        req.kind = ActionKind::View;
        req.title = tr("Show %1").arg(tabName);
        req.apply = [self, tabId, gone](std::any&) {
            if (!self || !self->showAgentTab(tabId)) return gone();
            return ok(tr("Tab %1 is shown.").arg(tabId), tr("tab %1").arg(tabId));
        };
        return req;
    }

    if (name == QLatin1String("set_view")) {
        const auto columns = uintValue(args, "columns");
        const auto shift = uintValue(args, "shift");
        const QString format = args.value("format").toString().trimmed().toLower();
        std::optional<DisplayFormat> fmt;
        if (!format.isEmpty()) {
            for (DisplayFormat f : kAllDisplayFormats) {
                const auto n = formatName(f);
                if (QString::fromLatin1(n.data(), static_cast<qsizetype>(n.size())).toLower() == format) fmt = f;
            }
            if (!fmt) return fail(tr("Unknown format \"%1\": use image, binary, hex, octal, ascii or bcd.").arg(format));
        }
        if (!columns && !shift && !fmt) return fail(tr("Give columns, shift or format."));
        if (columns && (*columns < 1 || *columns > kAgentMaxRowBits)) return fail(tr("columns must be 1 to %1.").arg(kAgentMaxRowBits));
        QStringList what;
        if (columns) what << tr("rows of %1 bits").arg(*columns);
        if (shift) what << tr("shift %1").arg(*shift);
        if (fmt) what << tr("%1 view").arg(format);
        req.kind = ActionKind::View;
        req.title = tr("Show %1 with %2").arg(tabName, what.join(QStringLiteral(", ")));
        req.apply = [self, tabId, columns, shift, fmt, gone](std::any&) {
            if (!self || !self->showAgentTab(tabId)) return gone();
            if (fmt) self->applyFormat(*fmt);
            if (columns) self->m_rowSpin->setValue(static_cast<int>(*columns));
            if (shift) self->m_shiftSpin->setValue(static_cast<int>(std::min<std::uint64_t>(*shift, static_cast<std::uint64_t>(self->m_shiftSpin->maximum()))));
            const RowGeometry& g = self->m_view->geometry();
            return ok(tr("Tab %1 now shows rows of %2 bits, shift %3: %4 rows.").arg(tabId).arg(g.rowBits).arg(g.shift).arg(g.rowCount()),
                      tr("tab %1: %2 bits per row").arg(tabId).arg(g.rowBits));
        };
        return req;
    }

    if (name == QLatin1String("select")) {
        const QString mode = args.value("mode").toString();
        const RowGeometry g = tabOpt->geometry;
        const std::uint64_t size = tabOpt->source->bitSize();
        std::uint64_t a = 0, b = 0, column = 0, bits = 0;
        if (mode == QLatin1String("bits")) {
            a = uintValue(args, "start").value_or(0);
            b = uintValue(args, "length").value_or(1);
            if (a >= size || b == 0) return fail(tr("The range is outside the data (%1 bits).").arg(size));
            b = std::min(b, size - a);
            req.title = tr("Select bits %1-%2 in %3").arg(a).arg(a + b - 1).arg(tabName);
        } else if (mode == QLatin1String("rows") || mode == QLatin1String("columns")) {
            a = uintValue(args, "first_row").value_or(0);
            if (a >= g.rowCount()) return fail(tr("first_row is past the last row (%1 rows).").arg(g.rowCount()));
            b = std::min(uintValue(args, "rows").value_or(g.rowCount() - a), g.rowCount() - a);
            if (b == 0) return fail(tr("rows must be at least 1."));
            if (mode == QLatin1String("columns")) {
                column = uintValue(args, "column").value_or(0);
                bits = uintValue(args, "bits").value_or(1);
                if (column >= g.rowBits || bits == 0) return fail(tr("The columns are outside the row (%1 bits).").arg(g.rowBits));
                bits = std::min(bits, g.rowBits - column);
                req.title = tr("Select bits %1-%2 of rows %3-%4 in %5").arg(column).arg(column + bits - 1).arg(a).arg(a + b - 1).arg(tabName);
            } else {
                req.title = tr("Select rows %1-%2 in %3").arg(a).arg(a + b - 1).arg(tabName);
            }
        } else {
            return fail(tr("mode must be bits, rows or columns."));
        }
        req.kind = ActionKind::View;
        req.apply = [self, tabId, mode, a, b, column, bits, gone](std::any&) {
            if (!self || !self->showAgentTab(tabId)) return gone();
            BitView* v = self->m_view;
            if (mode == QLatin1String("bits")) {
                v->selectRange(a, b);
                v->scrollToRow(v->displayRowOf(a));
            } else if (mode == QLatin1String("rows")) {
                v->selectRows(a, a + b - 1);
                v->scrollToRow(a);
            } else {
                v->selectColumns(a, a + b - 1, column, bits, true);
            }
            return ok(tr("Selected: %1.").arg(self->selectionDescription()), tr("selected in tab %1").arg(tabId));
        };
        return req;
    }

    if (name == QLatin1String("go_to")) {
        const auto pos = uintValue(args, "position");
        if (!pos || *pos >= tabOpt->source->bitSize()) return fail(tr("position must be inside the data (%1 bits).").arg(tabOpt->source->bitSize()));
        req.kind = ActionKind::View;
        req.title = tr("Go to bit %1 in %2").arg(*pos).arg(tabName);
        req.apply = [self, tabId, p = *pos, gone](std::any&) {
            if (!self || !self->showAgentTab(tabId)) return gone();
            self->m_view->goTo(p);
            return ok(tr("The cursor is at bit %1 of tab %2.").arg(p).arg(tabId), tr("bit %1").arg(p));
        };
        return req;
    }

    if (name == QLatin1String("set_fields")) {
        const QJsonArray list = args.value("fields").toArray();
        if (list.isEmpty()) return fail(tr("Give at least one field: {name, offset, length}."));
        std::vector<Field> fields;
        QStringList lines;
        for (const QJsonValue& v : list) {
            const QJsonObject o = v.toObject();
            Field f;
            f.name = o.value("name").toString().trimmed();
            const auto off = uintValue(o, "offset");
            const auto len = uintValue(o, "length");
            if (f.name.isEmpty() || !off || !len || *len == 0 || *len > 4096)
                return fail(tr("Each field needs a name, an offset and a length of 1 to 4096 bits."));
            f.offset = *off;
            f.length = *len;
            const auto type = fieldTypeOf(o.value("type").toString());
            if (!type) return fail(tr("Unknown field type \"%1\".").arg(o.value("type").toString()));
            f.type = *type;
            f.note = o.value("note").toString();
            if (f.offset + f.length > tabOpt->geometry.rowBits)
                lines << tr("%1 @%2 +%3 (past the row width of %4 bits!)").arg(f.name).arg(f.offset).arg(f.length).arg(tabOpt->geometry.rowBits);
            else
                lines << tr("%1 @%2 +%3").arg(f.name).arg(f.offset).arg(f.length);
            fields.push_back(f);
        }
        const bool replace = args.value("replace").toBool();
        req.kind = ActionKind::View;
        req.title = tr("%1 fields in %2: %3").arg(replace ? tr("Replace the") : tr("Add"), tabName, lines.join(QStringLiteral(", ")));
        req.apply = [self, tabId, fields, replace, gone](std::any&) {
            if (!self || !self->showAgentTab(tabId)) return gone();
            std::vector<Field> all = replace ? std::vector<Field>{} : self->m_fieldPanel->fields();
            static const QColor palette[] = {QColor(52, 152, 219), QColor(231, 76, 60),  QColor(46, 204, 113),
                                             QColor(155, 89, 182), QColor(241, 196, 15), QColor(230, 126, 34),
                                             QColor(26, 188, 156), QColor(236, 64, 122)};
            for (Field f : fields) {
                const auto same = std::find_if(all.begin(), all.end(), [&](const Field& x) { return x.name == f.name; });
                if (same != all.end()) {
                    f.color = same->color;
                    *same = f;
                } else {
                    f.color = palette[all.size() % std::size(palette)];
                    all.push_back(f);
                }
            }
            self->m_fieldPanel->setFields(all);
            self->m_fieldDock->show();
            return ok(tr("Tab %1 has %2 fields.").arg(tabId).arg(all.size()), tr("%1 fields").arg(all.size()));
        };
        return req;
    }

    if (name == QLatin1String("add_bookmark")) {
        const auto start = uintValue(args, "start");
        const std::uint64_t size = tabOpt->source->bitSize();
        if (!start || *start >= size) return fail(tr("start must be inside the data (%1 bits).").arg(size));
        Bookmark bm;
        bm.start = *start;
        bm.length = std::min(std::max<std::uint64_t>(1, uintValue(args, "length").value_or(1)), size - *start);
        bm.name = args.value("name").toString().trimmed();
        if (bm.name.isEmpty()) bm.name = tr("Agent finding");
        bm.note = args.value("note").toString();
        req.kind = ActionKind::View;
        req.title = tr("Bookmark \"%1\" at bit %2 (%3 bits) in %4").arg(bm.name).arg(bm.start).arg(bm.length).arg(tabName);
        req.apply = [self, tabId, bm, gone](std::any&) mutable {
            if (!self || !self->showAgentTab(tabId)) return gone();
            bm.color = self->m_bookmarks->nextColor();
            self->m_bookmarks->add(bm);
            self->m_bookmarkDock->show();
            return ok(tr("Bookmark \"%1\" added to tab %2.").arg(bm.name).arg(tabId), bm.name);
        };
        return req;
    }

    if (name == QLatin1String("open_tool_output")) {
        auto setup = agent::toolCallSetup(args, *tabOpt, *this, &err);
        if (!setup) return fail(err);
        auto tab = std::make_shared<agent::TabSnapshot>(std::move(*tabOpt));
        const ToolInfo info = setup->tool->info();
        const bool whole = setup->begin == 0 && setup->end == tab->source->bitSize();
        req.kind = ActionKind::Create;
        req.title = tr("Run %1 on %2%3 and open its output as a new tab")
                        .arg(QString::fromStdString(info.name), tabName,
                             whole ? QString() : tr(" (bits %1-%2)").arg(setup->begin).arg(setup->end - 1));
        QStringList params;
        for (const ParamDef& d : setup->tool->params()) {
            const bool text = d.type == ParamDef::Type::Text || d.type == ParamDef::Type::Pattern || d.type == ParamDef::Type::SaveFile;
            params << QStringLiteral("%1 = %2").arg(QString::fromStdString(d.label),
                                                    text ? QString::fromStdString(setup->values.text(d.id))
                                                         : d.type == ParamDef::Type::Choice && setup->values.integer(d.id) < static_cast<std::int64_t>(d.choices.size())
                                                               ? QString::fromStdString(d.choices[static_cast<std::size_t>(setup->values.integer(d.id))])
                                                               : QString::number(setup->values.integer(d.id)));
        }
        req.details = params.join(QLatin1Char('\n'));
        const agent::ToolCallSetup st = *setup;
        req.compute = [st, tab](JobControl& control) -> std::any { return agent::runTool(st, *tab, control); };
        const bool reports = policy().allowToolReports;
        req.apply = [self, st, tab, whole, reports](std::any& computed) {
            if (!self) return fail(tr("BitDigger closed."));
            const auto& run = std::any_cast<const agent::ToolRun&>(computed);
            const QString toolName = QString::fromStdString(st.tool->info().name);
            QString report = QString::fromStdString(run.report);
            if (report.size() > 4000) report = report.left(4000) + tr("\n... (report cut)");
            if (!run.bits) {
                return ok(tr("%1 produced no output data.%2").arg(toolName, reports && !report.isEmpty() ? tr("\nReport:\n") + report : QString()),
                          tr("no output"));
            }
            // The new tab remembers how it was made: the parent's recipe plus this step.
            QJsonArray recipe;
            QString parentTitle = tab->title;
            for (const auto& d : self->m_docs) {
                if (d->agentId == tab->id) {
                    recipe = d->recipe;
                    parentTitle = d->title;
                }
            }
            {
                ToolInput in{*tab->source, st.begin, st.end, tab->geometry, tab->fields};
                recipe.append(recipeStep(*st.tool, st.values, in, !whole));
            }
            const QString what = run.outputName.empty() ? toolName : QString::fromStdString(run.outputName);
            auto lengths = run.rowLengths.empty() ? nullptr
                                                  : makePacketLengths(run.rowBits ? run.rowBits : tab->geometry.rowBits, run.rowLengths);
            self->addDerivedDocument(run.bits, tr("%1 of %2").arg(what, parentTitle),
                                     tr("%1 applied to %2 by an AI agent").arg(toolName, parentTitle), recipe, lengths);
            if (run.rowBits > 0) self->m_rowSpin->setValue(static_cast<int>(std::min<std::uint64_t>(run.rowBits, kAgentMaxRowBits)));
            const int newId = self->m_docs[static_cast<std::size_t>(self->m_current)]->agentId;
            QString text = tr("Opened tab %1 \"%2\": %3 bits%4.")
                               .arg(newId)
                               .arg(self->m_docs[static_cast<std::size_t>(self->m_current)]->title)
                               .arg(run.bits->bitSize())
                               .arg(run.rowBits ? tr(", rows of %1 bits").arg(run.rowBits) : QString());
            if (lengths) text += tr(" Its rows are %1 packets with known lengths.").arg(run.rowLengths.size());
            if (reports && !report.isEmpty()) text += tr("\nReport:\n") + report;
            return ok(text, tr("opened tab %1").arg(newId));
        };
        return req;
    }

    if (name == QLatin1String("set_packet_lengths")) {
        req.kind = ActionKind::Create;
        if (args.value("clear").toBool()) {
            req.title = tr("Remove the packet lengths of %1").arg(tabName);
            req.apply = [self, tabId, gone](std::any&) {
                if (!self || !self->showAgentTab(tabId)) return gone();
                self->setCurrentLengths(nullptr);
                return ok(tr("Tab %1 has no packet lengths now.").arg(tabId), tr("lengths cleared"));
            };
            return req;
        }
        const QString fieldName = args.value("field").toString().trimmed();
        const auto f = std::find_if(tabOpt->fields.begin(), tabOpt->fields.end(),
                                    [&](const FieldRef& x) { return QString::fromStdString(x.name) == fieldName; });
        if (f == tabOpt->fields.end()) return fail(tr("Tab %1 has no field \"%2\": define it with set_fields first.").arg(tabId).arg(fieldName));
        const QString unit = args.value("unit").toString(QStringLiteral("bytes"));
        const std::uint64_t unitBits = unit == QLatin1String("bits") ? 1 : unit == QLatin1String("words16") ? 16 : unit == QLatin1String("words32") ? 32 : 8;
        const QString from = args.value("counts_from").toString(QStringLiteral("row_start"));
        const LengthBase base = from == QLatin1String("field_start") ? LengthBase::FieldStart
                                : from == QLatin1String("field_end") ? LengthBase::FieldEnd : LengthBase::RowStart;
        const bool little = args.value("little_endian").toBool();
        const long long add = static_cast<long long>(args.value("add_bytes").toDouble());
        const std::uint64_t offset = f->offset, length = f->length;
        req.title = tr("Mark the rows of %1 as packets: length = field \"%2\" in %3 from the %4%5")
                        .arg(tabName, fieldName, unit,
                             base == LengthBase::RowStart ? tr("row start") : base == LengthBase::FieldStart ? tr("field start") : tr("field end"))
                        .arg(add ? tr(", %1%2 bytes").arg(add > 0 ? QStringLiteral("+") : QString()).arg(add) : QString());
        req.apply = [self, tabId, offset, length, unitBits, little, base, add, gone](std::any&) {
            if (!self || !self->showAgentTab(tabId) || !self->m_source) return gone();
            const RowGeometry& g = self->m_view->geometry();
            auto l = bd::lengthsFromField(*self->m_source, g, offset, length, unitBits, little, base, add);
            std::map<std::uint64_t, std::uint64_t> counts;
            for (std::uint64_t b : l->bits) ++counts[b];
            self->setCurrentLengths(l);
            QStringList common;
            std::vector<std::pair<std::uint64_t, std::uint64_t>> sorted(counts.begin(), counts.end());
            std::sort(sorted.begin(), sorted.end(), [](auto& x, auto& y) { return x.second > y.second; });
            for (std::size_t i = 0; i < std::min<std::size_t>(5, sorted.size()); ++i)
                common << tr("%1 bits (%2 rows)").arg(sorted[i].first).arg(sorted[i].second);
            return ok(tr("Tab %1: %2 rows are packets now. Most common lengths: %3.").arg(tabId).arg(l->bits.size()).arg(common.join(QStringLiteral(", "))),
                      tr("%1 packets").arg(l->bits.size()));
        };
        return req;
    }

    if (name == QLatin1String("add_python_tool")) {
        const QString file = args.value("name").toString().trimmed();
        const QString code = args.value("code").toString();
        if (!QRegularExpression(QStringLiteral("^[A-Za-z0-9_]{1,64}$")).match(file).hasMatch())
            return fail(tr("name must be 1 to 64 letters, digits or _."));
        if (code.trimmed().isEmpty() || code.size() > 200000) return fail(tr("code must be 1 to 200000 characters."));
        {
            // Tools the user made permanent stay as they are.
            const auto usage = agent::loadToolUsage();
            for (const QString& id : toolIdsInScript(code))
                if (const auto it = usage.find(id); it != usage.end() && !it->second.promoted.isEmpty())
                    return fail(tr("%1 is a permanent tool the user kept (%2); give your tool another id.")
                                    .arg(id, QDir::toNativeSeparators(it->second.script)));
        }
        if (!PythonEngine::instance().isAvailable()) return fail(tr("Python is not available in this BitDigger."));
        const QString dir = scriptFolders().value(1);
        const QString path = QDir(dir).filePath(QStringLiteral("agent_%1.py").arg(file));
        req.kind = ActionKind::Code;
        req.title = tr("Save this Python tool as %1 and load it. It runs inside BitDigger when you or an agent use it.%2")
                        .arg(QDir::toNativeSeparators(path), QFile::exists(path) ? tr(" (It replaces the file of that name.)") : QString());
        req.details = code;
        req.apply = [self, dir, path, code](std::any&) {
            if (!self) return fail(tr("BitDigger closed."));
            if (self->jobRunning()) return fail(tr("A task is running in BitDigger; try again when it is done."));
            QDir().mkpath(dir);
            QFile out(path);
            if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return fail(tr("Cannot write %1: %2").arg(path, out.errorString()));
            out.write(code.toUtf8());
            out.close();
            const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
            for (const QString& id : toolIdsInScript(code))
                agent::updateToolUsage(id, [&](agent::ToolUsage& u) {
                    u.agentWritten = true;
                    u.script = path;
                    u.written = now;
                });
            const std::vector<std::string> before = self->m_pythonToolIds;
            const qsizetype messagesBefore = self->m_tools->messages().size();
            self->reloadPythonTools();
            QStringList added;
            for (const std::string& id : self->m_pythonToolIds)
                if (std::find(before.begin(), before.end(), id) == before.end()) added << QString::fromStdString(id);
            QStringList notes;
            const QString fileName = QFileInfo(path).fileName();
            const QStringList& messages = self->m_tools->messages();
            for (qsizetype i = messagesBefore; i < messages.size(); ++i)
                if (messages[i].contains(fileName)) notes << messages[i];
            QString text = tr("Saved %1.").arg(QDir::toNativeSeparators(path));
            text += added.isEmpty() ? tr(" No new tool ids were loaded.") : tr(" New tools: %1.").arg(added.join(QStringLiteral(", ")));
            if (!notes.isEmpty()) text += tr("\nLoader messages:\n") + notes.join(QLatin1Char('\n'));
            const bool error = notes.join(QString()).contains(QStringLiteral("rror"));
            return agent::CallResult{text, error && added.isEmpty(), added.isEmpty() ? tr("no tools loaded") : added.join(QStringLiteral(", "))};
        };
        return req;
    }

    return fail(tr("Unknown action \"%1\".").arg(name));
}

} // namespace bd
