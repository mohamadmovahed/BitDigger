// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "plugin_api/BitDiggerPlugin.h"

#include <QStringList>

#include <memory>
#include <vector>

class QLibrary;

namespace bd {

/// All tools: built-in ones and those from plugin libraries.
class ToolRegistry : public ToolSink {
public:
    ToolRegistry();
    ~ToolRegistry() override;

    void add(std::unique_ptr<ITool> tool) override;
    const std::vector<std::unique_ptr<ITool>>& tools() const { return m_tools; }
    const ITool* find(const std::string& id) const;
    /// Removes a tool (e.g. before reloading Python scripts). Do not call while the tool runs.
    void remove(const std::string& id);
    void addMessages(const QStringList& messages) { m_messages << messages; }

    /// Plugin folders: "plugins" next to the executable, ../lib/bitdigger/plugins (Linux installs) and the
    /// folders in BITDIGGER_PLUGIN_PATH.
    static QStringList defaultPluginFolders();
    /// Loads every plugin library in `folders`. Returns one line per library (loaded or why not).
    QStringList loadPlugins(const QStringList& folders);
    const QStringList& messages() const { return m_messages; }

private:
    std::vector<std::unique_ptr<ITool>> m_tools;
    std::vector<std::unique_ptr<QLibrary>> m_libraries; // kept loaded for the lifetime of the tools
    QStringList m_messages;
    QString m_currentPlugin;
};

} // namespace bd
