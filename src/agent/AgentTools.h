// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The tools BitDigger offers to AI agents (through MCP): read-only analysis of the open tabs. Everything here is
// independent of the GUI; the application supplies a Workspace with snapshots of its tabs.

#include "core/BitSource.h"
#include "core/Job.h"
#include "core/PacketLengths.h"
#include "core/RowLayout.h"
#include "plugin_api/BitDiggerPlugin.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <any>
#include <functional>
#include <optional>
#include <memory>
#include <variant>
#include <vector>

namespace bd::agent {

/// What the user lets agents see. Enforced here, whatever the client or model does.
struct DataPolicy {
    enum class Level {
        StatisticsOnly, ///< summaries, statistics, positions; no raw bits
        Limited,        ///< raw bits too, at most maxBitsPerCall per call
        Full            ///< no limit on raw bits
    };
    Level level = Level::Limited;
    std::uint64_t maxBitsPerCall = 8192;
    bool selectionOnly = false;    ///< Limited: raw bits only from inside the current selection
    bool allowToolReports = true;  ///< reports of analysis tools (they may quote decoded content)
    bool allowImages = true;       ///< render_view pictures of the bits (not with StatisticsOnly)
    std::uint64_t maxImageBits = std::uint64_t{4} << 20; ///< Limited: bits one picture may show

    /// One line for agents and the activity log, e.g. "limited: up to 8192 raw bits per call".
    QString describe() const;
};

/// One open tab as the agent sees it, taken on the GUI thread. The source stays valid while the snapshot lives.
struct TabSnapshot {
    int id = 0;          ///< stable while the tab is open
    QString title;
    QString origin;      ///< how a derived tab was made
    QString filePath;
    std::shared_ptr<const BitSource> source; ///< the data as displayed (bit order / inversion applied)
    RowGeometry geometry;                    ///< columns (rowBits) and shift
    std::vector<FieldRef> fields;
    std::shared_ptr<const PacketLengths> lengths; ///< when the rows are packets (matches geometry)
    bool current = false;
    bool hasSelection = false;
    BitPos selectionStart = 0; ///< bits covered by the selection (a Rows / Columns block: its whole rows)
    BitPos selectionEnd = 0;
    QString selectionText;     ///< how the user sees the selection, e.g. "rows 5-9" (their index base)
    int indexBase = 1;         ///< the user sees indexes from this base; agent tools always count from 0
    QString recipe;            ///< JSON array of the tool steps that made this tab (empty for opened files)
    QStringList notes;         ///< analysis notes kept with the tab's file ("2026-12-03 you: ...")
};

struct CallResult {
    CallResult() = default;
    CallResult(QString text_, bool isError_ = false, QString summary_ = {})
        : text(std::move(text_)), isError(isError_), summary(std::move(summary_)) {}
    QString text;
    bool isError = false;
    QString summary; ///< one line for the activity log
    QByteArray png;  ///< a picture to go with the text (render_view)
};
/// The slow part of a call, run on a worker thread. It only uses what prepareCall captured.
using CallJob = std::function<CallResult(JobControl&)>;

/// What an action changes, for the user's permissions (View > AI Agents).
enum class ActionKind {
    View,   ///< the view: columns, selection, fields, bookmarks, the current tab
    Create, ///< new tabs (tool output), packet lengths
    Code,   ///< Python tools: code that runs in BitDigger
    Memory  ///< analysis notes and lessons
};
const char* actionKindName(ActionKind kind);

/// An agent action: approved by the user (or their standing permission), optionally computed on a worker
/// thread, then applied on the GUI thread.
struct ActionRequest {
    ActionKind kind = ActionKind::View;
    QString title;   ///< what will happen, e.g. "Set the columns of tab 1 to 1504 bits"
    QString details; ///< more to review before approving (e.g. the code of a Python tool)
    std::function<std::any(JobControl&)> compute; ///< optional, worker thread, after approval
    std::function<CallResult(std::any& computed)> apply; ///< GUI thread
};

class Workspace {
public:
    virtual ~Workspace() = default;
    /// Called on the GUI thread.
    virtual std::vector<TabSnapshot> tabs() const = 0;
    virtual std::vector<const ITool*> analysisTools() const = 0;
    virtual DataPolicy policy() const = 0;

    /// Actions (tools that change something). A workspace that offers none refuses them.
    virtual std::variant<CallResult, ActionRequest> prepareAction(const QString& name, const QJsonObject& args) {
        (void)args;
        return CallResult{QStringLiteral("\"%1\" is not available here.").arg(name), true, QStringLiteral("not available")};
    }
    /// Asks the user (or applies their standing permission) and calls `answer` once, now or later.
    virtual void requestApproval(int callId, const ActionRequest& request, std::function<void(bool approved, QString reason)> answer) {
        (void)callId;
        (void)request;
        answer(false, QStringLiteral("Actions are not available."));
    }
    /// The client cancelled a call that waits for approval.
    virtual void withdrawApproval(int callId) { (void)callId; }
    /// Keeps a note with a tab (its file's project). False when the tab is gone.
    virtual bool addTabNote(int tabId, const QString& text, const QString& author) {
        (void)tabId;
        (void)text;
        (void)author;
        return false;
    }

    /// Tools only this workspace offers (e.g. open_file in headless mode), listed after the standard ones.
    virtual QJsonArray extraToolDefinitions() const { return {}; }
    /// Handles an extra tool; nullopt for any other name.
    virtual std::optional<std::variant<CallResult, CallJob, ActionRequest>> prepareExtra(const QString& name, const QJsonObject& args) {
        (void)name;
        (void)args;
        return std::nullopt;
    }
};

/// MCP tool definitions (name, description, inputSchema) of every agent tool.
QJsonArray toolDefinitions();
/// Guidance for agents, sent as the server instructions when a client connects.
QString serverInstructions();

/// Checks the arguments and takes what the call needs from the workspace (on the GUI thread). Returns either
/// the result (quick calls and errors) or a job to run on a worker thread.
/// Action tools go to workspace.prepareAction().
std::variant<CallResult, CallJob, ActionRequest> prepareCall(const QString& name, const QJsonObject& args, Workspace& workspace);
/// True for the tools that change something (they need the user's permission).
bool isActionTool(const QString& name);

/// What running an analysis tool gives (for opening its output as a tab).
struct ToolRun {
    std::shared_ptr<const BitSource> bits; ///< nullptr: no output data
    std::string report;
    std::string outputName;
    std::uint64_t rowBits = 0;
    std::vector<std::uint64_t> rowLengths;
};
/// Validates and prepares an analysis tool call from agent arguments (tool, params, range) on a tab.
struct ToolCallSetup {
    const ITool* tool = nullptr;
    ParamValues values;
    BitPos begin = 0, end = 0;
};
std::optional<ToolCallSetup> toolCallSetup(const QJsonObject& args, const TabSnapshot& tab, const Workspace& ws, QString* error);
ToolRun runTool(const ToolCallSetup& setup, const TabSnapshot& tab, JobControl& control);
/// The tab an argument "tab" names, or the current one.
std::optional<TabSnapshot> findTab(const QJsonObject& args, const Workspace& ws, QString* error);

/// The parameters of an analysis tool from JSON: numbers, booleans, choice indexes or names, texts.
ParamValues paramValuesFromJson(const std::vector<ParamDef>& defs, const QJsonObject& json, QString* error);

} // namespace bd::agent
