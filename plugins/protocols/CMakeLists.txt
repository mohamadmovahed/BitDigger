# Protocols plugin: MPEG-TS, CCSDS frames and packets, file carver.
add_library(bitdigger_protocols_plugin MODULE ProtocolsPlugin.cpp)
target_link_libraries(bitdigger_protocols_plugin PRIVATE bitdigger_plugin_api)
set_target_properties(bitdigger_protocols_plugin PROPERTIES
    PREFIX ""
    OUTPUT_NAME "bitdigger_protocols"
    CXX_VISIBILITY_PRESET hidden
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/src/app/plugins"
    LIBRARY_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/src/app/plugins"
    LIBRARY_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/src/app/plugins")
install(TARGETS bitdigger_protocols_plugin LIBRARY DESTINATION bin/plugins)
