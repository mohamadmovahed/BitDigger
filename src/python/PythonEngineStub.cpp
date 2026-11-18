// SPDX-License-Identifier: GPL-3.0-or-later
// Used when BitDigger is built without Python (BITDIGGER_WITH_PYTHON=OFF or Python/pybind11 not found).
#include "python/PythonEngine.h"

namespace bd {

namespace {
constexpr const char* kNotBuilt = "this BitDigger was built without Python support";
}

PythonEngine& PythonEngine::instance() {
    static PythonEngine engine;
    return engine;
}

bool PythonEngine::isBuiltIn() {
    return false;
}

bool PythonEngine::initialize(std::string* error) {
    if (error) {
        *error = kNotBuilt;
    }
    return false;
}

std::string PythonEngine::version() const {
    return {};
}

void PythonEngine::setHost(Host host) {
    m_host = std::move(host);
}

std::string PythonEngine::execute(const std::string&) {
    return std::string("Python is not available: ") + kNotBuilt + "\n";
}

std::string PythonEngine::runFile(const std::string& path) {
    return execute(path);
}

std::vector<std::string> PythonEngine::loadToolScripts(const std::vector<std::string>&, ToolSink&) {
    return {};
}

} // namespace bd
