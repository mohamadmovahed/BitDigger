# AI agent access: the agent tools and the Model Context Protocol (MCP) server. Qt Core and Network only, so the
# stdio bridge (bitdigger-mcp) can use it without the GUI.
find_package(Qt6 REQUIRED COMPONENTS Core Network)
add_library(bitdigger_agent STATIC
    AgentTools.h AgentTools.cpp
    McpServer.h McpServer.cpp
    AgentServer.h AgentServer.cpp
    McpHttpServer.h McpHttpServer.cpp
    ChatAgent.h ChatAgent.cpp
)
target_include_directories(bitdigger_agent PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bitdigger_agent PUBLIC bitdigger_core bitdigger_plugin_api Qt6::Core Qt6::Network)
target_compile_definitions(bitdigger_agent PRIVATE BITDIGGER_VERSION="${PROJECT_VERSION}")
