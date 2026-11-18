// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "plugin_api/BitDiggerPlugin.h"

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace bd {

/// Embedded Python interpreter (optional at build time).
///
/// Scripts use the "bitdigger" module (imported as bd in the console):
///   bd.data()                   current document as a Data object
///   Data.bits(start, count)     NumPy uint8 array of 0/1 values
///   Data.packed(start, count)   NumPy uint8 array, 8 bits per byte, from any bit position
///   Data.read(pos, n)           integer of n <= 64 bits
///   bd.selection(), bd.cursor(), bd.frame_bits(), bd.shift(), bd.fields()
///   bd.open_bits(bits, name)    opens a 0/1 array (or packed bytes, packed=True) as a new document
///   bd.select(start, length), bd.goto(pos)
///   @bd.tool(...)               turns a function into a tool in the Tools menu (see scripts/examples.py)
///
/// The interpreter runs in the GUI process. Console commands run on the GUI thread; Python tools run on a
/// worker thread (only one Python call runs at a time because of Python's global interpreter lock).
class PythonEngine {
public:
    /// Callbacks into the application. Only called from the console (GUI thread), never from tools.
    struct Host {
        std::function<std::shared_ptr<const BitSource>()> currentData;
        std::function<std::pair<BitPos, BitPos>()> selection;
        std::function<BitPos()> cursor;
        std::function<RowGeometry()> frames;
        std::function<std::vector<FieldRef>()> fields;
        std::function<void(std::shared_ptr<const BitSource>, const std::string& name)> openData;
        std::function<void(BitPos start, std::uint64_t length)> select;
    };

    static PythonEngine& instance();

    /// Starts the interpreter. Returns false (with a reason) when Python is not built in or not installed.
    bool initialize(std::string* error = nullptr);
    bool isAvailable() const { return m_available; }
    static bool isBuiltIn();
    std::string version() const;

    void setHost(Host host);
    const Host& host() const { return m_host; }

    /// Runs console input: an expression prints its value, statements are executed. Returns printed output.
    std::string execute(const std::string& code);
    /// Runs a script file in the console namespace.
    std::string runFile(const std::string& path);

    /// Loads tool scripts (*.py) from `folders` and adds their tools to `sink`. Returns one message per file.
    std::vector<std::string> loadToolScripts(const std::vector<std::string>& folders, ToolSink& sink);

    /// Most bits a Python tool receives at once (they are unpacked to one byte per bit).
    static constexpr std::uint64_t kMaxToolBits = std::uint64_t{1} << 31;

private:
    PythonEngine() = default;

    bool m_available = false;
    bool m_tried = false;
    std::string m_error;
    Host m_host;
    void* m_savedThread = nullptr; // PyThreadState* while the GUI thread does not hold the GIL
};

} // namespace bd
