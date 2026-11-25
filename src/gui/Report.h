// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"

#include <QString>
#include <QStringList>

#include <utility>
#include <vector>

namespace bd {

/// What a findings report contains: the document, bookmarks and fields with their notes, search results and the
/// selection. Positions are 0-based; `indexBase` says how to show them.
struct ReportData {
    QString title;
    QString filePath;
    std::uint64_t totalBits = 0;
    std::uint64_t rowBits = 0;
    std::uint64_t shift = 0;
    QString format;
    int indexBase = 1;
    QStringList recipe; ///< how a derived tab was made
    struct Mark {
        QString name;
        BitPos start = 0;
        std::uint64_t length = 0;
        QString value;
        QString note;
    };
    std::vector<Mark> bookmarks;
    struct FieldInfo {
        QString name;
        std::uint64_t offset = 0;
        std::uint64_t length = 0;
        QString type;
        QString note;
        QStringList values; ///< in the first rows
    };
    std::vector<FieldInfo> fields;
    struct Results {
        QString title;
        QString description;
        std::uint64_t count = 0;
        std::vector<std::pair<BitPos, QString>> hits; ///< the first ones
    };
    std::vector<Results> results;
    QString selection;      ///< description
    QString selectionValue; ///< hex or binary
};

/// A self-contained HTML page.
QString reportHtml(const ReportData& data);
/// One line per item: section, name, bit, byte offset, length, value, note.
QString reportCsv(const ReportData& data);

} // namespace bd
