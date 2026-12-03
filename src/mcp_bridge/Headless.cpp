// SPDX-License-Identifier: GPL-3.0-or-later
#include "mcp_bridge/Headless.h"

#include "core/FileSource.h"

#include <QDate>
#include <QFileInfo>
#include <QJsonArray>

#include <algorithm>
#include <cmath>

namespace bd::headless {

using agent::ActionKind;
using agent::ActionRequest;
using agent::CallResult;

namespace {

CallResult fail(const QString& text) {
    return {text, true, QStringLiteral("error: ") + text.section(QLatin1Char('\n'), 0, 0)};
}
CallResult ok(const QString& text, const QString& summary) {
    return {text, false, summary};
}
std::optional<std::uint64_t> uintValue(const QJsonObject& a, const char* key) {
    const QJsonValue v = a.value(QLatin1String(key));
    if (v.isDouble() && v.toDouble() >= 0) return static_cast<std::uint64_t>(std::llround(v.toDouble()));
    if (v.isString()) {
        bool good = false;
        const qulonglong n = v.toString().trimmed().toULongLong(&good, 0);
        if (good) return n;
    }
    return std::nullopt;
}

} // namespace

QString usage() {
    return QStringLiteral(
        "bitdigger-mcp --headless [options] [files...]\n"
        "  Serves the agent tools without the BitDigger window (MCP over stdio, or HTTP with --http).\n"
        "  --root DIR          open_file may open files only inside DIR (default: the current folder)\n"
        "  --policy P          what agents may see: stats | limited[:BITS] (default limited:8192) | full\n"
        "  --no-reports        hide the reports of analysis tools\n"
        "  --no-images         no pictures of the data (render_view)\n"
        "  --allow KINDS       actions done without asking: none, view, create, memory, comma separated\n"
        "                      (default view,memory; memory = notes and lessons)\n"
        "  --plugins DIR       also load plugins from DIR (repeatable)\n"
        "  --http PORT         serve MCP over HTTP on 127.0.0.1:PORT instead of stdio; the bearer token comes from\n"
        "                      BITDIGGER_MCP_TOKEN or is printed at start\n");
}

QString parseOptions(const QStringList& args, Options& o) {
    o.root = QDir::currentPath();
    for (qsizetype i = 0; i < args.size(); ++i) {
        const QString a = args[i];
        auto next = [&](QString* out) {
            if (i + 1 >= args.size()) return false;
            *out = args[++i];
            return true;
        };
        QString v;
        if (a == QLatin1String("--headless")) continue;
        if (a == QLatin1String("--root")) {
            if (!next(&v)) return QStringLiteral("--root needs a folder");
            if (!QFileInfo(v).isDir()) return QStringLiteral("--root: no folder %1").arg(v);
            o.root = QFileInfo(v).canonicalFilePath();
        } else if (a == QLatin1String("--policy")) {
            if (!next(&v)) return QStringLiteral("--policy needs stats, limited[:BITS] or full");
            if (v == QLatin1String("stats")) {
                o.policy.level = agent::DataPolicy::Level::StatisticsOnly;
            } else if (v == QLatin1String("full")) {
                o.policy.level = agent::DataPolicy::Level::Full;
            } else if (v.startsWith(QLatin1String("limited"))) {
                o.policy.level = agent::DataPolicy::Level::Limited;
                if (v.contains(QLatin1Char(':'))) {
                    bool good = false;
                    const qulonglong n = v.section(QLatin1Char(':'), 1).toULongLong(&good);
                    if (!good || n == 0) return QStringLiteral("--policy limited:BITS needs a number of bits");
                    o.policy.maxBitsPerCall = n;
                }
            } else {
                return QStringLiteral("--policy: use stats, limited[:BITS] or full");
            }
        } else if (a == QLatin1String("--no-reports")) {
            o.policy.allowToolReports = false;
        } else if (a == QLatin1String("--no-images")) {
            o.policy.allowImages = false;
        } else if (a == QLatin1String("--allow")) {
            if (!next(&v)) return QStringLiteral("--allow needs none, view, memory or create (comma separated)");
            o.allowed.clear();
            for (const QString& k : v.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                if (k == QLatin1String("view")) o.allowed.insert(ActionKind::View);
                else if (k == QLatin1String("create")) o.allowed.insert(ActionKind::Create);
                else if (k == QLatin1String("memory")) o.allowed.insert(ActionKind::Memory);
                else if (k != QLatin1String("none")) return QStringLiteral("--allow: unknown kind %1 (view, create, memory or none)").arg(k);
            }
        } else if (a == QLatin1String("--plugins")) {
            if (!next(&v)) return QStringLiteral("--plugins needs a folder");
            o.pluginFolders << v;
        } else if (a == QLatin1String("--http")) {
            ++i; // handled by main
        } else if (a.startsWith(QLatin1String("--"))) {
            return QStringLiteral("Unknown option %1\n\n%2").arg(a, usage());
        } else {
            o.files << a;
        }
    }
    return {};
}

Workspace::Workspace(Options options) : m_options(std::move(options)) {
    m_pluginMessages = m_registry.loadPlugins(ToolRegistry::defaultPluginFolders() + m_options.pluginFolders);
}

Workspace::Tab* Workspace::tab(int id) {
    for (Tab& t : m_tabs)
        if (t.id == id) return &t;
    return nullptr;
}

int Workspace::addTab(Tab t) {
    t.id = m_nextId++;
    m_current = t.id;
    m_tabs.push_back(std::move(t));
    return m_current;
}

int Workspace::openFile(const QString& path, QString* error) {
    std::string err;
    auto src = FileSource::open(QFileInfo(path).absoluteFilePath().toStdString(), &err);
    if (!src) {
        if (error) *error = QString::fromStdString(err);
        return 0;
    }
    Tab t;
    t.title = QFileInfo(path).fileName();
    t.path = QFileInfo(path).absoluteFilePath();
    t.source = std::shared_ptr<const BitSource>(std::move(src));
    t.geometry = RowGeometry{t.source->bitSize(), 8, 0};
    return addTab(std::move(t));
}

std::vector<agent::TabSnapshot> Workspace::tabs() const {
    std::vector<agent::TabSnapshot> out;
    for (const Tab& t : m_tabs) {
        agent::TabSnapshot s;
        s.id = t.id;
        s.title = t.title;
        s.origin = t.origin;
        s.filePath = t.path;
        s.source = t.source;
        s.geometry = t.geometry;
        s.fields = t.fields;
        s.lengths = t.lengths && t.lengths->matches(t.geometry) ? t.lengths : nullptr;
        s.current = t.id == m_current;
        s.hasSelection = t.hasSelection;
        s.selectionStart = t.selStart;
        s.selectionEnd = t.selEnd;
        s.selectionText = QStringLiteral("bits %1-%2").arg(t.selStart).arg(t.selEnd ? t.selEnd - 1 : 0);
        s.indexBase = 0;
        s.notes = t.notes;
        out.push_back(std::move(s));
    }
    return out;
}

std::vector<const ITool*> Workspace::analysisTools() const {
    std::vector<const ITool*> out;
    for (const auto& t : m_registry.tools()) out.push_back(t.get());
    return out;
}

void Workspace::requestApproval(int, const ActionRequest& request, std::function<void(bool, QString)> answer) {
    if (m_options.allowed.count(request.kind)) {
        answer(true, {});
        return;
    }
    answer(false, QStringLiteral("headless mode does not allow agents to %1 (start bitdigger-mcp with --allow).")
                      .arg(QLatin1String(agent::actionKindName(request.kind))));
}

bool Workspace::addTabNote(int tabId, const QString& text, const QString& author) {
    Tab* t = tab(tabId);
    if (!t) return false;
    t->notes << QStringLiteral("%1 %2: %3").arg(QDate::currentDate().toString(Qt::ISODate), author, text);
    return true;
}

QJsonArray Workspace::extraToolDefinitions() const {
    auto def = [](const char* name, const char* title, const QString& description, QJsonObject props, QStringList required) {
        return QJsonObject{{"name", QLatin1String(name)},
                           {"title", QLatin1String(title)},
                           {"description", description},
                           {"inputSchema", QJsonObject{{"type", "object"}, {"properties", props}, {"required", QJsonArray::fromStringList(required)}}},
                           {"annotations", QJsonObject{{"readOnlyHint", true}, {"openWorldHint", false}}}};
    };
    return QJsonArray{
        def("open_file", "Open file",
            QStringLiteral("Opens a file as a new tab (headless mode). Paths are relative to %1; files outside it cannot "
                           "be opened.").arg(QDir::toNativeSeparators(m_options.root)),
            {{"path", QJsonObject{{"type", "string"}, {"description", "File path"}}}}, {"path"}),
        def("close_tab", "Close tab", QStringLiteral("Closes a tab (headless mode)."),
            {{"tab", QJsonObject{{"type", "integer"}, {"description", "Tab id"}}}}, {"tab"}),
    };
}

std::optional<std::variant<CallResult, agent::CallJob, ActionRequest>> Workspace::prepareExtra(const QString& name, const QJsonObject& args) {
    if (name == QLatin1String("open_file")) {
        const QString asked = args.value("path").toString();
        if (asked.isEmpty()) return fail(QStringLiteral("Give a path."));
        const QFileInfo info(QDir(m_options.root).filePath(asked));
        const QString canonical = info.canonicalFilePath();
        const QString root = QFileInfo(m_options.root).canonicalFilePath();
        if (canonical.isEmpty() || !info.isFile()) return fail(QStringLiteral("No file %1.").arg(asked));
        if (!(canonical + QLatin1Char('/')).startsWith(root + QLatin1Char('/')) || canonical == root)
            return fail(QStringLiteral("%1 is outside the folder agents may open (%2).").arg(asked, QDir::toNativeSeparators(root)));
        QString error;
        const int id = openFile(canonical, &error);
        if (!id) return fail(QStringLiteral("Cannot open %1: %2").arg(asked, error));
        const Tab* t = tab(id);
        return ok(QStringLiteral("Opened tab %1 \"%2\": %3 bits (%4 bytes).").arg(id).arg(t->title).arg(t->source->bitSize()).arg(t->source->bitSize() / 8),
                  QStringLiteral("tab %1").arg(id));
    }
    if (name == QLatin1String("close_tab")) {
        const auto id = uintValue(args, "tab");
        const auto it = std::find_if(m_tabs.begin(), m_tabs.end(), [&](const Tab& t) { return id && t.id == static_cast<int>(*id); });
        if (it == m_tabs.end()) return fail(QStringLiteral("There is no such tab."));
        m_tabs.erase(it);
        if (m_current == static_cast<int>(*id)) m_current = m_tabs.empty() ? 0 : m_tabs.back().id;
        return ok(QStringLiteral("Closed tab %1.").arg(*id), QStringLiteral("closed"));
    }
    return std::nullopt;
}

std::variant<CallResult, ActionRequest> Workspace::prepareAction(const QString& name, const QJsonObject& args) {
    QString err;
    auto snap = agent::findTab(args, *this, &err);
    if (!snap) return fail(err);
    const int id = snap->id;
    ActionRequest req;
    req.kind = ActionKind::View;
    auto gone = [id] { return fail(QStringLiteral("Tab %1 was closed.").arg(id)); };

    if (name == QLatin1String("switch_tab")) {
        req.title = QStringLiteral("Switch to tab %1").arg(id);
        req.apply = [this, id, gone](std::any&) {
            if (!tab(id)) return gone();
            m_current = id;
            return ok(QStringLiteral("Tab %1 is current.").arg(id), QStringLiteral("tab %1").arg(id));
        };
        return req;
    }
    if (name == QLatin1String("set_view")) {
        const auto columns = uintValue(args, "columns");
        const auto shift = uintValue(args, "shift");
        if (!columns && !shift) return fail(QStringLiteral("Give columns or shift (the format has no meaning without a window)."));
        if (columns && (*columns == 0 || *columns > (1u << 20))) return fail(QStringLiteral("columns must be 1 to 1048576."));
        req.title = QStringLiteral("Lay out tab %1 in rows").arg(id);
        req.apply = [this, id, columns, shift, gone](std::any&) {
            Tab* t = tab(id);
            if (!t) return gone();
            if (columns) t->geometry.rowBits = *columns;
            if (shift) t->geometry.shift = *shift;
            m_current = id;
            return ok(QStringLiteral("Tab %1: rows of %2 bits, shift %3: %4 rows.").arg(id).arg(t->geometry.rowBits).arg(t->geometry.shift).arg(t->geometry.rowCount()),
                      QStringLiteral("%1 bits per row").arg(t->geometry.rowBits));
        };
        return req;
    }
    if (name == QLatin1String("select")) {
        const QString mode = args.value("mode").toString();
        const RowGeometry g = snap->geometry;
        BitPos a = 0, b = 0;
        if (mode == QLatin1String("bits")) {
            a = uintValue(args, "start").value_or(0);
            b = a + uintValue(args, "length").value_or(1);
        } else if (mode == QLatin1String("rows") || mode == QLatin1String("columns")) {
            const std::uint64_t first = uintValue(args, "first_row").value_or(0);
            const std::uint64_t rows = uintValue(args, "rows").value_or(g.rowCount() > first ? g.rowCount() - first : 0);
            a = g.rowStart(first);
            b = g.rowStart(first + rows);
        } else {
            return fail(QStringLiteral("mode must be bits, rows or columns."));
        }
        b = std::min<BitPos>(b, snap->source->bitSize());
        if (a >= b) return fail(QStringLiteral("The range is outside the data."));
        req.title = QStringLiteral("Select bits %1-%2 of tab %3").arg(a).arg(b - 1).arg(id);
        req.apply = [this, id, a, b, gone](std::any&) {
            Tab* t = tab(id);
            if (!t) return gone();
            t->hasSelection = true;
            t->selStart = a;
            t->selEnd = b;
            return ok(QStringLiteral("Selected bits %1-%2 of tab %3 (the range \"selection\" refers to).").arg(a).arg(b - 1).arg(id),
                      QStringLiteral("selected"));
        };
        return req;
    }
    if (name == QLatin1String("go_to")) {
        return ok(QStringLiteral("Nothing to scroll in headless mode."), QStringLiteral("no window"));
    }
    if (name == QLatin1String("set_fields")) {
        std::vector<FieldRef> fields;
        for (const QJsonValue& v : args.value("fields").toArray()) {
            const QJsonObject o = v.toObject();
            const auto off = uintValue(o, "offset");
            const auto len = uintValue(o, "length");
            if (o.value("name").toString().isEmpty() || !off || !len || *len == 0) return fail(QStringLiteral("Each field needs a name, an offset and a length."));
            fields.push_back({o.value("name").toString().toStdString(), *off, *len});
        }
        if (fields.empty()) return fail(QStringLiteral("Give at least one field."));
        const bool replace = args.value("replace").toBool();
        req.title = QStringLiteral("Set fields of tab %1").arg(id);
        req.apply = [this, id, fields, replace, gone](std::any&) {
            Tab* t = tab(id);
            if (!t) return gone();
            if (replace) t->fields.clear();
            for (const FieldRef& f : fields) {
                auto same = std::find_if(t->fields.begin(), t->fields.end(), [&](const FieldRef& x) { return x.name == f.name; });
                if (same != t->fields.end()) *same = f;
                else t->fields.push_back(f);
            }
            return ok(QStringLiteral("Tab %1 has %2 fields.").arg(id).arg(t->fields.size()), QStringLiteral("%1 fields").arg(t->fields.size()));
        };
        return req;
    }
    if (name == QLatin1String("add_bookmark")) {
        const auto start = uintValue(args, "start");
        if (!start || *start >= snap->source->bitSize()) return fail(QStringLiteral("start must be inside the data."));
        const QString bname = args.value("name").toString();
        const std::uint64_t length = std::max<std::uint64_t>(1, uintValue(args, "length").value_or(1));
        const QString note = args.value("note").toString();
        req.title = QStringLiteral("Bookmark %1 in tab %2").arg(bname).arg(id);
        req.apply = [this, id, bname, start, length, note, gone](std::any&) {
            Tab* t = tab(id);
            if (!t) return gone();
            t->bookmarks.emplace_back(bname, *start, length, note);
            return ok(QStringLiteral("Bookmark \"%1\" added (tab %2 has %3).").arg(bname).arg(id).arg(t->bookmarks.size()), bname);
        };
        return req;
    }
    if (name == QLatin1String("open_tool_output")) {
        auto setup = agent::toolCallSetup(args, *snap, *this, &err);
        if (!setup) return fail(err);
        auto shot = std::make_shared<agent::TabSnapshot>(std::move(*snap));
        const agent::ToolCallSetup st = *setup;
        req.kind = ActionKind::Create;
        req.title = QStringLiteral("Open the output of %1 as a tab").arg(QString::fromStdString(st.tool->info().name));
        req.compute = [st, shot](JobControl& control) -> std::any { return agent::runTool(st, *shot, control); };
        const bool reports = m_options.policy.allowToolReports;
        req.apply = [this, st, shot, reports](std::any& computed) {
            const auto& run = std::any_cast<const agent::ToolRun&>(computed);
            const QString toolName = QString::fromStdString(st.tool->info().name);
            QString report = QString::fromStdString(run.report).left(4000);
            if (!run.bits) return ok(QStringLiteral("%1 produced no output data.%2").arg(toolName, reports ? QStringLiteral("\nReport:\n") + report : QString()),
                                     QStringLiteral("no output"));
            Tab t;
            t.title = QStringLiteral("%1 of %2").arg(run.outputName.empty() ? toolName : QString::fromStdString(run.outputName), shot->title);
            t.origin = QStringLiteral("%1 applied to %2 by an AI agent").arg(toolName, shot->title);
            t.source = run.bits;
            t.geometry = RowGeometry{run.bits->bitSize(), run.rowBits ? run.rowBits : 8, 0};
            if (!run.rowLengths.empty()) t.lengths = makePacketLengths(t.geometry.rowBits, run.rowLengths);
            const int newId = addTab(std::move(t));
            QString text = QStringLiteral("Opened tab %1: %2 bits%3.").arg(newId).arg(run.bits->bitSize())
                               .arg(run.rowBits ? QStringLiteral(", rows of %1 bits").arg(run.rowBits) : QString());
            if (reports && !report.isEmpty()) text += QStringLiteral("\nReport:\n") + report;
            return ok(text, QStringLiteral("opened tab %1").arg(newId));
        };
        return req;
    }
    if (name == QLatin1String("set_packet_lengths")) {
        req.kind = ActionKind::Create;
        if (args.value("clear").toBool()) {
            req.title = QStringLiteral("Clear packet lengths of tab %1").arg(id);
            req.apply = [this, id, gone](std::any&) {
                Tab* t = tab(id);
                if (!t) return gone();
                t->lengths.reset();
                return ok(QStringLiteral("Tab %1 has no packet lengths now.").arg(id), QStringLiteral("cleared"));
            };
            return req;
        }
        const std::string fieldName = args.value("field").toString().toStdString();
        const auto f = std::find_if(snap->fields.begin(), snap->fields.end(), [&](const FieldRef& x) { return x.name == fieldName; });
        if (f == snap->fields.end()) return fail(QStringLiteral("Tab %1 has no field \"%2\".").arg(id).arg(QString::fromStdString(fieldName)));
        const QString unit = args.value("unit").toString(QStringLiteral("bytes"));
        const std::uint64_t unitBits = unit == QLatin1String("bits") ? 1 : unit == QLatin1String("words16") ? 16 : unit == QLatin1String("words32") ? 32 : 8;
        const QString from = args.value("counts_from").toString();
        const LengthBase base = from == QLatin1String("field_start") ? LengthBase::FieldStart
                                : from == QLatin1String("field_end") ? LengthBase::FieldEnd : LengthBase::RowStart;
        const bool little = args.value("little_endian").toBool();
        const long long add = static_cast<long long>(args.value("add_bytes").toDouble());
        const std::uint64_t offset = f->offset, length = f->length;
        req.title = QStringLiteral("Set packet lengths of tab %1 from field %2").arg(id).arg(QString::fromStdString(fieldName));
        req.apply = [this, id, offset, length, unitBits, little, base, add, gone](std::any&) {
            Tab* t = tab(id);
            if (!t) return gone();
            t->lengths = lengthsFromField(*t->source, t->geometry, offset, length, unitBits, little, base, add);
            return ok(QStringLiteral("Tab %1: %2 rows are packets now.").arg(id).arg(t->lengths->bits.size()), QStringLiteral("lengths set"));
        };
        return req;
    }
    if (name == QLatin1String("add_python_tool")) return fail(QStringLiteral("Python tools need the BitDigger window (not headless mode)."));
    return fail(QStringLiteral("Unknown action \"%1\".").arg(name));
}

} // namespace bd::headless
