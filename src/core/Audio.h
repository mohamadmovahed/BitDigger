// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"
#include "core/Compare.h" // DiffRun

#include <cstdint>
#include <string>
#include <vector>

namespace bd {

// ---- G.711 (ITU-T) companding --------------------------------------------------------------------------

/// A-law byte -> 16-bit linear sample (the standard's even-bit inversion is included).
std::int16_t alawToLinear(std::uint8_t a);
/// µ-law byte -> 16-bit linear sample.
std::int16_t mulawToLinear(std::uint8_t u);
std::uint8_t linearToAlaw(std::int16_t sample);
std::uint8_t linearToMulaw(std::int16_t sample);

// ---- reading samples from bits -------------------------------------------------------------------------

enum class AudioEncoding : std::uint8_t {
    SignedPcm,   ///< two's complement
    UnsignedPcm, ///< offset binary (0 = most negative)
    ALaw,        ///< G.711 A-law, 8 bits
    MuLaw        ///< G.711 µ-law, 8 bits
};

struct AudioFormat {
    AudioEncoding encoding = AudioEncoding::SignedPcm;
    unsigned bitsPerSample = 16; ///< 1..32 (8 for A-law / µ-law)
    unsigned slotBits = 0;       ///< bits each sample takes in the data (>= bitsPerSample; 0 = the same); the
                                 ///< sample is in the first bits of its slot, the rest is skipped
    unsigned channels = 1;       ///< interleaved, 1..8
    unsigned sampleRate = 8000;  ///< samples per second per channel
    bool littleEndian = false;   ///< byte order of samples of 16, 24 or 32 bits
    bool reverseBits = false;    ///< each sample's bits arrive least significant first

    unsigned slot() const { return slotBits > bitsPerSample ? slotBits : bitsPerSample; }
    /// Bits of one frame (one sample of every channel).
    std::uint64_t frameBits() const { return static_cast<std::uint64_t>(slot()) * channels; }
    /// The settings are usable (the reason otherwise).
    std::string check() const;
};

/// Decodes one sample's raw bits (`bits` = bitsPerSample bits, right-aligned, in the order read) to 16 bits.
std::int16_t decodeSample(std::uint64_t bits, const AudioFormat& format);
/// Encodes a 16-bit sample to raw bits as decodeSample() reads them (right-aligned, bitsPerSample bits).
std::uint64_t encodeSample(std::int16_t sample, const AudioFormat& format);

/// Decoded audio: interleaved 16-bit samples.
struct AudioData {
    std::vector<std::int16_t> samples;
    unsigned channels = 1;
    unsigned sampleRate = 8000;
    bool truncated = false; ///< stopped at maxFrames

    std::uint64_t frames() const { return channels ? samples.size() / channels : 0; }
    double seconds() const { return sampleRate ? static_cast<double>(frames()) / sampleRate : 0.0; }
};

/// Reads the bits of `ranges` one after the other (for example the same columns of every row: a TDM timeslot)
/// and decodes whole frames, at most `maxFrames`.
AudioData decodeAudio(const BitSource& src, const std::vector<DiffRun>& ranges, const AudioFormat& format,
                      std::uint64_t maxFrames);

/// The data bit where bit `streamBit` of the joined `ranges` is (the last bit when past the end).
BitPos streamToDataBit(const std::vector<DiffRun>& ranges, std::uint64_t streamBit);

/// A WAV file (16-bit PCM) of the samples.
std::vector<std::uint8_t> wavFile(const AudioData& audio);

/// Linear interpolation to another sample rate, keeping the channels.
AudioData resample(const AudioData& audio, unsigned sampleRate);

} // namespace bd
