// SPDX-License-Identifier: GPL-3.0-or-later
#include "coding/Convolutional.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <limits>

namespace bd::coding {

namespace {
void setError(std::string* e, std::string m) {
    if (e) {
        *e = std::move(m);
    }
}

std::vector<std::string> splitList(std::string_view text) {
    std::vector<std::string> parts;
    std::string cur;
    for (char c : text) {
        if (c == ',' || c == ';' || c == '/' || std::isspace(static_cast<unsigned char>(c))) {
            if (!cur.empty()) {
                parts.push_back(cur);
                cur.clear();
            }
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) {
        parts.push_back(cur);
    }
    return parts;
}
} // namespace

unsigned ConvCode::symbolsPerPeriod() const {
    unsigned total = 0;
    for (unsigned g = 0; g < n(); ++g) {
        for (unsigned t = 0; t < period(); ++t) {
            total += sent(g, t) ? 1 : 0;
        }
    }
    return total;
}

std::optional<ConvCode> parseCode(std::string_view generators, std::string_view puncture, std::string_view invert,
                                  std::string* error) {
    ConvCode code;
    for (const std::string& g : splitList(generators)) {
        std::uint32_t v = 0;
        for (char c : g) {
            if (c < '0' || c > '7') {
                setError(error, "Generators are octal numbers, e.g. 171, 133");
                return std::nullopt;
            }
            v = v * 8 + static_cast<std::uint32_t>(c - '0');
            if (v >= (1u << 16)) {
                setError(error, "Constraint length is limited to 16");
                return std::nullopt;
            }
        }
        if (v == 0) {
            setError(error, "A generator cannot be 0");
            return std::nullopt;
        }
        code.generators.push_back(v);
    }
    if (code.generators.size() < 2 || code.generators.size() > 8) {
        setError(error, "Enter 2 to 8 generators (rate 1/2 to 1/8)");
        return std::nullopt;
    }
    unsigned width = 0;
    for (std::uint32_t g : code.generators) {
        width = std::max(width, static_cast<unsigned>(std::bit_width(g)));
    }
    code.K = width;
    if (code.K < 2) {
        setError(error, "Constraint length must be at least 2");
        return std::nullopt;
    }

    const auto rows = splitList(puncture);
    if (!rows.empty()) {
        if (rows.size() != code.generators.size()) {
            setError(error, "The puncturing pattern needs one row per generator, e.g. 101, 110");
            return std::nullopt;
        }
        for (const std::string& r : rows) {
            if (r.size() != rows[0].size()) {
                setError(error, "All puncturing rows must have the same length");
                return std::nullopt;
            }
            std::vector<std::uint8_t> row;
            for (char c : r) {
                if (c != '0' && c != '1') {
                    setError(error, "Puncturing rows use 1 (sent) and 0 (removed)");
                    return std::nullopt;
                }
                row.push_back(static_cast<std::uint8_t>(c - '0'));
            }
            code.puncture.push_back(std::move(row));
        }
        for (std::size_t t = 0; t < code.puncture[0].size(); ++t) {
            bool any = false;
            for (const auto& row : code.puncture) {
                any = any || row[t];
            }
            if (!any) {
                setError(error, "Each puncturing column must send at least one bit");
                return std::nullopt;
            }
        }
    }

    code.invert.assign(code.generators.size(), 0);
    std::string inv;
    for (char c : invert) {
        if (c == '0' || c == '1') {
            inv += c;
        } else if (!std::isspace(static_cast<unsigned char>(c)) && c != ',') {
            setError(error, "The inversion mask uses 0 and 1, one per generator");
            return std::nullopt;
        }
    }
    if (!inv.empty() && inv.size() != code.generators.size()) {
        setError(error, "The inversion mask needs one digit per generator");
        return std::nullopt;
    }
    for (std::size_t i = 0; i < inv.size(); ++i) {
        code.invert[i] = static_cast<std::uint8_t>(inv[i] - '0');
    }
    return code;
}

// ---- encoder ------------------------------------------------------------------------------------

ConvEncoder::ConvEncoder(const ConvCode& code) : m_code(code) {}

void ConvEncoder::encode(bool bit, std::vector<std::uint8_t>& out) {
    const std::uint32_t reg = (static_cast<std::uint32_t>(bit) << (m_code.K - 1)) | m_state;
    for (unsigned g = 0; g < m_code.n(); ++g) {
        if (m_code.sent(g, m_step)) {
            out.push_back(static_cast<std::uint8_t>((std::popcount(reg & m_code.generators[g]) & 1) ^ m_code.invert[g]));
        }
    }
    m_state = reg >> 1;
    ++m_step;
}

// ---- Viterbi decoder ----------------------------------------------------------------------------

namespace {
constexpr std::uint32_t kUnreachable = 1u << 28;
}

ViterbiDecoder::ViterbiDecoder(const ConvCode& code, Options options)
    : m_code(code), m_options(options), m_states(1u << (code.K - 1)) {
    m_depth = options.traceback ? options.traceback : (code.puncture.empty() ? 6 : 12) * code.K;
    m_metrics.assign(m_states, options.startInZero ? kUnreachable : 0);
    if (options.startInZero) {
        m_metrics[0] = 0;
    }
    m_next.resize(m_states);
    m_symbols.assign(code.n(), 0);
    m_have.assign(code.n(), 0);
    m_patternCost.resize(std::size_t{1} << code.n());
    m_outputs.resize(std::size_t{1} << code.K);
    for (std::uint32_t reg = 0; reg < m_outputs.size(); ++reg) {
        std::uint32_t bits = 0;
        for (unsigned g = 0; g < code.n(); ++g) {
            bits |= static_cast<std::uint32_t>((std::popcount(reg & code.generators[g]) & 1) ^ code.invert[g]) << g;
        }
        m_outputs[reg] = bits;
    }
    m_activeByPhase.resize(code.period());
    for (unsigned phase = 0; phase < code.period(); ++phase) {
        for (unsigned g = 0; g < code.n(); ++g) {
            if (code.sent(g, phase)) {
                m_activeByPhase[phase].push_back(g);
            }
        }
    }
    m_active = m_activeByPhase[0];
}

void ViterbiDecoder::push(std::uint8_t symbol, std::vector<std::uint8_t>& out) {
    m_symbols[m_active[m_filled]] = symbol;
    m_have[m_active[m_filled]] = 1;
    if (++m_filled < m_active.size()) {
        return;
    }
    step();
    // Next step's sent generators
    m_filled = 0;
    std::fill(m_have.begin(), m_have.end(), 0);
    m_active = m_activeByPhase[m_step % m_code.period()];
    // Block traceback: once depth + block steps are pending, emit the oldest block.
    const std::size_t block = m_depth;
    if (m_pendingSteps >= m_depth + block) {
        const auto best = static_cast<std::uint32_t>(std::min_element(m_metrics.begin(), m_metrics.end()) - m_metrics.begin());
        traceback(best, m_pendingSteps, block, out);
    }
}

void ViterbiDecoder::step() {
    const unsigned n = m_code.n();
    // Cost of expecting 0 or 1 on each generator in this step.
    std::uint32_t c0[8] = {}, c1[8] = {};
    for (unsigned g = 0; g < n; ++g) {
        if (!m_have[g]) {
            continue; // punctured: no information
        }
        const std::uint32_t s = m_symbols[g];
        if (m_options.soft) {
            c0[g] = s;
            c1[g] = 255 - s;
        } else {
            c0[g] = s ? 1 : 0;
            c1[g] = s ? 0 : 1;
        }
    }
    // Only 2^n distinct output patterns exist: cost each once.
    for (std::uint32_t pattern = 0; pattern < m_patternCost.size(); ++pattern) {
        std::uint32_t cost = 0;
        for (unsigned g = 0; g < n; ++g) {
            cost += (pattern >> g & 1u) ? c1[g] : c0[g];
        }
        m_patternCost[pattern] = cost;
    }
    const std::uint32_t* out = m_outputs.data();
    const std::uint32_t* pc = m_patternCost.data();

    const unsigned K = m_code.K;
    m_decisions.resize((m_pendingSteps + 1) * m_states);
    std::uint8_t* dec = m_decisions.data() + m_pendingSteps * m_states;
    std::uint32_t best = std::numeric_limits<std::uint32_t>::max();
    // Butterflies: predecessors s0 = 2j and s1 = 2j+1 lead to j (input 0) and j + S/2 (input 1).
    const std::uint32_t half = m_states / 2;
    const std::uint32_t high = 1u << (K - 1); // input bit in the register
    const std::uint32_t* metric = m_metrics.data();
    std::uint32_t* next = m_next.data();
    for (std::uint32_t j = 0; j < half; ++j) {
        const std::uint32_t s0 = 2 * j;
        const std::uint32_t s1 = s0 + 1;
        const std::uint32_t p0 = metric[s0];
        const std::uint32_t p1 = metric[s1];
        // input 0 -> state j
        const std::uint32_t a0 = p0 + pc[out[s0]];
        const std::uint32_t a1 = p1 + pc[out[s1]];
        // input 1 -> state j + half
        const std::uint32_t b0 = p0 + pc[out[high | s0]];
        const std::uint32_t b1 = p1 + pc[out[high | s1]];
        const bool pa = a1 < a0;
        const bool pb = b1 < b0;
        next[j] = pa ? a1 : a0;
        next[j + half] = pb ? b1 : b0;
        dec[j] = pa;
        dec[j + half] = pb;
        best = std::min(best, std::min(next[j], next[j + half]));
    }
    for (std::uint32_t& m : m_next) {
        m = std::min(m - best, kUnreachable); // keep metrics small
    }
    m_metrics.swap(m_next);
    ++m_pendingSteps;
    ++m_step;
}

void ViterbiDecoder::traceback(std::uint32_t state, std::size_t steps, std::size_t emit, std::vector<std::uint8_t>& out) {
    const unsigned K = m_code.K;
    const std::uint32_t mask = m_states - 1;
    std::vector<std::uint8_t> bits(steps);
    for (std::size_t i = steps; i-- > 0;) {
        bits[i] = static_cast<std::uint8_t>(state >> (K - 2));
        state = ((state << 1) & mask) | m_decisions[i * m_states + state];
    }
    out.insert(out.end(), bits.begin(), bits.begin() + static_cast<std::ptrdiff_t>(emit));
    m_decisions.erase(m_decisions.begin(), m_decisions.begin() + static_cast<std::ptrdiff_t>(emit * m_states));
    m_pendingSteps -= emit;
}

void ViterbiDecoder::finish(std::vector<std::uint8_t>& out, bool terminated) {
    if (m_pendingSteps == 0) {
        return;
    }
    const std::uint32_t start =
        terminated ? 0u
                   : static_cast<std::uint32_t>(std::min_element(m_metrics.begin(), m_metrics.end()) - m_metrics.begin());
    const std::size_t before = out.size();
    traceback(start, m_pendingSteps, m_pendingSteps, out);
    if (terminated) {
        // Remove the tail bits from what was just emitted (they are zeros that flushed the encoder).
        const std::size_t tail = std::min<std::size_t>(m_code.K - 1, out.size() - before);
        out.resize(out.size() - tail);
    }
}

} // namespace bd::coding
