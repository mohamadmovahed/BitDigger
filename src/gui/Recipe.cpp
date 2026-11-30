// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/Recipe.h"

#include "gui/ToolRegistry.h"
#include "gui/IndexBase.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStandardPaths>

namespace bd {

namespace {
QString qs(const std::string& s) {
    return QString::fromStdString(s);
}
bool isText(ParamDef::Type t) {
    return t == ParamDef::Type::Text || t == ParamDef::Type::SaveFile || t == ParamDef::Type::Pattern;
}
} // namespace

QJsonObject recipeStep(const ITool& tool, const ParamValues& values, const ToolInput& in, bool selectionOnly) {
    QJsonObject step;
    const ToolInfo info = tool.info();
    step["tool"] = qs(info.id);
    step["name"] = qs(info.name);
    QJsonObject params;
    for (const ParamDef& p : tool.params()) {
        if (isText(p.type)) {
            params[qs(p.id)] = qs(values.text(p.id));
        } else {
            params[qs(p.id)] = static_cast<qint64>(values.integer(p.id));
        }
    }
    step["params"] = params;
    step["rowBits"] = QString::number(in.frames.rowBits);
    step["shift"] = QString::number(in.frames.shift);
    QJsonArray fields;
    for (const FieldRef& f : in.fields) {
        fields.append(QJsonObject{{"name", qs(f.name)}, {"offset", QString::number(f.offset)}, {"length", QString::number(f.length)}});
    }
    step["fields"] = fields;
    if (selectionOnly) {
        step["begin"] = QString::number(in.begin);
        step["end"] = QString::number(in.end);
        step["columnFirst"] = QString::number(in.columnFirst);
        step["columnBits"] = QString::number(in.columnBits);
    }
    return step;
}

QStringList describeRecipe(const QJsonArray& steps) {
    QStringList lines;
    int n = 1;
    for (const auto& v : steps) {
        const QJsonObject s = v.toObject();
        QStringList params;
        const QJsonObject p = s["params"].toObject();
        for (auto it = p.begin(); it != p.end(); ++it) {
            params << QStringLiteral("%1 %2").arg(it.key(), it.value().isString() ? it.value().toString()
                                                                                  : QString::number(it.value().toInteger()));
        }
        QString line = QStringLiteral("%1. %2").arg(n++).arg(s["name"].toString());
        if (!params.isEmpty()) line += QStringLiteral(" (") + params.join(QStringLiteral(", ")) + QLatin1Char(')');
        line += QObject::tr(", rows of %1 bits").arg(s["rowBits"].toString());
        if (s.contains("begin")) line += QObject::tr(", bits %1-%2 only").arg(s["begin"].toString(), s["end"].toString());
        lines << line;
    }
    return lines;
}

QString checkRecipe(const ToolRegistry& tools, const QJsonArray& steps) {
    if (steps.isEmpty()) return QObject::tr("The recipe has no steps.");
    for (const auto& v : steps) {
        const QJsonObject s = v.toObject();
        if (!tools.find(s["tool"].toString().toStdString())) {
            return QObject::tr("The tool \"%1\" (%2) is not available. Is its plugin or Python script loaded?")
                .arg(s["name"].toString(), s["tool"].toString());
        }
    }
    return {};
}

RecipeResult runRecipe(const ToolRegistry& tools, const QJsonArray& steps, std::shared_ptr<const BitSource> input,
                       JobControl& control, std::shared_ptr<const PacketLengths> inputLengths) {
    RecipeResult result;
    std::shared_ptr<const BitSource> current = std::move(input);
    std::shared_ptr<const PacketLengths> lengths = std::move(inputLengths);
    int n = 0;
    for (const auto& v : steps) {
        ++n;
        if (control.cancelled()) return result;
        const QJsonObject s = v.toObject();
        const ITool* tool = tools.find(s["tool"].toString().toStdString());
        if (!tool) {
            result.error = "Step " + std::to_string(n) + ": tool " + s["tool"].toString().toStdString() + " not available.";
            return result;
        }
        ParamValues values;
        const QJsonObject p = s["params"].toObject();
        for (const ParamDef& d : tool->params()) {
            const QJsonValue jv = p.value(qs(d.id));
            if (isText(d.type)) {
                values.setText(d.id, jv.isString() ? jv.toString().toStdString() : d.defaultText);
            } else {
                values.set(d.id, jv.isDouble() ? jv.toInteger() : d.defaultValue);
            }
        }
        const BitPos size = current->bitSize();
        RowGeometry frames{size, std::max<std::uint64_t>(1, s["rowBits"].toString().toULongLong()), s["shift"].toString().toULongLong()};
        std::vector<FieldRef> fields;
        for (const auto& fv : s["fields"].toArray()) {
            const QJsonObject f = fv.toObject();
            fields.push_back({f["name"].toString().toStdString(), f["offset"].toString().toULongLong(), f["length"].toString().toULongLong()});
        }
        ToolInput in{*current, 0, size, frames, fields};
        in.indexBase = static_cast<std::uint64_t>(indexBase());
        if (lengths && lengths->matches(frames)) in.rowLengths = &lengths->bits;
        if (s.contains("begin")) {
            in.begin = std::min<BitPos>(size, s["begin"].toString().toULongLong());
            in.end = std::min<BitPos>(size, s["end"].toString().toULongLong());
            in.columnFirst = s["columnFirst"].toString().toULongLong();
            in.columnBits = s["columnBits"].toString().toULongLong();
        }
        const std::string invalid = tool->validate(values, in);
        if (!invalid.empty()) {
            result.error = "Step " + std::to_string(n) + " (" + tool->info().name + "): " + invalid;
            return result;
        }
        BitWriter writer;
        ToolOutput out{writer, {}, {}, 0, {}};
        control.setTotal(in.end - in.begin);
        tool->run(in, values, out, control);
        if (control.cancelled()) return result;
        if (!out.report.empty()) {
            result.report += "== " + std::to_string(n) + ". " + tool->info().name + " ==\n" + out.report + "\n\n";
        }
        if (writer.bitCount() > 0) {
            current = writer.finish(tool->info().name);
            result.bits = current;
            result.rowBits = out.rowBits ? out.rowBits : frames.rowBits;
            lengths = makePacketLengths(result.rowBits, std::move(out.rowLengths));
            result.lengths = lengths;
        } else if (out.rowBits) {
            result.rowBits = out.rowBits;
        }
    }
    return result;
}

QString recipesFolder() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/recipes");
}

bool saveRecipe(const QString& folder, const QString& name, const QJsonArray& steps, QString* error) {
    QDir().mkpath(folder);
    QString safe = name;
    safe.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), QStringLiteral("_"));
    QFile f(folder + QLatin1Char('/') + safe + QStringLiteral(".bitdigger-recipe"));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = f.errorString();
        return false;
    }
    const QJsonObject root{{"format", "bitdigger-recipe"}, {"version", 1}, {"name", name}, {"steps", steps}};
    f.write(QJsonDocument(root).toJson());
    return true;
}

QList<QPair<QString, QString>> listRecipes(const QString& folder) {
    QList<QPair<QString, QString>> out;
    const QDir dir(folder);
    for (const QFileInfo& fi : dir.entryInfoList({QStringLiteral("*.bitdigger-recipe")}, QDir::Files, QDir::Name)) {
        QFile f(fi.absoluteFilePath());
        QString name = fi.completeBaseName();
        if (f.open(QIODevice::ReadOnly)) {
            const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
            if (o.contains("name")) name = o["name"].toString();
        }
        out.append({name, fi.absoluteFilePath()});
    }
    return out;
}

QJsonArray loadRecipe(const QString& path, QString* error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = f.errorString();
        return {};
    }
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (o["format"].toString() != QStringLiteral("bitdigger-recipe")) {
        if (error) *error = QObject::tr("Not a BitDigger recipe file.");
        return {};
    }
    return o["steps"].toArray();
}

} // namespace bd
