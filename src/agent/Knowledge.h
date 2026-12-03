// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// What BitDigger learns as people use it, kept in the application data folder (shared by the window and
// bitdigger-mcp --headless): format signatures, and lessons that apply across files. Plain JSON files, readable and
// editable, exportable and importable.

#include "core/Signatures.h"

#include <QJsonObject>
#include <QString>

#include <optional>
#include <vector>

namespace bd::agent {

/// The folder (created when needed). BITDIGGER_DATA_DIR overrides it.
QString knowledgeFolder();

class SignatureLibrary {
public:
    /// Loads the user's signatures from the knowledge folder (missing file: none).
    static SignatureLibrary load(QString* error = nullptr);
    bool save(QString* error = nullptr) const;

    /// Built-in signatures first, then the user's.
    std::vector<FormatSignature> all() const;
    const std::vector<FormatSignature>& user() const { return m_user; }
    /// Adds or replaces (same id). Gives the signature an id and date when it has none.
    const FormatSignature& add(FormatSignature s);
    bool remove(const std::string& id);

    /// Adds the signatures of an exported file (same ids replaced); returns how many.
    int importFile(const QString& path, QString* error = nullptr);
    bool exportFile(const QString& path, const std::vector<std::string>& ids, QString* error = nullptr) const;

    static QJsonObject toJson(const FormatSignature& s);
    static std::optional<FormatSignature> fromJson(const QJsonObject& o);

private:
    std::vector<FormatSignature> m_user;
};

struct Lesson {
    QString id, text, author, created;
};

/// Lessons that apply across files ("our receivers write captures LSB first").
std::vector<Lesson> loadLessons();
bool saveLessons(const std::vector<Lesson>& lessons, QString* error = nullptr);
Lesson addLesson(const QString& text, const QString& author);

} // namespace bd::agent
