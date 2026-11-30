# bitdigger-mcp: the stdio MCP server AI clients start; it forwards tool calls to the running BitDigger.
qt_add_executable(bitdigger_mcp main.cpp Headless.h Headless.cpp ${CMAKE_SOURCE_DIR}/src/gui/ToolRegistry.cpp)
target_include_directories(bitdigger_mcp PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(bitdigger_mcp PRIVATE bitdigger_agent bitdigger_tools)
target_compile_definitions(bitdigger_mcp PRIVATE BITDIGGER_VERSION="${PROJECT_VERSION}")
# Next to BitDigger, where the AI Agents panel tells the user to find it.
set_target_properties(bitdigger_mcp PROPERTIES OUTPUT_NAME bitdigger-mcp
                      RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/src/app
                      RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_BINARY_DIR}/src/app
                      RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/src/app)
install(TARGETS bitdigger_mcp RUNTIME DESTINATION bin)
