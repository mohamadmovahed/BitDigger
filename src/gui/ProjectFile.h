// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "gui/BookmarkPanel.h"
#include "gui/FieldPanel.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <vector>

namespace bd {

/// Per-data-file state saved as JSON in "<data file>.bitdigger": bookmarks and view settings.
/// If the data file's folder is not writable the project goes to the application data folder instead.
struct ProjectState {
    std::vector<Bookmark> bookmarks;
    std::vector<Field> fields;
    QJsonObject view;
    QStringList notes; ///< analysis notes ("2026-12-03 you: ...")
};

class ProjectFile {
public:
    /// "<dataFile>.bitdigger" next to the data file.
    static QString preferredPath(const QString& dataFile);
    /// Fallback location in the application data folder, keyed by a hash of the data file path.
    static QString fallbackPath(const QString& dataFile);
    /// Existing project file for `dataFile`, or empty.
    static QString existingPath(const QString& dataFile);

    static bool load(const QString& dataFile, ProjectState& state, QString* error = nullptr);
    /// Saves next to the data file, falling back to the application data folder. Returns the path used.
    static QString save(const QString& dataFile, const ProjectState& state, QString* error = nullptr);
};

} // namespace bd
