// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Signatures.h"

#include "core/Analysis.h"
#include "core/BitSource.h"
#include "core/FrameFinder.h"
#include "core/ResultStore.h"
#include "core/Search.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

namespace bd {

namespace {
constexpr std::uint64_t kSampleBits = std::uint64_t{1} << 23;

double byteEntropy(const BitSource& src, BitPos begin, BitPos end) {
    JobControl c;
    const auto e = blockEntropy(src, begin, end, 1, 1 << 20, c);
    return e.empty() ? 0 : e[0];
}

std::vector<ColumnSegment> segmentsAt(const BitSource& src, BitPos begin, BitPos end, std::uint64_t period, std::uint64_t shift) {
    BitPos first = shift;
    while (first < begin) first += period;
    if (end <= first || (end - first) / period < 4) return {};
    JobControl c;
    const ColumnStats stats = computeColumnStats(src, RowGeometry{end, period, first}, 0, 4000, c);
    if (stats.rows < 4) return {};
    return columnSegments(stats);
}

/// The class of every bit of the frame, from segments.
std::vector<int> classesOf(const std::vector<ColumnSegment>& segs, std::uint64_t period) {
    std::vector<int> v(period, -1);
    for (const auto& s : segs)
        for (std::uint64_t b = s.offset; b < s.offset + s.length && b < period; ++b) v[b] = static_cast<int>(s.kind);
    return v;
}

std::string hexOrBits(const std::string& bits) {
    if (bits.empty() || bits.size() % 4) return bits;
    std::string s = "0x";
    for (std::size_t i = 0; i < bits.size(); i += 4) {
        int v = 0;
        for (int k = 0; k < 4; ++k) v = v * 2 + (bits[i + static_cast<std::size_t>(k)] == '1');
        s += "0123456789ABCDEF"[v];
    }
    return s;
}

double binomialTail(unsigned n, unsigned k) { // sum_{i<=k} C(n, i)
    double sum = 0, c = 1;
    for (unsigned i = 0; i <= k && i <= n; ++i) {
        sum += c;
        c = c * double(n - i) / double(i + 1);
    }
    return sum;
}
} // namespace

Fingerprint fingerprintOf(const BitSource& src, BitPos begin, BitPos end, JobControl& control) {
    Fingerprint f;
    end = std::min(end, src.bitSize());
    if (end <= begin) return f;
    FrameFinderOptions o;
    o.begin = begin;
    o.end = std::min<BitPos>(end, begin + kSampleBits);
    const auto found = findFrameStructure(src, o, control);
    f.entropy = byteEntropy(src, begin, std::min<BitPos>(end, begin + kSampleBits));
    if (found.empty()) return f;
    const FrameCandidate& c = found.front();
    f.period = c.period;
    f.shift = c.shift;
    f.sync = c.sync;
    f.constantBits = c.constantBits;
    f.confidence = c.confidence;
    f.columns = segmentsAt(src, begin, o.end, c.period, c.shift);
    return f;
}

FormatSignature signatureFromLayout(const BitSource& src, BitPos begin, BitPos end, std::uint64_t rowBits, std::uint64_t shift,
                                    std::vector<SignatureField> fields, JobControl&) {
    FormatSignature s;
    end = std::min<BitPos>(std::min(end, src.bitSize()), begin + kSampleBits);
    s.period = rowBits;
    s.entropy = byteEntropy(src, begin, end);
    for (const ColumnSegment& seg : segmentsAt(src, begin, end, rowBits, shift % std::max<std::uint64_t>(1, rowBits)))
        s.columns.push_back({seg.offset, seg.length, seg.kind, seg.value});
    if (!s.columns.empty() && s.columns.front().offset == 0 && s.columns.front().kind == ColumnKind::Constant && s.columns.front().length >= 8)
        s.sync = s.columns.front().value.substr(0, 64);
    s.fields = std::move(fields);
    return s;
}

std::vector<SignatureMatch> matchSignatures(const BitSource& src, BitPos begin, BitPos end, const std::vector<FormatSignature>& library,
                                            JobControl& control) {
    std::vector<SignatureMatch> out;
    end = std::min<BitPos>(std::min(end, src.bitSize()), begin + kSampleBits);
    if (end <= begin + 64) return out;
    const std::uint64_t n = end - begin;
    const double entropy = byteEntropy(src, begin, end);
    bool haveFingerprint = false;
    Fingerprint fp;
    control.setTotal(library.size());
    for (std::size_t i = 0; i < library.size(); ++i) {
        control.advance(1);
        if (control.cancelled()) break;
        const FormatSignature& sig = library[i];
        std::string evidence;
        double structure = -1, columns = -1, ent = -1;
        std::uint64_t shift = 0;
        bool aligned = false;
        if (!sig.sync.empty()) {
            const auto pattern = parseBinaryPattern(sig.sync);
            if (!pattern) continue;
            PatternSearchOptions o;
            o.pattern = *pattern;
            // Long sync words may have a few bit errors; short ones (<= 16 bits) must match exactly, or random data
            // matches them everywhere.
            o.maxErrors = sig.sync.size() > 16 ? static_cast<unsigned>(sig.sync.size() / 16) : 0;
            o.range = BitRange{begin, end};
            o.maxHits = 200000;
            ResultStore store;
            JobControl c;
            searchPattern(src, o, store, c);
            const std::uint64_t hits = store.size();
            char buf[160];
            const double randomRate = binomialTail(static_cast<unsigned>(sig.sync.size()), o.maxErrors) / std::pow(2.0, double(sig.sync.size()));
            if (sig.period > 0) {
                // Hits at the same place of every frame: the best phase of the period, less what chance gives there.
                std::map<std::uint64_t, std::uint64_t> phases;
                for (std::uint64_t k = 0; k < hits; ++k) ++phases[store.at(k).pos % sig.period];
                std::uint64_t best = 0, bestPhase = 0;
                for (const auto& [ph, count] : phases)
                    if (count > best) {
                        best = count;
                        bestPhase = ph;
                    }
                const double frames = double(n) / double(sig.period);
                const double chance = frames * randomRate;
                structure = hits >= 3 ? std::clamp((double(best) - chance) / std::max(1.0, frames - chance), 0.0, 1.0) : 0;
                if (best >= 3) {
                    shift = bestPhase;
                    aligned = true;
                }
                std::snprintf(buf, sizeof buf, "sync %s: %llu hits, %llu of about %.0f frames at the same place of the %llu-bit frame",
                              hexOrBits(sig.sync).c_str(), static_cast<unsigned long long>(hits), static_cast<unsigned long long>(best),
                              frames, static_cast<unsigned long long>(sig.period));
            } else {
                // No fixed period: how much more often the sync word occurs than in random bits.
                // Back-to-back sync words (idle flags, preambles) are much stronger evidence than single ones.
                const double expected = double(n) * randomRate;
                const double ratio = double(hits) / std::max(expected, 1e-9);
                std::set<std::uint64_t> at;
                for (std::uint64_t k = 0; k < hits; ++k) at.insert(store.at(k).pos);
                std::uint64_t chained = 0;
                for (std::uint64_t p : at) chained += at.count(p + sig.sync.size());
                const double chainRatio = double(chained) / std::max(expected * randomRate, 1e-9);
                const double single = hits >= 3 ? std::log10(std::max(ratio, 1.0)) / 3 : 0;
                const double chain = chained >= 3 ? std::log10(std::max(chainRatio, 1.0)) / 4 : 0;
                structure = std::clamp(std::max(single, chain), 0.0, 1.0);
                std::snprintf(buf, sizeof buf, "sync %s: %llu hits (%.0f times as many as in random bits), %llu back to back",
                              hexOrBits(sig.sync).c_str(), static_cast<unsigned long long>(hits), ratio,
                              static_cast<unsigned long long>(chained));
            }
            evidence = buf;
        } else if (sig.period > 0) {
            if (!haveFingerprint) {
                JobControl c;
                fp = fingerprintOf(src, begin, end, c);
                haveFingerprint = true;
            }
            if (fp.period == sig.period) structure = 1;
            else if (fp.period && (fp.period % sig.period == 0 || sig.period % fp.period == 0)) structure = 0.5;
            else structure = 0;
            if (fp.period == sig.period) {
                shift = fp.shift;
                aligned = true;
            }
            evidence = "frame length " + std::to_string(fp.period) + " bits here, " + std::to_string(sig.period) + " in the signature";
        }
        if (aligned && sig.period > 0 && !sig.columns.empty()) {
            const auto mine = classesOf(segmentsAt(src, begin, end, sig.period, shift), sig.period);
            std::uint64_t same = 0, total = 0;
            for (const auto& col : sig.columns)
                for (std::uint64_t b = col.offset; b < col.offset + col.length && b < sig.period; ++b, ++total)
                    if (mine[b] == static_cast<int>(col.kind)) ++same;
            if (total) {
                columns = double(same) / double(total);
                evidence += "; bit columns " + std::to_string(static_cast<int>(columns * 100 + 0.5)) + " % alike";
            }
        }
        if (sig.entropy >= 0) {
            ent = 1 - std::min(1.0, std::fabs(entropy - sig.entropy) / 2);
            char buf[64];
            std::snprintf(buf, sizeof buf, "; entropy %.2f (signature %.2f)", entropy, sig.entropy);
            evidence += buf;
        }
        double sum = 0, weight = 0;
        if (structure >= 0) sum += 0.55 * structure, weight += 0.55;
        if (columns >= 0) sum += 0.35 * columns, weight += 0.35;
        if (ent >= 0) sum += 0.10 * ent, weight += 0.10;
        if (weight == 0) continue;
        double score = sum / weight;
        if (structure == 0) score = std::min(score, 0.15); // the sync word or frame length is what identifies a format
        if (score < 0.2) continue;
        out.push_back({i, score, shift, evidence});
    }
    std::stable_sort(out.begin(), out.end(), [](const SignatureMatch& a, const SignatureMatch& b) { return a.score > b.score; });
    return out;
}

const std::vector<FormatSignature>& builtinSignatures() {
    static const std::vector<FormatSignature> list = [] {
        std::vector<FormatSignature> v;
        auto add = [&](std::string id, std::string name, std::string description, std::uint64_t period, std::string sync,
                       std::vector<SignatureField> fields = {}, std::vector<std::string> notes = {}) {
            FormatSignature s;
            s.id = std::move(id);
            s.name = std::move(name);
            s.description = std::move(description);
            s.source = "built-in";
            s.period = period;
            s.sync = std::move(sync);
            s.fields = std::move(fields);
            s.notes = std::move(notes);
            if (period && !s.sync.empty()) s.columns.push_back({0, s.sync.size(), ColumnKind::Constant, s.sync});
            v.push_back(std::move(s));
        };
        add("builtin.mpeg-ts", "MPEG transport stream", "188-byte packets starting with the sync byte 0x47 (DVB, ATSC, IPTV)", 1504,
            "01000111",
            {{"sync", 0, 8, "Hex", "0x47"}, {"TEI", 8, 1, "Unsigned", "transport error"}, {"PUSI", 9, 1, "Unsigned", "payload unit start"},
             {"priority", 10, 1, "Unsigned", ""}, {"PID", 11, 13, "Unsigned", "packet identifier"},
             {"scrambling", 24, 2, "Unsigned", ""}, {"adaptation", 26, 2, "Unsigned", "adaptation field control"},
             {"CC", 28, 4, "Unsigned", "continuity counter"}},
            {"Tools > Protocols > MPEG-TS Packets and the TS Analyzer decode it."});
        add("builtin.ccsds-asm", "CCSDS frames (ASM 0x1ACFFC1D)",
            "CCSDS TM / AOS transfer frames or channel-coded blocks after the attached sync marker; the frame length is set by "
            "the mission", 0, "00011010110011111111110000011101", {},
            {"Frames are usually scrambled with the CCSDS randomizer (x^8 + x^7 + x^5 + x^3 + 1) after the ASM; Tools > Channel "
             "Coding > Descrambler / Scrambler restarted at every row."});
        add("builtin.hdlc", "HDLC / PPP flags (0x7E)", "Bit-stuffed (synchronous) or byte-stuffed (asynchronous) HDLC framing, idle flags",
            0, "01111110", {}, {"Tools > Framing > HDLC / PPP Decode."});
        add("builtin.8b10b", "8b/10b line code (comma)", "K28.1 / K28.5 / K28.7 commas of the 8b/10b code (Gigabit Ethernet, Fibre "
            "Channel, SATA, PCIe 1-2, USB 3.0)", 0, "0011111", {}, {"Tools > Line Codes > 8b/10b Decode."});
        add("builtin.ethernet-preamble", "Ethernet preamble and SFD", "Seven 0x55 bytes and the start frame delimiter 0xD5 before each "
            "Ethernet frame (as seen on the wire)", 0, "0101010101010101010101010101010101010101010101010101010111010101");
        add("builtin.dvbs2-sof", "DVB-S2 physical layer frames (SOF)", "The 26-bit start-of-frame of DVB-S2 / S2X PL headers in "
            "demodulated bits", 0, "01100011010010111010000010", {}, {"Tools > Protocols > BBFrame Analysis for the baseband frames."});
        add("builtin.gps-lnav", "GPS L1 C/A navigation message", "300-bit subframes (10 words of 30 bits) starting with the TLM "
            "preamble 10001011, 50 bit/s", 300, "10001011",
            {{"preamble", 0, 8, "Binary", "TLM preamble"}, {"TLM message", 8, 14, "Unsigned", ""}, {"TOW", 30, 17, "Unsigned", "time of week count"},
             {"subframe ID", 49, 3, "Unsigned", ""}},
            {"Words are 24 data + 6 parity bits; data bits are inverted when D30 of the previous word is 1."});
        return v;
    }();
    return list;
}

} // namespace bd
