find_package(Catch2 3 QUIET)
if(NOT Catch2_FOUND)
    include(FetchContent)
    FetchContent_Declare(Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG v3.7.1
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(Catch2)
    list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
endif()
include(Catch)

add_executable(core_tests
    test_bitsource.cpp
    test_filesource.cpp
    test_format.cpp
    test_layout.cpp
    test_scroll.cpp
    test_offsets.cpp
    test_bcd.cpp
    test_inspector.cpp
    test_search.cpp
    test_frames.cpp test_columnstats.cpp test_ecc.cpp test_packets.cpp test_analysis.cpp test_template.cpp
    test_tools.cpp
    test_coding.cpp
    test_dvbs2.cpp
)
target_link_libraries(core_tests PRIVATE bitdigger_core bitdigger_tools bitdigger_coding Catch2::Catch2WithMain)
catch_discover_tests(core_tests)

find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(gui_tests test_bitview.cpp)
target_link_libraries(gui_tests PRIVATE bitdigger_gui bitdigger_coding Qt6::Test Catch2::Catch2)
target_compile_definitions(gui_tests PRIVATE BITDIGGER_TEST_PLUGIN_DIR="$<TARGET_FILE_DIR:bitdigger_example_plugin>")
add_dependencies(gui_tests bitdigger_example_plugin bitdigger_voice_plugin bitdigger_decoders_plugin)
catch_discover_tests(gui_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

if(BITDIGGER_WITH_PYTHON)
    add_executable(python_tests test_python.cpp)
    target_link_libraries(python_tests PRIVATE bitdigger_python_impl Catch2::Catch2WithMain)
    target_compile_definitions(python_tests PRIVATE BITDIGGER_SCRIPTS_DIR="${CMAKE_SOURCE_DIR}/scripts")
    catch_discover_tests(python_tests DISCOVERY_MODE PRE_TEST)

    # Loads the real module from the build tree, as the application does.
    add_executable(python_module_tests test_python_module.cpp)
    target_link_libraries(python_module_tests PRIVATE bitdigger_python Catch2::Catch2WithMain)
    target_compile_definitions(python_module_tests PRIVATE BITDIGGER_MODULE_DIR="${CMAKE_BINARY_DIR}/src/app")
    catch_discover_tests(python_module_tests DISCOVERY_MODE PRE_TEST)
endif()

# AI agent access: tools, MCP protocol and the bitdigger-mcp bridge against a running server.
add_executable(agent_tests test_agent.cpp)
target_link_libraries(agent_tests PRIVATE bitdigger_agent bitdigger_tools Catch2::Catch2)
target_compile_definitions(agent_tests PRIVATE BITDIGGER_MCP_BRIDGE="$<TARGET_FILE:bitdigger_mcp>")
add_dependencies(agent_tests bitdigger_mcp)
catch_discover_tests(agent_tests)
