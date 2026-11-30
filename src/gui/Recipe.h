// SPDX-License-Identifier: GPL-3.0-or-later
// Tool recipes: the chain of tools (with their settings) that produced a document, saved as JSON and run
// again on other data in one go.
#pragma once

#include "core/PacketLengths.h"

#include "plugin_api/BitDiggerPlugin.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <memory>

namespace bd {

class ToolRegistry;

/// One step: the tool, its settings and the row geometry, fields and range it ran with.
QJsonObject recipeStep(const ITool& tool, const ParamValues& values, const ToolInput& input, bool selectionOnly);

/// Readable one-line description of each step, e.g. "1. Descrambler / Scrambler (preset 2, mode 0)".
QStringList describeRecipe(const QJsonArray& steps);

struct RecipeResult {
    std::shared_ptr<const BitSource> bits; ///< output of the last step that produced data (null if none)
    std::string report;                    ///< reports of all steps, with headings
    std::uint64_t rowBits = 0;
    std::shared_ptr<const PacketLengths> lengths; ///< packet lengths of the output rows, if the last step gave them
    std::string error;
};

/// Checks that every tool of the recipe is available. Returns an error message or "".
QString checkRecipe(const ToolRegistry& tools, const QJsonArray& steps);

/// Runs the steps one after another (on a worker thread): each step reads the previous step's output.
RecipeResult runRecipe(const ToolRegistry& tools, const QJsonArray& steps, std::shared_ptr<const BitSource> input,
                       JobControl& control, std::shared_ptr<const PacketLengths> inputLengths = nullptr);

/// Saved recipes: <folder>/<name>.bitdigger-recipe (JSON). The default folder is in the user's app data.
QString recipesFolder();
bool saveRecipe(const QString& folder, const QString& name, const QJsonArray& steps, QString* error = nullptr);
/// Name -> file path, sorted by name.
QList<QPair<QString, QString>> listRecipes(const QString& folder);
QJsonArray loadRecipe(const QString& path, QString* error = nullptr);

} // namespace bd
