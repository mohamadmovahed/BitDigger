// SPDX-License-Identifier: GPL-3.0-or-later
// Voice tools: G.711 A-law / µ-law to linear PCM and back, and audio samples to a WAV file. Playback is in the
// Voice Player panel (Tools > Voice > Voice Player). Built as a plugin (bitdigger_voice).
#include "core/Audio.h"
#include "plugin_api/BitDiggerPlugin.h"

#include <cstdio>
#include <sstream>

using namespace bd;

namespace {

ParamDef choice(std::string id, std::string label, std::vector<std::string> choices, std::int64_t def = 0,
                std::string tip = {}) {
    ParamDef p;
    p.id = std::move(id);
    p.label = std::move(label);
    p.type = ParamDef::Type::Choice;
    p.choices = std::move(choices);
    p.defaultValue = def;
    p.tooltip = std::move(tip);
    return p;
}
ParamDef integer(std::string id, std::string label, std::int64_t def, std::int64_t min, std::int64_t max,
                 std::string tip = {}) {
    ParamDef p;
    p.id = std::move(id);
    p.label = std::move(label);
    p.defaultValue = def;
    p.min = min;
    p.max = max;
    p.tooltip = std::move(tip);
    return p;
}
ParamDef flag(std::string id, std::string label, bool def, std::string tip = {}) {
    ParamDef p;
    p.id = std::move(id);
    p.label = std::move(label);
    p.type = ParamDef::Type::Boolean;
    p.defaultValue = def ? 1 : 0;
    p.tooltip = std::move(tip);
    return p;
}

const std::vector<std::string> kLaws{"A-law (Europe, E1)", "µ-law (North America, Japan, T1)"};
const std::vector<std::string> kByteOrder{"Big endian (most significant byte first)", "Little endian (WAV, PC)"};
const char* kReverseTip = "Each sample's bits arrive least significant bit first (some serial lines and E1 captures).";

/// The input bits as ranges: [begin, end), or the selected columns of each row.
std::vector<DiffRun> inputRanges(const ToolInput& in) {
    std::vector<DiffRun> ranges;
    if (in.columnBits == 0) {
        if (in.end > in.begin) ranges.push_back({in.begin, in.end - in.begin});
        return ranges;
    }
    const RowGeometry& g = in.frames;
    for (std::uint64_t row = g.rowOf(in.begin); g.rowStart(row) < in.end; ++row) {
        const BitPos start = g.rowStart(row) + in.columnFirst;
        if (start >= in.source.bitSize()) break;
        ranges.push_back({start, std::min<std::uint64_t>(in.columnBits, in.source.bitSize() - start)});
    }
    return ranges;
}

std::uint64_t totalBits(const std::vector<DiffRun>& ranges) {
    std::uint64_t n = 0;
    for (const DiffRun& r : ranges) n += r.length;
    return n;
}

std::string duration(double seconds) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%d:%04.1f", static_cast<int>(seconds) / 60, seconds - 60.0 * (static_cast<int>(seconds) / 60));
    return buf;
}

class G711DecodeTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"voice.g711.decode", "G.711 Decode (A-law / µ-law)", "Voice",
                "Converts 8-bit A-law or µ-law samples to 16-bit linear PCM in a new tab (one sample per row). "
                "Select columns to decode one timeslot of every frame."};
    }
    std::vector<ParamDef> params() const override {
        return {choice("law", "Companding", kLaws), choice("order", "Output byte order", kByteOrder),
                flag("reverse", "Sample bits are LSB first", false, kReverseTip)};
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        AudioFormat f;
        f.encoding = p.integer("law") == 0 ? AudioEncoding::ALaw : AudioEncoding::MuLaw;
        f.bitsPerSample = 8;
        f.reverseBits = p.flag("reverse");
        const bool little = p.integer("order") == 1;
        const auto ranges = inputRanges(in);
        const AudioData audio = decodeAudio(in.source, ranges, f, ~std::uint64_t{0} / 64);
        for (std::size_t i = 0; i < audio.samples.size(); ++i) {
            const auto v = static_cast<std::uint16_t>(audio.samples[i]);
            out.bits.writeBits(little ? static_cast<std::uint16_t>((v >> 8) | (v << 8)) : v, 16);
            if ((i & 0xFFFF) == 0) {
                control.advance(0x10000 * 8);
                if (control.cancelled()) return;
            }
        }
        out.rowBits = 16;
        out.outputName = std::string(f.encoding == AudioEncoding::ALaw ? "A-law" : "µ-law") + " as 16-bit PCM";
        std::ostringstream r;
        r << audio.samples.size() << " samples (" << duration(audio.samples.size() / 8000.0) << " at 8000 Hz)";
        if (totalBits(ranges) % 8) r << "; the last " << totalBits(ranges) % 8 << " bits are not a whole sample";
        out.report = r.str();
    }
};

class G711EncodeTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"voice.g711.encode", "G.711 Encode (A-law / µ-law)", "Voice",
                "Converts linear PCM samples to 8-bit A-law or µ-law in a new tab."};
    }
    std::vector<ParamDef> params() const override {
        return {choice("law", "Companding", kLaws), integer("bits", "Input bits per sample", 16, 8, 32),
                choice("sign", "Input samples", {"Signed", "Unsigned (offset binary)"}),
                choice("order", "Input byte order", kByteOrder), flag("reverse", "Output bits LSB first", false, kReverseTip)};
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        AudioFormat pcm;
        pcm.encoding = p.integer("sign") == 0 ? AudioEncoding::SignedPcm : AudioEncoding::UnsignedPcm;
        pcm.bitsPerSample = static_cast<unsigned>(p.integer("bits", 16));
        pcm.littleEndian = p.integer("order") == 1;
        AudioFormat law;
        law.encoding = p.integer("law") == 0 ? AudioEncoding::ALaw : AudioEncoding::MuLaw;
        law.bitsPerSample = 8;
        law.reverseBits = p.flag("reverse");
        const AudioData audio = decodeAudio(in.source, inputRanges(in), pcm, ~std::uint64_t{0} / 64);
        for (std::size_t i = 0; i < audio.samples.size(); ++i) {
            out.bits.writeBits(encodeSample(audio.samples[i], law), 8);
            if ((i & 0xFFFF) == 0) {
                control.advance(0x10000ULL * pcm.bitsPerSample);
                if (control.cancelled()) return;
            }
        }
        out.rowBits = 8;
        out.outputName = law.encoding == AudioEncoding::ALaw ? "A-law" : "µ-law";
        out.report = std::to_string(audio.samples.size()) + " samples encoded";
    }
};

class WavTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"voice.wav", "Save Audio as WAV File", "Voice",
                "Decodes the samples with the settings below and writes a 16-bit WAV file that any player opens."};
    }
    std::vector<ParamDef> params() const override {
        ParamDef file;
        file.id = "file";
        file.label = "WAV file";
        file.type = ParamDef::Type::SaveFile;
        file.choices = {"WAV files (*.wav);;All files (*)"};
        file.defaultText = "audio.wav";
        return {file,
                choice("encoding", "Encoding", {"Signed PCM", "Unsigned PCM", "A-law (G.711)", "µ-law (G.711)"}, 2),
                integer("bits", "Bits per sample", 8, 1, 32, "A-law and µ-law use 8"),
                integer("slot", "Bits per sample slot", 0, 0, 64, "Bits each sample takes in the data (0 = the same as the sample); the rest is skipped"),
                integer("channels", "Channels (interleaved)", 1, 1, 8),
                integer("rate", "Sample rate (Hz)", 8000, 1, 384000),
                choice("order", "Byte order", kByteOrder),
                flag("reverse", "Sample bits are LSB first", false, kReverseTip)};
    }
    static AudioFormat format(const ParamValues& p) {
        AudioFormat f;
        f.encoding = static_cast<AudioEncoding>(p.integer("encoding"));
        f.bitsPerSample = static_cast<unsigned>(p.integer("bits", 8));
        f.slotBits = static_cast<unsigned>(p.integer("slot"));
        f.channels = static_cast<unsigned>(p.integer("channels", 1));
        f.sampleRate = static_cast<unsigned>(p.integer("rate", 8000));
        f.littleEndian = p.integer("order") == 1;
        f.reverseBits = p.flag("reverse");
        return f;
    }
    std::string validate(const ParamValues& p, const ToolInput&) const override {
        if (p.text("file").empty()) return "Choose a file to write";
        return format(p).check();
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl&) const override {
        const AudioFormat f = format(p);
        const AudioData audio = decodeAudio(in.source, inputRanges(in), f, (std::uint64_t{0xFFFFFFF0} - 44) / 2 / f.channels);
        const auto wav = wavFile(audio);
        std::FILE* file = std::fopen(p.text("file").c_str(), "wb");
        if (!file || std::fwrite(wav.data(), 1, wav.size(), file) != wav.size()) {
            if (file) std::fclose(file);
            out.report = "Could not write " + p.text("file");
            return;
        }
        std::fclose(file);
        out.report = "Wrote " + p.text("file") + ": " + std::to_string(audio.frames()) + " frames, " +
                     std::to_string(audio.channels) + " channel(s), " + std::to_string(audio.sampleRate) + " Hz, " +
                     duration(audio.seconds()) + (audio.truncated ? " (cut at the WAV size limit)" : "");
    }
};

} // namespace

BD_PLUGIN_EXPORT int bitdigger_plugin_api_version() {
    return kPluginApiVersion;
}

BD_PLUGIN_EXPORT void bitdigger_register_tools(ToolSink& sink) {
    sink.add(std::make_unique<G711DecodeTool>());
    sink.add(std::make_unique<G711EncodeTool>());
    sink.add(std::make_unique<WavTool>());
}
