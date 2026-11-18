// SPDX-License-Identifier: GPL-3.0-or-later
// Example external plugin: a report-only tool. Build it next to BitDigger and copy the library into the
// "plugins" folder beside the executable; it then appears under Tools > Statistics.
#include "plugin_api/BitDiggerPlugin.h"

#include <algorithm>
#include <sstream>

namespace {

class BitStatisticsTool : public bd::ITool {
public:
    bd::ToolInfo info() const override {
        return {"example.statistics", "Bit Statistics", "Statistics",
                "Counts ones and zeros, transitions and the longest runs. (Example plugin.)"};
    }
    std::vector<bd::ParamDef> params() const override { return {}; }
    void run(const bd::ToolInput& in, const bd::ParamValues&, bd::ToolOutput& out,
             bd::JobControl& control) const override {
        bd::BitReader r(in.source, in.begin, in.end);
        std::uint64_t ones = 0, total = 0, transitions = 0, run = 0, longest[2] = {0, 0};
        bool previous = false;
        while (!r.atEnd()) {
            const bool b = r.readBit();
            if (total > 0 && b != previous) {
                ++transitions;
                run = 0;
            }
            ++run;
            longest[b] = std::max(longest[b], run);
            ones += b;
            previous = b;
            if ((++total & 0xFFFFF) == 0) {
                control.advance(0x100000);
                if (control.cancelled()) {
                    return;
                }
            }
        }
        std::ostringstream s;
        s.precision(4);
        s << "Bits: " << total << "\n"
          << "Ones: " << ones << " (" << (total ? 100.0 * ones / total : 0) << " %)\n"
          << "Zeros: " << total - ones << "\n"
          << "Transitions: " << transitions << "\n"
          << "Longest run of 0s: " << longest[0] << "\n"
          << "Longest run of 1s: " << longest[1];
        out.report = s.str();
    }
};

} // namespace

BD_PLUGIN_EXPORT int bitdigger_plugin_api_version() {
    return bd::kPluginApiVersion;
}

BD_PLUGIN_EXPORT void bitdigger_register_tools(bd::ToolSink& sink) {
    sink.add(std::make_unique<BitStatisticsTool>());
}
