// SPDX-License-Identifier: GPL-3.0-or-later
//
// BitDigger tool / plugin interface.
//
// A tool reads bits from the current data (whole data or the selection) and writes new bits and/or a text
// report. It describes its settings with ParamDef entries; BitDigger builds the settings dialog from them,
// runs the tool in the background and opens the output as a new document.
//
// External plugins are shared libraries placed in a "plugins" folder next to the BitDigger executable (or in
// a folder listed in the BITDIGGER_PLUGIN_PATH environment variable). They export two C functions:
//
//     BD_PLUGIN_EXPORT int  bitdigger_plugin_api_version();          // return bd::kPluginApiVersion
//     BD_PLUGIN_EXPORT void bitdigger_register_tools(bd::ToolSink&); // add tools
//
// Plugins exchange C++ objects with the application, so they must be built with the same compiler and
// standard library as BitDigger, against the same version of these headers.
#pragma once

#include "core/BitSource.h"
#include "core/BitWriter.h"
#include "core/Job.h"
#include "core/RowLayout.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#if defined(_WIN32)
#define BD_PLUGIN_EXPORT extern "C" __declspec(dllexport)
#else
#define BD_PLUGIN_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace bd {

/// Bump when ITool, ParamDef, ToolInput or ToolOutput change incompatibly.
inline constexpr int kPluginApiVersion = 2; // 2: packet lengths in ToolInput / ToolOutput

/// One setting of a tool. The dialog shows `label` with an editor chosen by `type`.
struct ParamDef {
    enum class Type {
        Integer, ///< spin box between min and max
        Boolean, ///< check box
        Choice,  ///< combo box of `choices`; value = index
        Text,    ///< line edit (e.g. a hex key or a polynomial)
        Field,   ///< combo box of the document's fields; value = index into ToolInput::fields
        SaveFile, ///< path of a file to write, with a Browse button; `choices[0]` is the file filter, e.g.
                  ///< "PCAP files (*.pcap)". Value = text.
        Pattern   ///< bit pattern: binary ("0111 1110", x = don't care) or hex ("0x1ACF FC1D"); the dialog fills
                  ///< it from the selected bits and has a "From Selection" button. Value = text; see parseToolPattern().
    };

    std::string id;
    std::string label;
    Type type = Type::Integer;
    std::int64_t defaultValue = 0;
    std::int64_t min = 0;
    std::int64_t max = 1'000'000;
    std::vector<std::string> choices;
    std::string defaultText;
    std::string tooltip;
};

/// Values chosen in the dialog, by ParamDef::id.
class ParamValues {
public:
    void set(const std::string& id, std::int64_t value) { m_numbers[id] = value; }
    void setText(const std::string& id, std::string text) { m_texts[id] = std::move(text); }

    std::int64_t integer(const std::string& id, std::int64_t fallback = 0) const {
        const auto it = m_numbers.find(id);
        return it == m_numbers.end() ? fallback : it->second;
    }
    bool flag(const std::string& id) const { return integer(id) != 0; }
    std::string text(const std::string& id) const {
        const auto it = m_texts.find(id);
        return it == m_texts.end() ? std::string() : it->second;
    }

private:
    std::map<std::string, std::int64_t> m_numbers;
    std::map<std::string, std::string> m_texts;
};

/// A field defined in the document (bit range inside every frame).
struct FieldRef {
    std::string name;
    std::uint64_t offset = 0;
    std::uint64_t length = 0;
};

struct ToolInput {
    const BitSource& source;    ///< the data as displayed (bit order / inversion applied)
    BitPos begin = 0;           ///< bits to process: [begin, end)
    BitPos end = 0;
    RowGeometry frames;         ///< current frame width and shift (for frame-based tools)
    std::vector<FieldRef> fields;
    /// When the user selected a Columns block: the block's bits inside each row ([begin, end) then covers its rows).
    /// 0 bits = whole rows.
    std::uint64_t columnFirst = 0;
    std::uint64_t columnBits = 0;
    /// The user's index base (1 or 0): add it to bit / row numbers shown in reports.
    std::uint64_t indexBase = 0;
    /// When the rows are packets padded to one width: the length in bits of each row of `frames` (file order;
    /// rows past the end are whole rows). nullptr when the lengths are not known.
    const std::vector<std::uint64_t>* rowLengths = nullptr;

    /// Length in bits of row `row` of `frames` (the whole row when the lengths are not known).
    std::uint64_t rowLength(std::uint64_t row) const {
        const std::uint64_t whole = frames.bitsInRow(row);
        if (!rowLengths || row >= rowLengths->size()) return whole;
        return std::min((*rowLengths)[row], whole);
    }
};

struct ToolOutput {
    BitWriter& bits;     ///< output bits; leave empty when the tool only reports
    std::string report;  ///< optional text shown to the user (statistics, warnings)
    std::string outputName; ///< optional title for the output document
    std::uint64_t rowBits = 0; ///< optional row width for showing the output (0 = keep the current width)
    /// Optional: when the output rows are packets padded to rowBits, the length in bits of each row.
    std::vector<std::uint64_t> rowLengths;
};

struct ToolInfo {
    std::string id;          ///< unique, stable identifier, e.g. "line.manchester"
    std::string name;        ///< menu text, e.g. "Manchester Decode"
    std::string category;    ///< menu group, e.g. "Line Codes"
    std::string description; ///< one or two sentences shown in the dialog
};

class ITool {
public:
    virtual ~ITool() = default;
    virtual ToolInfo info() const = 0;
    virtual std::vector<ParamDef> params() const = 0;
    /// Returns an error message for invalid settings, or an empty string.
    virtual std::string validate(const ParamValues&, const ToolInput&) const { return {}; }
    /// Runs on a worker thread. Call control.advance() with processed input bits; stop if control.cancelled().
    virtual void run(const ToolInput& input, const ParamValues& params, ToolOutput& output, JobControl& control) const = 0;
};

/// Receives the tools a plugin provides.
class ToolSink {
public:
    virtual ~ToolSink() = default;
    virtual void add(std::unique_ptr<ITool> tool) = 0;
};

/// Parses a Pattern parameter: "0x..." is hex ('?' = don't-care nibble); text of only 0, 1, x, ?, spaces and
/// '_' is binary ('x'/'?' = don't care); anything else is hex. Returns false for an empty or invalid pattern.
/// `value` and `care` get one entry (0/1) per bit, most significant first.
inline bool parseToolPattern(const std::string& text, std::vector<std::uint8_t>& value, std::vector<std::uint8_t>& care) {
    value.clear();
    care.clear();
    std::string t;
    for (char c : text) {
        if (c != ' ' && c != '_' && c != '\t') {
            t += c;
        }
    }
    bool hex = t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X');
    if (hex) {
        t = t.substr(2);
    } else {
        hex = t.find_first_not_of("01xX?") != std::string::npos;
    }
    for (char c : t) {
        if (!hex) {
            const bool dc = c == 'x' || c == 'X' || c == '?';
            value.push_back(c == '1');
            care.push_back(dc ? 0 : 1);
            continue;
        }
        int v = -1;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
        else if (c != '?') return false;
        for (int k = 3; k >= 0; --k) {
            value.push_back(v >= 0 ? (v >> k) & 1 : 0);
            care.push_back(v >= 0 ? 1 : 0);
        }
    }
    return !value.empty();
}

/// Sequential reader for tools: reads bits from [begin, end) with the source's byte map applied.
class BitReader {
public:
    BitReader(const BitSource& src, BitPos begin, BitPos end)
        : m_data(src.data()), m_map(src.byteMap()), m_pos(begin), m_end(std::min(end, src.bitSize())) {}

    bool atEnd() const { return m_pos >= m_end; }
    std::uint64_t remaining() const { return m_end - m_pos; }
    BitPos position() const { return m_pos; }

    bool readBit() {
        const std::uint8_t b = m_map ? m_map[m_data[m_pos >> 3]] : m_data[m_pos >> 3];
        const bool bit = (b >> (7 - (m_pos & 7))) & 1u;
        ++m_pos;
        return bit;
    }

private:
    const std::uint8_t* m_data;
    const std::uint8_t* m_map;
    BitPos m_pos;
    BitPos m_end;
};

} // namespace bd
