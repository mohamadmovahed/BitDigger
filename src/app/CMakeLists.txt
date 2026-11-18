qt_add_executable(bitdigger WIN32 main.cpp)
target_link_libraries(bitdigger PRIVATE bitdigger_gui)
target_compile_definitions(bitdigger PRIVATE BITDIGGER_VERSION="${PROJECT_VERSION}")
set_target_properties(bitdigger PROPERTIES OUTPUT_NAME BitDigger)

if(WIN32)
    # Icon and version information of BitDigger.exe
    set(BITDIGGER_ICO "${CMAKE_SOURCE_DIR}/assets/bitdigger.ico")
    file(TO_CMAKE_PATH "${BITDIGGER_ICO}" BITDIGGER_ICO)
    configure_file(bitdigger.rc.in ${CMAKE_CURRENT_BINARY_DIR}/bitdigger.rc @ONLY)
    target_sources(bitdigger PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/bitdigger.rc)
endif()

install(TARGETS bitdigger RUNTIME DESTINATION bin)

if(WIN32)
    # Bundle the Qt runtime into the install tree (used by CPack).
    qt_generate_deploy_app_script(
        TARGET bitdigger
        OUTPUT_SCRIPT deploy_script
        NO_UNSUPPORTED_PLATFORM_ERROR)
    install(SCRIPT ${deploy_script})
    # And the Microsoft C++ runtime, so BitDigger runs on PCs without the Visual C++ redistributable.
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION bin)
    set(CMAKE_INSTALL_UCRT_LIBRARIES TRUE)
    include(InstallRequiredSystemLibraries)
elseif(UNIX AND NOT APPLE)
    install(FILES bitdigger.desktop DESTINATION share/applications)
    install(FILES ${CMAKE_SOURCE_DIR}/assets/bitdigger.png DESTINATION share/icons/hicolor/256x256/apps)
endif()
