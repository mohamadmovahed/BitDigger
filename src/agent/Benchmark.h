// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// A benchmark of captures with known answers: transport streams (plain, LSB first, NRZ-I), scrambled CCSDS frames, a
// custom telemetry format, GPS navigation subframes, HDLC, NMEA text and random bytes. BitDigger's own analysis
// (frame finder, signatures, transforms, randomness, positions) runs on each and is scored, so changes to the
// heuristics show up as numbers; the same files and their answers can be written out to score AI agents.

#include "core/BitSource.h"
#include "plugin_api/BitDiggerPlugin.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <memory>
#include <vector>

namespace bd::agent {

struct BenchmarkCase {
    QString name, description;
    std::shared_ptr<const BitSource> data;
    QJsonObject answer; ///< the facts an analysis should find (period, shift, sync, format, transform, fields, ...)
};

/// The cases (deterministic: the same bits every time).
std::vector<BenchmarkCase> benchmarkCases();

struct BenchmarkCheck {
    QString caseName, what;
    bool passed = false;
    QString got;
};

/// Runs BitDigger's analysis on every case. `tools` are the analysis tools (the descrambler checks need the
/// channel coding plugin's scrambler; without it they are skipped).
std::vector<BenchmarkCheck> runBenchmark(const std::vector<const ITool*>& tools);
/// "case  check  ok/FAIL  got", and the score.
QString benchmarkReport(const std::vector<BenchmarkCheck>& checks);
/// Writes <name>.bin for every case, answers.json and README.md (how to score an agent) into `folder`.
bool writeBenchmark(const QString& folder, QString* error = nullptr);

} // namespace bd::agent
