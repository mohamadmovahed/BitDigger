// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/ProjectFile.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>

namespace bd {

namespace {
constexpr int kVersion = 1;

QJsonObject toJson(const ProjectState& state) {
    QJsonArray marks;
    for (const Bookmark& b : state.bookmarks) {
        marks.append(QJsonObject{
            {"name", b.name},
            // 64-bit positions as strings: JSON numbers lose precision above 2^53.
            {"start", QString::number(b.start)},
            {"length", QString::number(b.length)},
            {"color", b.color.name()},
            {"note", b.note},
        });
    }
    QJsonArray fields;
    for (const Field& f : state.fields) {
        fields.append(QJsonObject{
            {"name", f.name},
            {"offset", QString::number(f.offset)},
            {"length", QString::number(f.length)},
            {"color", f.color.name()},
            {"type", QString::fromLatin1(fieldTypeName(f.type).data(), static_cast<qsizetype>(fieldTypeName(f.type).size()))},
            {"note", f.note},
        });
    }
    QJsonObject root{{"app", "BitDigger"}, {"version", kVersion}, {"bookmarks", marks}, {"fields", fields}, {"view", state.view}};
    if (!state.notes.isEmpty()) root["notes"] = QJsonArray::fromStringList(state.notes);
    return root;
}

bool writeFile(const QString& path, const QByteArray& bytes, QString* error) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit()) {
        if (error) {
            *error = f.errorString();
        }
        return false;
    }
    return true;
}
} // namespace

QString ProjectFile::preferredPath(const QString& dataFile) {
    return QFileInfo(dataFile).absoluteFilePath() + QStringLiteral(".bitdigger");
}

QString ProjectFile::fallbackPath(const QString& dataFile) {
    const QByteArray hash = QCryptographicHash::hash(QFileInfo(dataFile).absoluteFilePath().toUtf8(),
                                                     QCryptographicHash::Sha1)
                                .toHex();
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/projects";
    return dir + "/" + QFileInfo(dataFile).fileName() + "-" + QString::fromLatin1(hash.left(12)) + ".bitdigger";
}

QString ProjectFile::existingPath(const QString& dataFile) {
    for (const QString& p : {preferredPath(dataFile), fallbackPath(dataFile)}) {
        if (QFileInfo::exists(p)) {
            return p;
        }
    }
    return {};
}

bool ProjectFile::load(const QString& dataFile, ProjectState& state, QString* error) {
    const QString path = existingPath(dataFile);
    if (path.isEmpty()) {
        return false;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) {
            *error = f.errorString();
        }
        return false;
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &parseError);
    if (!doc.isObject()) {
        if (error) {
            *error = parseError.errorString();
        }
        return false;
    }
    const QJsonObject root = doc.object();
    state.bookmarks.clear();
    for (const QJsonValue& v : root.value("bookmarks").toArray()) {
        const QJsonObject o = v.toObject();
        Bookmark b;
        b.name = o.value("name").toString();
        b.start = o.value("start").toString().toULongLong();
        b.length = std::max<qulonglong>(1, o.value("length").toString().toULongLong());
        b.color = QColor(o.value("color").toString());
        if (!b.color.isValid()) {
            b.color = Qt::darkYellow;
        }
        b.note = o.value("note").toString();
        state.bookmarks.push_back(std::move(b));
    }
    state.notes.clear();
    for (const QJsonValue& v : root.value("notes").toArray()) state.notes << v.toString();
    state.fields.clear();
    for (const QJsonValue& v : root.value("fields").toArray()) {
        const QJsonObject o = v.toObject();
        Field field;
        field.name = o.value("name").toString();
        field.offset = o.value("offset").toString().toULongLong();
        field.length = std::max<qulonglong>(1, o.value("length").toString().toULongLong());
        field.color = QColor(o.value("color").toString());
        if (!field.color.isValid()) {
            field.color = Qt::darkCyan;
        }
        field.note = o.value("note").toString();
        const QString type = o.value("type").toString();
        for (FieldType t : kAllFieldTypes) {
            if (type == QLatin1String(fieldTypeName(t).data(), static_cast<qsizetype>(fieldTypeName(t).size()))) {
                field.type = t;
            }
        }
        state.fields.push_back(std::move(field));
    }
    state.view = root.value("view").toObject();
    return true;
}

QString ProjectFile::save(const QString& dataFile, const ProjectState& state, QString* error) {
    const QByteArray bytes = QJsonDocument(toJson(state)).toJson(QJsonDocument::Indented);
    // Keep using an existing file wherever it is; otherwise try next to the data, then the app folder.
    const QString existing = existingPath(dataFile);
    QStringList candidates;
    if (!existing.isEmpty()) {
        candidates << existing;
    }
    candidates << preferredPath(dataFile) << fallbackPath(dataFile);
    candidates.removeDuplicates();
    for (const QString& path : candidates) {
        if (writeFile(path, bytes, error)) {
            return path;
        }
    }
    return {};
}

} // namespace bd
