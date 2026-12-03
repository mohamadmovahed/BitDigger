// SPDX-License-Identifier: GPL-3.0-or-later
#include "agent/Knowledge.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

namespace bd::agent {

namespace {
const char* kKinds[] = {"constant", "counter", "random", "varying"};

QString kindName(ColumnKind k) {
    return QLatin1String(kKinds[static_cast<int>(k)]);
}
ColumnKind kindOf(const QString& s) {
    for (int i = 0; i < 4; ++i)
        if (s == QLatin1String(kKinds[i])) return static_cast<ColumnKind>(i);
    return ColumnKind::Varying;
}
QString str(const std::string& s) {
    return QString::fromStdString(s);
}

std::optional<QJsonDocument> readJson(const QString& path, QString* error) {
    QFile f(path);
    if (!f.exists()) return QJsonDocument();
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = f.errorString();
        return std::nullopt;
    }
    QJsonParseError perr;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &perr);
    if (perr.error != QJsonParseError::NoError) {
        if (error) *error = QStringLiteral("%1: %2").arg(path, perr.errorString());
        return std::nullopt;
    }
    return doc;
}

bool writeJson(const QString& path, const QJsonDocument& doc, QString* error) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error) *error = f.errorString();
        return false;
    }
    f.write(doc.toJson(QJsonDocument::Indented));
    if (!f.commit()) {
        if (error) *error = f.errorString();
        return false;
    }
    return true;
}
} // namespace

QString knowledgeFolder() {
    QString dir = qEnvironmentVariable("BITDIGGER_DATA_DIR");
    if (dir.isEmpty()) dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    return dir;
}

QJsonObject SignatureLibrary::toJson(const FormatSignature& s) {
    QJsonArray columns, fields, notes;
    for (const auto& c : s.columns) {
        QJsonObject o{{"offset", qint64(c.offset)}, {"length", qint64(c.length)}, {"kind", kindName(c.kind)}};
        if (!c.value.empty()) o["value"] = str(c.value);
        columns.append(o);
    }
    for (const auto& f : s.fields)
        fields.append(QJsonObject{{"name", str(f.name)}, {"offset", qint64(f.offset)}, {"length", qint64(f.length)},
                                  {"type", str(f.type)}, {"note", str(f.note)}});
    for (const auto& n : s.notes) notes.append(str(n));
    QJsonObject o{{"id", str(s.id)},        {"name", str(s.name)}, {"description", str(s.description)},
                  {"source", str(s.source)}, {"created", str(s.created)}, {"period", qint64(s.period)},
                  {"sync", str(s.sync)},    {"columns", columns},  {"fields", fields},
                  {"notes", notes},         {"transform", str(s.transform)}};
    if (s.entropy >= 0) o["entropy"] = s.entropy;
    if (!s.recipe.empty()) o["recipe"] = QJsonDocument::fromJson(QByteArray::fromStdString(s.recipe)).array();
    return o;
}

std::optional<FormatSignature> SignatureLibrary::fromJson(const QJsonObject& o) {
    FormatSignature s;
    s.id = o.value("id").toString().toStdString();
    s.name = o.value("name").toString().toStdString();
    if (s.id.empty() || s.name.empty()) return std::nullopt;
    s.description = o.value("description").toString().toStdString();
    s.source = o.value("source").toString().toStdString();
    s.created = o.value("created").toString().toStdString();
    s.period = static_cast<std::uint64_t>(std::max<qint64>(0, o.value("period").toInteger()));
    s.sync = o.value("sync").toString().toStdString();
    if (s.sync.find_first_not_of("01") != std::string::npos || s.sync.size() > 256) return std::nullopt;
    for (const QJsonValue& v : o.value("columns").toArray()) {
        const QJsonObject c = v.toObject();
        s.columns.push_back({static_cast<std::uint64_t>(c.value("offset").toInteger()), static_cast<std::uint64_t>(c.value("length").toInteger()),
                             kindOf(c.value("kind").toString()), c.value("value").toString().toStdString()});
    }
    for (const QJsonValue& v : o.value("fields").toArray()) {
        const QJsonObject f = v.toObject();
        s.fields.push_back({f.value("name").toString().toStdString(), static_cast<std::uint64_t>(f.value("offset").toInteger()),
                            static_cast<std::uint64_t>(f.value("length").toInteger()), f.value("type").toString().toStdString(),
                            f.value("note").toString().toStdString()});
    }
    for (const QJsonValue& v : o.value("notes").toArray()) s.notes.push_back(v.toString().toStdString());
    s.entropy = o.contains("entropy") ? o.value("entropy").toDouble() : -1;
    s.transform = o.value("transform").toString().toStdString();
    if (o.value("recipe").isArray()) s.recipe = QJsonDocument(o.value("recipe").toArray()).toJson(QJsonDocument::Compact).toStdString();
    return s;
}

SignatureLibrary SignatureLibrary::load(QString* error) {
    SignatureLibrary lib;
    const auto doc = readJson(QDir(knowledgeFolder()).filePath(QStringLiteral("signatures.json")), error);
    if (!doc) return lib;
    for (const QJsonValue& v : doc->object().value("signatures").toArray())
        if (auto s = fromJson(v.toObject())) lib.m_user.push_back(std::move(*s));
    return lib;
}

bool SignatureLibrary::save(QString* error) const {
    QJsonArray list;
    for (const auto& s : m_user) list.append(toJson(s));
    return writeJson(QDir(knowledgeFolder()).filePath(QStringLiteral("signatures.json")),
                     QJsonDocument(QJsonObject{{"app", "BitDigger"}, {"kind", "format signatures"}, {"signatures", list}}), error);
}

std::vector<FormatSignature> SignatureLibrary::all() const {
    std::vector<FormatSignature> v = builtinSignatures();
    v.insert(v.end(), m_user.begin(), m_user.end());
    return v;
}

const FormatSignature& SignatureLibrary::add(FormatSignature s) {
    if (s.id.empty()) s.id = "user." + QUuid::createUuid().toString(QUuid::Id128).left(12).toStdString();
    if (s.created.empty()) s.created = QDate::currentDate().toString(Qt::ISODate).toStdString();
    if (s.source.empty()) s.source = "user";
    for (auto& existing : m_user)
        if (existing.id == s.id) {
            existing = std::move(s);
            return existing;
        }
    m_user.push_back(std::move(s));
    return m_user.back();
}

bool SignatureLibrary::remove(const std::string& id) {
    const auto it = std::find_if(m_user.begin(), m_user.end(), [&](const FormatSignature& s) { return s.id == id; });
    if (it == m_user.end()) return false;
    m_user.erase(it);
    return true;
}

int SignatureLibrary::importFile(const QString& path, QString* error) {
    if (!QFile::exists(path)) {
        if (error) *error = QStringLiteral("No file %1").arg(path);
        return -1;
    }
    const auto doc = readJson(path, error);
    if (!doc) return -1;
    int n = 0;
    for (const QJsonValue& v : doc->object().value("signatures").toArray()) {
        auto s = fromJson(v.toObject());
        if (!s || s->id.rfind("builtin.", 0) == 0) continue;
        if (s->source.empty() || s->source == "user") s->source = "imported from " + QFileInfo(path).fileName().toStdString();
        add(std::move(*s));
        ++n;
    }
    return n;
}

bool SignatureLibrary::exportFile(const QString& path, const std::vector<std::string>& ids, QString* error) const {
    QJsonArray list;
    for (const auto& s : all())
        if (ids.empty() || std::find(ids.begin(), ids.end(), s.id) != ids.end()) list.append(toJson(s));
    return writeJson(path, QJsonDocument(QJsonObject{{"app", "BitDigger"}, {"kind", "format signatures"}, {"signatures", list}}), error);
}

std::vector<Lesson> loadLessons() {
    std::vector<Lesson> out;
    const auto doc = readJson(QDir(knowledgeFolder()).filePath(QStringLiteral("lessons.json")), nullptr);
    if (!doc) return out;
    for (const QJsonValue& v : doc->object().value("lessons").toArray()) {
        const QJsonObject o = v.toObject();
        out.push_back({o.value("id").toString(), o.value("text").toString(), o.value("author").toString(), o.value("created").toString()});
    }
    return out;
}

bool saveLessons(const std::vector<Lesson>& lessons, QString* error) {
    QJsonArray list;
    for (const auto& l : lessons) list.append(QJsonObject{{"id", l.id}, {"text", l.text}, {"author", l.author}, {"created", l.created}});
    return writeJson(QDir(knowledgeFolder()).filePath(QStringLiteral("lessons.json")),
                     QJsonDocument(QJsonObject{{"app", "BitDigger"}, {"kind", "lessons"}, {"lessons", list}}), error);
}

Lesson addLesson(const QString& text, const QString& author) {
    auto lessons = loadLessons();
    Lesson l{QUuid::createUuid().toString(QUuid::Id128).left(12), text, author, QDateTime::currentDateTime().toString(Qt::ISODate)};
    lessons.push_back(l);
    saveLessons(lessons);
    return l;
}

} // namespace bd::agent
