// SPDX-License-Identifier: GPL-3.0-or-later
#include "python/PythonEngine.h"

#include <catch2/catch_test_macros.hpp>

using namespace bd;

TEST_CASE("The application loads the Python module at runtime", "[python]") {
    PythonEngine::setModuleDirectory(BITDIGGER_MODULE_DIR);
    CHECK(PythonEngine::isBuiltIn());
    auto& engine = PythonEngine::instance();
    std::string error;
    const bool ok = engine.initialize(&error);
    INFO(error);
    REQUIRE(ok);
    CHECK(engine.isAvailable());
    CHECK(engine.execute("6 * 7") == "42\n");
    CHECK(engine.execute("import numpy; numpy.ones(3).sum()").find("3") != std::string::npos);
}
