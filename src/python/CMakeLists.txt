# Embedded Python scripting (optional).
#
# The interpreter is in a separate module, bitdigger_python.{dll,so}, next to the executable. BitDigger loads it
# at runtime (bitdigger_python = the loader), so the application starts without Python installed.
if(BITDIGGER_WITH_PYTHON)
    add_library(bitdigger_python_impl STATIC PythonEngine.h PythonEngineImpl.cpp)
    target_link_libraries(bitdigger_python_impl PUBLIC bitdigger_plugin_api pybind11::embed)

    add_library(bitdigger_python_module MODULE PythonModule.cpp)
    target_link_libraries(bitdigger_python_module PRIVATE bitdigger_python_impl)
    set_target_properties(bitdigger_python_module PROPERTIES
        PREFIX ""
        OUTPUT_NAME "bitdigger_python"
        CXX_VISIBILITY_PRESET hidden
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/src/app"
        LIBRARY_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/src/app"
        LIBRARY_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/src/app")
    install(TARGETS bitdigger_python_module LIBRARY DESTINATION bin)
endif()

add_library(bitdigger_python STATIC PythonEngine.h PythonEngineLoader.cpp)
target_link_libraries(bitdigger_python PUBLIC bitdigger_plugin_api ${CMAKE_DL_LIBS})
if(BITDIGGER_WITH_PYTHON)
    target_compile_definitions(bitdigger_python PRIVATE
        BITDIGGER_HAS_PYTHON=1
        BITDIGGER_PYTHON_MODULE_FILE="bitdigger_python${CMAKE_SHARED_MODULE_SUFFIX}"
        BITDIGGER_PYTHON_VERSION="${Python3_VERSION_MAJOR}.${Python3_VERSION_MINOR}")
    add_dependencies(bitdigger_python bitdigger_python_module)
endif()

# Example and user tool scripts are copied next to the executable.
add_custom_target(bitdigger_scripts ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/scripts ${CMAKE_BINARY_DIR}/src/app/scripts
    COMMENT "Copying Python tool scripts")
install(DIRECTORY ${CMAKE_SOURCE_DIR}/scripts/ DESTINATION bin/scripts FILES_MATCHING PATTERN "*.py")
