// SPDX-License-Identifier: GPL-3.0-or-later
// Loads the Python module (bitdigger_python.dll / .so) at runtime, so BitDigger starts and works without
// Python installed; scripting is then reported as not available.
#include "python/PythonEngine.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace bd {

namespace {

/// Stand-in when the module cannot be used: reports why on every call.
class UnavailableEngine final : public PythonEngine {
public:
    explicit UnavailableEngine(std::string reason) : m_reason(std::move(reason)) {}
    bool initialize(std::string* error) override {
        if (error) {
            *error = m_reason;
        }
        return false;
    }
    bool isAvailable() const override { return false; }
    std::string version() const override { return {}; }
    void setHost(Host host) override { m_host = std::move(host); }
    const Host& host() const override { return m_host; }
    std::string execute(const std::string&) override { return "Python is not available: " + m_reason + "\n"; }
    std::string runFile(const std::string& path) override { return execute(path); }
    std::vector<std::string> loadToolScripts(const std::vector<std::string>&, ToolSink&) override { return {}; }

private:
    std::string m_reason;
    Host m_host;
};

std::string& moduleDirectory() {
    static std::string dir;
    return dir;
}

PythonEngine* loadModule(std::string& reason) {
#ifndef BITDIGGER_HAS_PYTHON
    reason = "this BitDigger was built without Python support";
    return nullptr;
#else
    using CreateFn = PythonEngine* (*)(int);
    std::string path = moduleDirectory().empty() ? std::string() : moduleDirectory() + "/";
    path += BITDIGGER_PYTHON_MODULE_FILE;
    CreateFn create = nullptr;
#ifdef _WIN32
    const int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    std::wstring wide(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wide.data(), n);
    HMODULE module = LoadLibraryW(wide.c_str());
    if (!module) {
        const DWORD code = GetLastError();
        reason = code == ERROR_MOD_NOT_FOUND
                     ? "Python " BITDIGGER_PYTHON_VERSION " (64-bit) is not installed or not on the PATH"
                     : "cannot load " + path + " (error " + std::to_string(code) + ")";
        return nullptr;
    }
    create = reinterpret_cast<CreateFn>(GetProcAddress(module, "bitdigger_create_python_engine"));
#else
    // RTLD_GLOBAL: Python extension modules such as NumPy expect the interpreter's symbols to be global.
    void* module = dlopen(path.c_str(), RTLD_NOW | RTLD_GLOBAL);
    if (!module) {
        const char* error = dlerror();
        reason = std::string("cannot load the Python module: ") + (error ? error : path);
        return nullptr;
    }
    create = reinterpret_cast<CreateFn>(dlsym(module, "bitdigger_create_python_engine"));
#endif
    if (!create) {
        reason = path + " is not a BitDigger Python module";
        return nullptr;
    }
    PythonEngine* engine = create(PythonEngine::kModuleVersion);
    if (!engine) {
        reason = path + " belongs to a different BitDigger version";
    }
    return engine; // the module stays loaded for the lifetime of the process
#endif
}

} // namespace

void PythonEngine::setModuleDirectory(const std::string& utf8Path) {
    moduleDirectory() = utf8Path;
}

bool PythonEngine::isBuiltIn() {
#ifdef BITDIGGER_HAS_PYTHON
    return true;
#else
    return false;
#endif
}

PythonEngine& PythonEngine::instance() {
    static PythonEngine* engine = [] {
        std::string reason;
        if (PythonEngine* loaded = loadModule(reason)) {
            return loaded;
        }
        static UnavailableEngine unavailable(reason);
        return static_cast<PythonEngine*>(&unavailable);
    }();
    return *engine;
}

} // namespace bd
