# Voice plugin: G.711 A-law / µ-law decode and encode, audio to WAV file.
add_library(bitdigger_voice_plugin MODULE VoicePlugin.cpp)
target_link_libraries(bitdigger_voice_plugin PRIVATE bitdigger_plugin_api)
set_target_properties(bitdigger_voice_plugin PROPERTIES
    PREFIX ""
    OUTPUT_NAME "bitdigger_voice"
    CXX_VISIBILITY_PRESET hidden
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/src/app/plugins"
    LIBRARY_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/src/app/plugins"
    LIBRARY_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/src/app/plugins")
install(TARGETS bitdigger_voice_plugin LIBRARY DESTINATION bin/plugins)
