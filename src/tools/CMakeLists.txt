# Plugin API (header-only on top of the core) and the tools built into BitDigger.
add_library(bitdigger_plugin_api INTERFACE)
target_include_directories(bitdigger_plugin_api INTERFACE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(bitdigger_plugin_api INTERFACE bitdigger_core)

add_library(bitdigger_tools STATIC BuiltinTools.h BuiltinTools.cpp)
target_link_libraries(bitdigger_tools PUBLIC bitdigger_plugin_api)
