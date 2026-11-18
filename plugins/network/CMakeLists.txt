# Network plugin: IPv4 packet search and PCAP writer.
add_library(bitdigger_network_plugin MODULE NetworkPlugin.cpp)
target_link_libraries(bitdigger_network_plugin PRIVATE bitdigger_plugin_api)
set_target_properties(bitdigger_network_plugin PROPERTIES
    PREFIX ""
    OUTPUT_NAME "bitdigger_network"
    CXX_VISIBILITY_PRESET hidden
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/src/app/plugins"
    LIBRARY_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/src/app/plugins"
    LIBRARY_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/src/app/plugins")
install(TARGETS bitdigger_network_plugin LIBRARY DESTINATION bin/plugins)
