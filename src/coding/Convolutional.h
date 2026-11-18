// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bd::coding {

/// A rate 1/n convolutional code, optionally punctured.
///
/// Generators use the usual octal notation: the most significant bit of each generator is the current input,
/// e.g. 171 and 133 (octal) for the K = 7 NASA/CCSDS code. For every input bit the encoder sends the outputs of
/// generators 0..n-1 in order, skipping punctured ones.
struct ConvCode {
    unsigned K = 7;                               ///< constraint length (2..16)
    std::vector<std::uint32_t> generators;        ///< bit K-1 = current input
    std::vector<std::vector<std::uint8_t>> puncture; ///< [generator][step % period], 1 = sent; empty = none
    std::vector<std::uint8_t> invert;             ///< 1 = this output is inverted (e.g. CCSDS G2)

    unsigned n() const { return static_cast<unsigned>(generators.size()); }
    unsigned period() const { return puncture.empty() ? 1 : static_cast<unsigned>(puncture[0].size()); }
    bool sent(unsigned generator, std::uint64_t step) const {
        return puncture.empty() || puncture[generator][step % period()];
    }
    /// Coded bits sent per puncturing period.
    unsigned symbolsPerPeriod() const;
};

/// Parses generators ("171, 133", octal), a puncturing pattern ("101, 110": one row per generator, or empty)
/// and an inversion mask ("01" = invert the second output, or empty).
std::optional<ConvCode> parseCode(std::string_view generators, std::string_view puncture, std::string_view invert,
                                  std::string* error = nullptr);

class ConvEncoder {
public:
    explicit ConvEncoder(const ConvCode& code);
    /// Encodes one input bit and appends the coded (non-punctured) bits to `out`.
    void encode(bool bit, std::vector<std::uint8_t>& out);

private:
    const ConvCode& m_code;
    std::uint32_t m_state = 0;
    std::uint64_t m_step = 0;
};

/// Streaming Viterbi decoder with block traceback.
class ViterbiDecoder {
public:
    struct Options {
        bool soft = false;           ///< symbols are 0..255 (0 = certainly 0, 255 = certainly 1); else 0/1
        bool startInZero = true;     ///< the encoder started in state 0
        unsigned traceback = 0;      ///< traceback depth in steps; 0 = automatic
    };

    ViterbiDecoder(const ConvCode& code, Options options);

    /// Feeds one received coded bit (transmit order, punctured bits absent). Appends decoded bits when ready.
    void push(std::uint8_t symbol, std::vector<std::uint8_t>& out);
    /// Decodes everything still pending. With `terminated`, the encoder ended in state 0 and the last K-1 bits
    /// (tail bits) are dropped.
    void finish(std::vector<std::uint8_t>& out, bool terminated = false);

    unsigned tracebackDepth() const { return m_depth; }

private:
    void step();
    void traceback(std::uint32_t state, std::size_t steps, std::size_t emit, std::vector<std::uint8_t>& out);

    const ConvCode& m_code;
    Options m_options;
    unsigned m_states;
    unsigned m_depth;
    std::vector<std::uint32_t> m_metrics;
    std::vector<std::uint32_t> m_next;
    std::vector<std::uint8_t> m_symbols;      ///< symbols of the current step, by generator
    std::vector<std::uint8_t> m_have;         ///< which generators of the current step are filled
    std::vector<unsigned> m_active;           ///< generators sent in the current step
    std::size_t m_filled = 0;
    std::uint64_t m_step = 0;
    std::vector<std::uint32_t> m_outputs;     ///< encoder outputs (bitmask over generators) for each register value
    std::vector<std::uint32_t> m_patternCost; ///< branch cost per output pattern (2^n entries) for this step
    std::vector<std::vector<unsigned>> m_activeByPhase; ///< sent generators for each puncturing phase
    std::vector<std::uint8_t> m_decisions;    ///< pending steps x states
    std::size_t m_pendingSteps = 0;
};

} // namespace bd::coding
