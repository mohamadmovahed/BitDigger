# Decoders plugin: Gray code, 8b/10b, 64b/66b, CAN, ASN.1 BER, AIS, Mode S / ADS-B.
add_library(bitdigger_decoders_plugin MODULE DecodersPlugin.cpp)
target_link_libraries(bitdigger_decoders_plugin PRIVATE bitdigger_plugin_api bitdigger_coding)
set_target_properties(bitdigger_decoders_plugin PROPERTIES
    PREFIX ""
    OUTPUT_NAME "bitdigger_decoders"
    CXX_VISIBILITY_PRESET hidden
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/src/app/plugins"
    LIBRARY_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/src/app/plugins"
    LIBRARY_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/src/app/plugins")
install(TARGETS bitdigger_decoders_plugin LIBRARY DESTINATION bin/plugins)
