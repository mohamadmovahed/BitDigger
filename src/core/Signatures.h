// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Format signatures: what was learned about a format (frame length, sync word, which bit columns are constant /
// counters / random, entropy, named fields, how to decode it), and matching new data against them. Matching works
// on the data itself: the signature's sync word is searched, its period checked, and the bit columns compared at
// the alignment found, so every match comes with its evidence.

#include "core/ColumnStats.h"
#include "core/Job.h"

#include <string>
#include <vector>

namespace bd {

struct SignatureColumn {
    std::uint64_t offset = 0, length = 0; ///< bits inside the frame
    ColumnKind kind = ColumnKind::Varying;
    std::string value;                    ///< Constant: '0'/'1' bits
};

struct SignatureField {
    std::string name;
    std::uint64_t offset = 0, length = 0;
    std::string type, note;
};

struct FormatSignature {
    std::string id, name, description;
    std::string source;              ///< "built-in", "user", or where it was imported from
    std::string created;             ///< ISO date
    std::uint64_t period = 0;        ///< frame length in bits; 0 = not periodic (packets of varying length)
    std::string sync;                ///< '0'/'1' bits at the frame start (or anywhere when period is 0); may be empty
    std::vector<SignatureColumn> columns;
    double entropy = -1;             ///< byte entropy of the data; < 0 unknown
    std::vector<SignatureField> fields;
    std::string transform;           ///< what had to be undone first, e.g. "bit order reversed", "CCSDS descrambling"
    std::string recipe;              ///< the tool steps that decode it (JSON, opaque here)
    std::vector<std::string> notes;
};

/// The fingerprint of data: frame structure (Find Frame Structure), column classes at that alignment, entropy.
struct Fingerprint {
    std::uint64_t period = 0, shift = 0;
    std::string sync;
    std::uint64_t constantBits = 0;
    std::vector<ColumnSegment> columns;
    double entropy = 0;
    double confidence = 0;
};
Fingerprint fingerprintOf(const BitSource& src, BitPos begin, BitPos end, JobControl& control);

/// A signature from a layout the user confirmed: rows of `rowBits` from `shift`, with its fields. The sync word is
/// the constant run at the start of the frame (if any).
FormatSignature signatureFromLayout(const BitSource& src, BitPos begin, BitPos end, std::uint64_t rowBits, std::uint64_t shift,
                                    std::vector<SignatureField> fields, JobControl& control);

struct SignatureMatch {
    std::size_t index = 0;   ///< into the library given to matchSignatures
    double score = 0;        ///< 0..1
    std::uint64_t shift = 0; ///< frame start found (period > 0)
    std::string evidence;
};

/// Scores every signature against [begin, end) (a sample of at most 8 Mbit); best first, scores below 0.2 left out.
std::vector<SignatureMatch> matchSignatures(const BitSource& src, BitPos begin, BitPos end, const std::vector<FormatSignature>& library,
                                            JobControl& control);

/// Signatures that come with BitDigger (formats whose sync words and frame lengths are fixed by their standards).
const std::vector<FormatSignature>& builtinSignatures();

} // namespace bd
