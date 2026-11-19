// SPDX-License-Identifier: GPL-3.0-or-later
#include "coding/Crc.h"

#include <algorithm>
#include <set>

namespace bd::coding {

const std::vector<CrcParams>& crcPresets() {
    static const std::vector<CrcParams> presets = {
        {"CRC-8", 8, 0x07, 0x00, false, false, 0x00, 0xF4},
        {"CRC-8/MAXIM (1-Wire)", 8, 0x31, 0x00, true, true, 0x00, 0xA1},
        {"CRC-8/DVB-S2", 8, 0xD5, 0x00, false, false, 0x00, 0xBC},
        {"CRC-8/AUTOSAR", 8, 0x2F, 0xFF, false, false, 0xFF, 0xDF},
        {"CRC-16/CCITT-FALSE (IBM-3740)", 16, 0x1021, 0xFFFF, false, false, 0x0000, 0x29B1},
        {"CRC-16/X-25 (HDLC, PPP)", 16, 0x1021, 0xFFFF, true, true, 0xFFFF, 0x906E},
        {"CRC-16/XMODEM", 16, 0x1021, 0x0000, false, false, 0x0000, 0x31C3},
        {"CRC-16/KERMIT", 16, 0x1021, 0x0000, true, true, 0x0000, 0x2189},
        {"CRC-16/GENIBUS (EPC)", 16, 0x1021, 0xFFFF, false, false, 0xFFFF, 0xD64E},
        {"CRC-16/ARC", 16, 0x8005, 0x0000, true, true, 0x0000, 0xBB3D},
        {"CRC-16/MODBUS", 16, 0x8005, 0xFFFF, true, true, 0x0000, 0x4B37},
        {"CRC-16/UMTS (BUYPASS)", 16, 0x8005, 0x0000, false, false, 0x0000, 0xFEE8},
        {"CRC-16/DNP", 16, 0x3D65, 0x0000, true, true, 0xFFFF, 0xEA82},
        {"CRC-24/OPENPGP", 24, 0x864CFB, 0xB704CE, false, false, 0x000000, 0x21CF02},
        {"CRC-24/BLE", 24, 0x00065B, 0x555555, true, true, 0x000000, 0xC25A56},
        {"CRC-24/LTE-A", 24, 0x864CFB, 0x000000, false, false, 0x000000, 0xCDE703},
        {"CRC-32 (Ethernet, ZIP)", 32, 0x04C11DB7, 0xFFFFFFFF, true, true, 0xFFFFFFFF, 0xCBF43926},
        {"CRC-32/BZIP2", 32, 0x04C11DB7, 0xFFFFFFFF, false, false, 0xFFFFFFFF, 0xFC891918},
        {"CRC-32/MPEG-2", 32, 0x04C11DB7, 0xFFFFFFFF, false, false, 0x00000000, 0x0376E6E7},
        {"CRC-32C (Castagnoli)", 32, 0x1EDC6F41, 0xFFFFFFFF, true, true, 0xFFFFFFFF, 0xE3069283},
        {"CRC-32/AUTOSAR", 32, 0xF4ACFB13, 0xFFFFFFFF, true, true, 0xFFFFFFFF, 0x1697D06A},
        {"CRC-32Q", 32, 0x814141AB, 0x00000000, false, false, 0x00000000, 0x3010BF7F},
        {"CRC-64/ECMA-182", 64, 0x42F0E1EBA9EA3693ull, 0, false, false, 0, 0x6C40DF5F0B497347ull},
        {"CRC-64/XZ", 64, 0x42F0E1EBA9EA3693ull, ~0ull, true, true, ~0ull, 0x995DC9BBDF1939FAull},
    };
    return presets;
}

std::uint64_t reflect(std::uint64_t v, unsigned bits) {
    std::uint64_t r = 0;
    for (unsigned i = 0; i < bits; ++i) {
        r = (r << 1) | ((v >> i) & 1);
    }
    return r;
}

namespace {
std::uint64_t maskOf(unsigned width) {
    return width >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << width) - 1;
}

/// Register after feeding the bits (no refOut / xorOut).
std::uint64_t crcRegister(unsigned width, std::uint64_t poly, std::uint64_t init, bool refIn,
                          const std::uint8_t* bits, std::size_t count) {
    const std::uint64_t mask = maskOf(width);
    const unsigned top = width - 1;
    std::uint64_t crc = init & mask;
    for (std::size_t g = 0; g < count; g += 8) {
        const std::size_t n = std::min<std::size_t>(8, count - g);
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint64_t b = bits[g + (refIn ? n - 1 - i : i)] & 1u;
            const std::uint64_t fb = ((crc >> top) & 1u) ^ b;
            crc = (crc << 1) & mask;
            if (fb) {
                crc ^= poly;
            }
        }
    }
    return crc & mask;
}
} // namespace

std::uint64_t crcBits(const CrcParams& p, const std::uint8_t* bits, std::size_t count) {
    std::uint64_t r = crcRegister(p.width, p.poly, p.init, p.refIn, bits, count);
    if (p.refOut) {
        r = reflect(r, p.width);
    }
    return (r ^ p.xorOut) & maskOf(p.width);
}

std::uint64_t crcBytes(const CrcParams& p, const std::uint8_t* bytes, std::size_t count) {
    std::vector<std::uint8_t> bits(count * 8);
    for (std::size_t i = 0; i < count; ++i) {
        for (int k = 0; k < 8; ++k) {
            bits[i * 8 + static_cast<std::size_t>(k)] = (bytes[i] >> (7 - k)) & 1u;
        }
    }
    return crcBits(p, bits.data(), bits.size());
}

const char* crcFieldOrderName(CrcFieldOrder order) {
    switch (order) {
    case CrcFieldOrder::Normal: return "as is";
    case CrcFieldOrder::ByteSwapped: return "bytes swapped (little endian)";
    case CrcFieldOrder::BitReversed: return "bits reversed";
    case CrcFieldOrder::BitReversedByteSwapped: return "bits reversed in each byte";
    }
    return "";
}

std::uint64_t applyFieldOrder(std::uint64_t v, unsigned width, CrcFieldOrder order) {
    auto swapBytes = [&](std::uint64_t x) {
        std::uint64_t r = 0;
        for (unsigned i = 0; i < width / 8; ++i) {
            r = (r << 8) | ((x >> (8 * i)) & 0xFF);
        }
        return r;
    };
    switch (order) {
    case CrcFieldOrder::Normal: return v;
    case CrcFieldOrder::ByteSwapped: return width % 8 == 0 ? swapBytes(v) : v;
    case CrcFieldOrder::BitReversed: return reflect(v, width);
    case CrcFieldOrder::BitReversedByteSwapped: return width % 8 == 0 ? swapBytes(reflect(v, width)) : reflect(v, width);
    }
    return v;
}

std::vector<CrcCandidate> findCrc(const std::vector<CrcSample>& samples, unsigned width,
                                  const std::function<bool(std::uint64_t, std::uint64_t)>& progress) {
    std::vector<CrcCandidate> out;
    if (samples.size() < 2 || width == 0 || width > 64) {
        return out;
    }
    const std::size_t len = samples.front().data.size();
    for (const CrcSample& s : samples) {
        if (s.data.size() != len) {
            return out;
        }
    }
    const std::uint64_t mask = maskOf(width);
    // A CRC is affine in the data: crc(a) ^ crc(b) = L(a ^ b), independent of init and xorOut. Test candidate
    // polynomials on a few sample differences first.
    struct Diff {
        std::vector<std::uint8_t> data;
        std::uint64_t crc;
    };
    std::vector<Diff> diffs;
    for (std::size_t i = 1; i < samples.size() && diffs.size() < 6; ++i) {
        Diff d{std::vector<std::uint8_t>(len), samples[i].crc ^ samples[0].crc};
        bool any = false;
        for (std::size_t k = 0; k < len; ++k) {
            d.data[k] = samples[i].data[k] ^ samples[0].data[k];
            any |= d.data[k] != 0;
        }
        if (any) {
            diffs.push_back(std::move(d));
        }
    }
    if (diffs.empty()) {
        return out;
    }
    std::vector<CrcFieldOrder> orders{CrcFieldOrder::Normal, CrcFieldOrder::BitReversed};
    if (width % 8 == 0 && width > 8) {
        orders.push_back(CrcFieldOrder::ByteSwapped);
        orders.push_back(CrcFieldOrder::BitReversedByteSwapped);
    }
    // The field order is linear, so the stored difference maps to the CRC difference.
    std::vector<std::uint64_t> polys;
    if (width <= 16) {
        for (std::uint64_t p = 1; p <= mask; p += 2) {
            polys.push_back(p);
        }
    } else {
        std::set<std::uint64_t> known;
        for (const CrcParams& p : crcPresets()) {
            if (p.width == width) {
                known.insert(p.poly);
            }
        }
        const std::uint64_t extra32[] = {0x04C11DB7, 0x1EDC6F41, 0x741B8CD7, 0x32583499, 0x814141AB, 0xA833982B,
                                         0x000000AF, 0xF4ACFB13, 0x5D6DCB, 0x864CFB, 0x00065B, 0x800063, 0x328B63};
        for (std::uint64_t p : extra32) {
            if ((p & ~mask) == 0 && (p >> (width - 1)) != 0) {
                known.insert(p);
            }
        }
        polys.assign(known.begin(), known.end());
    }
    const std::uint64_t total = polys.size();
    std::uint64_t done = 0;
    for (std::uint64_t poly : polys) {
        if (progress && (++done & 1023) == 0 && !progress(done, total)) {
            return out;
        }
        for (bool refIn : {false, true}) {
            for (bool refOut : {false, true}) {
                for (CrcFieldOrder order : orders) {
                    bool ok = true;
                    for (const Diff& d : diffs) {
                        std::uint64_t r = crcRegister(width, poly, 0, refIn, d.data.data(), len);
                        if (refOut) {
                            r = reflect(r, width);
                        }
                        if (r != applyFieldOrder(d.crc, width, order)) {
                            ok = false;
                            break;
                        }
                    }
                    if (!ok) {
                        continue;
                    }
                    // Solve init / xorOut: try init 0 and all ones, xorOut follows from the first sample.
                    CrcCandidate best;
                    bool found = false;
                    for (std::uint64_t init : {std::uint64_t{0}, mask}) {
                        CrcParams p;
                        p.width = width;
                        p.poly = poly;
                        p.init = init;
                        p.refIn = refIn;
                        p.refOut = refOut;
                        p.xorOut = 0;
                        const std::uint64_t target = applyFieldOrder(samples[0].crc, width, order);
                        p.xorOut = (crcBits(p, samples[0].data.data(), len) ^ target) & mask;
                        std::uint64_t matches = 0;
                        for (const CrcSample& s : samples) {
                            matches += crcBits(p, s.data.data(), len) == applyFieldOrder(s.crc, width, order);
                        }
                        CrcCandidate c{p, order, matches, {}};
                        for (const CrcParams& preset : crcPresets()) {
                            if (preset.width == width && preset.poly == poly && preset.init == init &&
                                preset.refIn == refIn && preset.refOut == refOut && preset.xorOut == p.xorOut) {
                                c.preset = preset.name;
                            }
                        }
                        // Prefer a preset, then xorOut 0 / all ones (init 0 tried first).
                        const auto rank = [&](const CrcCandidate& x) {
                            return (x.preset.empty() ? 0 : 4) + (x.params.xorOut == 0 || x.params.xorOut == mask ? 2 : 0);
                        };
                        if (!found || rank(c) > rank(best)) {
                            best = c;
                            found = true;
                        }
                    }
                    out.push_back(best);
                }
            }
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const CrcCandidate& a, const CrcCandidate& b) {
        if (a.matches != b.matches) return a.matches > b.matches;
        return !a.preset.empty() && b.preset.empty();
    });
    return out;
}

} // namespace bd::coding
