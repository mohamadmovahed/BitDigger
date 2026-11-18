# Embedded Python scripting (optional). Without Python a stub keeps the same interface.
if(BITDIGGER_WITH_PYTHON)
    add_library(bitdigger_python STATIC PythonEngine.h PythonEngine.cpp)
    target_link_libraries(bitdigger_python PUBLIC bitdigger_plugin_api PRIVATE pybind11::embed)
    target_compile_definitions(bitdigger_python PUBLIC BITDIGGER_HAS_PYTHON=1)
    if(WIN32)
        set(_pydll "python${Python3_VERSION_MAJOR}${Python3_VERSION_MINOR}.dll")
        target_compile_definitions(bitdigger_python PRIVATE
            BITDIGGER_PYTHON_DLL=L"${_pydll}"
            BITDIGGER_PYTHON_VERSION="${Python3_VERSION_MAJOR}.${Python3_VERSION_MINOR}")
        if(MSVC)
            # Start without Python installed; the engine checks for the DLL before using it.
            target_link_options(bitdigger_python INTERFACE "/DELAYLOAD:${_pydll}")
            target_link_libraries(bitdigger_python INTERFACE delayimp)
        endif()
    endif()
else()
    add_library(bitdigger_python STATIC PythonEngine.h PythonEngineStub.cpp)
    target_link_libraries(bitdigger_python PUBLIC bitdigger_plugin_api)
endif()

# Example and user tool scripts are copied next to the executable.
add_custom_target(bitdigger_scripts ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/scripts ${CMAKE_BINARY_DIR}/src/app/scripts
    COMMENT "Copying Python tool scripts")
install(DIRECTORY ${CMAKE_SOURCE_DIR}/scripts/ DESTINATION bin/scripts FILES_MATCHING PATTERN "*.py")
