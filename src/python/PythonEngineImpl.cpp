// SPDX-License-Identifier: GPL-3.0-or-later
#include "python/PythonEngine.h"

#include <pybind11/embed.h>
#include <pybind11/numpy.h>
#include <pybind11/stl.h>

#include <filesystem>
#include <stdexcept>


namespace py = pybind11;

namespace bd {

namespace {

class PythonEngineImpl final : public PythonEngine {
public:
    bool initialize(std::string* error) override;
    bool isAvailable() const override { return m_available; }
    std::string version() const override;
    void setHost(Host host) override { m_host = std::move(host); }
    const Host& host() const override { return m_host; }
    std::string execute(const std::string& code) override;
    std::string runFile(const std::string& path) override;
    std::vector<std::string> loadToolScripts(const std::vector<std::string>& folders, ToolSink& sink) override;

private:
    bool m_available = false;
    bool m_tried = false;
    std::string m_error;
    Host m_host;
    void* m_savedThread = nullptr; // PyThreadState* while the GUI thread does not hold the GIL
};

PythonEngineImpl& engineImpl() {
    static PythonEngineImpl engine;
    return engine;
}

// UTF-8 std::string <-> std::filesystem::path (C++20 uses char8_t for u8 strings).
std::filesystem::path pathFromUtf8(const std::string& s) {
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}
std::string utf8FromPath(const std::filesystem::path& p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}

thread_local bool tInTool = false; // host callbacks are not available inside tools

void requireHost(const std::function<void()>& check) {
    if (tInTool) {
        throw std::runtime_error("This function is only available in the console, not inside tools");
    }
    check();
}

/// Python view of a BitSource.
struct Data {
    std::shared_ptr<const BitSource> source;

    std::uint64_t clampCount(std::uint64_t start, std::int64_t count) const {
        const std::uint64_t total = source->bitSize();
        if (start > total) {
            throw py::index_error("start is beyond the end of the data");
        }
        const std::uint64_t avail = total - start;
        return count < 0 ? avail : std::min<std::uint64_t>(static_cast<std::uint64_t>(count), avail);
    }

    py::array_t<std::uint8_t> bits(std::uint64_t start, std::int64_t count) const {
        const std::uint64_t n = clampCount(start, count);
        if (n > PythonEngine::kMaxToolBits) {
            throw py::value_error("At most 2^31 bits at a time; read the data in parts");
        }
        py::array_t<std::uint8_t> out(static_cast<py::ssize_t>(n));
        std::uint8_t* p = out.mutable_data();
        const std::uint8_t* data = source->data();
        const std::uint8_t* map = source->byteMap();
        {
            py::gil_scoped_release release;
            for (std::uint64_t i = 0; i < n; ++i) {
                const BitPos pos = start + i;
                const std::uint8_t b = map ? map[data[pos >> 3]] : data[pos >> 3];
                p[i] = (b >> (7 - (pos & 7))) & 1u;
            }
        }
        return out;
    }

    py::array_t<std::uint8_t> packed(std::uint64_t start, std::int64_t count) const {
        const std::uint64_t n = clampCount(start, count < 0 ? -1 : count * 8);
        const std::uint64_t bytes = (n + 7) / 8;
        py::array_t<std::uint8_t> out(static_cast<py::ssize_t>(bytes));
        std::uint8_t* p = out.mutable_data();
        {
            py::gil_scoped_release release;
            for (std::uint64_t i = 0; i < bytes; ++i) {
                const auto bits = static_cast<unsigned>(std::min<std::uint64_t>(8, n - i * 8));
                p[i] = static_cast<std::uint8_t>(readBits(*source, start + i * 8, bits) << (8 - bits));
            }
        }
        return out;
    }

    std::uint64_t read(std::uint64_t pos, unsigned n) const {
        if (n > 64 || pos + n > source->bitSize()) {
            throw py::index_error("read(pos, n): n must be <= 64 and inside the data");
        }
        return readBits(*source, pos, n);
    }
};

/// Turns a 0/1 array, bytes or list into a BitSource.
std::shared_ptr<const BitSource> sourceFrom(const py::object& bits, bool packed, std::int64_t bitCount,
                                            const std::string& name) {
    BitWriter writer;
    if (packed) {
        py::module_ np = py::module_::import("numpy");
        const py::object asArray = py::isinstance<py::bytes>(bits) || py::isinstance<py::bytearray>(bits)
                                       ? np.attr("frombuffer")(bits, np.attr("uint8"))
                                       : np.attr("asarray")(bits, np.attr("uint8"));
        const py::buffer_info info = py::array_t<std::uint8_t, py::array::c_style | py::array::forcecast>(asArray).request();
        const auto* p = static_cast<const std::uint8_t*>(info.ptr);
        const std::uint64_t total = bitCount < 0 ? static_cast<std::uint64_t>(info.size) * 8 : static_cast<std::uint64_t>(bitCount);
        for (std::uint64_t i = 0; i < total; ++i) {
            writer.writeBit((p[i >> 3] >> (7 - (i & 7))) & 1u);
        }
    } else {
        const auto arr = py::array_t<std::uint8_t, py::array::c_style | py::array::forcecast>(
            py::module_::import("numpy").attr("asarray")(bits).attr("__ne__")(0));
        const std::uint8_t* p = arr.data();
        for (py::ssize_t i = 0; i < arr.size(); ++i) {
            writer.writeBit(p[i] != 0);
        }
    }
    return writer.finish(name);
}

// Python helpers that are easier to write in Python: tool registration, console evaluation.
constexpr const char* kPrelude = R"PY(
import sys, io, traceback

_tools = []

def Int(id, label, default=0, min=0, max=1000000, tooltip=""):
    """Integer setting shown as a spin box."""
    return dict(type="int", id=id, label=label, default=int(default), min=int(min), max=int(max), tooltip=tooltip)

def Bool(id, label, default=False, tooltip=""):
    """On/off setting shown as a check box."""
    return dict(type="bool", id=id, label=label, default=1 if default else 0, tooltip=tooltip)

def Choice(id, label, choices, default=0, tooltip=""):
    """One of several options; the tool receives the index."""
    return dict(type="choice", id=id, label=label, choices=list(choices), default=int(default), tooltip=tooltip)

def Text(id, label, default="", tooltip=""):
    """Free text, e.g. a hex key or a polynomial."""
    return dict(type="text", id=id, label=label, default=str(default), tooltip=tooltip)

def Pattern(id, label="Pattern", default="", tooltip=""):
    """Bit pattern: binary ("0111 1110", x = don't care) or hex ("0x7E"); filled from the selected bits.
    The tool receives the text; bitdigger.parse_pattern(text) gives (value, care) lists of 0/1."""
    return dict(type="pattern", id=id, label=label, default=str(default), tooltip=tooltip)

def SaveFile(id, label="File", filter="All files (*)", default="", tooltip=""):
    """Path of a file to write, with a Browse button."""
    return dict(type="savefile", id=id, label=label, filter=str(filter), default=str(default), tooltip=tooltip)

def Field(id, label="Field", tooltip=""):
    """One of the document's fields; the tool receives the index into ctx.fields."""
    return dict(type="field", id=id, label=label, tooltip=tooltip)

def tool(id, name, category="Python", description="", params=()):
    """Decorator: registers fn(bits, params, ctx) as a tool.

    bits   NumPy uint8 array of 0/1 values (the input range)
    params dict of setting values by id
    ctx    .start .end .frame_bits .shift .fields .packet_lengths .progress(fraction) .cancelled()
           packet_lengths: when the rows are packets, the length in bits of each row (a list), else None
    Return a 0/1 array (new document), a str (report), a tuple (bits, report), or None.
    A 2-D array (frames x bits) opens with one frame per row. A dict sets more:
    dict(bits=..., frame_bits=N, report="...", name="...", packet_lengths=[bits of each row])
    (every key optional; packet_lengths marks the rows as packets padded to frame_bits).
    """
    def register(fn):
        _tools.append(dict(id=id, name=name, category=category, description=description,
                           params=list(params), run=fn))
        return fn
    return register

def _console_run(code, ns):
    out = io.StringIO()
    saved = sys.stdout, sys.stderr
    sys.stdout = sys.stderr = out
    try:
        # Like the interactive prompt: expression statements print their value ("single" mode);
        # pasted blocks with several statements run as a script.
        try:
            compiled = compile(code, "<console>", "single")
        except SyntaxError:
            compiled = compile(code, "<console>", "exec")
        exec(compiled, ns)
    except SystemExit:
        print("exit() is not available in the console")
    except BaseException:
        traceback.print_exc()
    finally:
        sys.stdout, sys.stderr = saved
    return out.getvalue()

def _exec_file(source, path, ns):
    out = io.StringIO()
    saved = sys.stdout, sys.stderr
    sys.stdout = sys.stderr = out
    try:
        ns["__file__"] = path
        exec(compile(source, path, "exec"), ns)
    except SystemExit:
        pass
    except BaseException:
        traceback.print_exc()
    finally:
        sys.stdout, sys.stderr = saved
    return out.getvalue()

def _load_script(path):
    before = len(_tools)
    ns = {"__file__": path, "__name__": "__bitdigger_script__"}
    with open(path, encoding="utf-8") as f:
        exec(compile(f.read(), path, "exec"), ns)
    for d in _tools[before:]:
        d["file"] = path
    return _tools[before:]
)PY";

/// Context object passed to Python tools.
struct ToolContext {
    std::uint64_t start = 0;
    std::uint64_t end = 0;
    std::uint64_t frameBits = 0;
    std::uint64_t shift = 0;
    py::list fields;
    py::object packetLengths = py::none(); ///< list of bits per row, or None
    JobControl* control = nullptr;
};

class PythonTool : public ITool {
public:
    PythonTool(py::dict def) : m_def(std::move(def)) {
        m_info.id = py::str(m_def["id"]);
        m_info.name = py::str(m_def["name"]);
        m_info.category = py::str(m_def["category"]);
        m_info.description = py::str(m_def["description"]);
        if (m_def.contains("file")) { // where the tool comes from, to find it again (e.g. to remove it)
            m_info.description += (m_info.description.empty() ? "" : "\n\n") + std::string("Python script: ") +
                                  std::string(py::str(m_def["file"]));
        }
        for (const py::handle& h : py::list(m_def["params"])) {
            const py::dict p = py::reinterpret_borrow<py::dict>(h);
            ParamDef d;
            d.id = py::str(p["id"]);
            d.label = py::str(p["label"]);
            d.tooltip = p.contains("tooltip") ? std::string(py::str(p["tooltip"])) : std::string();
            const std::string type = py::str(p["type"]);
            if (type == "int") {
                d.type = ParamDef::Type::Integer;
                d.defaultValue = p["default"].cast<std::int64_t>();
                d.min = p["min"].cast<std::int64_t>();
                d.max = p["max"].cast<std::int64_t>();
            } else if (type == "bool") {
                d.type = ParamDef::Type::Boolean;
                d.defaultValue = p["default"].cast<std::int64_t>();
            } else if (type == "choice") {
                d.type = ParamDef::Type::Choice;
                d.choices = p["choices"].cast<std::vector<std::string>>();
                d.defaultValue = p["default"].cast<std::int64_t>();
            } else if (type == "text") {
                d.type = ParamDef::Type::Text;
                d.defaultText = py::str(p["default"]);
            } else if (type == "pattern") {
                d.type = ParamDef::Type::Pattern;
                d.defaultText = py::str(p["default"]);
            } else if (type == "savefile") {
                d.type = ParamDef::Type::SaveFile;
                d.defaultText = py::str(p["default"]);
                d.choices = {py::str(p["filter"])};
            } else if (type == "field") {
                d.type = ParamDef::Type::Field;
            } else {
                throw std::runtime_error("Unknown setting type \"" + type + "\"");
            }
            m_params.push_back(std::move(d));
        }
    }

    ~PythonTool() override {
        py::gil_scoped_acquire gil;
        py::object release = std::move(m_def); // drop the Python objects while holding the GIL
    }

    ToolInfo info() const override { return m_info; }
    std::vector<ParamDef> params() const override { return m_params; }

    std::string validate(const ParamValues&, const ToolInput& input) const override {
        if (input.end - input.begin > PythonEngine::kMaxToolBits) {
            return "Python tools take at most 2^31 bits (256 MiB); select a smaller range.";
        }
        return {};
    }

    void run(const ToolInput& in, const ParamValues& values, ToolOutput& out, JobControl& control) const override {
        py::gil_scoped_acquire gil;
        tInTool = true;
        struct Reset {
            ~Reset() { tInTool = false; }
        } reset;
        try {
            Data data{std::shared_ptr<const BitSource>(&in.source, [](const BitSource*) {})};
            py::array_t<std::uint8_t> bits = data.bits(in.begin, static_cast<std::int64_t>(in.end - in.begin));

            py::dict params;
            for (const ParamDef& p : m_params) {
                switch (p.type) {
                case ParamDef::Type::Text:
                case ParamDef::Type::SaveFile:
                case ParamDef::Type::Pattern:
                    params[py::str(p.id)] = values.text(p.id);
                    break;
                case ParamDef::Type::Boolean:
                    params[py::str(p.id)] = values.flag(p.id);
                    break;
                default:
                    params[py::str(p.id)] = values.integer(p.id);
                }
            }
            auto ctx = std::make_shared<ToolContext>();
            ctx->start = in.begin;
            ctx->end = in.end;
            ctx->frameBits = in.frames.rowBits;
            ctx->shift = in.frames.shift;
            for (const FieldRef& f : in.fields) {
                ctx->fields.append(py::dict(py::arg("name") = f.name, py::arg("offset") = f.offset,
                                            py::arg("length") = f.length));
            }
            if (in.rowLengths) {
                py::list l;
                for (std::uint64_t v : *in.rowLengths) l.append(v);
                ctx->packetLengths = l;
            }
            ctx->control = &control;

            const py::object result = m_def["run"](bits, params, py::cast(ctx));
            control.advance(in.end - in.begin);

            py::object outBits = py::none();
            if (py::isinstance<py::str>(result)) {
                out.report = py::str(result);
            } else if (py::isinstance<py::dict>(result)) {
                const py::dict d = py::reinterpret_borrow<py::dict>(result);
                if (d.contains("bits")) outBits = d["bits"];
                if (d.contains("report") && !d["report"].is_none()) out.report = py::str(d["report"]);
                if (d.contains("name") && !d["name"].is_none()) out.outputName = py::str(d["name"]);
                if (d.contains("packet_lengths") && !d["packet_lengths"].is_none()) {
                    for (const py::handle v : d["packet_lengths"]) {
                        const auto len = v.cast<std::int64_t>();
                        if (len < 0) throw std::runtime_error("packet_lengths must not be negative");
                        out.rowLengths.push_back(static_cast<std::uint64_t>(len));
                    }
                }
                if (d.contains("frame_bits") && !d["frame_bits"].is_none()) {
                    const auto fb = d["frame_bits"].cast<std::int64_t>();
                    if (fb < 0) throw std::runtime_error("frame_bits must be positive");
                    out.rowBits = static_cast<std::uint64_t>(fb);
                }
            } else if (py::isinstance<py::tuple>(result)) {
                const py::tuple t = py::reinterpret_borrow<py::tuple>(result);
                if (t.size() > 0) {
                    outBits = t[0];
                }
                if (t.size() > 1 && !t[1].is_none()) {
                    out.report = py::str(t[1]);
                }
            } else {
                outBits = result;
            }
            if (!outBits.is_none()) {
                const py::object asArray = py::module_::import("numpy").attr("asarray")(outBits);
                // A 2-D array: one frame per row.
                if (asArray.attr("ndim").cast<int>() == 2 && out.rowBits == 0) {
                    out.rowBits = asArray.attr("shape").cast<py::tuple>()[1].cast<std::uint64_t>();
                }
                const auto arr = py::array_t<std::uint8_t, py::array::c_style | py::array::forcecast>(asArray.attr("__ne__")(0));
                const std::uint8_t* p = arr.data();
                const auto n = arr.size();
                py::gil_scoped_release release;
                for (py::ssize_t i = 0; i < n; ++i) {
                    out.bits.writeBit(p[i] != 0);
                }
            }
        } catch (py::error_already_set& e) {
            throw std::runtime_error(std::string("Python error in ") + m_info.name + ":\n" + e.what());
        }
    }

private:
    py::dict m_def;
    ToolInfo m_info;
    std::vector<ParamDef> m_params;
};

py::dict& consoleNamespace() {
    static py::dict* ns = nullptr;
    if (!ns) {
        ns = new py::dict(); // intentionally never destroyed (the interpreter is not finalized)
    }
    return *ns;
}

} // namespace

PYBIND11_EMBEDDED_MODULE(bitdigger, m) {
    m.doc() = "BitDigger scripting interface";

    py::class_<Data>(m, "Data", "Bits of a document (as displayed: bit order / inversion applied)")
        .def_property_readonly("name", [](const Data& d) { return d.source->displayName(); })
        .def_property_readonly("bit_size", [](const Data& d) { return d.source->bitSize(); })
        .def("__len__", [](const Data& d) { return d.source->bitSize(); })
        .def("bits", &Data::bits, py::arg("start") = 0, py::arg("count") = -1,
             "NumPy uint8 array of 0/1 values for `count` bits from `start` (-1 = to the end)")
        .def("packed", &Data::packed, py::arg("start") = 0, py::arg("count") = -1,
             "NumPy uint8 array of `count` bytes taken from bit position `start` (MSB first)")
        .def("read", &Data::read, py::arg("pos"), py::arg("n"), "Integer value of n <= 64 bits at pos")
        .def("__repr__", [](const Data& d) {
            return "<bitdigger.Data '" + d.source->displayName() + "', " + std::to_string(d.source->bitSize()) + " bits>";
        });

    py::class_<ToolContext, std::shared_ptr<ToolContext>>(m, "ToolContext")
        .def_readonly("start", &ToolContext::start)
        .def_readonly("end", &ToolContext::end)
        .def_readonly("frame_bits", &ToolContext::frameBits)
        .def_readonly("shift", &ToolContext::shift)
        .def_readonly("fields", &ToolContext::fields)
        .def_readonly("packet_lengths", &ToolContext::packetLengths)
        .def("cancelled", [](const ToolContext& c) { return c.control && c.control->cancelled(); })
        .def("progress", [](ToolContext& c, double fraction) {
            if (c.control) {
                const auto target = static_cast<std::uint64_t>(std::clamp(fraction, 0.0, 1.0) * static_cast<double>(c.end - c.start));
                const std::uint64_t done = c.control->done();
                if (target > done) {
                    c.control->advance(target - done);
                }
            }
        });

    auto& engine = engineImpl();
    m.def("data", [&engine]() {
        std::shared_ptr<const BitSource> src;
        requireHost([&] {
            if (!engine.host().currentData || !(src = engine.host().currentData())) {
                throw std::runtime_error("No document is open");
            }
        });
        return Data{src};
    }, "The current document's data");
    m.def("selection", [&engine]() {
        std::pair<BitPos, BitPos> s;
        requireHost([&] { s = engine.host().selection(); });
        return s;
    }, "(start, end) of the selection in bits");
    m.def("cursor", [&engine]() {
        BitPos c = 0;
        requireHost([&] { c = engine.host().cursor(); });
        return c;
    });
    m.def("frame_bits", [&engine]() {
        RowGeometry g;
        requireHost([&] { g = engine.host().frames(); });
        return g.rowBits;
    }, "Current frame (row) width in bits");
    m.def("shift", [&engine]() {
        RowGeometry g;
        requireHost([&] { g = engine.host().frames(); });
        return g.shift;
    });
    m.def("fields", [&engine]() {
        py::list list;
        requireHost([&] {
            for (const FieldRef& f : engine.host().fields()) {
                list.append(py::dict(py::arg("name") = f.name, py::arg("offset") = f.offset, py::arg("length") = f.length));
            }
        });
        return list;
    });
    m.def("packet_lengths", [&engine]() -> py::object {
        std::vector<std::uint64_t> l;
        requireHost([&] { if (engine.host().packetLengths) l = engine.host().packetLengths(); });
        if (l.empty()) return py::none();
        py::list out;
        for (std::uint64_t v : l) out.append(v);
        return out;
    }, "Length in bits of each row when the rows are packets (a list), else None");
    m.def("open_bits", [&engine](const py::object& bits, const std::string& name, bool packed, std::int64_t bitCount,
                                 std::int64_t frameBits, const py::object& packetLengths) {
        requireHost([] {});
        std::uint64_t fb = frameBits > 0 ? static_cast<std::uint64_t>(frameBits) : 0;
        if (fb == 0 && !packed) { // a 2-D 0/1 array: one frame per row
            const py::object a = py::module_::import("numpy").attr("asarray")(bits);
            if (a.attr("ndim").cast<int>() == 2) fb = a.attr("shape").cast<py::tuple>()[1].cast<std::uint64_t>();
        }
        auto src = sourceFrom(bits, packed, bitCount, name);
        std::vector<std::uint64_t> lengths;
        if (!packetLengths.is_none()) {
            for (const py::handle v : packetLengths) {
                const auto len = v.cast<std::int64_t>();
                if (len < 0) throw py::value_error("packet_lengths must not be negative");
                lengths.push_back(static_cast<std::uint64_t>(len));
            }
        }
        engine.host().openData(src, name, fb, std::move(lengths));
        return Data{src};
    }, py::arg("bits"), py::arg("name") = "Python output", py::arg("packed") = false, py::arg("bit_count") = -1,
       py::arg("frame_bits") = 0, py::arg("packet_lengths") = py::none(),
       "Opens bits as a new document: a 0/1 array (2-D: one frame per row), or bytes with packed=True. "
       "frame_bits sets the frame (row) width of the new document; packet_lengths (bits of each row) marks the "
       "rows as packets padded to that width.");
    m.def("set_frame_bits", [&engine](std::int64_t bits, std::int64_t shift) {
        if (bits <= 0 || shift < 0) throw py::value_error("frame_bits must be > 0 and shift >= 0");
        requireHost([&] { engine.host().setFrames(static_cast<std::uint64_t>(bits), static_cast<std::uint64_t>(shift)); });
    }, py::arg("frame_bits"), py::arg("shift") = 0, "Sets the frame (row) width and shift of the current document");
    m.def("parse_pattern", [](const std::string& text) -> py::object {
        std::vector<std::uint8_t> value, care;
        if (!parseToolPattern(text, value, care)) {
            return py::none();
        }
        return py::make_tuple(value, care);
    }, py::arg("text"), "Parses a Pattern setting: returns (value, care) lists of 0/1, or None when invalid.");
    m.def("select", [&engine](std::uint64_t start, std::uint64_t length) {
        requireHost([&] { engine.host().select(start, length); });
    }, py::arg("start"), py::arg("length"));
    m.def("goto", [&engine](std::uint64_t pos) {
        requireHost([&] { engine.host().select(pos, 1); });
    }, py::arg("pos"));

    py::exec(kPrelude, m.attr("__dict__"));
}

PythonEngine& pythonEngineImpl() {
    return engineImpl();
}

bool PythonEngineImpl::initialize(std::string* error) {
    if (m_tried) {
        if (error) {
            *error = m_error;
        }
        return m_available;
    }
    m_tried = true;
    try {
        py::initialize_interpreter(false); // do not install Python's Ctrl+C handler
        {
            py::module_ bd = py::module_::import("bitdigger");
            py::dict& ns = consoleNamespace();
            ns["bd"] = bd;
            ns["__name__"] = "__console__";
            try {
                ns["np"] = py::module_::import("numpy");
            } catch (py::error_already_set& e) {
                m_error = std::string("NumPy is not installed; bits() and Python tools need it (") + e.what() + ")";
            }
        }
        m_savedThread = PyEval_SaveThread(); // let worker threads take the GIL
        m_available = true;
    } catch (const std::exception& e) {
        m_error = e.what();
    }
    if (error) {
        *error = m_error;
    }
    return m_available;
}

std::string PythonEngineImpl::version() const {
    if (!m_available) {
        return {};
    }
    py::gil_scoped_acquire gil;
    return py::str(py::module_::import("sys").attr("version"));
}

std::string PythonEngineImpl::execute(const std::string& code) {
    if (!m_available) {
        return "Python is not available: " + m_error + "\n";
    }
    py::gil_scoped_acquire gil;
    try {
        return py::str(py::module_::import("bitdigger").attr("_console_run")(code, consoleNamespace()));
    } catch (const std::exception& e) {
        return std::string(e.what()) + "\n";
    }
}

std::string PythonEngineImpl::runFile(const std::string& path) {
    if (!m_available) {
        return "Python is not available: " + m_error + "\n";
    }
    py::gil_scoped_acquire gil;
    try {
        py::module_ bd = py::module_::import("bitdigger");
        py::object source = py::module_::import("io").attr("open")(path, "r", py::arg("encoding") = "utf-8").attr("read")();
        return py::str(bd.attr("_exec_file")(source, path, consoleNamespace()));
    } catch (const std::exception& e) {
        return std::string(e.what()) + "\n";
    }
}

std::vector<std::string> PythonEngineImpl::loadToolScripts(const std::vector<std::string>& folders, ToolSink& sink) {
    std::vector<std::string> messages;
    if (!m_available) {
        return messages;
    }
    py::gil_scoped_acquire gil;
    py::module_ bd = py::module_::import("bitdigger");
    namespace fs = std::filesystem;
    for (const std::string& folder : folders) {
        std::error_code ec;
        if (!fs::is_directory(pathFromUtf8(folder), ec)) {
            continue;
        }
        std::vector<fs::path> files;
        for (const auto& entry : fs::directory_iterator(pathFromUtf8(folder), ec)) {
            if (entry.path().extension() == ".py") {
                files.push_back(entry.path());
            }
        }
        std::sort(files.begin(), files.end());
        for (const fs::path& file : files) {
            const std::string name = utf8FromPath(file.filename());
            try {
                const py::list defs = bd.attr("_load_script")(utf8FromPath(file));
                for (const py::handle& h : defs) {
                    sink.add(std::make_unique<PythonTool>(py::reinterpret_borrow<py::dict>(h)));
                }
                messages.push_back(name + ": " + std::to_string(defs.size()) + " Python tool(s) loaded");
            } catch (const std::exception& e) {
                messages.push_back(name + ": error: " + e.what());
            }
        }
    }
    return messages;
}

} // namespace bd
