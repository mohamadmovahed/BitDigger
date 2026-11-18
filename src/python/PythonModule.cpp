// SPDX-License-Identifier: GPL-3.0-or-later
// Entry point of the Python module loaded by PythonEngine::instance().
#include "python/PythonEngine.h"

BD_PLUGIN_EXPORT bd::PythonEngine* bitdigger_create_python_engine(int version) {
    return version == bd::PythonEngine::kModuleVersion ? &bd::pythonEngineImpl() : nullptr;
}
