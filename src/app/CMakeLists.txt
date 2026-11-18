qt_add_executable(bitdigger WIN32 main.cpp)
target_link_libraries(bitdigger PRIVATE bitdigger_gui)
target_compile_definitions(bitdigger PRIVATE BITDIGGER_VERSION="${PROJECT_VERSION}")
set_target_properties(bitdigger PROPERTIES OUTPUT_NAME BitDigger)

install(TARGETS bitdigger RUNTIME DESTINATION bin)

# Bundle the Qt runtime into the install tree on Windows (used by CPack).
if(WIN32)
    qt_generate_deploy_app_script(
        TARGET bitdigger
        OUTPUT_SCRIPT deploy_script
        NO_UNSUPPORTED_PLATFORM_ERROR)
    install(SCRIPT ${deploy_script})
endif()
