// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "plugin_api/BitDiggerPlugin.h"

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace bd {

/// Embedded Python interpreter (optional).
///
/// The interpreter lives in a separate module (bitdigger_python.dll / .so next to the executable) that BitDigger
/// loads at runtime. Without Python installed the module does not load and scripting is reported as not
/// available; BitDigger itself still runs.
///
/// Scripts use the "bitdigger" module (imported as bd in the console):
///   bd.data()                   current document as a Data object
///   Data.bits(start, count)     NumPy uint8 array of 0/1 values
///   Data.packed(start, count)   NumPy uint8 array, 8 bits per byte, from any bit position
///   Data.read(pos, n)           integer of n <= 64 bits
///   bd.selection(), bd.cursor(), bd.frame_bits(), bd.shift(), bd.fields(), bd.packet_lengths()
///   bd.open_bits(bits, name)    opens a 0/1 array (or packed bytes, packed=True) as a new document
///   bd.select(start, length), bd.goto(pos)
///   @bd.tool(...)               turns a function into a tool in the Tools menu (see scripts/examples.py)
///
/// Console commands run on the GUI thread; Python tools run on a worker thread (only one Python call runs at
/// a time because of Python's global interpreter lock).
class PythonEngine {
public:
    /// Callbacks into the application. Only called from the console (GUI thread), never from tools.
    struct Host {
        std::function<std::shared_ptr<const BitSource>()> currentData;
        std::function<std::pair<BitPos, BitPos>()> selection;
        std::function<BitPos()> cursor;
        std::function<RowGeometry()> frames;
        std::function<std::vector<FieldRef>()> fields;
        /// `frameBits` 0 = keep the current row width. `packetLengths` (bits per row, may be empty): the rows are
        /// packets padded to frameBits.
        std::function<void(std::shared_ptr<const BitSource>, const std::string& name, std::uint64_t frameBits,
                           std::vector<std::uint64_t> packetLengths)>
            openData;
        /// The current document's packet lengths (bits per row) when its rows are packets; empty otherwise.
        std::function<std::vector<std::uint64_t>()> packetLengths;
        std::function<void(BitPos start, std::uint64_t length)> select;
        /// Sets the current document's frame (row) width and shift.
        std::function<void(std::uint64_t frameBits, std::uint64_t shift)> setFrames;
    };

    virtual ~PythonEngine() = default;

    /// The engine: loaded from the Python module on first use, or a stand-in that reports why it is missing.
    static PythonEngine& instance();
    /// Folder that holds the Python module (normally the executable's folder). Call before instance().
    static void setModuleDirectory(const std::string& utf8Path);
    /// True when this BitDigger was built with Python support.
    static bool isBuiltIn();

    /// Starts the interpreter. Returns false (with a reason) when Python is not available.
    virtual bool initialize(std::string* error = nullptr) = 0;
    virtual bool isAvailable() const = 0;
    virtual std::string version() const = 0;

    virtual void setHost(Host host) = 0;
    virtual const Host& host() const = 0;

    /// Runs console input: an expression prints its value, statements are executed. Returns printed output.
    virtual std::string execute(const std::string& code) = 0;
    /// Runs a script file in the console namespace.
    virtual std::string runFile(const std::string& path) = 0;

    /// Loads tool scripts (*.py) from `folders` and adds their tools to `sink`. Returns one message per file.
    virtual std::vector<std::string> loadToolScripts(const std::vector<std::string>& folders, ToolSink& sink) = 0;

    /// Most bits a Python tool receives at once (they are unpacked to one byte per bit).
    static constexpr std::uint64_t kMaxToolBits = std::uint64_t{1} << 31;
    /// Bump when this interface changes; the module is rejected when versions differ.
    static constexpr int kModuleVersion = 2;
};

/// The implementation inside the Python module (also linked directly by the Python tests).
PythonEngine& pythonEngineImpl();

} // namespace bd
