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

#include <functional>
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
};

class Workspace {
public:
    virtual ~Workspace() = default;
    /// Called on the GUI thread.
    virtual std::vector<TabSnapshot> tabs() const = 0;
    virtual std::vector<const ITool*> analysisTools() const = 0;
    virtual DataPolicy policy() const = 0;
};

/// MCP tool definitions (name, description, inputSchema) of every agent tool.
QJsonArray toolDefinitions();
/// Guidance for agents, sent as the server instructions when a client connects.
QString serverInstructions();

struct CallResult {
    QString text;
    bool isError = false;
    QString summary; ///< one line for the activity log
};
/// The slow part of a call, run on a worker thread. It only uses what prepareCall captured.
using CallJob = std::function<CallResult(JobControl&)>;

/// Checks the arguments and takes what the call needs from the workspace (on the GUI thread). Returns either
/// the result (quick calls and errors) or a job to run on a worker thread.
std::variant<CallResult, CallJob> prepareCall(const QString& name, const QJsonObject& args, const Workspace& workspace);

/// The parameters of an analysis tool from JSON: numbers, booleans, choice indexes or names, texts.
ParamValues paramValuesFromJson(const std::vector<ParamDef>& defs, const QJsonObject& json, QString* error);

} // namespace bd::agent
