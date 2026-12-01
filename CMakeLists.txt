cmake_minimum_required(VERSION 3.21)

project(BitDigger
    VERSION 0.4.0
    DESCRIPTION "Bit-level analyzer for large binary files"
    HOMEPAGE_URL "https://github.com/mohamadmovahed/BitDigger"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(BITDIGGER_BUILD_TESTS "Build unit tests" ON)
option(BITDIGGER_WITH_PYTHON "Embed Python for scripting (needs Python 3 development files and pybind11)" ON)

if(MSVC)
    add_compile_options(/W4 /permissive- /utf-8 /Zc:__cplusplus)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets)

if(BITDIGGER_WITH_PYTHON)
    find_package(Python3 3.8 COMPONENTS Interpreter Development.Embed)
    if(Python3_FOUND)
        find_package(pybind11 CONFIG)
    endif()
    if(NOT Python3_FOUND OR NOT pybind11_FOUND)
        message(WARNING "Python 3 development files or pybind11 not found: building without Python scripting")
        set(BITDIGGER_WITH_PYTHON OFF)
    else()
        message(STATUS "Python scripting: Python ${Python3_VERSION}, pybind11 ${pybind11_VERSION}")
    endif()
endif()
qt_standard_project_setup()

set(CMAKE_POSITION_INDEPENDENT_CODE ON) # core is also linked into plugin modules

add_subdirectory(src/core)
add_subdirectory(src/tools)
add_subdirectory(src/coding)
add_subdirectory(src/python)
add_subdirectory(src/agent)
add_subdirectory(src/mcp_bridge)
add_subdirectory(src/gui)
add_subdirectory(src/app)
add_subdirectory(plugins/example)
add_subdirectory(plugins/coding)
add_subdirectory(plugins/network)
add_subdirectory(plugins/framing)
add_subdirectory(plugins/protocols)
add_subdirectory(plugins/voice)
add_subdirectory(plugins/decoders)

if(BITDIGGER_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# ---- Packaging ---------------------------------------------------------------
# Windows: BitDigger-<version>-win64.exe (installer with Start menu shortcut and uninstaller) and a portable ZIP.
# Linux: tar.gz.
set(CPACK_PACKAGE_NAME "BitDigger")
set(CPACK_PACKAGE_VENDOR "BitDigger project")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Bit-level analyzer for large binary files")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "BitDigger")
set(CPACK_PACKAGE_EXECUTABLES "BitDigger;BitDigger")
if(WIN32)
    set(CPACK_GENERATOR "NSIS;ZIP")
    set(CPACK_PACKAGE_FILE_NAME "BitDigger-${PROJECT_VERSION}-win64")
    file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/assets/bitdigger.ico" _ico)
    string(REPLACE "\\" "\\\\" _ico "${_ico}")
    set(CPACK_NSIS_MUI_ICON "${_ico}")
    set(CPACK_NSIS_MUI_UNIICON "${_ico}")
    set(CPACK_NSIS_INSTALLED_ICON_NAME "bin\\\\BitDigger.exe")
    set(CPACK_NSIS_DISPLAY_NAME "BitDigger ${PROJECT_VERSION}")
    set(CPACK_NSIS_PACKAGE_NAME "BitDigger")
    set(CPACK_NSIS_URL_INFO_ABOUT "https://github.com/mohamadmovahed/BitDigger")
    set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
    set(CPACK_NSIS_MODIFY_PATH OFF)
    set(CPACK_NSIS_CREATE_ICONS_EXTRA
        "CreateShortCut '$DESKTOP\\\\BitDigger.lnk' '$INSTDIR\\\\bin\\\\BitDigger.exe'")
    set(CPACK_NSIS_DELETE_ICONS_EXTRA "Delete '$DESKTOP\\\\BitDigger.lnk'")
else()
    set(CPACK_GENERATOR "TGZ")
endif()
include(CPack)
