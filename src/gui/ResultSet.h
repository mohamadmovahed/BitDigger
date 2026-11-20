// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Search.h"

#include <QColor>
#include <QString>

#include <memory>

namespace bd {

/// The results of one search: what was searched, the hits, and the job's state.
/// Shared between the running job (worker thread) and the UI.
struct ResultSet {
    enum class Type { Strings, Pattern, Diff, Floats };

    Type type = Type::Strings;
    QString title;       ///< short tab title
    QString description; ///< full description of the search
    QColor color = QColor(255, 196, 0);
    std::shared_ptr<const BitSource> source; ///< the data as searched (with bit order / inversion)
    std::shared_ptr<const BitSource> base;   ///< the document's data, to match results with documents
    std::shared_ptr<const BitSource> other;  ///< Diff: the data compared with
    BitPos otherOffset = 0;                  ///< Diff: where `other` is read from
    std::shared_ptr<ResultStore> store = std::make_shared<ResultStore>();
    StringFinderOptions strings; ///< for decoding string hits
    bool extractRowsWhenDone = false; ///< open the rows that contain a result as a new document
    JobControl control;
    bool running = true;
    JobResult result;
    double seconds = 0;

    /// Text shown for a hit: decoded string, or the matched bits.
    QString text(const Hit& hit, std::size_t maxChars = 200) const;
    /// Short description of the hit kind: "ASCII", "BCD", "exact", "2 errors, inverted".
    QString info(const Hit& hit) const;
};

} // namespace bd
