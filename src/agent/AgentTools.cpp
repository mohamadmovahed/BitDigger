// SPDX-License-Identifier: GPL-3.0-or-later
#include "agent/AgentTools.h"

#include "core/Analysis.h"
#include "core/Autocorrelation.h"
#include "core/BitWriter.h"
#include "core/Compare.h"
#include "core/ColumnStats.h"
#include "core/FrameFinder.h"
#include "core/Signatures.h"
#include "agent/Knowledge.h"
#include "core/ResultStore.h"
#include "core/Search.h"

#include <QBuffer>
#include <QImage>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <optional>
#include <unordered_map>

namespace bd::agent {

namespace {

// ---- limits ------------------------------------------------------------------------------------------
constexpr std::uint64_t kMaxTextBits = 1 << 17;          ///< raw bits in one reply, whatever the policy
constexpr std::uint64_t kMaxRows = 512;                  ///< read_rows
constexpr std::uint64_t kStatsScanBits = std::uint64_t{1} << 30; ///< bit_statistics scans at most 128 MB
constexpr std::uint64_t kAutocorrBits = std::uint64_t{1} << 26;  ///< autocorrelation sample (8 MB)
constexpr std::uint64_t kMaxLag = std::uint64_t{1} << 22;
constexpr std::uint64_t kPreviewBits = 512;              ///< run_analysis_tool output preview

QString pct(double f) {
    return QString::number(f * 100.0, 'f', 1) + QStringLiteral(" %");
}

CallResult error(const QString& text) {
    return {text, true, QStringLiteral("error: ") + text.section(QLatin1Char('\n'), 0, 0)};
}

// ---- JSON schema helpers -----------------------------------------------------------------------------

QJsonObject prop(const char* type, const QString& description) {
    return {{"type", QLatin1String(type)}, {"description", description}};
}
QJsonObject intProp(const QString& description, std::int64_t min = 0) {
    QJsonObject o = prop("integer", description);
    o["minimum"] = static_cast<qint64>(min);
    return o;
}

QJsonObject tabProp() {
    return intProp(QStringLiteral("Tab id from list_tabs. Omit for the tab the user is looking at."), 0);
}
void addRange(QJsonObject& props) {
    props["start"] = intProp(QStringLiteral("First bit (0-based). Default 0."));
    props["length"] = intProp(QStringLiteral("Number of bits. Default: to the end of the data."), 1);
    props["selection"] = prop("boolean", QStringLiteral("Use the user's current selection as the range (overrides start/length)."));
}

QJsonObject tool(const char* name, const char* title, const QString& description, QJsonObject props,
                 QStringList required = {}) {
    QJsonObject schema{{"type", "object"}, {"properties", props}};
    if (!required.isEmpty()) schema["required"] = QJsonArray::fromStringList(required);
    return QJsonObject{{"name", QLatin1String(name)},
                       {"title", QLatin1String(title)},
                       {"description", description},
                       {"inputSchema", schema},
                       {"annotations", QJsonObject{{"title", QLatin1String(title)},
                                                   {"readOnlyHint", true},
                                                   {"destructiveHint", false},
                                                   {"openWorldHint", false}}}};
}

/// A tool that changes something: shown to clients as not read-only.
QJsonObject action(const char* name, const char* title, const QString& description, QJsonObject props,
                   QStringList required = {}) {
    QJsonObject t = tool(name, title, description, std::move(props), std::move(required));
    t["annotations"] = QJsonObject{{"title", QLatin1String(title)},
                                   {"readOnlyHint", false},
                                   {"destructiveHint", false},
                                   {"openWorldHint", false}};
    return t;
}

// ---- argument access ---------------------------------------------------------------------------------

std::optional<std::int64_t> intArg(const QJsonObject& a, const char* key) {
    const QJsonValue v = a.value(QLatin1String(key));
    if (v.isDouble()) return static_cast<std::int64_t>(std::llround(v.toDouble()));
    if (v.isString()) {
        bool ok = false;
        const qlonglong n = v.toString().trimmed().toLongLong(&ok, 0);
        if (ok) return n;
    }
    return std::nullopt;
}
std::uint64_t uintArg(const QJsonObject& a, const char* key, std::uint64_t fallback) {
    const auto v = intArg(a, key);
    return v && *v >= 0 ? static_cast<std::uint64_t>(*v) : fallback;
}
bool boolArg(const QJsonObject& a, const char* key, bool fallback) {
    const QJsonValue v = a.value(QLatin1String(key));
    if (v.isBool()) return v.toBool();
    if (v.isDouble()) return v.toDouble() != 0;
    if (v.isString()) return v.toString() == QLatin1String("true") || v.toString() == QLatin1String("1");
    return fallback;
}

/// The tab an argument names (or the current one).
std::optional<TabSnapshot> findTabImpl(const QJsonObject& a, const Workspace& ws, QString* err) {
    auto tabs = ws.tabs();
    if (tabs.empty()) {
        *err = QStringLiteral("No data is open in BitDigger. Ask the user to open a file.");
        return std::nullopt;
    }
    if (const auto id = intArg(a, "tab")) {
        for (auto& t : tabs)
            if (t.id == *id) return std::move(t);
        *err = QStringLiteral("There is no tab %1. Call list_tabs for the open tabs.").arg(*id);
        return std::nullopt;
    }
    for (auto& t : tabs)
        if (t.current) return std::move(t);
    return std::move(tabs.front());
}

struct Range {
    BitPos start = 0;
    std::uint64_t length = 0;
    BitPos end() const { return start + length; }
};

std::optional<Range> rangeArg(const QJsonObject& a, const TabSnapshot& t, QString* err) {
    const std::uint64_t size = t.source->bitSize();
    if (boolArg(a, "selection", false)) {
        if (!t.hasSelection) {
            *err = QStringLiteral("The user has nothing selected in tab %1.").arg(t.id);
            return std::nullopt;
        }
        return Range{t.selectionStart, t.selectionEnd - t.selectionStart};
    }
    const std::uint64_t start = uintArg(a, "start", 0);
    if (start >= size) {
        *err = QStringLiteral("start %1 is past the end of the data (%2 bits).").arg(start).arg(size);
        return std::nullopt;
    }
    const std::uint64_t length = std::min(uintArg(a, "length", size - start), size - start);
    if (length == 0) {
        *err = QStringLiteral("The range is empty.");
        return std::nullopt;
    }
    return Range{start, length};
}

QString rangeText(const Range& r) {
    return QStringLiteral("bits %1-%2 (%3 bits)").arg(r.start).arg(r.end() - 1).arg(r.length);
}

/// Empty when the policy lets the agent read these raw bits.
QString rawCheck(const TabSnapshot& t, const std::vector<Range>& ranges, const DataPolicy& p) {
    using L = DataPolicy::Level;
    if (p.level == L::StatisticsOnly) {
        return QStringLiteral("The user's data policy allows statistics only: raw bits cannot be read. Use "
                              "tab_summary, bit_statistics, column_statistics, autocorrelation, search_pattern or "
                              "run_analysis_tool, or ask the user to allow raw bits in BitDigger's AI Agents panel.");
    }
    std::uint64_t total = 0;
    for (const Range& r : ranges) total += r.length;
    if (p.level == L::Limited && total > p.maxBitsPerCall) {
        return QStringLiteral("The user's data policy allows at most %1 raw bits per call; this asks for %2. Read "
                              "a smaller range.").arg(p.maxBitsPerCall).arg(total);
    }
    if (total > kMaxTextBits) {
        return QStringLiteral("At most %1 bits can be returned in one call; this asks for %2.").arg(kMaxTextBits).arg(total);
    }
    if (p.level == L::Limited && p.selectionOnly) {
        if (!t.hasSelection) {
            return QStringLiteral("The user's data policy allows raw bits only from inside their selection, and "
                                  "nothing is selected in tab %1.").arg(t.id);
        }
        for (const Range& r : ranges) {
            if (r.start < t.selectionStart || r.end() > t.selectionEnd) {
                return QStringLiteral("The user's data policy allows raw bits only from inside their selection "
                                      "(bits %1-%2).").arg(t.selectionStart).arg(t.selectionEnd - 1);
            }
        }
    }
    return {};
}

// ---- bit text ----------------------------------------------------------------------------------------

QString binaryText(const BitSource& s, BitPos pos, std::uint64_t n, bool group = true) {
    QString out;
    out.reserve(static_cast<qsizetype>(n + n / 8));
    for (std::uint64_t i = 0; i < n; ++i) {
        if (group && i && i % 8 == 0) out += QLatin1Char(' ');
        out += readBit(s, pos + i) ? QLatin1Char('1') : QLatin1Char('0');
    }
    return out;
}

/// Hex nibbles from `pos`; a tail of fewer than 4 bits is added in binary ("... +101b").
QString hexText(const BitSource& s, BitPos pos, std::uint64_t n, bool group = true) {
    static const char digits[] = "0123456789ABCDEF";
    QString out;
    const std::uint64_t nibbles = n / 4;
    for (std::uint64_t i = 0; i < nibbles; ++i) {
        if (group && i && i % 2 == 0) out += QLatin1Char(' ');
        out += QLatin1Char(digits[readBits(s, pos + i * 4, 4)]);
    }
    if (n % 4) {
        out += QStringLiteral(" +") + binaryText(s, pos + nibbles * 4, n % 4, false) + QLatin1Char('b');
    }
    return out;
}

QString bitsAsHexOrBinary(const std::string& bits) {
    if (bits.size() % 4 != 0) return QString::fromStdString(bits);
    static const char digits[] = "0123456789ABCDEF";
    QString out = QStringLiteral("0x");
    for (std::size_t i = 0; i < bits.size(); i += 4) {
        int v = 0;
        for (int k = 0; k < 4; ++k) v = v * 2 + (bits[i + static_cast<std::size_t>(k)] == '1');
        out += QLatin1Char(digits[v]);
    }
    return out;
}

// ---- statistics --------------------------------------------------------------------------------------

struct BitStats {
    std::uint64_t bits = 0, ones = 0, transitions = 0;
    std::uint64_t longestZeros = 0, longestOnes = 0;
    BitPos longestZerosAt = 0, longestOnesAt = 0;
};

BitStats bitStats(const BitSource& s, BitPos start, std::uint64_t n, JobControl& control) {
    BitStats st;
    st.bits = n;
    control.setTotal(n);
    bool prev = false;
    std::uint64_t run = 0;
    BitPos runStart = start;
    for (std::uint64_t i = 0; i < n;) {
        if (control.cancelled()) break;
        const unsigned take = static_cast<unsigned>(std::min<std::uint64_t>(64, n - i));
        const std::uint64_t w = readBits(s, start + i, take);
        st.ones += static_cast<std::uint64_t>(std::popcount(w));
        for (unsigned k = 0; k < take; ++k) {
            const bool b = (w >> (take - 1 - k)) & 1u;
            const BitPos pos = start + i + k;
            if (i + k > 0 && b != prev) {
                ++st.transitions;
                run = 0;
                runStart = pos;
            }
            ++run;
            if (b && run > st.longestOnes) {
                st.longestOnes = run;
                st.longestOnesAt = runStart;
            } else if (!b && run > st.longestZeros) {
                st.longestZeros = run;
                st.longestZerosAt = runStart;
            }
            prev = b;
        }
        i += take;
        control.advance(take);
    }
    return st;
}

struct ByteStats {
    std::uint64_t bytes = 0;
    double entropy = 0;
    std::vector<std::pair<int, std::uint64_t>> top; ///< value, count
};

ByteStats byteStats(const BitSource& s, BitPos start, std::uint64_t n, std::size_t topCount) {
    ByteStats b;
    std::uint64_t hist[256] = {};
    b.bytes = n / 8;
    for (std::uint64_t i = 0; i < b.bytes; ++i) ++hist[readBits(s, start + i * 8, 8)];
    for (std::uint64_t c : hist) {
        if (c) {
            const double p = double(c) / double(b.bytes);
            b.entropy -= p * std::log2(p);
        }
    }
    for (int v = 0; v < 256; ++v)
        if (hist[v]) b.top.emplace_back(v, hist[v]);
    std::sort(b.top.begin(), b.top.end(), [](auto& x, auto& y) { return x.second > y.second; });
    if (b.top.size() > topCount) b.top.resize(topCount);
    return b;
}

QString lengthsText(const PacketLengths& l, std::uint64_t rows) {
    std::map<std::uint64_t, std::uint64_t> counts;
    std::uint64_t lo = ~std::uint64_t{0}, hi = 0;
    for (std::uint64_t r = 0; r < rows; ++r) {
        const std::uint64_t b = l.at(r);
        lo = std::min(lo, b);
        hi = std::max(hi, b);
        ++counts[b];
    }
    if (rows == 0) return QStringLiteral("none");
    auto common = std::max_element(counts.begin(), counts.end(), [](auto& a, auto& b) { return a.second < b.second; });
    auto bytes = [](std::uint64_t bits) {
        return bits % 8 ? QStringLiteral("%1 bits").arg(bits) : QStringLiteral("%1 bytes").arg(bits / 8);
    };
    return QStringLiteral("%1 packets of %2 to %3, most common %4 (%5 packets), %6 different lengths")
        .arg(rows)
        .arg(bytes(lo), bytes(hi), bytes(common->first))
        .arg(common->second)
        .arg(counts.size());
}

QString tabLine(const TabSnapshot& t) {
    QString s = QStringLiteral("tab %1%2 \"%3\": %4 bits (%5 bytes), columns %6, shift %7, %8 rows")
                    .arg(t.id)
                    .arg(t.current ? QStringLiteral(" (current)") : QString(), t.title)
                    .arg(t.source->bitSize())
                    .arg(t.source->bitSize() / 8)
                    .arg(t.geometry.rowBits)
                    .arg(t.geometry.shift)
                    .arg(t.geometry.rowCount());
    if (!t.fields.empty()) s += QStringLiteral(", %1 fields").arg(t.fields.size());
    if (t.lengths) s += QStringLiteral(", rows are packets with known lengths");
    if (t.hasSelection) s += QStringLiteral(", selection: bits %1-%2").arg(t.selectionStart).arg(t.selectionEnd - 1);
    return s;
}

// ---- autocorrelation peaks ---------------------------------------------------------------------------

struct Peak {
    std::uint64_t lag;
    double value;
};

std::vector<Peak> findPeaks(const std::vector<double>& r, std::size_t count, std::uint64_t minLag) {
    std::vector<Peak> peaks;
    for (std::size_t k = std::max<std::size_t>(1, minLag); k + 1 < r.size(); ++k) {
        if (r[k] > r[k - 1] && r[k] >= r[k + 1]) peaks.push_back({k, r[k]});
    }
    std::sort(peaks.begin(), peaks.end(), [](const Peak& a, const Peak& b) { return a.value > b.value; });
    if (peaks.size() > count) peaks.resize(count);
    return peaks;
}

// ---- analysis tools ----------------------------------------------------------------------------------

QString typeName(ParamDef::Type t) {
    switch (t) {
    case ParamDef::Type::Integer: return QStringLiteral("integer");
    case ParamDef::Type::Boolean: return QStringLiteral("boolean");
    case ParamDef::Type::Choice: return QStringLiteral("choice");
    case ParamDef::Type::Text: return QStringLiteral("text");
    case ParamDef::Type::Field: return QStringLiteral("field");
    case ParamDef::Type::SaveFile: return QStringLiteral("file (not available to agents; always empty)");
    case ParamDef::Type::Pattern: return QStringLiteral("bit pattern");
    }
    return {};
}

QString paramText(const ParamDef& d) {
    QString s = QStringLiteral("  - %1 (%2): %3").arg(QString::fromStdString(d.id), typeName(d.type),
                                                    QString::fromStdString(d.label));
    switch (d.type) {
    case ParamDef::Type::Integer:
        s += QStringLiteral(". Default %1, range %2..%3").arg(d.defaultValue).arg(d.min).arg(d.max);
        break;
    case ParamDef::Type::Boolean:
        s += QStringLiteral(". Default %1").arg(d.defaultValue ? QStringLiteral("true") : QStringLiteral("false"));
        break;
    case ParamDef::Type::Choice: {
        QStringList c;
        for (std::size_t i = 0; i < d.choices.size(); ++i)
            c << QStringLiteral("%1=\"%2\"").arg(i).arg(QString::fromStdString(d.choices[i]));
        s += QStringLiteral(". Default %1. Index or name of: %2").arg(d.defaultValue).arg(c.join(QStringLiteral(", ")));
        break;
    }
    case ParamDef::Type::Field:
        s += QStringLiteral(". Index or name of a field of the tab");
        break;
    case ParamDef::Type::Text:
    case ParamDef::Type::Pattern:
        if (!d.defaultText.empty()) s += QStringLiteral(". Default \"%1\"").arg(QString::fromStdString(d.defaultText));
        break;
    case ParamDef::Type::SaveFile:
        break;
    }
    if (!d.tooltip.empty()) s += QStringLiteral(". ") + QString::fromStdString(d.tooltip);
    return s;
}

QString toolDetails(const ITool& t) {
    const ToolInfo info = t.info();
    QString s = QStringLiteral("%1 — %2 [%3]\n%4\n").arg(QString::fromStdString(info.id), QString::fromStdString(info.name),
                                                       QString::fromStdString(info.category),
                                                       QString::fromStdString(info.description));
    const auto defs = t.params();
    if (defs.empty()) {
        s += QStringLiteral("Parameters: none\n");
    } else {
        s += QStringLiteral("Parameters:\n");
        for (const ParamDef& d : defs) s += paramText(d) + QLatin1Char('\n');
    }
    return s;
}

const ITool* findAnalysisTool(const Workspace& ws, const QString& id) {
    for (const ITool* t : ws.analysisTools())
        if (QString::fromStdString(t->info().id) == id) return t;
    return nullptr;
}

QString outputStatistics(const BitSource& data) {
    JobControl c2;
    const std::uint64_t scan = std::min(data.bitSize(), kStatsScanBits);
    const BitStats st = bitStats(data, 0, scan, c2);
    const ByteStats b = byteStats(data, 0, std::min<std::uint64_t>(scan, std::uint64_t{1} << 26), 4);
    return QStringLiteral("Output statistics: ones %1, byte entropy %2 bits per byte, longest run of 0s %3, of 1s %4\n")
        .arg(pct(double(st.ones) / double(std::max<std::uint64_t>(1, st.bits))))
        .arg(b.entropy, 0, 'f', 3)
        .arg(st.longestZeros)
        .arg(st.longestOnes);
}

/// Bits as 0/1 bytes (for transforms).
std::vector<std::uint8_t> unpack(const BitSource& s, BitPos start, std::uint64_t n) {
    std::vector<std::uint8_t> v(n);
    for (std::uint64_t i = 0; i < n; i += 64) {
        const unsigned take = static_cast<unsigned>(std::min<std::uint64_t>(64, n - i));
        const std::uint64_t w = readBits(s, start + i, take);
        for (unsigned k = 0; k < take; ++k) v[i + k] = static_cast<std::uint8_t>((w >> (take - 1 - k)) & 1u);
    }
    return v;
}

std::shared_ptr<const BitSource> pack(const std::vector<std::uint8_t>& bits, const char* name) {
    BitWriter w;
    for (std::uint8_t b : bits) w.writeBit(b != 0);
    return w.finish(name);
}

/// How much structure a bit sequence shows: byte entropy, and the strongest autocorrelation peak (in noise units)
/// at lags 8..4096.
struct Structure {
    double entropy = 8;
    double peakZ = 0;
    std::uint64_t peakLag = 0;
    std::uint64_t patternHits = 0;
};

Structure structureOf(const BitSource& s, const std::optional<BitPattern>& pattern) {
    Structure st;
    const std::uint64_t n = s.bitSize();
    st.entropy = byteStats(s, 0, n, 1).entropy;
    if (n >= 2048) {
        JobControl c;
        const PackedBits bits = packBits(s, {DiffRun{0, n}}, n);
        const auto r = autocorrelation(bits, std::min<std::uint64_t>(4096, n / 4), c, 1, true);
        const double noise = 1.0 / std::sqrt(double(n));
        for (std::size_t k = 8; k < r.size(); ++k)
            if (r[k] / noise > st.peakZ) {
                st.peakZ = r[k] / noise;
                st.peakLag = k;
            }
    }
    if (pattern) {
        ResultStore store;
        PatternSearchOptions o;
        o.pattern = *pattern;
        o.maxErrors = static_cast<unsigned>(pattern->size() / 16);
        o.maxHits = 1'000'000;
        JobControl c;
        searchPattern(s, o, store, c);
        st.patternHits = store.size();
    }
    return st;
}

} // namespace

// ---- public helpers ----------------------------------------------------------------------------------

const char* actionKindName(ActionKind kind) {
    switch (kind) {
    case ActionKind::View: return "change the view";
    case ActionKind::Create: return "create tabs and packet lengths";
    case ActionKind::Code: return "add Python tools";
    case ActionKind::Memory: return "write notes and lessons";
    }
    return "";
}

bool isActionTool(const QString& name) {
    static const QStringList names{"switch_tab", "set_view", "select", "go_to", "set_fields", "add_bookmark",
                                   "open_tool_output", "set_packet_lengths", "add_python_tool", "save_signature", "add_note"};
    return names.contains(name);
}

std::optional<TabSnapshot> findTab(const QJsonObject& args, const Workspace& ws, QString* error) {
    QString e;
    auto t = findTabImpl(args, ws, &e);
    if (!t && error) *error = e;
    return t;
}

std::optional<ToolCallSetup> toolCallSetup(const QJsonObject& args, const TabSnapshot& tab, const Workspace& ws, QString* err) {
    const QString id = args.value("tool").toString().trimmed();
    const ITool* t = findAnalysisTool(ws, id);
    if (!t) {
        *err = QStringLiteral("No tool \"%1\". Call list_analysis_tools for the ids.").arg(id);
        return std::nullopt;
    }
    auto r = rangeArg(args, tab, err);
    if (!r) return std::nullopt;
    QString perr;
    ParamValues values = paramValuesFromJson(t->params(), args.value("params").toObject(), &perr);
    if (!perr.isEmpty()) {
        *err = perr + QStringLiteral("\n\n") + toolDetails(*t);
        return std::nullopt;
    }
    ToolInput in{*tab.source, r->start, r->end(), tab.geometry, tab.fields};
    if (tab.lengths) in.rowLengths = &tab.lengths->bits;
    if (const std::string v = t->validate(values, in); !v.empty()) {
        *err = QString::fromStdString(v) + QStringLiteral("\n\n") + toolDetails(*t);
        return std::nullopt;
    }
    return ToolCallSetup{t, std::move(values), r->start, r->end()};
}

ToolRun runTool(const ToolCallSetup& setup, const TabSnapshot& tab, JobControl& control) {
    ToolInput in{*tab.source, setup.begin, setup.end, tab.geometry, tab.fields};
    if (tab.lengths) in.rowLengths = &tab.lengths->bits;
    in.indexBase = 0;
    BitWriter writer;
    ToolOutput out{writer, {}, {}, 0, {}};
    control.setTotal(setup.end - setup.begin);
    setup.tool->run(in, setup.values, out, control);
    ToolRun run;
    run.report = out.report;
    run.outputName = out.outputName;
    run.rowBits = out.rowBits;
    run.rowLengths = std::move(out.rowLengths);
    if (!control.cancelled() && writer.bitCount() > 0)
        run.bits = writer.finish(out.outputName.empty() ? setup.tool->info().name : out.outputName);
    // Counted, so tools agents write and keep using can be offered as permanent tools.
    recordToolRun(QString::fromStdString(setup.tool->info().id), true, !control.cancelled(), tab.title);
    return run;
}

// ---- policy ------------------------------------------------------------------------------------------

QString DataPolicy::describe() const {
    QString s;
    switch (level) {
    case Level::StatisticsOnly: s = QStringLiteral("statistics only (no raw bits)"); break;
    case Level::Limited:
        s = QStringLiteral("limited: up to %1 raw bits per call%2")
                .arg(maxBitsPerCall)
                .arg(selectionOnly ? QStringLiteral(", only from inside the user's selection") : QString());
        break;
    case Level::Full: s = QStringLiteral("full access to raw bits"); break;
    }
    if (!allowToolReports) s += QStringLiteral("; analysis tool reports hidden");
    if (level != Level::StatisticsOnly)
        s += allowImages ? (level == Level::Limited ? QStringLiteral("; pictures of up to %1 bits").arg(maxImageBits) : QStringLiteral("; pictures allowed"))
                         : QStringLiteral("; no pictures");
    return s;
}

// ---- parameters --------------------------------------------------------------------------------------

ParamValues paramValuesFromJson(const std::vector<ParamDef>& defs, const QJsonObject& json, QString* err) {
    ParamValues v;
    for (const ParamDef& d : defs) {
        if (d.type == ParamDef::Type::Text || d.type == ParamDef::Type::Pattern || d.type == ParamDef::Type::SaveFile)
            v.setText(d.id, d.type == ParamDef::Type::SaveFile ? std::string() : d.defaultText);
        else
            v.set(d.id, d.defaultValue);
    }
    for (auto it = json.begin(); it != json.end(); ++it) {
        const std::string key = it.key().toStdString();
        const auto d = std::find_if(defs.begin(), defs.end(), [&](const ParamDef& p) { return p.id == key; });
        if (d == defs.end()) {
            QStringList ids;
            for (const ParamDef& p : defs) ids << QString::fromStdString(p.id);
            if (err) *err = QStringLiteral("Unknown parameter \"%1\". Parameters: %2").arg(it.key(), ids.join(QStringLiteral(", ")));
            return {};
        }
        const QJsonValue val = it.value();
        switch (d->type) {
        case ParamDef::Type::Integer:
        case ParamDef::Type::Field: {
            std::optional<std::int64_t> n;
            if (val.isDouble()) n = static_cast<std::int64_t>(std::llround(val.toDouble()));
            else if (val.isString()) {
                bool ok = false;
                const qlonglong x = val.toString().toLongLong(&ok, 0);
                if (ok) n = x;
            }
            if (!n) {
                if (err) *err = QStringLiteral("Parameter \"%1\" needs a number.").arg(it.key());
                return {};
            }
            if (d->type == ParamDef::Type::Integer && (*n < d->min || *n > d->max)) {
                if (err) *err = QStringLiteral("Parameter \"%1\" must be between %2 and %3.").arg(it.key()).arg(d->min).arg(d->max);
                return {};
            }
            v.set(d->id, *n);
            break;
        }
        case ParamDef::Type::Boolean:
            v.set(d->id, val.isBool() ? val.toBool() : val.toDouble() != 0);
            break;
        case ParamDef::Type::Choice: {
            std::optional<std::int64_t> index;
            if (val.isDouble()) {
                index = static_cast<std::int64_t>(val.toDouble());
            } else {
                const QString want = val.toString().trimmed();
                for (std::size_t i = 0; i < d->choices.size() && !index; ++i)
                    if (QString::fromStdString(d->choices[i]).compare(want, Qt::CaseInsensitive) == 0) index = std::int64_t(i);
                for (std::size_t i = 0; i < d->choices.size() && !index; ++i)
                    if (!want.isEmpty() && QString::fromStdString(d->choices[i]).startsWith(want, Qt::CaseInsensitive))
                        index = std::int64_t(i);
            }
            if (!index || *index < 0 || *index >= static_cast<std::int64_t>(d->choices.size())) {
                if (err) *err = QStringLiteral("Parameter \"%1\" must be one of:\n%2").arg(it.key(), paramText(*d));
                return {};
            }
            v.set(d->id, *index);
            break;
        }
        case ParamDef::Type::Text:
        case ParamDef::Type::Pattern:
            v.setText(d->id, val.isString() ? val.toString().toStdString() : QString::number(val.toDouble(), 'g', 17).toStdString());
            break;
        case ParamDef::Type::SaveFile:
            if (!val.toString().isEmpty()) {
                if (err) *err = QStringLiteral("Agents cannot write files: leave \"%1\" out.").arg(it.key());
                return {};
            }
            break;
        }
    }
    return v;
}

// ---- definitions -------------------------------------------------------------------------------------

QJsonArray toolDefinitions() {
    QJsonArray tools;
    tools.append(tool("list_tabs", "List tabs",
                      QStringLiteral("Lists the data tabs open in BitDigger: id, title, size, the user's column width "
                                     "(bits per row), shift, fields, packet lengths and selection. Start here."),
                      {}));
    {
        QJsonObject p{{"tab", tabProp()}};
        tools.append(tool("tab_summary", "Tab summary",
                          QStringLiteral("Overview of one tab: size, rows, fields, packet lengths, selection, share of "
                                         "ones, byte entropy and an entropy profile along the data. Also states the "
                                         "user's data policy."),
                          p));
    }
    {
        QJsonObject p{{"tab", tabProp()}};
        addRange(p);
        p["format"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"hex", "binary"}},
                                  {"description", "hex (default) or binary"}};
        tools.append(tool("read_bits", "Read bits",
                          QStringLiteral("Raw bits of a range, as hex or binary lines with their bit offsets. Limited "
                                         "by the user's data policy; prefer the statistics tools for large ranges."),
                          p, {"start", "length"}));
    }
    {
        QJsonObject p{{"tab", tabProp()}};
        p["first_row"] = intProp(QStringLiteral("First row (0-based). Default 0."));
        p["rows"] = intProp(QStringLiteral("Number of rows, at most 512. Default 16."), 1);
        p["first_column"] = intProp(QStringLiteral("First bit inside each row. Default 0."));
        p["columns"] = intProp(QStringLiteral("Bits per row to show. Default: the whole row."), 1);
        p["row_bits"] = intProp(QStringLiteral("Row width in bits for this call; default: the tab's column width."), 1);
        p["shift"] = intProp(QStringLiteral("Bits before the first row for this call; default: the tab's shift."));
        p["format"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"hex", "binary"}},
                                  {"description", "hex (default when the width is a multiple of 4) or binary"}};
        tools.append(tool("read_rows", "Read rows",
                          QStringLiteral("Rows of the data laid out as frames (one line per row), like BitDigger's "
                                         "view. Good to compare headers of consecutive frames. Packet rows show only "
                                         "the packet's bits. Limited by the user's data policy."),
                          p));
    }
    {
        QJsonObject p{{"tab", tabProp()}};
        addRange(p);
        p["blocks"] = intProp(QStringLiteral("Parts of the entropy profile, 1..64. Default 16."), 1);
        tools.append(tool("bit_statistics", "Bit statistics",
                          QStringLiteral("Statistics of a range: share of ones, bit transitions, longest runs of 0s and "
                                         "1s (idle fill, padding), byte entropy (8 = random/encrypted/compressed or "
                                         "scrambled), most common byte values and an entropy profile."),
                          p));
    }
    {
        QJsonObject p{{"tab", tabProp()}};
        p["first_row"] = intProp(QStringLiteral("First row. Default 0."));
        p["max_rows"] = intProp(QStringLiteral("Rows to analyse, at most 1000000. Default 10000."), 2);
        p["row_bits"] = intProp(QStringLiteral("Row width in bits for this call; default: the tab's column width."), 1);
        p["shift"] = intProp(QStringLiteral("Bits before the first row for this call; default: the tab's shift."));
        p["detail_first_column"] = intProp(QStringLiteral("Also list per-column numbers from this bit (with detail_columns)."));
        p["detail_columns"] = intProp(QStringLiteral("How many columns to list in detail, at most 256."), 1);
        tools.append(tool("column_statistics", "Column statistics",
                          QStringLiteral("With the data laid out in rows of row_bits, classifies every bit column: "
                                         "Constant (sync words, fixed header bits; with their value), Counter (frame "
                                         "counters), Random (scrambled/encrypted payload) or Varying. Use it once the "
                                         "row width matches the frame length."),
                          p));
    }
    {
        QJsonObject p{{"tab", tabProp()}};
        addRange(p);
        p["max_lag"] = intProp(QStringLiteral("Largest lag in bits (at most 4194304). Default: 65536 or half the range."), 2);
        p["peaks"] = intProp(QStringLiteral("Number of peaks to list, 1..50. Default 10."), 1);
        p["min_lag"] = intProp(QStringLiteral("Ignore lags below this. Default 2."), 1);
        p["remove_mean"] = prop("boolean", QStringLiteral("Centre the bits on their mean first (default true)."));
        tools.append(tool("autocorrelation", "Autocorrelation",
                          QStringLiteral("Autocorrelation of the bits as ±1 (FFT). Peaks reveal frame periods: e.g. a "
                                         "sync word every 1504 bits gives peaks at 1504, 3008, ... Independent of the "
                                         "view's column width. Samples the first 64 Mbit of the range."),
                          p));
    }
    {
        QJsonObject p{{"tab", tabProp()}};
        p["pattern"] = prop("string", QStringLiteral("Hex with 0x (\"0x1ACFFC1D\", ? = don't-care nibble) or binary "
                                                     "(\"0111 1110\", x = don't-care bit)."));
        p["max_errors"] = intProp(QStringLiteral("Allowed bit errors (Hamming distance), 0..16. Default 0."));
        p["also_inverted"] = prop("boolean", QStringLiteral("Also find the inverted pattern."));
        p["byte_aligned"] = prop("boolean", QStringLiteral("Only at byte boundaries (default: any bit)."));
        p["max_hits"] = intProp(QStringLiteral("Stop after this many hits, at most 1000000. Default 100000."), 1);
        p["list"] = intProp(QStringLiteral("Hit positions to list, at most 200. Default 20."));
        addRange(p);
        tools.append(tool("search_pattern", "Search pattern",
                          QStringLiteral("Finds a bit pattern (sync word, header, magic number) anywhere in the bits. "
                                         "Returns the number of hits, the first positions, the most common distances "
                                         "between hits (frame length) and where hits fall in the tab's rows."),
                          p, {"pattern"}));
    }
    {
        QJsonObject p;
        p["query"] = prop("string", QStringLiteral("Only tools whose id, name, category or description contains this."));
        p["tool"] = prop("string", QStringLiteral("A tool id: show its description and every parameter."));
        tools.append(tool("list_analysis_tools", "List analysis tools",
                          QStringLiteral("BitDigger's analysis and decoding tools (CRC finder, descrambler search, "
                                         "frame sync, HDLC, line codes, Reed-Solomon, IPv4 search, DVB, ...), run "
                                         "with run_analysis_tool. Pass tool=<id> for its parameters."),
                          p));
    }
    {
        QJsonObject p{{"tab", tabProp()}};
        p["tool"] = prop("string", QStringLiteral("Tool id from list_analysis_tools."));
        p["params"] = QJsonObject{{"type", "object"},
                                  {"description", "Parameter values by id; missing ones take their defaults. Choices "
                                                  "by index or name."}};
        addRange(p);
        tools.append(tool("run_analysis_tool", "Run analysis tool",
                          QStringLiteral("Runs one of BitDigger's tools on a tab (with the tab's rows, fields and packet "
                                         "lengths) and returns its report plus statistics of its output (e.g. the "
                                         "entropy of descrambled data). The output is not kept as a tab."),
                          p, {"tool"}));
    }
    {
        QJsonObject p{{"tab", tabProp()}};
        addRange(p);
        p["max_period"] = intProp(QStringLiteral("Longest frame to consider, in bits. Default: 65536."), 16);
        tools.append(tool("find_frame_structure", "Find frame structure",
                          QStringLiteral("One call for the usual first question: the frame length (autocorrelation), "
                                         "where frames start (shift) and the sync word (bits constant in every frame), "
                                         "checked against the data, with a confidence. Apply a result with set_view "
                                         "(columns, shift) and set_fields."),
                          p));
    }

    {
        QJsonObject p{{"tab", tabProp()}};
        p["field"] = prop("string", QStringLiteral("A field name of the tab. Omit for all fields (or give offset and length)."));
        p["offset"] = intProp(QStringLiteral("Bit offset inside the row (instead of a field)."));
        p["length"] = intProp(QStringLiteral("Bits, 1..64 (with offset)."), 1);
        p["little_endian"] = prop("boolean", QStringLiteral("Read whole-byte values little endian."));
        p["first_row"] = intProp(QStringLiteral("First row. Default 0."));
        p["max_rows"] = intProp(QStringLiteral("Rows to read, at most 1000000. Default 100000."), 1);
        tools.append(tool("field_statistics", "Field statistics",
                          QStringLiteral("Values of a field across the rows: range, distinct values, the most common "
                                         "ones, whether it counts up (frame counter) or never decreases (timestamp), "
                                         "and whether it matches the packet lengths (a length field: \"length = "
                                         "value x 8 + 32 bits\"). Use it to name header fields."),
                          p));
    }
    {
        QJsonObject p{{"tab", tabProp()}};
        addRange(p);
        p["pattern"] = prop("string", QStringLiteral("A sync word to look for in every result (hex with 0x or binary): "
                                                     "transforms where it appears rank first."));
        p["sample_bits"] = intProp(QStringLiteral("Bits to transform from the start of the range, 4096..8388608. Default 1048576."), 4096);
        tools.append(tool("scan_transforms", "Scan transforms",
                          QStringLiteral("Tries the usual ways bits get disguised and ranks the results by structure: "
                                         "inversion, bit order in bytes, NRZ-I, Manchester (both phases and polarities), "
                                         "and every known descrambler. Lower byte entropy, a stronger autocorrelation "
                                         "peak, or hits of the given sync word mean the transform probably undoes "
                                         "something. Apply a winner with open_tool_output."),
                          p));
    }

    {
        QJsonObject p{{"tab", tabProp()}};
        p["first_row"] = intProp(QStringLiteral("First row. Default 0."));
        p["rows"] = intProp(QStringLiteral("Rows to show. Default: as many as fit (up to 1024)."), 1);
        p["first_column"] = intProp(QStringLiteral("First bit inside each row. Default 0."));
        p["columns"] = intProp(QStringLiteral("Bits per row to show. Default: the whole row."), 1);
        p["row_bits"] = intProp(QStringLiteral("Row width in bits for this picture; default: the tab's column width."), 1);
        p["shift"] = intProp(QStringLiteral("Bits before the first row; default: the tab's shift."));
        tools.append(tool("render_view", "Render view",
                          QStringLiteral("A picture of the bits laid out in rows (one pixel per bit, black = 1; wide rows "
                                         "are scaled down to grey levels = share of ones), with the tab's fields as "
                                         "coloured bars on top and packet padding in blue. Look at it to see frame "
                                         "alignment, headers, counters (diagonal patterns), padding, and scrambled "
                                         "versus structured regions at a glance. Counts as raw data for the policy."),
                          p));
    }

    {
        tools.append(tool("list_signatures", "List format signatures",
                          QStringLiteral("The formats BitDigger knows: built-in ones (MPEG-TS, CCSDS ASM, HDLC, 8b/10b, GPS, "
                                         "...) and those people saved from earlier analyses, with frame length, sync word, "
                                         "fields and notes."),
                          {}));
        QJsonObject p{{"tab", tabProp()}};
        addRange(p);
        tools.append(tool("match_signatures", "Recognise format",
                          QStringLiteral("Compares the data with every known format signature (sync word, frame length, which "
                                         "bit columns are constant / counters / random, entropy) and lists the matches with "
                                         "their evidence, where frames start, the fields and what was learned about the "
                                         "format. Call it early: a match means the format was analysed before."),
                          p));
        tools.append(tool("get_notes", "Get notes",
                          QStringLiteral("Analysis notes kept with this tab's file (findings, hypotheses ruled out, open "
                                         "questions) and lessons that apply to all files. Read them before starting, so "
                                         "work continues where it stopped."),
                          {{"tab", tabProp()}}));
    }

    // ---- actions (with the user's permission) ----
    const QString needs = QStringLiteral(" Needs the user's permission (they may be asked).");
    tools.append(action("switch_tab", "Switch tab", QStringLiteral("Shows a tab in BitDigger.") + needs,
                        {{"tab", tabProp()}}, {"tab"}));
    {
        QJsonObject p{{"tab", tabProp()}};
        p["columns"] = intProp(QStringLiteral("Row width in bits (e.g. the frame length)."), 1);
        p["shift"] = intProp(QStringLiteral("Bits before the first row (aligns frames)."));
        p["format"] = QJsonObject{{"type", "string"},
                                  {"enum", QJsonArray{"image", "binary", "hex", "octal", "ascii", "bcd"}},
                                  {"description", "How the bits are shown."}};
        tools.append(action("set_view", "Set view",
                            QStringLiteral("Lays a tab out in rows: sets its column width (bits per row), shift and "
                                           "display format, and shows the tab. Lines frames up for the user.") + needs,
                            p));
    }
    {
        QJsonObject p{{"tab", tabProp()}};
        p["mode"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"bits", "rows", "columns"}},
                                {"description", "bits: start/length; rows: first_row/rows; columns: the same bits "
                                                "(column, bits) in rows first_row.. (rows)."}};
        p["start"] = intProp(QStringLiteral("bits: first bit."));
        p["length"] = intProp(QStringLiteral("bits: number of bits."), 1);
        p["first_row"] = intProp(QStringLiteral("rows / columns: first row."));
        p["rows"] = intProp(QStringLiteral("rows / columns: number of rows (default: to the last row)."), 1);
        p["column"] = intProp(QStringLiteral("columns: first bit inside the row."));
        p["bits"] = intProp(QStringLiteral("columns: bits inside the row."), 1);
        tools.append(action("select", "Select",
                            QStringLiteral("Selects bits, rows or a column block in a tab and scrolls to it, to show "
                                           "the user what you mean.") + needs,
                            p, {"mode"}));
    }
    tools.append(action("go_to", "Go to", QStringLiteral("Moves the cursor of a tab to a bit and scrolls there.") + needs,
                        {{"tab", tabProp()}, {"position", intProp(QStringLiteral("Bit position."))}}, {"position"}));
    {
        QJsonObject field{{"type", "object"},
                          {"properties", QJsonObject{{"name", prop("string", QStringLiteral("Field name"))},
                                                     {"offset", intProp(QStringLiteral("First bit inside the row"))},
                                                     {"length", intProp(QStringLiteral("Bits"), 1)},
                                                     {"type", QJsonObject{{"type", "string"},
                                                                          {"description", "How the value is shown: unsigned (default), signed, unsigned-le, signed-le, hex, binary, ascii, bcd, tbcd"}}},
                                                     {"note", prop("string", QStringLiteral("What the field means"))}}},
                          {"required", QJsonArray{"name", "offset", "length"}}};
        QJsonObject p{{"tab", tabProp()}};
        p["fields"] = QJsonObject{{"type", "array"}, {"items", field}, {"description", "Fields of the rows (frames)."}};
        p["replace"] = prop("boolean", QStringLiteral("Replace the tab's fields (default: add to them)."));
        tools.append(action("set_fields", "Set fields",
                            QStringLiteral("Defines named fields in the rows (e.g. sync, counter, length, CRC): "
                                           "BitDigger colours them and shows their values for every row.") + needs,
                            p, {"fields"}));
    }
    {
        QJsonObject p{{"tab", tabProp()}};
        p["start"] = intProp(QStringLiteral("First bit."));
        p["length"] = intProp(QStringLiteral("Bits (default 1)."), 1);
        p["name"] = prop("string", QStringLiteral("Short name"));
        p["note"] = prop("string", QStringLiteral("What you found there"));
        tools.append(action("add_bookmark", "Add bookmark",
                            QStringLiteral("Marks a finding in a tab with a named bookmark and a note.") + needs,
                            p, {"start", "name"}));
    }
    {
        QJsonObject p{{"tab", tabProp()}};
        p["tool"] = prop("string", QStringLiteral("Tool id from list_analysis_tools."));
        p["params"] = QJsonObject{{"type", "object"}, {"description", "Parameter values by id (as for run_analysis_tool)."}};
        addRange(p);
        tools.append(action("open_tool_output", "Open tool output",
                            QStringLiteral("Runs an analysis tool and opens its output (descrambled data, decoded "
                                           "frames, packets, ...) as a new tab, recorded as a recipe step. Returns the "
                                           "new tab's id.") + needs,
                            p, {"tool"}));
    }
    {
        QJsonObject p{{"tab", tabProp()}};
        p["field"] = prop("string", QStringLiteral("Name of the field holding each row's length."));
        p["unit"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"bytes", "bits", "words16", "words32"}},
                                {"description", "Unit of the length value (default bytes)."}};
        p["little_endian"] = prop("boolean", QStringLiteral("The field is little endian."));
        p["counts_from"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"row_start", "field_start", "field_end"}},
                                       {"description", "Where the counted length starts (default row_start, e.g. IPv4 total length)."}};
        p["add_bytes"] = QJsonObject{{"type", "integer"}, {"description", "Added to the length (header or CRC not counted; may be negative)."}};
        p["clear"] = prop("boolean", QStringLiteral("Remove the tab's packet lengths instead."));
        tools.append(action("set_packet_lengths", "Set packet lengths",
                            QStringLiteral("Marks the rows of a tab as packets whose length is read from a field of "
                                           "each row (or clears that). Packet tools, sorting and filtering then use "
                                           "the lengths.") + needs,
                            p));
    }
    {
        QJsonObject p;
        p["name"] = prop("string", QStringLiteral("File name for the script (letters, digits, _), e.g. \"ccsds_decode\"."));
        p["code"] = prop("string", QStringLiteral("The Python source."));
        tools.append(action(
            "add_python_tool", "Add Python tool",
            QStringLiteral(
                "Saves a Python tool script in the user's scripts folder and loads it, so it appears in BitDigger's "
                "Tools menu and in list_analysis_tools (run it with run_analysis_tool or open_tool_output). The user "
                "always reviews the code first. Look in list_analysis_tools first: tools marked \"written by an AI "
                "agent\" came from earlier sessions; reuse one, or improve it under the same name (that replaces its "
                "script). Tools the user made permanent cannot be replaced. API:\n"
                "import numpy as np\nimport bitdigger as bd\n"
                "@bd.tool(\"agent.my_tool\", \"My Tool\", \"Agent tools\", \"What it does.\", params=[bd.Int(\"n\", \"N\", 8, 1, 64)])\n"
                "def my_tool(bits, params, ctx):  # bits: NumPy uint8 array of 0/1; ctx.start, ctx.end, ctx.frame_bits, "
                "ctx.shift, ctx.fields, ctx.packet_lengths, ctx.progress(f), ctx.cancelled()\n"
                "    return 1 - bits  # array -> new data; str -> report; (bits, report); 2-D array -> one row per "
                "frame; dict(bits=, frame_bits=, packet_lengths=, report=, name=)\n"
                "Settings: bd.Int(id,label,default,min,max), bd.Bool(id,label,default), bd.Choice(id,label,choices,"
                "default), bd.Text(id,label,default), bd.Pattern(id,label), bd.Field(id,label).") + needs,
            p, {"name", "code"}));
    }
    {
        QJsonObject p{{"tab", tabProp()}};
        p["name"] = prop("string", QStringLiteral("Name of the format, e.g. \"Customer X telemetry v2\"."));
        p["description"] = prop("string", QStringLiteral("What it is and how it was identified."));
        p["notes"] = QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "string"}}},
                                 {"description", "What to know next time (transforms needed, field meanings, pitfalls)."}};
        p["transform"] = prop("string", QStringLiteral("What had to be undone first, if anything (e.g. \"CCSDS descrambling\")."));
        tools.append(action("save_signature", "Save format signature",
                            QStringLiteral("Remembers the format of a tab as it is laid out now (its column width = frame length, "
                                           "shift, fields and the steps that made the tab), so match_signatures recognises it in "
                                           "other files later. Use it once the structure is confirmed.") + needs,
                            p, {"name"}));
    }
    {
        QJsonObject p{{"tab", tabProp()}};
        p["text"] = prop("string", QStringLiteral("The note: a finding, a hypothesis ruled out (and why), or an open question."));
        p["scope"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"file", "all files"}},
                                 {"description", "file (default): kept with this tab's file; all files: a lesson for every analysis."}};
        tools.append(action("add_note", "Add note",
                            QStringLiteral("Keeps a note so the next session (yours or the user's) continues from here instead "
                                           "of repeating work.") + needs,
                            p, {"text"}));
    }
    return tools;
}

QString serverInstructions() {
    return QStringLiteral(
        "BitDigger is a bit-level analyzer. These tools read the data tabs the user has open, to help find out what "
        "the bits are: frame structure, sync words, headers, scrambling, coding and protocols.\n"
        "- All offsets, lengths, rows and columns are in bits and 0-based (the user may see indexes from 1).\n"
        "- A tab's \"columns\" is the row width the user chose; when it matches the frame length, frames line up.\n"
        "- Start with get_notes (earlier findings) and match_signatures (formats analysed before).\n"
        "- Suggested path: list_tabs -> tab_summary -> bit_statistics / autocorrelation (frame period) -> "
        "search_pattern (sync words, spacing) -> read_rows / column_statistics with row_bits = frame length -> "
        "list_analysis_tools and run_analysis_tool to test hypotheses (descramble, CRC, decode).\n"
        "- Before writing a Python tool (add_python_tool), check list_analysis_tools for one an earlier session wrote.\n"
        "- Back claims with tool results and quote bit offsets so the user can check them in BitDigger.\n"
        "- The user chooses how much raw data you may read; when a call is refused, use statistics instead.\n"
        "- Actions (switch_tab, set_view, select, go_to, set_fields, add_bookmark, open_tool_output, "
        "set_packet_lengths, add_python_tool, save_signature, add_note) change what the user sees and need their "
        "permission: use them to show "
        "your findings (lay frames out, name fields, bookmark sync words) once you are fairly sure, and say why. A "
        "declined action is the user's choice: do not retry it.\n"
        "- Before you finish, add_note your findings and dead ends; when a format is confirmed, save_signature it.");
}

// ---- calls -------------------------------------------------------------------------------------------

std::variant<CallResult, CallJob, ActionRequest> prepareCall(const QString& name, const QJsonObject& args, Workspace& ws) {
    if (auto extra = ws.prepareExtra(name, args)) return std::move(*extra);
    if (name == QLatin1String("list_signatures")) {
        QString err;
        const auto lib = SignatureLibrary::load(&err);
        QString out = err.isEmpty() ? QString() : QStringLiteral("(Could not read the user's signatures: %1)\n").arg(err);
        for (const FormatSignature& s : lib.all()) {
            out += QStringLiteral("%1 [%2, %3]: ").arg(QString::fromStdString(s.name), QString::fromStdString(s.id), QString::fromStdString(s.source));
            out += s.period ? QStringLiteral("frames of %1 bits").arg(s.period) : QStringLiteral("no fixed frame length");
            if (!s.sync.empty()) out += QStringLiteral(", sync %1").arg(bitsAsHexOrBinary(s.sync));
            if (!s.fields.empty()) out += QStringLiteral(", %1 fields").arg(s.fields.size());
            if (!s.description.empty()) out += QStringLiteral(". %1").arg(QString::fromStdString(s.description));
            out += QLatin1Char('\n');
        }
        return CallResult{out, false, QStringLiteral("%1 signatures").arg(lib.all().size())};
    }
    if (name == QLatin1String("save_signature") || name == QLatin1String("add_note")) {
        QString err;
        auto tabOpt = findTabImpl(args, ws, &err);
        if (!tabOpt) return error(err);
        auto tab = std::make_shared<TabSnapshot>(std::move(*tabOpt));
        ActionRequest req;
        if (name == QLatin1String("add_note")) {
            const QString text = args.value("text").toString().trimmed();
            if (text.isEmpty() || text.size() > 4000) return error(QStringLiteral("Give the note's text (up to 4000 characters)."));
            const bool lesson = args.value("scope").toString() == QLatin1String("all files");
            req.kind = ActionKind::Memory;
            req.title = lesson ? QStringLiteral("Remember for all files: \"%1\"").arg(text) : QStringLiteral("Note on tab %1: \"%2\"").arg(tab->id).arg(text);
            Workspace* w = &ws;
            req.apply = [w, tab, text, lesson](std::any&) {
                if (lesson) {
                    addLesson(text, QStringLiteral("agent"));
                    return CallResult{QStringLiteral("Lesson kept for all files."), false, QStringLiteral("lesson")};
                }
                if (!w->addTabNote(tab->id, text, QStringLiteral("agent")))
                    return CallResult{QStringLiteral("Tab %1 is gone.").arg(tab->id), true, QStringLiteral("tab gone")};
                return CallResult{QStringLiteral("Note kept with tab %1.").arg(tab->id), false, QStringLiteral("note")};
            };
            return req;
        }
        const QString sigName = args.value("name").toString().trimmed();
        if (sigName.isEmpty() || sigName.size() > 200) return error(QStringLiteral("Give the format a name."));
        if (tab->geometry.rowBits < 8) return error(QStringLiteral("Lay the tab out in frames first (set_view columns = frame length)."));
        req.kind = ActionKind::Create;
        req.title = QStringLiteral("Remember the format of tab %1 as \"%2\": frames of %3 bits from bit %4, %5 fields")
                        .arg(tab->id).arg(sigName).arg(tab->geometry.rowBits).arg(tab->geometry.shift).arg(tab->fields.size());
        std::vector<SignatureField> fields;
        for (const FieldRef& f : tab->fields) fields.push_back({f.name, f.offset, f.length, {}, {}});
        std::vector<std::string> notes;
        for (const QJsonValue& v : args.value("notes").toArray()) notes.push_back(v.toString().toStdString());
        const std::string description = args.value("description").toString().toStdString(), transform = args.value("transform").toString().toStdString();
        req.details = QString::fromStdString(description);
        req.compute = [tab, fields](JobControl& c) -> std::any {
            return signatureFromLayout(*tab->source, 0, tab->source->bitSize(), tab->geometry.rowBits, tab->geometry.shift, fields, c);
        };
        req.apply = [tab, sigName, description, transform, notes](std::any& computed) {
            FormatSignature s = std::any_cast<FormatSignature>(computed);
            s.name = sigName.toStdString();
            s.description = description;
            s.transform = transform;
            s.notes = notes;
            s.recipe = tab->recipe.toStdString();
            QString err;
            auto lib = SignatureLibrary::load(&err);
            const FormatSignature& saved = lib.add(std::move(s));
            const std::string id = saved.id;
            if (!lib.save(&err)) return CallResult{QStringLiteral("Could not save: %1").arg(err), true, QStringLiteral("not saved")};
            return CallResult{QStringLiteral("Saved format signature \"%1\" (%2): frames of %3 bits%4.")
                                  .arg(sigName, QString::fromStdString(id)).arg(tab->geometry.rowBits)
                                  .arg(saved.sync.empty() ? QString() : QStringLiteral(", sync %1").arg(bitsAsHexOrBinary(saved.sync))),
                              false, QStringLiteral("saved %1").arg(sigName)};
        };
        return req;
    }
    if (isActionTool(name)) {
        auto a = ws.prepareAction(name, args);
        if (auto* r = std::get_if<CallResult>(&a)) return *r;
        return std::get<ActionRequest>(std::move(a));
    }
    const DataPolicy policy = ws.policy();
    QString err;

    if (name == QLatin1String("list_tabs")) {
        const auto tabs = ws.tabs();
        if (tabs.empty()) return CallResult{QStringLiteral("No data is open in BitDigger."), false, QStringLiteral("no tabs")};
        QString s;
        for (const TabSnapshot& t : tabs) {
            s += tabLine(t) + QLatin1Char('\n');
            if (!t.origin.isEmpty()) s += QStringLiteral("    made by: ") + t.origin + QLatin1Char('\n');
        }
        s += QStringLiteral("Data policy: ") + policy.describe();
        return CallResult{s, false, QStringLiteral("%1 tabs").arg(tabs.size())};
    }

    if (name == QLatin1String("list_analysis_tools")) {
        const QString id = args.value("tool").toString().trimmed();
        if (!id.isEmpty()) {
            const ITool* t = findAnalysisTool(ws, id);
            if (!t) return error(QStringLiteral("No tool \"%1\". Call list_analysis_tools for the ids.").arg(id));
            return CallResult{toolDetails(*t), false, id};
        }
        const QString q = args.value("query").toString().trimmed();
        std::map<QString, QStringList> byCategory;
        const auto usage = loadToolUsage();
        int n = 0;
        for (const ITool* t : ws.analysisTools()) {
            const ToolInfo i = t->info();
            QString line = QStringLiteral("  %1 — %2: %3").arg(QString::fromStdString(i.id), QString::fromStdString(i.name),
                                                              QString::fromStdString(i.description).section(QStringLiteral(". "), 0, 0));
            if (const auto u = usage.find(QString::fromStdString(i.id)); u != usage.end() && u->second.agentWritten)
                line += QStringLiteral(" [%1]").arg(u->second.describe());
            if (!q.isEmpty() && !(QString::fromStdString(i.id) + QString::fromStdString(i.name) +
                                  QString::fromStdString(i.category) + QString::fromStdString(i.description))
                                     .contains(q, Qt::CaseInsensitive))
                continue;
            byCategory[QString::fromStdString(i.category)] << line;
            ++n;
        }
        QString s;
        for (const auto& [cat, lines] : byCategory) s += cat + QStringLiteral(":\n") + lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
        if (n == 0) s = QStringLiteral("No tool matches \"%1\".").arg(q);
        else s += QStringLiteral("Call list_analysis_tools with tool=<id> for a tool's parameters.");
        return CallResult{s, false, QStringLiteral("%1 tools").arg(n)};
    }

    // Everything else works on a tab.
    auto tabOpt = findTabImpl(args, ws, &err);
    if (!tabOpt) return error(err);
    auto tab = std::make_shared<TabSnapshot>(std::move(*tabOpt));
    if (!tab->source || tab->source->bitSize() == 0) return error(QStringLiteral("Tab %1 is empty.").arg(tab->id));
    const BitSource& src = *tab->source;

    if (name == QLatin1String("tab_summary")) {
        return CallJob([tab, policy](JobControl& control) {
            const BitSource& s = *tab->source;
            const std::uint64_t size = s.bitSize();
            QString out = QStringLiteral("Tab %1 \"%2\"%3\n").arg(tab->id).arg(tab->title, tab->current ? QStringLiteral(" (current)") : QString());
            if (!tab->filePath.isEmpty()) out += QStringLiteral("File: %1\n").arg(tab->filePath);
            if (!tab->origin.isEmpty()) out += QStringLiteral("Made by: %1\n").arg(tab->origin);
            out += QStringLiteral("Size: %1 bits (%2 bytes%3)\n").arg(size).arg(size / 8).arg(size % 8 ? QStringLiteral(" + %1 bits").arg(size % 8) : QString());
            const RowGeometry& g = tab->geometry;
            out += QStringLiteral("View: columns %1 bits%2, shift %3, %4 rows\n")
                       .arg(g.rowBits)
                       .arg(g.rowBits % 8 ? QString() : QStringLiteral(" (%1 bytes)").arg(g.rowBits / 8))
                       .arg(g.shift)
                       .arg(g.rowCount());
            if (!tab->fields.empty()) {
                out += QStringLiteral("Fields (bit offset inside each row, length):\n");
                for (const FieldRef& f : tab->fields)
                    out += QStringLiteral("  %1 @%2 +%3\n").arg(QString::fromStdString(f.name)).arg(f.offset).arg(f.length);
            }
            if (tab->lengths) out += QStringLiteral("Packet lengths: ") + lengthsText(*tab->lengths, g.rowCount()) + QLatin1Char('\n');
            if (tab->hasSelection) {
                out += QStringLiteral("Selection: %1 = bits %2-%3 (0-based)\n").arg(tab->selectionText).arg(tab->selectionStart).arg(tab->selectionEnd - 1);
            } else {
                out += QStringLiteral("Selection: none\n");
            }
            const std::uint64_t scan = std::min(size, kStatsScanBits);
            const BitStats st = bitStats(s, 0, scan, control);
            out += QStringLiteral("Ones: %1%2\n").arg(pct(double(st.ones) / double(std::max<std::uint64_t>(1, st.bits))),
                                                    scan < size ? QStringLiteral(" (first %1 bits)").arg(scan) : QString());
            JobControl c2;
            const auto whole = blockEntropy(s, 0, size, 1, 1 << 22, c2);
            if (!whole.empty()) out += QStringLiteral("Byte entropy: %1 bits per byte (8 = random)\n").arg(whole[0], 0, 'f', 2);
            const auto profile = blockEntropy(s, 0, size, 16, 1 << 16, c2);
            if (profile.size() > 1) {
                QStringList p;
                for (float e : profile) p << QString::number(e, 'f', 1);
                out += QStringLiteral("Entropy profile (%1 equal parts): %2\n").arg(profile.size()).arg(p.join(QLatin1Char(' ')));
            }
            out += QStringLiteral("Data policy: %1\n").arg(policy.describe());
            out += QStringLiteral("Indexes: the user sees indexes from %1; tool arguments and results here count from 0.").arg(tab->indexBase);
            return CallResult{out, false, QStringLiteral("tab %1").arg(tab->id)};
        });
    }

    if (name == QLatin1String("read_bits")) {
        auto r = rangeArg(args, *tab, &err);
        if (!r) return error(err);
        if (const QString e = rawCheck(*tab, {*r}, policy); !e.isEmpty()) return error(e);
        const bool binary = args.value("format").toString() == QLatin1String("binary");
        const std::uint64_t perLine = binary ? 64 : 256;
        QString out = QStringLiteral("Tab %1, %2, %3, %4 bits per line, offsets in bits:\n")
                          .arg(tab->id)
                          .arg(rangeText(*r), binary ? QStringLiteral("binary") : QStringLiteral("hex"))
                          .arg(perLine);
        for (std::uint64_t i = 0; i < r->length; i += perLine) {
            const std::uint64_t n = std::min(perLine, r->length - i);
            out += QStringLiteral("%1: %2\n").arg(r->start + i, 10).arg(binary ? binaryText(src, r->start + i, n) : hexText(src, r->start + i, n));
        }
        return CallResult{out, false, QStringLiteral("tab %1, %2 raw bits").arg(tab->id).arg(r->length)};
    }

    if (name == QLatin1String("read_rows")) {
        RowGeometry g = tab->geometry;
        g.rowBits = std::max<std::uint64_t>(1, uintArg(args, "row_bits", g.rowBits));
        g.shift = uintArg(args, "shift", g.shift);
        g.totalBits = src.bitSize();
        const bool customRows = g.rowBits != tab->geometry.rowBits || g.shift != tab->geometry.shift;
        const std::uint64_t rowCount = g.rowCount();
        const std::uint64_t first = uintArg(args, "first_row", 0);
        if (first >= rowCount) return error(QStringLiteral("first_row %1 is past the last row (%2 rows).").arg(first).arg(rowCount));
        const std::uint64_t rows = std::min({uintArg(args, "rows", 16), kMaxRows, rowCount - first});
        const std::uint64_t col = uintArg(args, "first_column", 0);
        if (col >= g.rowBits) return error(QStringLiteral("first_column %1 is past the row width (%2 bits).").arg(col).arg(g.rowBits));
        const std::uint64_t cols = std::min(uintArg(args, "columns", g.rowBits - col), g.rowBits - col);
        const PacketLengths* lengths = customRows ? nullptr : tab->lengths.get();
        std::vector<Range> ranges;
        std::vector<std::uint64_t> shown;
        for (std::uint64_t r = first; r < first + rows; ++r) {
            std::uint64_t inRow = g.bitsInRow(r);
            if (lengths) inRow = std::min(inRow, lengths->at(r));
            const std::uint64_t n = inRow > col ? std::min(cols, inRow - col) : 0;
            shown.push_back(n);
            if (n) ranges.push_back({g.rowStart(r) + col, n});
        }
        if (const QString e = rawCheck(*tab, ranges, policy); !e.isEmpty()) return error(e);
        const QString fmt = args.value("format").toString();
        const bool binary = fmt == QLatin1String("binary") || (fmt.isEmpty() && cols % 4 != 0);
        QString out = QStringLiteral("Tab %1, rows %2-%3 of %4 bits (shift %5), columns %6-%7, %8:\n")
                          .arg(tab->id)
                          .arg(first)
                          .arg(first + rows - 1)
                          .arg(g.rowBits)
                          .arg(g.shift)
                          .arg(col)
                          .arg(col + cols - 1)
                          .arg(binary ? QStringLiteral("binary") : QStringLiteral("hex"));
        std::uint64_t total = 0;
        for (std::uint64_t i = 0; i < rows; ++i) {
            const std::uint64_t r = first + i;
            const BitPos at = g.rowStart(r) + col;
            QString line = QStringLiteral("row %1 @%2").arg(r).arg(at);
            if (lengths) line += QStringLiteral(" [%1 bits]").arg(lengths->at(r));
            line += QStringLiteral(": ");
            if (shown[i]) line += binary ? binaryText(src, at, shown[i]) : hexText(src, at, shown[i]);
            else line += QStringLiteral("(no bits: past the packet's end)");
            out += line + QLatin1Char('\n');
            total += shown[i];
        }
        return CallResult{out, false, QStringLiteral("tab %1, %2 rows, %3 raw bits").arg(tab->id).arg(rows).arg(total)};
    }

    if (name == QLatin1String("bit_statistics")) {
        auto r = rangeArg(args, *tab, &err);
        if (!r) return error(err);
        const std::size_t blocks = static_cast<std::size_t>(std::clamp<std::uint64_t>(uintArg(args, "blocks", 16), 1, 64));
        const Range range = *r;
        return CallJob([tab, range, blocks](JobControl& control) {
            const BitSource& s = *tab->source;
            const std::uint64_t scan = std::min(range.length, kStatsScanBits);
            const BitStats st = bitStats(s, range.start, scan, control);
            if (control.cancelled()) return CallResult{QStringLiteral("Cancelled."), true, QStringLiteral("cancelled")};
            QString out = QStringLiteral("Tab %1, %2%3\n").arg(tab->id).arg(rangeText(range),
                scan < range.length ? QStringLiteral(" (statistics of the first %1 bits)").arg(scan) : QString());
            out += QStringLiteral("Ones: %1 (%2 of %3)\n").arg(pct(double(st.ones) / double(st.bits))).arg(st.ones).arg(st.bits);
            out += QStringLiteral("Transitions: %1 of bit pairs (50 % for random bits)\n").arg(pct(double(st.transitions) / double(std::max<std::uint64_t>(1, st.bits - 1))));
            out += QStringLiteral("Longest run of 0s: %1 bits at bit %2\n").arg(st.longestZeros).arg(st.longestZerosAt);
            out += QStringLiteral("Longest run of 1s: %1 bits at bit %2\n").arg(st.longestOnes).arg(st.longestOnesAt);
            const ByteStats b = byteStats(s, range.start, std::min<std::uint64_t>(scan, std::uint64_t{1} << 28), 8);
            if (b.bytes > 0) {
                out += QStringLiteral("Byte entropy: %1 bits per byte over %2 bytes from bit %3 (8 = random)\n")
                           .arg(b.entropy, 0, 'f', 3).arg(b.bytes).arg(range.start);
                QStringList top;
                for (const auto& [v, c] : b.top)
                    top << QStringLiteral("0x%1 %2").arg(v, 2, 16, QLatin1Char('0')).arg(pct(double(c) / double(b.bytes)));
                out += QStringLiteral("Most common bytes: %1\n").arg(top.join(QStringLiteral(", ")));
            }
            JobControl c2;
            const auto profile = blockEntropy(s, range.start, range.end(), blocks, 1 << 16, c2);
            if (profile.size() > 1) {
                QStringList p;
                for (float e : profile) p << QString::number(e, 'f', 2);
                out += QStringLiteral("Entropy profile (%1 equal parts of %2 bits): %3\n")
                           .arg(profile.size()).arg(range.length / profile.size()).arg(p.join(QLatin1Char(' ')));
            }
            return CallResult{out, false, QStringLiteral("tab %1, %2").arg(tab->id).arg(rangeText(range))};
        });
    }

    if (name == QLatin1String("column_statistics")) {
        RowGeometry g = tab->geometry;
        g.rowBits = std::max<std::uint64_t>(1, uintArg(args, "row_bits", g.rowBits));
        g.shift = uintArg(args, "shift", g.shift);
        g.totalBits = src.bitSize();
        if (g.rowBits > (std::uint64_t{1} << 24)) return error(QStringLiteral("row_bits is too large."));
        const std::uint64_t first = uintArg(args, "first_row", 0);
        const std::uint64_t maxRows = std::clamp<std::uint64_t>(uintArg(args, "max_rows", 10000), 2, 1'000'000);
        const std::uint64_t detailFirst = uintArg(args, "detail_first_column", 0);
        const std::uint64_t detailCols = std::min<std::uint64_t>(uintArg(args, "detail_columns", 0), 256);
        const bool values = policy.level != DataPolicy::Level::StatisticsOnly;
        return CallJob([tab, g, first, maxRows, detailFirst, detailCols, values](JobControl& control) {
            const ColumnStats stats = computeColumnStats(*tab->source, g, first, maxRows, control);
            if (control.cancelled()) return CallResult{QStringLiteral("Cancelled."), true, QStringLiteral("cancelled")};
            if (stats.rows < 2) return error(QStringLiteral("Fewer than 2 complete rows of %1 bits from row %2.").arg(g.rowBits).arg(first));
            QString out = QStringLiteral("Tab %1, rows of %2 bits (shift %3), %4 complete rows from row %5.\n")
                              .arg(tab->id).arg(g.rowBits).arg(g.shift).arg(stats.rows).arg(first);
            const auto segments = columnSegments(stats);
            out += QStringLiteral("Columns (bit offset inside the row, length, kind):\n");
            std::size_t shown = 0;
            for (const ColumnSegment& seg : segments) {
                if (++shown > 300) {
                    out += QStringLiteral("  ... %1 more segments\n").arg(segments.size() - 300);
                    break;
                }
                QString line = QStringLiteral("  %1-%2 (%3 bits): %4").arg(seg.offset).arg(seg.offset + seg.length - 1).arg(seg.length)
                                   .arg(QLatin1String(columnKindName(seg.kind)));
                if (seg.kind == ColumnKind::Constant) {
                    if (values) line += QStringLiteral(" = ") + (seg.value.size() <= 128 ? bitsAsHexOrBinary(seg.value) : QStringLiteral("(%1 bits)").arg(seg.value.size()));
                    else line += QStringLiteral(" (value hidden: statistics-only policy)");
                }
                if (seg.kind == ColumnKind::Counter) line += seg.lsbFirst ? QStringLiteral(", LSB first") : QStringLiteral(", MSB first");
                out += line + QLatin1Char('\n');
            }
            if (detailCols > 0) {
                out += QStringLiteral("Per column (share of rows with a 1 / share of row pairs where it changes):\n");
                for (std::uint64_t c = detailFirst; c < std::min<std::uint64_t>(detailFirst + detailCols, stats.ones.size()); ++c)
                    out += QStringLiteral("  %1: ones %2, changes %3\n").arg(c).arg(stats.ones[c], 0, 'f', 3).arg(stats.changes[c], 0, 'f', 3);
            }
            return CallResult{out, false, QStringLiteral("tab %1, %2 rows of %3 bits").arg(tab->id).arg(stats.rows).arg(g.rowBits)};
        });
    }

    if (name == QLatin1String("autocorrelation")) {
        auto r = rangeArg(args, *tab, &err);
        if (!r) return error(err);
        const Range range = *r;
        const std::uint64_t n = std::min(range.length, kAutocorrBits);
        if (n < 64) return error(QStringLiteral("The range is too short for an autocorrelation."));
        const std::uint64_t maxLag = std::clamp<std::uint64_t>(uintArg(args, "max_lag", std::min<std::uint64_t>(65536, n / 2)), 2, std::min(kMaxLag, n - 1));
        const std::size_t peaks = static_cast<std::size_t>(std::clamp<std::uint64_t>(uintArg(args, "peaks", 10), 1, 50));
        const std::uint64_t minLag = std::max<std::uint64_t>(1, uintArg(args, "min_lag", 2));
        const bool removeMean = boolArg(args, "remove_mean", true);
        return CallJob([tab, range, n, maxLag, peaks, minLag, removeMean](JobControl& control) {
            const PackedBits bits = packBits(*tab->source, {DiffRun{range.start, n}}, n);
            const auto r = autocorrelation(bits, maxLag, control, 0, removeMean);
            if (control.cancelled() || r.empty()) return CallResult{QStringLiteral("Cancelled."), true, QStringLiteral("cancelled")};
            const double noise = 1.0 / std::sqrt(double(n));
            QString out = QStringLiteral("Tab %1, autocorrelation of bits %2-%3 (%4 bits%5), lags %6..%7, %8.\n")
                              .arg(tab->id).arg(range.start).arg(range.start + n - 1).arg(n)
                              .arg(n < range.length ? QStringLiteral(", sampled from a longer range") : QString())
                              .arg(minLag).arg(maxLag)
                              .arg(removeMean ? QStringLiteral("mean removed") : QStringLiteral("bits as ±1"));
            out += QStringLiteral("Noise level for random bits: about ±%1.\n").arg(noise * 3, 0, 'f', 4);
            const auto found = findPeaks(r, peaks, minLag);
            if (found.empty()) {
                out += QStringLiteral("No peaks.\n");
            } else {
                out += QStringLiteral("Strongest peaks (lag in bits: correlation):\n");
                for (const Peak& p : found) {
                    out += QStringLiteral("  %1%2: %3 (%4x noise)\n")
                               .arg(p.lag)
                               .arg(p.lag % 8 == 0 ? QStringLiteral(" (%1 bytes)").arg(p.lag / 8) : QString())
                               .arg(p.value, 0, 'f', 4)
                               .arg(p.value / (noise), 0, 'f', 0);
                }
                // The period is the shortest strong lag: the top peak can be a multiple of it (3008 vs 1504).
                Peak best = found.front();
                for (const Peak& p : found)
                    if (p.lag < best.lag && p.value >= 0.75 * found.front().value && found.front().lag % p.lag == 0) best = p;
                int multiples = 0;
                for (const Peak& p : found)
                    if (p.lag != best.lag && p.lag % best.lag == 0) ++multiples;
                if (best.value > 5 * noise) {
                    out += QStringLiteral("Likely period: %1 bits%2.\n").arg(best.lag)
                               .arg(multiples ? QStringLiteral(" (%1 of the listed peaks are multiples of it)").arg(multiples) : QString());
                }
            }
            return CallResult{out, false, found.empty() ? QStringLiteral("no peaks") : QStringLiteral("peaks at %1").arg(found.front().lag)};
        });
    }

    if (name == QLatin1String("search_pattern")) {
        const QString text = args.value("pattern").toString().trimmed();
        if (text.isEmpty()) return error(QStringLiteral("Give a pattern, e.g. \"0x47\" or \"0111 1110\"."));
        std::string perr;
        std::optional<BitPattern> pattern;
        const bool hex = text.startsWith(QLatin1String("0x"), Qt::CaseInsensitive) ||
                         text.contains(QRegularExpression(QStringLiteral("[2-9a-fA-F]")));
        pattern = hex ? parseHexPattern(text.toStdString(), &perr) : parseBinaryPattern(text.toStdString(), &perr);
        if (!pattern || pattern->size() == 0) return error(QStringLiteral("Bad pattern: %1").arg(QString::fromStdString(perr)));
        auto r = rangeArg(args, *tab, &err);
        if (!r) return error(err);
        PatternSearchOptions o;
        o.pattern = *pattern;
        o.maxErrors = static_cast<unsigned>(std::min<std::uint64_t>(uintArg(args, "max_errors", 0), 16));
        o.alsoInverted = boolArg(args, "also_inverted", false);
        o.alignment = boolArg(args, "byte_aligned", false) ? Alignment::Byte : Alignment::AnyBit;
        o.range = BitRange{r->start, r->end()};
        o.maxHits = std::clamp<std::uint64_t>(uintArg(args, "max_hits", 100000), 1, 1'000'000);
        const std::uint64_t list = std::min<std::uint64_t>(uintArg(args, "list", 20), 200);
        const Range range = *r;
        return CallJob([tab, o, list, range, text](JobControl& control) {
            ResultStore store;
            const JobResult jr = searchPattern(*tab->source, o, store, control);
            if (jr.cancelled) return CallResult{QStringLiteral("Cancelled."), true, QStringLiteral("cancelled")};
            const std::uint64_t hits = store.size();
            QString out = QStringLiteral("Tab %1, pattern %2 (%3 bits), %4, up to %5 bit errors%6: %7 hits%8.\n")
                              .arg(tab->id).arg(text).arg(o.pattern.size()).arg(rangeText(range)).arg(o.maxErrors)
                              .arg(o.alsoInverted ? QStringLiteral(", also inverted") : QString())
                              .arg(hits)
                              .arg(jr.limitReached ? QStringLiteral(" (stopped at the limit)") : QString());
            if (hits == 0) return CallResult{out, false, QStringLiteral("no hits")};
            out += QStringLiteral("First hits (bit position%1):\n").arg(o.maxErrors ? QStringLiteral(", errors") : QString());
            for (std::uint64_t i = 0; i < std::min(list, hits); ++i) {
                const Hit h = store.at(i);
                out += QStringLiteral("  %1").arg(h.pos);
                if (o.maxErrors) out += QStringLiteral(", %1 errors").arg(h.count);
                if (h.flags & HitInverted) out += QStringLiteral(", inverted");
                out += QLatin1Char('\n');
            }
            if (hits > 1) {
                std::unordered_map<std::uint64_t, std::uint64_t> gaps;
                std::uint64_t prev = store.at(0).pos;
                for (std::uint64_t i = 1; i < hits; ++i) {
                    const std::uint64_t p = store.at(i).pos;
                    ++gaps[p - prev];
                    prev = p;
                }
                std::vector<std::pair<std::uint64_t, std::uint64_t>> sorted(gaps.begin(), gaps.end());
                std::sort(sorted.begin(), sorted.end(), [](auto& a, auto& b) { return a.second > b.second; });
                out += QStringLiteral("Most common distances between consecutive hits (bits: count):\n");
                for (std::size_t i = 0; i < std::min<std::size_t>(8, sorted.size()); ++i)
                    out += QStringLiteral("  %1%2: %3\n").arg(sorted[i].first)
                               .arg(sorted[i].first % 8 == 0 ? QStringLiteral(" (%1 bytes)").arg(sorted[i].first / 8) : QString())
                               .arg(sorted[i].second);
            }
            const RowGeometry& g = tab->geometry;
            if (g.rowBits > 1) {
                std::unordered_map<std::uint64_t, std::uint64_t> cols;
                for (std::uint64_t i = 0; i < hits; ++i) {
                    const BitPos p = store.at(i).pos;
                    if (p >= g.shift) ++cols[(p - g.shift) % g.rowBits];
                }
                std::vector<std::pair<std::uint64_t, std::uint64_t>> sorted(cols.begin(), cols.end());
                std::sort(sorted.begin(), sorted.end(), [](auto& a, auto& b) { return a.second > b.second; });
                out += QStringLiteral("Column inside the tab's rows of %1 bits (shift %2):").arg(g.rowBits).arg(g.shift);
                for (std::size_t i = 0; i < std::min<std::size_t>(3, sorted.size()); ++i)
                    out += QStringLiteral(" %1: %2").arg(sorted[i].first).arg(pct(double(sorted[i].second) / double(hits)));
                out += QLatin1Char('\n');
            }
            return CallResult{out, false, QStringLiteral("%1 hits").arg(hits)};
        });
    }

    if (name == QLatin1String("find_frame_structure")) {
        auto r = rangeArg(args, *tab, &err);
        if (!r) return error(err);
        FrameFinderOptions o;
        o.begin = r->start;
        o.end = r->end();
        o.maxPeriod = uintArg(args, "max_period", 0);
        const bool values = policy.level != DataPolicy::Level::StatisticsOnly;
        const Range range = *r;
        return CallJob([tab, o, values, range](JobControl& control) {
            const auto found = findFrameStructure(*tab->source, o, control);
            if (control.cancelled()) return CallResult{QStringLiteral("Cancelled."), true, QStringLiteral("cancelled")};
            QString out = QStringLiteral("Tab %1, %2:\n").arg(tab->id).arg(rangeText(range));
            if (found.empty()) {
                out += QStringLiteral("No periodic structure stands out (autocorrelation peaks are at noise level). The "
                                      "data may be scrambled, compressed, encrypted, or framed with varying lengths "
                                      "(try search_pattern for flags such as 0x7E, or scan_transforms).");
                return CallResult{out, false, QStringLiteral("no structure")};
            }
            int i = 0;
            for (const FrameCandidate& c : found) {
                out += QStringLiteral("%1. period %2 bits%3, correlation %4 (%5x noise), confidence %6 %\n")
                           .arg(++i).arg(c.period)
                           .arg(c.period % 8 == 0 ? QStringLiteral(" (%1 bytes)").arg(c.period / 8) : QString())
                           .arg(c.correlation, 0, 'f', 4).arg(c.correlation / c.noise, 0, 'f', 0)
                           .arg(qRound(c.confidence * 100));
                if (c.sync.empty()) {
                    out += QStringLiteral("   no bits are constant in every frame (frames may not start with a sync word).\n");
                } else {
                    out += QStringLiteral("   frames start at shift %1; the first %2 bits of every frame are constant%3; "
                                          "%4 % of frames match them.\n")
                               .arg(c.shift).arg(c.constantBits)
                               .arg(values ? QStringLiteral(" (sync %1)").arg(bitsAsHexOrBinary(c.sync)) : QStringLiteral(" (value hidden: statistics-only policy)"))
                               .arg(c.syncHits * 100, 0, 'f', 1);
                }
            }
            const FrameCandidate& b = found.front();
            out += QStringLiteral("To show it: set_view {columns: %1, shift: %2}").arg(b.period).arg(b.shift);
            if (!b.sync.empty()) out += QStringLiteral(", then set_fields with a sync field at offset 0, length %1").arg(b.constantBits);
            out += QStringLiteral(".");
            return CallResult{out, false, QStringLiteral("period %1, confidence %2 %").arg(b.period).arg(qRound(b.confidence * 100))};
        });
    }

    if (name == QLatin1String("render_view")) {
        if (policy.level == DataPolicy::Level::StatisticsOnly || !policy.allowImages)
            return error(QStringLiteral("The user's data policy does not allow pictures of the data. Use the statistics tools, "
                                        "or ask the user to allow pictures in BitDigger's AI Agents panel."));
        RowGeometry g = tab->geometry;
        g.rowBits = std::max<std::uint64_t>(1, uintArg(args, "row_bits", g.rowBits));
        g.shift = uintArg(args, "shift", g.shift);
        g.totalBits = src.bitSize();
        const bool customRows = g.rowBits != tab->geometry.rowBits || g.shift != tab->geometry.shift;
        const std::uint64_t first = uintArg(args, "first_row", 0);
        if (first >= g.rowCount()) return error(QStringLiteral("first_row is past the last row (%1 rows).").arg(g.rowCount()));
        const std::uint64_t col = uintArg(args, "first_column", 0);
        if (col >= g.rowBits) return error(QStringLiteral("first_column is past the row width (%1 bits).").arg(g.rowBits));
        const std::uint64_t cols = std::min(uintArg(args, "columns", g.rowBits - col), g.rowBits - col);
        // Wide rows: several bits per pixel (grey = share of ones), at most 1024 pixels across.
        const std::uint64_t bitsPerPixel = (cols + 1023) / 1024;
        const std::uint64_t width = (cols + bitsPerPixel - 1) / bitsPerPixel;
        const std::uint64_t cap = policy.level == DataPolicy::Level::Full ? (std::uint64_t{16} << 20) : policy.maxImageBits;
        std::uint64_t rows = std::min<std::uint64_t>({uintArg(args, "rows", 1024), 1024, g.rowCount() - first});
        rows = std::min<std::uint64_t>(rows, std::max<std::uint64_t>(1, cap / std::max<std::uint64_t>(1, cols)));
        if (rows * cols > cap)
            return error(QStringLiteral("One row of %1 bits is more than a picture may show under the user's policy (%2 bits). "
                                        "Show fewer columns.").arg(cols).arg(cap));
        if (policy.level == DataPolicy::Level::Limited && policy.selectionOnly) {
            const BitPos a = g.rowStart(first) + col, b = g.rowStart(first + rows - 1) + col + cols;
            if (!tab->hasSelection || a < tab->selectionStart || b > tab->selectionEnd)
                return error(QStringLiteral("The user's data policy allows raw bits only from inside their selection."));
        }
        const PacketLengths* lengths = customRows ? nullptr : tab->lengths.get();
        const std::vector<FieldRef> fields = customRows ? std::vector<FieldRef>{} : tab->fields;
        return CallJob([tab, g, first, rows, col, cols, bitsPerPixel, width, lengths, fields](JobControl&) {
            const int bar = fields.empty() ? 0 : 6;
            // Small pictures are enlarged so a model can make out single bits.
            const int scale = static_cast<int>(std::clamp<std::uint64_t>(512 / std::max<std::uint64_t>(width, rows), 1, 8));
            QImage img(static_cast<int>(width) * scale, static_cast<int>(rows) * scale + bar, QImage::Format_RGB32);
            img.fill(QColor(255, 255, 255));
            static const QRgb palette[] = {qRgb(52, 152, 219), qRgb(231, 76, 60), qRgb(46, 204, 113), qRgb(155, 89, 182),
                                           qRgb(241, 196, 15), qRgb(230, 126, 34), qRgb(26, 188, 156), qRgb(236, 64, 122)};
            QStringList legend;
            for (std::size_t i = 0; i < fields.size(); ++i) {
                const FieldRef& f = fields[i];
                const QRgb c = palette[i % std::size(palette)];
                static const char* names[] = {"blue", "red", "green", "purple", "yellow", "orange", "teal", "pink"};
                legend << QStringLiteral("%1 = %2").arg(QLatin1String(names[i % std::size(palette)]), QString::fromStdString(f.name));
                for (std::uint64_t b = f.offset; b < f.offset + f.length; ++b) {
                    if (b < col || b >= col + cols) continue;
                    const int x0 = static_cast<int>((b - col) / bitsPerPixel) * scale;
                    for (int x = x0; x < x0 + scale; ++x)
                        for (int y = 0; y < bar - 1; ++y) img.setPixel(x, y, c);
                }
            }
            const BitSource& s = *tab->source;
            for (std::uint64_t r = 0; r < rows; ++r) {
                const std::uint64_t row = first + r;
                std::uint64_t inRow = g.bitsInRow(row);
                const std::uint64_t packet = lengths ? std::min(inRow, lengths->at(row)) : inRow;
                for (std::uint64_t x = 0; x < width; ++x) {
                    const std::uint64_t b0 = col + x * bitsPerPixel;
                    const std::uint64_t b1 = std::min(col + cols, b0 + bitsPerPixel);
                    QRgb c;
                    if (b0 >= inRow) {
                        c = qRgb(225, 225, 225); // past the end of the data
                    } else {
                        std::uint64_t ones = 0, count = 0;
                        for (std::uint64_t b = b0; b < std::min(b1, inRow); b += 64) {
                            const unsigned take = static_cast<unsigned>(std::min<std::uint64_t>(64, std::min(b1, inRow) - b));
                            ones += static_cast<std::uint64_t>(std::popcount(readBits(s, g.rowStart(row) + b, take)));
                            count += take;
                        }
                        const int v = 255 - static_cast<int>(255 * ones / std::max<std::uint64_t>(1, count));
                        c = b0 >= packet ? qRgb(v / 2 + 60, v / 2 + 90, 200) : qRgb(v, v, v); // padding: blue
                    }
                    for (int yy = 0; yy < scale; ++yy)
                        for (int xx = 0; xx < scale; ++xx)
                            img.setPixel(static_cast<int>(x) * scale + xx, static_cast<int>(r) * scale + yy + bar, c);
                }
            }
            QByteArray png;
            QBuffer buffer(&png);
            buffer.open(QIODevice::WriteOnly);
            img.save(&buffer, "PNG");
            QString text = QStringLiteral("Tab %1: rows %2-%3 of %4 bits (shift %5), bits %6-%7 of each row; ")
                               .arg(tab->id).arg(first).arg(first + rows - 1).arg(g.rowBits).arg(g.shift).arg(col).arg(col + cols - 1);
            text += bitsPerPixel == 1 ? QStringLiteral("one pixel per bit, black = 1, white = 0")
                                      : QStringLiteral("each pixel is %1 bits, grey level = share of ones (black = all 1)").arg(bitsPerPixel);
            if (scale > 1) text += QStringLiteral(", enlarged %1x").arg(scale);
            if (!legend.isEmpty()) text += QStringLiteral(". Bars on top mark fields: %1").arg(legend.join(QStringLiteral(", ")));
            if (lengths) text += QStringLiteral(". Blue = padding after each packet");
            text += QLatin1Char('.');
            CallResult res{text, false, QStringLiteral("%1 x %2 picture").arg(img.width()).arg(img.height())};
            res.png = png;
            return res;
        });
    }

    if (name == QLatin1String("get_notes")) {
        QString out;
        out += tab->notes.isEmpty() ? QStringLiteral("No notes with tab %1.\n").arg(tab->id)
                                    : QStringLiteral("Notes with tab %1:\n  %2\n").arg(tab->id).arg(tab->notes.join(QStringLiteral("\n  ")));
        const auto lessons = loadLessons();
        if (lessons.empty()) {
            out += QStringLiteral("No lessons for all files yet.");
        } else {
            out += QStringLiteral("Lessons for all files:\n");
            for (const auto& l : lessons) out += QStringLiteral("  %1 (%2, %3)\n").arg(l.text, l.author, l.created.left(10));
        }
        return CallResult{out, false, QStringLiteral("%1 notes, %2 lessons").arg(tab->notes.size()).arg(lessons.size())};
    }

    if (name == QLatin1String("match_signatures")) {
        auto r = rangeArg(args, *tab, &err);
        if (!r) return error(err);
        const Range range = *r;
        const bool values = policy.level != DataPolicy::Level::StatisticsOnly;
        return CallJob([tab, range, values](JobControl& control) {
            QString loadError;
            const auto lib = SignatureLibrary::load(&loadError).all();
            const auto found = matchSignatures(*tab->source, range.start, range.end(), lib, control);
            if (control.cancelled()) return CallResult{QStringLiteral("Cancelled."), true, QStringLiteral("cancelled")};
            QString out = QStringLiteral("Tab %1, %2, compared with %3 format signatures:\n").arg(tab->id).arg(rangeText(range)).arg(lib.size());
            if (found.empty()) {
                out += QStringLiteral("No known format matches. Analyse it, and save_signature it when the structure is confirmed.");
                return CallResult{out, false, QStringLiteral("no match")};
            }
            int i = 0;
            for (const SignatureMatch& m : found) {
                if (++i > 5) break;
                const FormatSignature& s = lib[m.index];
                out += QStringLiteral("%1. %2 (%3) - %4 %\n   evidence: %5\n").arg(i).arg(QString::fromStdString(s.name), QString::fromStdString(s.source))
                           .arg(qRound(m.score * 100)).arg(QString::fromStdString(m.evidence));
                if (!s.description.empty()) out += QStringLiteral("   %1\n").arg(QString::fromStdString(s.description));
                if (s.period) out += QStringLiteral("   frames of %1 bits starting at bit %2 (set_view columns %1, shift %2)\n").arg(s.period).arg(m.shift);
                if (!s.sync.empty() && values) out += QStringLiteral("   sync %1\n").arg(bitsAsHexOrBinary(s.sync));
                if (!s.transform.empty()) out += QStringLiteral("   first undo: %1\n").arg(QString::fromStdString(s.transform));
                if (!s.fields.empty()) {
                    QStringList f;
                    for (const auto& x : s.fields) f << QStringLiteral("%1 @%2 +%3").arg(QString::fromStdString(x.name)).arg(x.offset).arg(x.length);
                    out += QStringLiteral("   fields: %1\n").arg(f.join(QStringLiteral(", ")));
                }
                for (const auto& n : s.notes) out += QStringLiteral("   note: %1\n").arg(QString::fromStdString(n));
                if (!s.recipe.empty()) out += QStringLiteral("   a recipe of %1 bytes decodes it (BitDigger: Tools > Recipes).\n").arg(s.recipe.size());
            }
            const auto& top = lib[found.front().index];
            return CallResult{out, false, QStringLiteral("%1 (%2 %)").arg(QString::fromStdString(top.name)).arg(qRound(found.front().score * 100))};
        });
    }

    if (name == QLatin1String("field_statistics")) {
        struct F {
            QString name;
            std::uint64_t offset, length;
        };
        std::vector<F> fields;
        const QString fieldName = args.value("field").toString();
        if (!fieldName.isEmpty()) {
            for (const FieldRef& f : tab->fields)
                if (QString::fromStdString(f.name) == fieldName) fields.push_back({fieldName, f.offset, f.length});
            if (fields.empty()) return error(QStringLiteral("Tab %1 has no field \"%2\".").arg(tab->id).arg(fieldName));
        } else if (args.contains("offset")) {
            const std::uint64_t len = uintArg(args, "length", 8);
            fields.push_back({QStringLiteral("bits %1-%2").arg(uintArg(args, "offset", 0)).arg(uintArg(args, "offset", 0) + len - 1),
                              uintArg(args, "offset", 0), len});
        } else {
            for (const FieldRef& f : tab->fields) fields.push_back({QString::fromStdString(f.name), f.offset, f.length});
            if (fields.empty()) return error(QStringLiteral("Tab %1 has no fields: give a field, or offset and length."));
        }
        for (const F& f : fields)
            if (f.length == 0 || f.length > 64 || f.offset + f.length > tab->geometry.rowBits)
                return error(QStringLiteral("Field %1 must be 1..64 bits inside the row of %2 bits.").arg(f.name).arg(tab->geometry.rowBits));
        const bool little = boolArg(args, "little_endian", false);
        const std::uint64_t first = uintArg(args, "first_row", 0);
        const std::uint64_t maxRows = std::clamp<std::uint64_t>(uintArg(args, "max_rows", 100000), 1, 1'000'000);
        const bool values = policy.level != DataPolicy::Level::StatisticsOnly;
        return CallJob([tab, fields, little, first, maxRows, values](JobControl& control) {
            const RowGeometry& g = tab->geometry;
            const std::uint64_t rows = g.rowCount() > first ? std::min(maxRows, g.rowCount() - first) : 0;
            if (rows == 0) return error(QStringLiteral("No rows from row %1.").arg(first));
            QString out = QStringLiteral("Tab %1, rows %2-%3 (rows of %4 bits):\n").arg(tab->id).arg(first).arg(first + rows - 1).arg(g.rowBits);
            for (const F& f : fields) {
                if (control.cancelled()) break;
                std::vector<std::uint64_t> v;
                std::vector<std::uint64_t> rowsUsed;
                for (std::uint64_t r = first; r < first + rows; ++r) {
                    std::uint64_t inRow = g.bitsInRow(r);
                    if (tab->lengths) inRow = std::min(inRow, tab->lengths->at(r));
                    if (f.offset + f.length > inRow) continue;
                    std::uint64_t x = readBits(*tab->source, g.rowStart(r) + f.offset, static_cast<unsigned>(f.length));
                    if (little && f.length % 8 == 0 && f.length > 8) {
                        std::uint64_t sw = 0;
                        for (unsigned i = 0; i < f.length / 8; ++i) sw = (sw << 8) | ((x >> (8 * i)) & 0xFF);
                        x = sw;
                    }
                    v.push_back(x);
                    rowsUsed.push_back(r);
                }
                out += QStringLiteral("%1 (bits %2-%3, %4 bits):").arg(f.name).arg(f.offset).arg(f.offset + f.length - 1).arg(f.length);
                if (v.empty()) {
                    out += QStringLiteral(" not inside any row.\n");
                    continue;
                }
                std::map<std::uint64_t, std::uint64_t> counts;
                for (std::uint64_t x : v) ++counts[x];
                const auto [mn, mx] = std::minmax_element(v.begin(), v.end());
                out += QStringLiteral(" %1 rows, %2 distinct values").arg(v.size()).arg(counts.size());
                if (values) out += QStringLiteral(", %1..%2").arg(*mn).arg(*mx);
                out += QLatin1Char('\n');
                if (counts.size() == 1) {
                    out += values ? QStringLiteral("  constant: %1 (0x%2)\n").arg(*mn).arg(QString::number(*mn, 16).toUpper())
                                  : QStringLiteral("  constant\n");
                    continue;
                }
                const std::uint64_t mask = f.length == 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << f.length) - 1;
                std::uint64_t up = 0, down = 0, nondecreasing = 0;
                for (std::size_t i = 1; i < v.size(); ++i) {
                    if (v[i] == ((v[i - 1] + 1) & mask)) ++up;
                    if (v[i] == ((v[i - 1] - 1) & mask)) ++down;
                    if (v[i] >= v[i - 1]) ++nondecreasing;
                }
                const double pairs = double(v.size() - 1);
                if (up / pairs > 0.9) out += QStringLiteral("  counts up by 1 per row in %1 % of rows (frame counter; it wraps at %2)\n").arg(up / pairs * 100, 0, 'f', 1).arg(mask);
                else if (down / pairs > 0.9) out += QStringLiteral("  counts down by 1 per row in %1 % of rows\n").arg(down / pairs * 100, 0, 'f', 1);
                else if (nondecreasing / pairs > 0.95) out += QStringLiteral("  never decreases in %1 % of rows (a timestamp or sequence number?)\n").arg(nondecreasing / pairs * 100, 0, 'f', 1);
                if (tab->lengths) {
                    for (std::uint64_t unit : {8, 1, 16, 32}) {
                        std::map<long long, std::uint64_t> diffs;
                        for (std::size_t i = 0; i < v.size(); ++i)
                            ++diffs[static_cast<long long>(tab->lengths->at(rowsUsed[i])) - static_cast<long long>(v[i] * unit)];
                        auto best = std::max_element(diffs.begin(), diffs.end(), [](auto& a, auto& b) { return a.second < b.second; });
                        if (double(best->second) / double(v.size()) >= 0.95) {
                            out += QStringLiteral("  matches the packet lengths in %1 % of rows: length = value x %2 %3 %4 bits (a length field)\n")
                                       .arg(double(best->second) / double(v.size()) * 100, 0, 'f', 1)
                                       .arg(unit == 1 ? QStringLiteral("1 bit") : QStringLiteral("%1 bits").arg(unit))
                                       .arg(best->first < 0 ? QStringLiteral("-") : QStringLiteral("+"))
                                       .arg(std::llabs(best->first));
                            break;
                        }
                    }
                } else if (*mx > 0 && *mx * 8 <= g.rowBits && counts.size() > 2) {
                    out += QStringLiteral("  every value x 8 fits in the row: could be a length in bytes (set_packet_lengths to try)\n");
                }
                if (values && counts.size() > 1) {
                    std::vector<std::pair<std::uint64_t, std::uint64_t>> top(counts.begin(), counts.end());
                    std::sort(top.begin(), top.end(), [](auto& a, auto& b) { return a.second > b.second; });
                    QStringList t;
                    for (std::size_t i = 0; i < std::min<std::size_t>(6, top.size()); ++i)
                        t << QStringLiteral("%1 (%2)").arg(top[i].first).arg(pct(double(top[i].second) / double(v.size())));
                    out += QStringLiteral("  most common: %1\n").arg(t.join(QStringLiteral(", ")));
                }
            }
            return CallResult{out, false, QStringLiteral("%1 fields").arg(fields.size())};
        });
    }

    if (name == QLatin1String("scan_transforms")) {
        auto r = rangeArg(args, *tab, &err);
        if (!r) return error(err);
        std::optional<BitPattern> pattern;
        const QString text = args.value("pattern").toString().trimmed();
        if (!text.isEmpty()) {
            std::string perr;
            const bool hex = text.startsWith(QLatin1String("0x"), Qt::CaseInsensitive) || text.contains(QRegularExpression(QStringLiteral("[2-9a-fA-F]")));
            pattern = hex ? parseHexPattern(text.toStdString(), &perr) : parseBinaryPattern(text.toStdString(), &perr);
            if (!pattern || pattern->size() == 0) return error(QStringLiteral("Bad pattern: %1").arg(QString::fromStdString(perr)));
        }
        const std::uint64_t n = std::min(r->length, std::clamp<std::uint64_t>(uintArg(args, "sample_bits", 1 << 20), 4096, 1 << 23));
        const ITool* scrambler = findAnalysisTool(ws, QStringLiteral("coding.scrambler"));
        const Range range{r->start, n};
        return CallJob([tab, range, pattern, scrambler](JobControl& control) {
            const BitSource& src = *tab->source;
            const std::vector<std::uint8_t> in = unpack(src, range.start, range.length);
            struct Result {
                QString name;
                Structure st;
                QString note;
            };
            std::vector<Result> results;
            auto add = [&](const QString& name, const std::vector<std::uint8_t>& bits, QString note = {}) {
                if (bits.size() < 1024) return;
                const auto s = pack(bits, "t");
                results.push_back({name, structureOf(*s, pattern), note});
            };
            add(QStringLiteral("as is"), in);
            {
                auto v = in;
                for (auto& b : v) b ^= 1;
                add(QStringLiteral("inverted"), v);
            }
            {
                auto v = in;
                for (std::size_t i = 0; i + 8 <= v.size(); i += 8) std::reverse(v.begin() + static_cast<std::ptrdiff_t>(i), v.begin() + static_cast<std::ptrdiff_t>(i + 8));
                add(QStringLiteral("bit order reversed in each byte (LSB first)"), v);
            }
            for (int inv = 0; inv < 2; ++inv) {
                std::vector<std::uint8_t> v(in.size());
                for (std::size_t i = 0; i < in.size(); ++i) v[i] = static_cast<std::uint8_t>((in[i] ^ (i ? in[i - 1] : 0) ^ inv) & 1);
                add(inv ? QStringLiteral("NRZ-I decode (a change = 0)") : QStringLiteral("NRZ-I decode (a change = 1)"), v);
            }
            for (int phase = 0; phase < 2; ++phase) {
                for (int pol = 0; pol < 2; ++pol) {
                    std::vector<std::uint8_t> v;
                    std::uint64_t bad = 0, pairs = 0;
                    for (std::size_t i = static_cast<std::size_t>(phase); i + 1 < in.size(); i += 2, ++pairs) {
                        if (in[i] == in[i + 1]) ++bad;
                        v.push_back(static_cast<std::uint8_t>(in[i] ^ pol));
                    }
                    const double badShare = pairs ? double(bad) / double(pairs) : 1;
                    if (badShare < 0.2)
                        add(QStringLiteral("Manchester decode (phase %1, %2)").arg(phase).arg(pol ? QStringLiteral("01 = 1") : QStringLiteral("10 = 1")), v,
                            QStringLiteral("%1 % invalid pairs").arg(badShare * 100, 0, 'f', 1));
                    else if (phase == 0 && pol == 0)
                        results.push_back({QStringLiteral("Manchester decode"), Structure{}, QStringLiteral("not Manchester: %1 % of bit pairs are 00 or 11").arg(badShare * 100, 0, 'f', 0)});
                }
            }
            if (scrambler) {
                const auto defs = scrambler->params();
                const auto preset = std::find_if(defs.begin(), defs.end(), [](const ParamDef& d) { return d.id == "preset"; });
                const auto sample = pack(in, "sample");
                if (preset != defs.end()) {
                    for (std::size_t i = 1; i < preset->choices.size() && !control.cancelled(); ++i) {
                        QString perr;
                        ParamValues pv = paramValuesFromJson(defs, QJsonObject{{"preset", static_cast<int>(i)}, {"mode", 0}}, &perr);
                        if (!perr.isEmpty()) continue;
                        ToolInput tin{*sample, 0, sample->bitSize(), RowGeometry{sample->bitSize(), 8, 0}, {}};
                        if (!scrambler->validate(pv, tin).empty()) continue;
                        BitWriter w;
                        ToolOutput o{w, {}, {}, 0, {}};
                        JobControl c;
                        scrambler->run(tin, pv, o, c);
                        if (w.bitCount() < 1024) continue;
                        const auto outBits = w.finish("d");
                        const QString label = QString::fromStdString(preset->choices[i]).section(QLatin1Char(':'), 0, 0);
                        results.push_back({QStringLiteral("descramble: %1").arg(label), structureOf(*outBits, pattern), {}});
                    }
                }
            }
            if (control.cancelled()) return CallResult{QStringLiteral("Cancelled."), true, QStringLiteral("cancelled")};
            const double perMbit = 1048576.0 / double(range.length);
            auto score = [&](const Result& x) {
                return (pattern ? double(x.st.patternHits) * perMbit : 0.0) * 10 + (8 - x.st.entropy) * 20 + std::min(x.st.peakZ, 200.0);
            };
            std::stable_sort(results.begin(), results.end(), [&](const Result& a, const Result& b) { return score(a) > score(b); });
            QString out = QStringLiteral("Tab %1, %2 bits from bit %3, transforms ranked by structure (byte entropy: 8 = random; "
                                         "autocorrelation peak in noise units at lags 8..4096%4):\n")
                              .arg(tab->id).arg(range.length).arg(range.start)
                              .arg(pattern ? QStringLiteral("; hits of the pattern with up to 1/16 bit errors") : QString());
            for (const Result& x : results) {
                out += QStringLiteral("  %1: entropy %2, peak %3x").arg(x.name).arg(x.st.entropy, 0, 'f', 3).arg(x.st.peakZ, 0, 'f', 0);
                if (x.st.peakLag) out += QStringLiteral(" at lag %1").arg(x.st.peakLag);
                if (pattern) out += QStringLiteral(", %1 pattern hits").arg(x.st.patternHits);
                if (!x.note.isEmpty()) out += QStringLiteral(" (%1)").arg(x.note);
                out += QLatin1Char('\n');
            }
            out += QStringLiteral("A transform clearly above \"as is\" is worth applying (open_tool_output with bits.reverse, "
                                  "line.differential, line.manchester or coding.scrambler).");
            return CallResult{out, false, results.empty() ? QStringLiteral("nothing") : QStringLiteral("best: %1").arg(results.front().name)};
        });
    }

    if (name == QLatin1String("run_analysis_tool")) {
        auto setup = toolCallSetup(args, *tab, ws, &err);
        if (!setup) return error(err);
        const Range range{setup->begin, setup->end - setup->begin};
        // Raw output preview: only when the policy would let the agent read the input range itself.
        std::uint64_t previewBits = 0;
        if (policy.level == DataPolicy::Level::Full) previewBits = kPreviewBits;
        else if (policy.level == DataPolicy::Level::Limited &&
                 (!policy.selectionOnly || (tab->hasSelection && range.start >= tab->selectionStart && range.end() <= tab->selectionEnd)))
            previewBits = std::min(kPreviewBits, policy.maxBitsPerCall);
        const bool reports = policy.allowToolReports;
        return CallJob([tab, setup = *setup, range, previewBits, reports](JobControl& control) {
            const ToolRun run = runTool(setup, *tab, control);
            if (control.cancelled()) return CallResult{QStringLiteral("Cancelled."), true, QStringLiteral("cancelled")};
            const ToolInfo info = setup.tool->info();
            QString text = QStringLiteral("Tool %1 (%2) on tab %3, %4.\n").arg(QString::fromStdString(info.name),
                                                                          QString::fromStdString(info.id)).arg(tab->id).arg(rangeText(range));
            if (!run.report.empty()) {
                text += reports ? QStringLiteral("Report:\n%1\n").arg(QString::fromStdString(run.report))
                                : QStringLiteral("Report: hidden by the user's data policy.\n");
            }
            const std::uint64_t outBits = run.bits ? run.bits->bitSize() : 0;
            if (outBits == 0) {
                text += QStringLiteral("Output: none.\n");
            } else {
                const BitSource& data = *run.bits;
                text += QStringLiteral("Output: %1 bits (not kept; open_tool_output opens it as a new tab).\n").arg(outBits);
                if (run.rowBits) text += QStringLiteral("Output rows: %1 bits\n").arg(run.rowBits);
                if (!run.rowLengths.empty()) {
                    auto l = makePacketLengths(run.rowBits ? run.rowBits : tab->geometry.rowBits, run.rowLengths);
                    if (l) text += QStringLiteral("Output packets: ") + lengthsText(*l, run.rowLengths.size()) + QLatin1Char('\n');
                }
                text += outputStatistics(data);
                if (previewBits) {
                    const std::uint64_t n = std::min(previewBits, outBits);
                    text += QStringLiteral("Output preview (first %1 bits, hex): %2\n").arg(n).arg(hexText(data, 0, n));
                }
            }
            return CallResult{text, false, QStringLiteral("%1: %2 output bits").arg(QString::fromStdString(info.id)).arg(outBits)};
        });
    }

    return error(QStringLiteral("Unknown tool \"%1\".").arg(name));
}

} // namespace bd::agent
