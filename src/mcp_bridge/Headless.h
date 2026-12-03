// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// bitdigger-mcp --headless: agents work without the BitDigger window. Files are opened by the agent (open_file,
// inside the allowed folder) or on the command line; tabs live in memory; the data policy and the allowed
// actions come from the command line, since there is nobody to ask.

#include "agent/AgentTools.h"
#include "gui/ToolRegistry.h"

#include <QDir>

#include <memory>
#include <set>

namespace bd::headless {

struct Options {
    agent::DataPolicy policy;
    std::set<agent::ActionKind> allowed{agent::ActionKind::View, agent::ActionKind::Memory}; ///< actions done without asking
    QString root;                 ///< open_file only inside this folder
    QStringList files;            ///< opened at start
    QStringList pluginFolders;
};

/// Parses the command line (after --headless). Returns an error message, or empty.
QString parseOptions(const QStringList& args, Options& options);
QString usage();

class Workspace : public agent::Workspace {
public:
    explicit Workspace(Options options);

    std::vector<agent::TabSnapshot> tabs() const override;
    std::vector<const ITool*> analysisTools() const override;
    agent::DataPolicy policy() const override { return m_options.policy; }
    std::variant<agent::CallResult, agent::ActionRequest> prepareAction(const QString& name, const QJsonObject& args) override;
    void requestApproval(int callId, const agent::ActionRequest& request, std::function<void(bool, QString)> answer) override;
    QJsonArray extraToolDefinitions() const override;
    bool addTabNote(int tabId, const QString& text, const QString& author) override;
    std::optional<std::variant<agent::CallResult, agent::CallJob, agent::ActionRequest>> prepareExtra(const QString& name,
                                                                                                    const QJsonObject& args) override;

    /// Opens a file as a new tab; returns its id, or 0 with an error.
    int openFile(const QString& path, QString* error);
    const QStringList& pluginMessages() const { return m_pluginMessages; }

private:
    struct Tab {
        int id = 0;
        QString title, origin, path;
        std::shared_ptr<const BitSource> source;
        RowGeometry geometry;
        std::vector<FieldRef> fields;
        std::shared_ptr<const PacketLengths> lengths;
        bool hasSelection = false;
        BitPos selStart = 0, selEnd = 0;
        std::vector<std::tuple<QString, BitPos, std::uint64_t, QString>> bookmarks; ///< name, start, length, note
        QStringList notes;
    };
    Tab* tab(int id);
    int addTab(Tab tab);

    Options m_options;
    ToolRegistry m_registry;
    QStringList m_pluginMessages;
    std::vector<Tab> m_tabs;
    int m_current = 0; ///< tab id
    int m_nextId = 1;
};

} // namespace bd::headless
