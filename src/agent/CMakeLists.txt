# AI agent access: the agent tools and the Model Context Protocol (MCP) server. No widgets, so the stdio bridge
# (bitdigger-mcp) can use it without a window.
find_package(Qt6 REQUIRED COMPONENTS Core Gui Network)
add_library(bitdigger_agent STATIC
    AgentTools.h AgentTools.cpp
    McpServer.h McpServer.cpp
    AgentServer.h AgentServer.cpp
    McpHttpServer.h McpHttpServer.cpp
    ChatAgent.h ChatAgent.cpp
    Knowledge.h Knowledge.cpp
    Benchmark.h Benchmark.cpp
)
target_include_directories(bitdigger_agent PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bitdigger_agent PUBLIC bitdigger_core bitdigger_coding bitdigger_plugin_api Qt6::Core Qt6::Gui Qt6::Network) # Gui: QImage for render_view (no window needed)
target_compile_definitions(bitdigger_agent PRIVATE BITDIGGER_VERSION="${PROJECT_VERSION}")
