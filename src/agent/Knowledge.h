// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// What BitDigger learns as people use it, kept in the application data folder (shared by the window and
// bitdigger-mcp --headless): format signatures, and lessons that apply across files. Plain JSON files, readable and
// editable, exportable and importable.

#include "core/Signatures.h"

#include <QJsonObject>
#include <QString>

#include <QStringList>

#include <functional>
#include <map>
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

/// How often a tool has been used, and whether an AI agent wrote it (tool_usage.json). Agent-written Python tools that
/// keep proving useful are offered for promotion to permanent tools.
struct ToolUsage {
    QString id;
    int userRuns = 0, agentRuns = 0, failures = 0;
    QStringList files;         ///< titles of the tabs it ran on (distinct, at most 20)
    QString firstUsed, lastUsed;
    bool agentWritten = false; ///< saved by add_python_tool
    QString script;            ///< its script file, when known
    QString written;           ///< when the agent wrote it
    QString promoted;          ///< when the user made it a permanent tool (empty: not promoted)
    bool dontSuggest = false;  ///< the user said not to suggest promoting it

    int runs() const { return userRuns + agentRuns; }
    int goodRuns() const { return runs() - failures; }
    /// Written by an agent, not promoted, used successfully 3 times on 2 files or more, and not declined.
    bool readyForPromotion() const;
    /// e.g. "written by an AI agent on 2026-12-03; used 5 times (2 by you) on 3 files; promoted 2026-12-04"
    QString describe() const;
};

std::map<QString, ToolUsage> loadToolUsage();
bool saveToolUsage(const std::map<QString, ToolUsage>& usage, QString* error = nullptr);
/// Changes one tool's record (created when missing) and saves; thread safe.
void updateToolUsage(const QString& id, const std::function<void(ToolUsage&)>& change);
/// Counts a run (thread safe). file: the tab's title.
void recordToolRun(const QString& id, bool byAgent, bool ok, const QString& file);

} // namespace bd::agent
