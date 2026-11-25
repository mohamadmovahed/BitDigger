// SPDX-License-Identifier: GPL-3.0-or-later
// MPEG transport stream analysis: packet statistics per PID and the PSI / SI tables (ISO/IEC 13818-1,
// ETSI EN 300 468): PAT, CAT, PMT, NIT, SDT, EIT present / following, TDT and TOT, with their descriptors.
#pragma once

#include "core/BitSource.h"
#include "core/Job.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace bd {

struct TsDescriptor {
    std::uint8_t tag = 0;
    std::vector<std::uint8_t> data;
    std::string name() const;    ///< e.g. "Service"
    std::string summary() const; ///< decoded fields, e.g. "TV, \"BBC One\", provider \"BBC\""
};

struct TsStream {
    std::uint8_t type = 0;
    std::uint16_t pid = 0;
    std::vector<TsDescriptor> descriptors;
    std::string kind() const;     ///< e.g. "H.264 video", "AC-3 audio", "Teletext"
    std::string language() const; ///< ISO 639 code, or empty
};

struct TsProgram {
    std::uint16_t number = 0;
    std::uint16_t pmtPid = 0;
    bool havePmt = false;
    std::uint8_t pmtVersion = 0;
    std::uint16_t pcrPid = 0x1FFF;
    std::vector<TsDescriptor> descriptors;
    std::vector<TsStream> streams;
    // From the SDT
    bool inSdt = false;
    std::string name, provider;
    std::uint8_t serviceType = 0;
    bool freeCaMode = false;
    std::uint8_t runningStatus = 0;
    bool eitPresentFollowing = false, eitSchedule = false;
    std::vector<TsDescriptor> sdtDescriptors;
    // From the EIT present / following
    std::string presentEvent, followingEvent;
    std::string presentStart, followingStart; ///< "2026-11-25 20:00:00 UTC, 1:30:00"
    bool scrambled() const { return freeCaMode; }
    static std::string serviceTypeName(std::uint8_t type);
};

struct TsPidStats {
    std::uint16_t pid = 0;
    std::uint64_t packets = 0, ccErrors = 0, scrambled = 0, tei = 0, pcrs = 0, pesStarts = 0;
    std::uint8_t streamId = 0;    ///< PES stream_id of the last PES start, 0 = none
    std::uint64_t firstPacket = 0; ///< index of the first packet
    BitPos firstPos = 0;           ///< bit position of the first packet
    std::string use;               ///< "PAT", "PMT of program 1", "video of program 1", ...
};

struct TsNetwork {
    std::uint16_t id = 0;
    std::string name;
    std::uint8_t version = 0;
    std::vector<TsDescriptor> descriptors;
    struct Entry {
        std::uint16_t tsid = 0, onid = 0;
        std::vector<TsDescriptor> descriptors;
    };
    std::vector<Entry> transportStreams;
};

struct TsTableCount {
    std::uint64_t sections = 0, crcErrors = 0;
    std::uint8_t version = 0;
};

struct TsAnalysis {
    unsigned packetSize = 0; ///< 188, 192 or 204; 0 = no transport stream found
    BitPos firstPos = 0;
    std::uint64_t packets = 0, syncLosses = 0;
    double bitrate = 0; ///< bits per second, from the PCRs (0 = unknown)
    bool havePat = false;
    std::uint16_t tsid = 0;
    std::uint8_t patVersion = 0;
    std::map<std::uint16_t, TsProgram> programs; ///< by program number (0 = network PID entry is not listed)
    std::uint16_t nitPid = 0x10;
    bool haveCat = false;
    std::vector<TsDescriptor> cat;
    bool haveNit = false;
    TsNetwork network;
    bool haveSdt = false;
    std::uint16_t sdtOnid = 0;
    std::string utcTime; ///< from the TDT / TOT
    std::vector<TsDescriptor> totDescriptors;
    std::map<std::uint16_t, TsPidStats> pids;
    std::map<std::uint8_t, TsTableCount> tables; ///< by table_id
    bool truncated = false;
    bool cancelled = false;

    static std::string tableName(std::uint8_t tableId);
};

/// Finds the packets (byte aligned, 188 / 192 / 204 bytes) in [begin, end) and analyses at most maxPackets.
TsAnalysis analyzeTransportStream(const BitSource& src, BitPos begin, BitPos end, JobControl& control,
                                  std::uint64_t maxPackets = 20'000'000);

/// DVB text (EN 300 468 annex A) to UTF-8.
std::string dvbText(const std::uint8_t* data, std::size_t size);

} // namespace bd
