// SPDX-License-Identifier: GPL-3.0-or-later
#include "tools/BuiltinTools.h"

#include "core/Compressed.h"
#include "core/Geo.h"
#include "core/Positions.h"
#include "core/Randomness.h"
#include "core/Timestamps.h"
#include "core/Search.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>

namespace bd {

namespace {

constexpr std::uint64_t kProgressStep = 1u << 20;

/// Calls control.advance() every kProgressStep bits; returns false when cancelled.
class Progress {
public:
    explicit Progress(JobControl& control) : m_control(control) {}
    bool step(std::uint64_t bits = 1) {
        m_pending += bits;
        if (m_pending >= kProgressStep) {
            m_control.advance(m_pending);
            m_pending = 0;
            return !m_control.cancelled();
        }
        return true;
    }
    ~Progress() { m_control.advance(m_pending); }

private:
    JobControl& m_control;
    std::uint64_t m_pending = 0;
};

ParamDef choice(std::string id, std::string label, std::vector<std::string> choices, std::int64_t def = 0,
                std::string tooltip = {}) {
    ParamDef p;
    p.id = std::move(id);
    p.label = std::move(label);
    p.type = ParamDef::Type::Choice;
    p.choices = std::move(choices);
    p.defaultValue = def;
    p.tooltip = std::move(tooltip);
    return p;
}

ParamDef integer(std::string id, std::string label, std::int64_t def, std::int64_t min, std::int64_t max,
                 std::string tooltip = {}) {
    ParamDef p;
    p.id = std::move(id);
    p.label = std::move(label);
    p.type = ParamDef::Type::Integer;
    p.defaultValue = def;
    p.min = min;
    p.max = max;
    p.tooltip = std::move(tooltip);
    return p;
}

ParamDef boolean(std::string id, std::string label, bool def, std::string tooltip = {}) {
    ParamDef p;
    p.id = std::move(id);
    p.label = std::move(label);
    p.type = ParamDef::Type::Boolean;
    p.defaultValue = def ? 1 : 0;
    p.tooltip = std::move(tooltip);
    return p;
}

// ---- Differential / NRZ-I -----------------------------------------------------------------------

class DifferentialTool : public ITool {
public:
    ToolInfo info() const override {
        return {"line.differential", "Differential / NRZ-I", "Line Codes",
                "Decode: each output bit says whether the input level changed. Encode: the inverse. "
                "Covers differential coding, NRZ-M (change = 1) and NRZ-S / USB (change = 0)."};
    }
    std::vector<ParamDef> params() const override {
        return {choice("mode", "Mode", {"Decode", "Encode"}),
                choice("change", "A level change means", {"1 (NRZ-M, differential)", "0 (NRZ-S, USB)"}),
                integer("initial", "Level before the first bit", 0, 0, 1)};
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const bool encode = p.integer("mode") == 1;
        const bool changeIsZero = p.integer("change") == 1;
        bool level = p.flag("initial");
        BitReader r(in.source, in.begin, in.end);
        Progress progress(control);
        while (!r.atEnd() && progress.step()) {
            const bool b = r.readBit();
            if (!encode) {
                out.bits.writeBit((b != level) != changeIsZero);
                level = b;
            } else {
                if (b != changeIsZero) {
                    level = !level;
                }
                out.bits.writeBit(level);
            }
        }
    }
};

// ---- Manchester ---------------------------------------------------------------------------------

class ManchesterTool : public ITool {
public:
    ToolInfo info() const override {
        return {"line.manchester", "Manchester Decode", "Line Codes",
                "Decodes each pair of input bits (half-bit cells) into one data bit. Pairs 00 and 11 are invalid "
                "and are counted in the report; try the other start bit if many pairs are invalid."};
    }
    std::vector<ParamDef> params() const override {
        return {choice("convention", "Convention",
                       {"IEEE 802.3 (01 = 1, 10 = 0)", "G.E. Thomas (10 = 1, 01 = 0)",
                        "Differential (no transition at cell start = 1)"}),
                integer("phase", "Start at input bit", 0, 0, 1, "Which half-bit the first cell starts on"),
                choice("invalid", "Invalid pair (00 / 11)", {"Output 0", "Skip it", "Stop decoding"})};
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const auto convention = p.integer("convention");
        const auto invalidMode = p.integer("invalid");
        BitReader r(in.source, in.begin + static_cast<BitPos>(p.integer("phase")), in.end);
        Progress progress(control);
        std::uint64_t invalid = 0;
        BitPos firstInvalid = 0;
        bool previousHalf = false;
        bool first = true;
        while (r.remaining() >= 2 && progress.step(2)) {
            const BitPos at = r.position();
            const bool a = r.readBit();
            const bool b = r.readBit();
            if (a == b) {
                if (invalid++ == 0) {
                    firstInvalid = at;
                }
                if (invalidMode == 2) {
                    break;
                }
                if (invalidMode == 0) {
                    out.bits.writeBit(false);
                }
                previousHalf = b;
                continue;
            }
            bool bit = false;
            switch (convention) {
            case 0:
                bit = !a && b;
                break;
            case 1:
                bit = a && !b;
                break;
            default:
                bit = first ? true : (a == previousHalf); // no transition at the cell boundary = 1
                break;
            }
            first = false;
            previousHalf = b;
            out.bits.writeBit(bit);
        }
        std::ostringstream report;
        report << "Decoded " << out.bits.bitCount() << " bits.";
        if (invalid) {
            report << "\n" << invalid << " invalid pairs (00 or 11); the first at input bit " << firstInvalid << ".";
        }
        out.report = report.str();
    }
};

// ---- Extract field ------------------------------------------------------------------------------

class ExtractFieldTool : public ITool {
public:
    ToolInfo info() const override {
        return {"frames.extract", "Extract Field from Frames", "Frames",
                "Concatenates one field from every frame (row) into a new bit stream, e.g. to collect the "
                "payload of each frame."};
    }
    std::vector<ParamDef> params() const override {
        ParamDef field;
        field.id = "field";
        field.label = "Field";
        field.type = ParamDef::Type::Field;
        return {field, boolean("padBytes", "Pad each field to whole bytes", false,
                               "Adds zero bits after each field so every field starts on a byte")};
    }
    std::string validate(const ParamValues& p, const ToolInput& in) const override {
        const auto i = static_cast<std::size_t>(p.integer("field", -1));
        if (in.fields.empty()) {
            return "Define a field first (drag across the ruler).";
        }
        if (i >= in.fields.size()) {
            return "Choose a field.";
        }
        if (in.fields[i].offset + in.fields[i].length > in.frames.rowBits) {
            return "The field does not fit in the current frame width.";
        }
        return {};
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const FieldRef& f = in.fields.at(static_cast<std::size_t>(p.integer("field")));
        const bool pad = p.flag("padBytes");
        const RowGeometry& g = in.frames;
        std::uint64_t frame = g.rowOf(in.begin);
        if (g.rowStart(frame) < in.begin) {
            ++frame;
        }
        std::uint64_t count = 0;
        Progress progress(control);
        for (; g.rowStart(frame) + f.offset + f.length <= in.end; ++frame) {
            BitReader r(in.source, g.rowStart(frame) + f.offset, g.rowStart(frame) + f.offset + f.length);
            while (!r.atEnd()) {
                out.bits.writeBit(r.readBit());
            }
            if (pad) {
                while (out.bits.bitCount() % 8) {
                    out.bits.writeBit(false);
                }
            }
            ++count;
            if (!progress.step(g.rowBits)) {
                return;
            }
        }
        out.report = "Extracted \"" + f.name + "\" from " + std::to_string(count) + " frames.";
        out.outputName = f.name;
    }
};

// ---- Decimate -----------------------------------------------------------------------------------

class DecimateTool : public ITool {
public:
    ToolInfo info() const override {
        return {"bits.decimate", "Keep Every N-th Unit", "Bits",
                "Splits the bits into units and keeps one unit out of every N, e.g. one channel of a "
                "time-multiplexed stream or every second bit of an oversampled signal."};
    }
    std::vector<ParamDef> params() const override {
        return {integer("unit", "Unit size (bits)", 1, 1, 4096), integer("every", "Keep 1 unit out of every", 2, 1, 1'000'000),
                integer("first", "Start with unit", 0, 0, 999'999, "0 = keep the first unit")};
    }
    std::string validate(const ParamValues& p, const ToolInput&) const override {
        return p.integer("first") >= p.integer("every") ? "\"Start with unit\" must be smaller than N." : std::string();
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const auto unit = static_cast<std::uint64_t>(p.integer("unit"));
        const auto every = static_cast<std::uint64_t>(p.integer("every"));
        const auto first = static_cast<std::uint64_t>(p.integer("first"));
        BitReader r(in.source, in.begin, in.end);
        Progress progress(control);
        for (std::uint64_t index = 0; r.remaining() >= unit; ++index) {
            const bool keep = index % every == first;
            for (std::uint64_t i = 0; i < unit; ++i) {
                const bool b = r.readBit();
                if (keep) {
                    out.bits.writeBit(b);
                }
            }
            if (!progress.step(unit)) {
                return;
            }
        }
    }
};

// ---- Block interleaver --------------------------------------------------------------------------

class BlockInterleaveTool : public ITool {
public:
    ToolInfo info() const override {
        return {"bits.block_interleave", "Block Interleave / Deinterleave", "Bits",
                "Treats each block of rows x columns bits as a matrix. Interleave writes row by row and reads "
                "column by column; deinterleave does the inverse. A last incomplete block is copied unchanged."};
    }
    std::vector<ParamDef> params() const override {
        return {choice("direction", "Direction", {"Deinterleave", "Interleave"}),
                integer("rows", "Rows", 8, 1, 1 << 20), integer("columns", "Columns", 8, 1, 1 << 20)};
    }
    std::string validate(const ParamValues& p, const ToolInput&) const override {
        return p.integer("rows") * p.integer("columns") > (std::int64_t{1} << 28) ? "Block too large." : std::string();
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const auto rows = static_cast<std::uint64_t>(p.integer("rows"));
        const auto cols = static_cast<std::uint64_t>(p.integer("columns"));
        const bool interleave = p.integer("direction") == 1;
        const std::uint64_t block = rows * cols;
        std::vector<std::uint8_t> bits(static_cast<std::size_t>(block));
        BitReader r(in.source, in.begin, in.end);
        Progress progress(control);
        while (r.remaining() >= block) {
            for (auto& b : bits) {
                b = r.readBit();
            }
            // Interleave: input index = row * cols + col, output in column order.
            // Deinterleave: input in column order (index = col * rows + row), output row order.
            for (std::uint64_t i = 0; i < block; ++i) {
                const std::uint64_t row = interleave ? i % rows : i / cols;
                const std::uint64_t col = interleave ? i / rows : i % cols;
                out.bits.writeBit(bits[static_cast<std::size_t>(interleave ? row * cols + col : col * rows + row)]);
            }
            if (!progress.step(block)) {
                return;
            }
        }
        while (!r.atEnd()) {
            out.bits.writeBit(r.readBit());
        }
    }
};

// ---- Reverse groups -----------------------------------------------------------------------------

class ReverseGroupsTool : public ITool {
public:
    ToolInfo info() const override {
        return {"bits.reverse", "Reverse Bit Order in Groups", "Bits",
                "Reverses the order of the bits inside every group of N bits (e.g. N = 16 for 16-bit words sent "
                "LSB first). A shorter last group is copied unchanged."};
    }
    std::vector<ParamDef> params() const override { return {integer("group", "Group size (bits)", 8, 2, 64)}; }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const auto n = static_cast<unsigned>(p.integer("group"));
        BitReader r(in.source, in.begin, in.end);
        Progress progress(control);
        while (r.remaining() >= n) {
            std::uint64_t v = 0;
            for (unsigned i = 0; i < n; ++i) {
                v |= static_cast<std::uint64_t>(r.readBit()) << i; // first bit becomes the least significant
            }
            out.bits.writeBits(v, n);
            if (!progress.step(n)) {
                return;
            }
        }
        while (!r.atEnd()) {
            out.bits.writeBit(r.readBit());
        }
    }
};

// ---- flip every n-th bit --------------------------------------------------------------------------

class FlipTool : public ITool {
public:
    ToolInfo info() const override {
        return {"bits.flip", "Flip Every N-th Bit", "Bits",
                "Inverts every N-th bit: in each group of N bits, the bits from the chosen position on (as many as "
                "given) are flipped. Counting runs over the whole data, or restarts at every row — this matters when "
                "the row width is not a multiple of N."};
    }
    std::vector<ParamDef> params() const override {
        return {integer("n", "Every N bits", 2, 1, 1'000'000),
                integer("first", "Flip from bit (in each group of N)", 1, 1, 1'000'000,
                        "1 = the first bit of each group"),
                integer("count", "Bits to flip each time", 1, 1, 1'000'000),
                choice("scope", "Count over",
                       {"The whole data (one long sequence)", "Each row (counting restarts at every row)"}, 0,
                       "Each row: the same columns are flipped in every row, whatever the row width.")};
    }
    std::string validate(const ParamValues& p, const ToolInput&) const override {
        const auto n = p.integer("n", 2), first = p.integer("first", 1), count = p.integer("count", 1);
        if (first > n) return "The bit to flip must be within the group of N bits.";
        if (first - 1 + count > n) return "The flipped bits must fit in the group of N bits.";
        return {};
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const auto n = static_cast<std::uint64_t>(p.integer("n", 2));
        const auto from = static_cast<std::uint64_t>(p.integer("first", 1)) - 1;
        const auto to = from + static_cast<std::uint64_t>(p.integer("count", 1)); // flip k in [from, to)
        const bool perRow = p.integer("scope") == 1;
        const RowGeometry& g = in.frames;
        BitReader r(in.source, in.begin, in.end);
        Progress progress(control);
        while (!r.atEnd()) {
            const BitPos pos = r.position();
            bool bit = r.readBit();
            std::uint64_t k;
            if (perRow) {
                if (pos < g.shift) { // before the first row: unchanged
                    out.bits.writeBit(bit);
                    if (!progress.step()) return;
                    continue;
                }
                k = ((pos - g.shift) % g.rowBits) % n;
            } else {
                k = (pos - in.begin) % n;
            }
            if (k >= from && k < to) bit = !bit;
            out.bits.writeBit(bit);
            if (!progress.step()) return;
        }
    }
};

// ---- XOR with pattern ---------------------------------------------------------------------------

class XorTool : public ITool {
public:
    ToolInfo info() const override {
        return {"bits.xor", "XOR with Pattern", "Bits",
                "XORs the data with a repeating key, e.g. to remove a fixed whitening sequence."};
    }
    std::vector<ParamDef> params() const override {
        ParamDef key;
        key.id = "key";
        key.label = "Key";
        key.type = ParamDef::Type::Text;
        key.defaultText = "FF";
        key.tooltip = "Hex digits, or binary digits when the format is Binary";
        return {key, choice("format", "Key format", {"Hex", "Binary"}),
                boolean("perFrame", "Restart the key at every frame", false)};
    }
    std::string validate(const ParamValues& p, const ToolInput&) const override {
        std::string error;
        return pattern(p, &error) ? std::string() : error;
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const BitPattern key = *pattern(p, nullptr);
        const bool perFrame = p.flag("perFrame");
        BitReader r(in.source, in.begin, in.end);
        Progress progress(control);
        std::size_t k = 0;
        while (!r.atEnd()) {
            const BitPos pos = r.position();
            if (perFrame && pos >= in.frames.shift && (pos - in.frames.shift) % in.frames.rowBits == 0) {
                k = 0;
            }
            out.bits.writeBit(r.readBit() != (key.value[k] != 0));
            k = (k + 1) % key.size();
            if (!progress.step()) {
                return;
            }
        }
    }

private:
    static std::optional<BitPattern> pattern(const ParamValues& p, std::string* error) {
        const std::string text = p.text("key");
        return p.integer("format") == 1 ? parseBinaryPattern(text, error) : parseHexPattern(text, error);
    }
};

// ---- randomness tests -------------------------------------------------------------------------------

class RandomnessTool : public ITool {
public:
    ToolInfo info() const override {
        return {"analysis.randomness", "Randomness Tests (NIST)", "Analysis",
                "Statistical tests from NIST SP 800-22: frequency, block frequency, runs, longest run, serial, "
                "approximate entropy, cumulative sums and linear complexity. Encrypted or well-compressed data passes; "
                "scrambled-but-structured, biased or patterned data fails. A P-value below 0.01 fails a test."};
    }
    std::vector<ParamDef> params() const override {
        return {integer("max", "Bits to test (Mbit)", 8, 1, 64, "Tests the first bits of the input, up to this many")};
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const std::uint64_t maxBits = static_cast<std::uint64_t>(p.integer("max", 8)) << 20;
        const RandomnessReport rep = randomnessTests(in.source, in.begin, in.end - in.begin, control, maxBits);
        std::ostringstream r;
        r << "Randomness tests (NIST SP 800-22) on " << rep.bits << " bits";
        if (rep.bits < in.end - in.begin) r << " (the first of " << (in.end - in.begin) << ")";
        r << ":\n";
        for (const RandomnessTest& t : rep.tests) {
            r << "  " << t.name << ": ";
            if (t.pValues.empty()) {
                r << "not run (too few bits)\n";
                continue;
            }
            r << "P = ";
            for (std::size_t i = 0; i < t.pValues.size(); ++i) {
                char buf[32];
                std::snprintf(buf, sizeof buf, t.pValues[i] < 0.0001 ? "%.2e" : "%.4f", t.pValues[i]);
                r << (i ? ", " : "") << buf;
            }
            r << (t.passed() ? "  pass" : "  FAIL") << "  (" << t.note << ")\n";
        }
        r << "Verdict: " << rep.verdict() << ".";
        out.report = r.str();
    }
};

// ---- compressed data --------------------------------------------------------------------------------

class CompressedTool : public ITool {
public:
    ToolInfo info() const override {
        return {"analysis.compressed", "Find Compressed Data", "Analysis",
                "Finds compressed streams at byte positions: zlib, gzip and ZIP entries are decompressed and their "
                "checksum checked (so every hit is real); xz, zstd, bzip2, LZ4 and 7z are recognised by their headers. "
                "Can open the decompressed data, one stream per row."};
    }
    std::vector<ParamDef> params() const override {
        return {choice("output", "Output", {"Report only", "Decompressed streams, one per row"}, 1),
                integer("max", "Streams at most", 200, 1, 100000)};
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        std::vector<std::uint8_t> bytes;
        for (BitPos pos = in.begin; pos + 8 <= in.end && bytes.size() < (std::size_t{512} << 20); pos += 8)
            bytes.push_back(static_cast<std::uint8_t>(readBits(in.source, pos, 8)));
        const bool keep = p.integer("output") == 1;
        const auto found = findCompressed(bytes, control, static_cast<std::size_t>(p.integer("max", 200)), keep);
        std::ostringstream r;
        std::size_t verified = 0, width = 0;
        for (const auto& s : found) {
            if (s.verified) ++verified;
            width = std::max(width, s.data.size());
        }
        r << found.size() << " compressed streams (" << verified << " decompressed and checked):\n";
        for (const auto& s : found) {
            r << "  byte " << (in.begin / 8 + s.byteOffset + in.indexBase) << ": " << s.format;
            if (s.compressedBytes) r << ", " << s.compressedBytes << " bytes";
            if (s.verified) r << " -> " << s.data.size() << " bytes decompressed, checksum ok";
            else if (s.compressedBytes) r << ", decompressed but not checked";
            else r << " (header only: not decompressed here)";
            if (!s.detail.empty()) r << ", " << s.detail;
            r << '\n';
        }
        if (in.begin % 8) r << "The input does not start at a byte boundary of the file: positions are counted from its first bit.\n";
        out.report = r.str();
        if (!keep || width == 0) return;
        for (const auto& s : found) {
            if (s.data.empty()) continue;
            for (std::uint8_t b : s.data) out.bits.writeBits(b, 8);
            for (std::size_t k = s.data.size(); k < width; ++k) out.bits.writeBits(0, 8);
            out.rowLengths.push_back(8 * s.data.size());
        }
        out.rowBits = 8 * width;
        out.outputName = "Decompressed";
    }
};

// ---- timestamps -------------------------------------------------------------------------------------

class TimestampsTool : public ITool {
public:
    ToolInfo info() const override {
        return {"analysis.timestamps", "Find Timestamps", "Analysis",
                "Finds dates stored as numbers: Unix seconds / milliseconds / microseconds, NTP, GPS and Windows "
                "FILETIME, big or little endian. In rows (frames, packets): byte-aligned columns whose values are dates "
                "that rarely go backwards. In a plain stream: chains of increasing dates."};
    }
    std::vector<ParamDef> params() const override {
        return {choice("mode", "Look", {"In the columns of the rows", "Anywhere in the data (chains of dates)"}),
                integer("from", "Dates from the year", 1995, 1601, 2200), integer("to", "Dates up to the year", 2040, 1601, 2200),
                integer("chain", "Stream: dates in a chain at least", 5, 3, 1000),
                integer("sample", "Stream: bytes to search (KB)", 1024, 1, 65536)};
    }
    std::string validate(const ParamValues& p, const ToolInput&) const override {
        return p.integer("from") <= p.integer("to") ? std::string() : std::string("The first year must not be after the last.");
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const int from = static_cast<int>(p.integer("from", 1995)), to = static_cast<int>(p.integer("to", 2040));
        std::ostringstream r;
        if (p.integer("mode") == 0) {
            const RowGeometry& g = in.frames;
            const std::uint64_t first = g.rowOf(in.begin);
            const auto cols = findTimestampColumns(in.source, g, first, 100000, from, to, control);
            r << "Timestamp columns in rows of " << g.rowBits << " bits (dates " << from << "-" << to << "):\n";
            if (cols.empty()) r << "  none. (Rows must line up with the records; or try \"Anywhere in the data\".)\n";
            for (const auto& c : cols) {
                r << "  bits " << c.offset << "-" << (c.offset + timeFormatBits(c.format) - 1) << ": " << timeFormatName(c.format) << ", "
                  << formatUtc(c.first) << " .. " << formatUtc(c.last) << ", " << c.rows << " rows, "
                  << static_cast<int>(c.nondecreasing * 100 + 0.5) << " % never go back, typical step " << c.typicalStep << " s";
                for (TimeFormat f : c.alsoAs) r << "; also reads as " << timeFormatName(f) << ": " << formatUtc(toUnixSeconds(f, 0) + c.first - toUnixSeconds(c.format, 0));
                r << '\n';
            }
        } else {
            const BitPos end = std::min<BitPos>(in.end, in.begin + static_cast<BitPos>(p.integer("sample", 1024)) * 8192);
            const auto runs = findTimestampRuns(in.source, in.begin, end, from, to, static_cast<unsigned>(p.integer("chain", 5)), control);
            r << "Chains of increasing dates (" << from << "-" << to << ") in " << (end - in.begin) / 8 << " bytes:\n";
            if (runs.empty()) r << "  none.\n";
            for (std::size_t i = 0; i < std::min<std::size_t>(runs.size(), 50); ++i) {
                const auto& t = runs[i];
                r << "  bit " << (t.pos + in.indexBase) << ": " << t.count << " x " << timeFormatName(t.format) << ", " << formatUtc(t.first)
                  << " .. " << formatUtc(t.last) << ", usually " << t.typicalGapBytes << " bytes apart\n";
            }
        }
        out.report = r.str();
    }
};

// ---- position reports --------------------------------------------------------------------------------

std::string fixedNumber(double v, int digits) {
    char buf[48];
    std::snprintf(buf, sizeof buf, "%.*f", digits, v);
    return buf;
}

std::string xmlEscape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else out += c;
    }
    return out;
}

class PositionsTool : public ITool {
public:
    ToolInfo info() const override {
        return {"protocols.positions", "Position Reports", "Protocols",
                "Finds and decodes position reports: NMEA 0183 (GGA, RMC, GLL, GNS; checksums checked), APRS, MGRS and "
                "UTM grid references, Plus Codes, coordinates written as text (decimal degrees, degrees and minutes, "
                "DMS), GPX, KML, Cursor on Target, SBS-1 (BaseStation), u-blox UBX NAV-PVT / NAV-POSLLH and RTCM 3 "
                "reference stations (1005 / 1006). Shows every position also as MGRS, and can save them as GPX, KML "
                "or CSV. (AIS and ADS-B have their own decoders.)"};
    }
    std::vector<ParamDef> params() const override {
        ParamDef save;
        save.id = "save";
        save.label = "Save positions as (optional)";
        save.type = ParamDef::Type::SaveFile;
        save.choices = {"GPX (*.gpx);;KML (*.kml);;CSV (*.csv)"};
        save.tooltip = "The format follows the file name: .gpx, .kml or .csv";
        return {integer("list", "Positions to list in the report", 100, 0, 1000000), save};
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        std::vector<std::uint8_t> bytes;
        for (BitPos pos = in.begin; pos + 8 <= in.end && bytes.size() < (std::size_t{256} << 20); pos += 8)
            bytes.push_back(static_cast<std::uint8_t>(readBits(in.source, pos, 8)));
        const auto found = findPositionReports(bytes, control);
        std::ostringstream r;
        std::map<std::string, std::size_t> counts;
        double minLat = 90, maxLat = -90, minLon = 180, maxLon = -180;
        for (const auto& x : found) {
            ++counts[x.protocol];
            minLat = std::min(minLat, x.lat);
            maxLat = std::max(maxLat, x.lat);
            minLon = std::min(minLon, x.lon);
            maxLon = std::max(maxLon, x.lon);
        }
        r << found.size() << " position reports";
        if (!found.empty())
            r << " within " << geo::formatLatLon({minLat, minLon}) << " .. " << geo::formatLatLon({maxLat, maxLon});
        r << ".\n";
        for (const auto& [name, n] : counts) r << "  " << name << ": " << n << '\n';
        const auto list = static_cast<std::size_t>(p.integer("list", 100));
        for (std::size_t i = 0; i < std::min(list, found.size()); ++i) {
            const auto& x = found[i];
            r << "byte " << (in.begin / 8 + x.byteOffset + in.indexBase) << ": " << x.protocol << (x.checked ? " (checksum ok)" : "") << ": "
              << geo::formatLatLon({x.lat, x.lon}, 6);
            if (const auto mgrs = geo::toMgrs({x.lat, x.lon})) r << " = MGRS " << *mgrs;
            if (x.altitude) r << ", altitude " << fixedNumber(*x.altitude, 1) << " m " << x.altitudeNote;
            if (!x.time.empty()) r << ", " << x.time;
            if (!x.detail.empty()) r << ", " << x.detail;
            r << '\n';
        }
        if (found.size() > list) r << "... " << (found.size() - list) << " more\n";
        const std::string path = p.text("save");
        if (!path.empty() && !found.empty()) {
            std::ofstream f(path, std::ios::binary);
            std::string ext = path.size() > 4 ? path.substr(path.size() - 4) : "";
            for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (ext == ".kml") {
                f << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<kml xmlns=\"http://www.opengis.net/kml/2.2\"><Document>\n";
                for (const auto& x : found)
                    f << "<Placemark><name>" << xmlEscape(x.protocol) << "</name><description>" << xmlEscape(x.time + " " + x.detail)
                      << "</description><Point><coordinates>" << fixedNumber(x.lon, 7) << ',' << fixedNumber(x.lat, 7)
                      << (x.altitude ? "," + fixedNumber(*x.altitude, 2) : std::string()) << "</coordinates></Point></Placemark>\n";
                f << "</Document></kml>\n";
            } else if (ext == ".csv") {
                f << "byte,protocol,latitude,longitude,altitude_m,mgrs,time,detail,checked\n";
                for (const auto& x : found) {
                    auto quote = [](std::string v) {
                        std::string q = "\"";
                        for (char c : v) q += c == '"' ? std::string("\"\"") : std::string(1, c);
                        return q + "\"";
                    };
                    f << x.byteOffset << ',' << quote(x.protocol) << ',' << fixedNumber(x.lat, 7) << ',' << fixedNumber(x.lon, 7) << ','
                      << (x.altitude ? fixedNumber(*x.altitude, 2) : "") << ',' << geo::toMgrs({x.lat, x.lon}).value_or("") << ','
                      << quote(x.time) << ',' << quote(x.detail) << ',' << (x.checked ? 1 : 0) << '\n';
                }
            } else {
                f << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<gpx version=\"1.1\" creator=\"BitDigger\" "
                     "xmlns=\"http://www.topografix.com/GPX/1/1\">\n";
                for (const auto& x : found) {
                    f << "<wpt lat=\"" << fixedNumber(x.lat, 7) << "\" lon=\"" << fixedNumber(x.lon, 7) << "\">";
                    if (x.altitude) f << "<ele>" << fixedNumber(*x.altitude, 2) << "</ele>";
                    f << "<name>" << xmlEscape(x.protocol) << "</name><desc>" << xmlEscape(x.time + " " + x.detail) << "</desc></wpt>\n";
                }
                f << "</gpx>\n";
            }
            r << (f ? "Saved to " + path : "Could not write " + path) << '\n';
        }
        out.report = r.str();
    }
};

class CoordinatesTool : public ITool {
public:
    ToolInfo info() const override {
        return {"analysis.coordinates", "Find Coordinates (Binary)", "Analysis",
                "For records of an unknown binary format laid out one per row: finds byte-aligned latitude / longitude "
                "pairs whose values are plausible and change smoothly from row to row - 32-bit integers in 1e-7 or 1e-6 "
                "degrees, Garmin semicircles, float or double degrees, either byte order."};
    }
    std::vector<ParamDef> params() const override { return {integer("rows", "Rows to check at most", 20000, 4, 1000000)}; }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const RowGeometry& g = in.frames;
        const auto cols = findCoordinateColumns(in.source, g, g.rowOf(in.begin), static_cast<std::uint64_t>(p.integer("rows", 20000)), control);
        std::ostringstream r;
        r << "Latitude / longitude columns in rows of " << g.rowBits << " bits:\n";
        if (cols.empty()) r << "  none. (The rows must line up with the records; Find Frame Structure can help.)\n";
        for (const auto& c : cols) {
            r << "  latitude bits " << c.latOffset << "-" << (c.latOffset + coordFormatBits(c.format) - 1) << ", longitude bits " << c.lonOffset << "-"
              << (c.lonOffset + coordFormatBits(c.format) - 1) << ": " << coordFormatName(c.format) << "; " << c.rows << " rows, "
              << static_cast<int>(c.valid * 100 + 0.5) << " % plausible; first " << geo::formatLatLon({c.firstLat, c.firstLon}, 6)
              << ", area " << geo::formatLatLon({c.minLat, c.minLon}, 4) << " .. " << geo::formatLatLon({c.maxLat, c.maxLon}, 4);
            for (CoordFormat f : c.alsoAs) r << "; also plausible as " << coordFormatName(f);
            r << '\n';
        }
        out.report = r.str();
    }
};

} // namespace

void registerBuiltinTools(ToolSink& sink) {
    sink.add(std::make_unique<RandomnessTool>());
    sink.add(std::make_unique<CompressedTool>());
    sink.add(std::make_unique<TimestampsTool>());
    sink.add(std::make_unique<PositionsTool>());
    sink.add(std::make_unique<CoordinatesTool>());
    sink.add(std::make_unique<DifferentialTool>());
    sink.add(std::make_unique<ManchesterTool>());
    sink.add(std::make_unique<ExtractFieldTool>());
    sink.add(std::make_unique<DecimateTool>());
    sink.add(std::make_unique<BlockInterleaveTool>());
    sink.add(std::make_unique<ReverseGroupsTool>());
    sink.add(std::make_unique<FlipTool>());
    sink.add(std::make_unique<XorTool>());
}

} // namespace bd
