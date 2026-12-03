// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Promoting a Python tool an AI agent wrote to a permanent tool: the script's @bd.tool(...) decorator gets the name,
// menu category and description the user chose (the id stays, so recipes keep working), and the file loses its
// "agent_" prefix.

#include <QString>
#include <QStringList>

#include <optional>

namespace bd {

struct ToolDeclaration {
    QString id, name, category, description;
};

/// The tools a script declares with @bd.tool("id", "name", "category", "description", ...) (missing values empty).
QList<ToolDeclaration> toolsInScript(const QString& code);
QStringList toolIdsInScript(const QString& code);

/// The script with the decorator of tool `id` given these name, category and description; nullopt with an error when
/// the decorator cannot be found or read.
std::optional<QString> rewriteToolDecorator(const QString& code, const QString& id, const QString& name, const QString& category,
                                            const QString& description, QString* error = nullptr);

/// "agent_ccsds.py" -> "ccsds.py" (other names unchanged).
QString promotedScriptName(const QString& fileName);

/// A Python string literal for s.
QString pythonString(const QString& s);

} // namespace bd
