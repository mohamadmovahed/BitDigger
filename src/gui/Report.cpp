// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/Report.h"

#include "core/Offsets.h"

#include <QDateTime>
#include <QLocale>

namespace bd {

namespace {
QString esc(const QString& s) {
    return s.toHtmlEscaped();
}
QString num(std::uint64_t v) {
    return QLocale().toString(static_cast<qulonglong>(v));
}
QString byteHex(BitPos pos) {
    return QStringLiteral("0x") + QString::fromStdString(formatByteBitHex(pos));
}
QString csvField(QString s) {
    if (s.contains(QLatin1Char(',')) || s.contains(QLatin1Char('"')) || s.contains(QLatin1Char('\n'))) {
        s.replace(QStringLiteral("\""), QStringLiteral("\"\""));
        return QLatin1Char('"') + s + QLatin1Char('"');
    }
    return s;
}
} // namespace

QString reportHtml(const ReportData& d) {
    const auto shown = [&](std::uint64_t i) { return i + static_cast<std::uint64_t>(d.indexBase); };
    QString h;
    h += QStringLiteral("<!doctype html><html><head><meta charset=\"utf-8\"><title>%1 — BitDigger report</title>").arg(esc(d.title));
    h += QStringLiteral(
        "<style>body{font:14px/1.45 system-ui,sans-serif;margin:2rem auto;max-width:1100px;padding:0 1rem;color:#1d2430}"
        "h1{font-size:1.5rem}h2{font-size:1.15rem;margin-top:2rem;border-bottom:1px solid #d8dde6;padding-bottom:.3rem}"
        "table{border-collapse:collapse;width:100%;margin:.5rem 0}th,td{border:1px solid #d8dde6;padding:.3rem .5rem;"
        "text-align:left;vertical-align:top}th{background:#f1f4f8}td.mono,code{font-family:ui-monospace,monospace;"
        "font-size:12.5px;word-break:break-all}.muted{color:#5b6573}"
        "@media (prefers-color-scheme:dark){body{background:#15181d;color:#e3e7ee}th{background:#232831}"
        "th,td{border-color:#353b45}h2{border-color:#353b45}.muted{color:#9aa3b0}}</style></head><body>");
    h += QStringLiteral("<h1>%1</h1>").arg(esc(d.title));
    h += QStringLiteral("<p class=\"muted\">BitDigger report, %1</p>").arg(QDateTime::currentDateTime().toString(Qt::ISODate));
    h += QStringLiteral("<table><tr><th>File</th><td>%1</td></tr><tr><th>Size</th><td>%2 bits (%3 bytes)</td></tr>"
                        "<tr><th>Rows</th><td>%4 bits per row, shift %5, shown as %6</td></tr>"
                        "<tr><th>Numbering</th><td>bits, rows and columns from %7; byte offsets from 0x0</td></tr></table>")
             .arg(esc(d.filePath.isEmpty() ? QStringLiteral("(made by tools)") : d.filePath), num(d.totalBits),
                  num(d.totalBits / 8), num(d.rowBits), num(d.shift), esc(d.format))
             .arg(d.indexBase);
    if (!d.recipe.isEmpty()) {
        h += QStringLiteral("<h2>How this data was made</h2><ol>");
        for (const QString& s : d.recipe) h += QStringLiteral("<li>%1</li>").arg(esc(s));
        h += QStringLiteral("</ol>");
    }
    h += QStringLiteral("<h2>Bookmarks (%1)</h2>").arg(d.bookmarks.size());
    if (d.bookmarks.empty()) {
        h += QStringLiteral("<p class=\"muted\">None.</p>");
    } else {
        h += QStringLiteral("<table><tr><th>Name</th><th>Bit</th><th>Byte</th><th>Length</th><th>Value</th><th>Note</th></tr>");
        for (const auto& b : d.bookmarks) {
            h += QStringLiteral("<tr><td>%1</td><td>%2</td><td><code>%3</code></td><td>%4 bits</td><td class=\"mono\">%5</td><td>%6</td></tr>")
                     .arg(esc(b.name), num(shown(b.start)), byteHex(b.start), num(b.length), esc(b.value), esc(b.note));
        }
        h += QStringLiteral("</table>");
    }
    h += QStringLiteral("<h2>Fields (%1)</h2>").arg(d.fields.size());
    if (d.fields.empty()) {
        h += QStringLiteral("<p class=\"muted\">None.</p>");
    } else {
        h += QStringLiteral("<table><tr><th>Name</th><th>Bits in the row</th><th>Type</th><th>Values in the first rows</th><th>Note</th></tr>");
        for (const auto& f : d.fields) {
            h += QStringLiteral("<tr><td>%1</td><td>%2 – %3 (%4 bits)</td><td>%5</td><td class=\"mono\">%6</td><td>%7</td></tr>")
                     .arg(esc(f.name), num(shown(f.offset)), num(shown(f.offset + f.length - 1)), num(f.length), esc(f.type),
                          esc(f.values.join(QStringLiteral(", "))), esc(f.note));
        }
        h += QStringLiteral("</table>");
    }
    if (!d.results.empty()) {
        h += QStringLiteral("<h2>Search results</h2>");
        for (const auto& r : d.results) {
            h += QStringLiteral("<h3>%1 — %2 results</h3><p class=\"muted\">%3</p>").arg(esc(r.title), num(r.count), esc(r.description));
            if (!r.hits.empty()) {
                h += QStringLiteral("<table><tr><th>Bit</th><th>Byte</th><th>Value</th></tr>");
                for (const auto& [pos, text] : r.hits) {
                    h += QStringLiteral("<tr><td>%1</td><td><code>%2</code></td><td class=\"mono\">%3</td></tr>")
                             .arg(num(shown(pos)), byteHex(pos), esc(text));
                }
                h += QStringLiteral("</table>");
                if (r.count > r.hits.size()) {
                    h += QStringLiteral("<p class=\"muted\">… %1 more</p>").arg(num(r.count - r.hits.size()));
                }
            }
        }
    }
    if (!d.selection.isEmpty()) {
        h += QStringLiteral("<h2>Selection</h2><p>%1</p>").arg(esc(d.selection));
        if (!d.selectionValue.isEmpty()) {
            h += QStringLiteral("<p class=\"mono\"><code>%1</code></p>").arg(esc(d.selectionValue));
        }
    }
    h += QStringLiteral("</body></html>\n");
    return h;
}

QString reportCsv(const ReportData& d) {
    const auto shown = [&](std::uint64_t i) { return QString::number(i + static_cast<std::uint64_t>(d.indexBase)); };
    QString c = QStringLiteral("section,name,bit,byte,length,value,note\n");
    auto line = [&](const QStringList& cells) {
        QStringList out;
        for (const QString& s : cells) out << csvField(s);
        c += out.join(QLatin1Char(',')) + QLatin1Char('\n');
    };
    line({QStringLiteral("document"), d.title, QString(), QString(), QString::number(d.totalBits),
          QStringLiteral("%1 bits per row, shift %2").arg(d.rowBits).arg(d.shift), d.filePath});
    for (const auto& b : d.bookmarks) {
        line({QStringLiteral("bookmark"), b.name, shown(b.start), byteHex(b.start), QString::number(b.length), b.value, b.note});
    }
    for (const auto& f : d.fields) {
        line({QStringLiteral("field"), f.name, shown(f.offset), QString(), QString::number(f.length),
              f.type + QStringLiteral(": ") + f.values.join(QStringLiteral(" ")), f.note});
    }
    for (const auto& r : d.results) {
        for (const auto& [pos, text] : r.hits) {
            line({QStringLiteral("result"), r.title, shown(pos), byteHex(pos), QString(), text, QString()});
        }
    }
    return c;
}

} // namespace bd
