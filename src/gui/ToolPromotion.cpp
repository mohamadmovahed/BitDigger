// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/ToolPromotion.h"

#include <QRegularExpression>

#include <array>

namespace bd {

namespace {

struct Arg {
    QString keyword;           ///< empty for a positional argument
    qsizetype start = 0, end = 0; ///< the value's text
    bool isString = false;
    QString value;             ///< decoded, for string literals
};

struct Decorator {
    qsizetype close = 0; ///< position of the closing parenthesis
    std::vector<Arg> args;
};

bool isSpace(QChar c) { return c.isSpace(); }

/// Skips spaces, newlines and # comments.
qsizetype skipBlank(const QString& s, qsizetype i) {
    while (i < s.size()) {
        if (isSpace(s[i])) ++i;
        else if (s[i] == QLatin1Char('#')) {
            while (i < s.size() && s[i] != QLatin1Char('\n')) ++i;
        } else break;
    }
    return i;
}

/// A string literal at i (optional r/u prefix, single, double or triple quotes); returns the end, or -1.
qsizetype readString(const QString& s, qsizetype i, QString* value) {
    bool raw = false;
    while (i < s.size() && QStringLiteral("rRuU").contains(s[i])) {
        raw = raw || s[i].toLower() == QLatin1Char('r');
        ++i;
    }
    if (i >= s.size() || (s[i] != QLatin1Char('"') && s[i] != QLatin1Char('\''))) return -1;
    const QChar q = s[i];
    const bool triple = s.mid(i, 3) == QString(3, q);
    const qsizetype quoteLen = triple ? 3 : 1;
    i += quoteLen;
    QString v;
    while (i < s.size()) {
        if (!raw && s[i] == QLatin1Char('\\') && i + 1 < s.size()) {
            const QChar e = s[i + 1];
            v += e == QLatin1Char('n') ? QChar('\n') : e == QLatin1Char('t') ? QChar('\t') : e;
            i += 2;
            continue;
        }
        if (triple ? s.mid(i, 3) == QString(3, q) : s[i] == q) {
            if (value) *value = v;
            return i + quoteLen;
        }
        if (!triple && s[i] == QLatin1Char('\n')) return -1;
        v += s[i++];
    }
    return -1;
}

/// The arguments of the call whose '(' is at open.
std::optional<Decorator> readCall(const QString& s, qsizetype open) {
    Decorator d;
    qsizetype i = open + 1;
    while (true) {
        i = skipBlank(s, i);
        if (i >= s.size()) return std::nullopt;
        if (s[i] == QLatin1Char(')')) {
            d.close = i;
            return d;
        }
        Arg a;
        static const QRegularExpression kw(QStringLiteral("\\G([A-Za-z_]\\w*)\\s*=(?!=)"));
        if (const auto m = kw.match(s, i); m.hasMatch()) {
            a.keyword = m.captured(1);
            i = skipBlank(s, m.capturedEnd());
        }
        a.start = i;
        QString v;
        const qsizetype strEnd = readString(s, i, &v);
        qsizetype after = strEnd >= 0 ? skipBlank(s, strEnd) : -1;
        if (strEnd >= 0 && after < s.size() && (s[after] == QLatin1Char(',') || s[after] == QLatin1Char(')'))) {
            a.isString = true;
            a.value = v;
            a.end = strEnd;
            i = after;
        } else {
            // Any other expression: up to the next comma or ')' at this level.
            int depth = 0;
            while (i < s.size()) {
                const QChar c = s[i];
                if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
                    const qsizetype e = readString(s, i, nullptr);
                    if (e < 0) return std::nullopt;
                    i = e;
                    continue;
                }
                if (c == QLatin1Char('#')) {
                    i = skipBlank(s, i);
                    continue;
                }
                if (c == QLatin1Char('(') || c == QLatin1Char('[') || c == QLatin1Char('{')) ++depth;
                else if (c == QLatin1Char(')') || c == QLatin1Char(']') || c == QLatin1Char('}')) {
                    if (depth == 0) break;
                    --depth;
                } else if (c == QLatin1Char(',') && depth == 0) break;
                ++i;
            }
            if (i >= s.size()) return std::nullopt;
            a.end = i;
            while (a.end > a.start && isSpace(s[a.end - 1])) --a.end;
        }
        d.args.push_back(a);
        if (s[i] == QLatin1Char(',')) ++i;
    }
}

const std::array<const char*, 4> kNames{"id", "name", "category", "description"};

/// The value of argument k (0 id, 1 name, 2 category, 3 description), positional or by keyword.
const Arg* argument(const Decorator& d, int k) {
    for (std::size_t i = 0; i < d.args.size(); ++i) {
        const Arg& a = d.args[i];
        if (a.keyword.isEmpty() ? static_cast<int>(i) == k : a.keyword == QLatin1String(kNames[static_cast<std::size_t>(k)])) return &a;
    }
    return nullptr;
}

std::vector<std::pair<qsizetype, Decorator>> decorators(const QString& code) {
    std::vector<std::pair<qsizetype, Decorator>> out;
    static const QRegularExpression re(QStringLiteral("@\\s*(?:[A-Za-z_]\\w*\\s*\\.\\s*)?tool\\s*\\("));
    for (auto it = re.globalMatch(code); it.hasNext();) {
        const auto m = it.next();
        if (auto d = readCall(code, m.capturedEnd() - 1)) out.emplace_back(m.capturedStart(), std::move(*d));
    }
    return out;
}

} // namespace

QString pythonString(const QString& s) {
    QString out = QStringLiteral("\"");
    for (QChar c : s) {
        if (c == QLatin1Char('\\') || c == QLatin1Char('"')) out += QLatin1Char('\\') + QString(c);
        else if (c == QLatin1Char('\n')) out += QStringLiteral("\\n");
        else if (c == QLatin1Char('\r')) continue;
        else if (c == QLatin1Char('\t')) out += QStringLiteral("\\t");
        else out += c;
    }
    return out + QLatin1Char('"');
}

QList<ToolDeclaration> toolsInScript(const QString& code) {
    QList<ToolDeclaration> out;
    for (const auto& [pos, d] : decorators(code)) {
        const Arg* a = argument(d, 0);
        if (!a || !a->isString) continue;
        auto value = [&](int k) {
            const Arg* v = argument(d, k);
            return v && v->isString ? v->value : QString();
        };
        out.push_back({a->value, value(1), value(2), value(3)});
    }
    return out;
}

QStringList toolIdsInScript(const QString& code) {
    QStringList ids;
    for (const ToolDeclaration& t : toolsInScript(code)) ids << t.id;
    return ids;
}

std::optional<QString> rewriteToolDecorator(const QString& code, const QString& id, const QString& name, const QString& category,
                                            const QString& description, QString* error) {
    for (const auto& [pos, d] : decorators(code)) {
        const Arg* idArg = argument(d, 0);
        if (!idArg || !idArg->isString || idArg->value != id) continue;
        // Replace from the end of the text backwards, so earlier positions stay valid.
        struct Edit {
            qsizetype start, end;
            QString text;
        };
        std::vector<Edit> edits;
        const std::array<QString, 4> values{QString(), name, category, description};
        QString missing;
        for (int k = 1; k <= 3; ++k) {
            const Arg* a = argument(d, k);
            if (a && !a->isString) {
                if (error) *error = QStringLiteral("The %1 of tool %2 is not a plain string in the script; edit it there.").arg(QLatin1String(kNames[static_cast<std::size_t>(k)]), id);
                return std::nullopt;
            }
            if (a) edits.push_back({a->start, a->end, pythonString(values[k])});
            else missing += QStringLiteral(", %1=%2").arg(QLatin1String(kNames[static_cast<std::size_t>(k)]), pythonString(values[k]));
        }
        if (!missing.isEmpty()) edits.push_back({d.args.back().end, d.args.back().end, missing});
        std::sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b) { return a.start > b.start; });
        QString out = code;
        for (const Edit& e : edits) out.replace(e.start, e.end - e.start, e.text);
        return out;
    }
    if (error) *error = QStringLiteral("No @bd.tool(\"%1\", ...) decorator in the script.").arg(id);
    return std::nullopt;
}

QString promotedScriptName(const QString& fileName) {
    if (fileName.startsWith(QLatin1String("agent_")) && fileName.size() > 9) return fileName.mid(6);
    return fileName;
}

} // namespace bd
