# Channel coding plugin: descrambler, polynomial finder, convolutional encoder, Viterbi decoder.
add_library(bitdigger_coding_plugin MODULE CodingPlugin.cpp EccTools.cpp AnalysisTools.cpp)
target_link_libraries(bitdigger_coding_plugin PRIVATE bitdigger_plugin_api bitdigger_coding)
set_target_properties(bitdigger_coding_plugin PROPERTIES
    PREFIX ""
    OUTPUT_NAME "bitdigger_coding"
    CXX_VISIBILITY_PRESET hidden
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/src/app/plugins"
    LIBRARY_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/src/app/plugins"
    LIBRARY_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/src/app/plugins")
install(TARGETS bitdigger_coding_plugin LIBRARY DESTINATION bin/plugins)
