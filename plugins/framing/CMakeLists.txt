# Framing plugin: sync word search, frame period finder, HDLC decoder.
add_library(bitdigger_framing_plugin MODULE FramingPlugin.cpp)
target_link_libraries(bitdigger_framing_plugin PRIVATE bitdigger_plugin_api bitdigger_coding)
set_target_properties(bitdigger_framing_plugin PROPERTIES
    PREFIX ""
    OUTPUT_NAME "bitdigger_framing"
    CXX_VISIBILITY_PRESET hidden
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/src/app/plugins"
    LIBRARY_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/src/app/plugins"
    LIBRARY_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/src/app/plugins")
install(TARGETS bitdigger_framing_plugin LIBRARY DESTINATION bin/plugins)
