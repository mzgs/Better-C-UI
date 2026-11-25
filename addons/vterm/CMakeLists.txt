list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")
find_package(VTerm REQUIRED)
find_package(Threads REQUIRED)

add_library(cui_vterm STATIC
    cui_vterm.c
    cui_vterm_pty.c)
add_library(cui::vterm ALIAS cui_vterm)
set_target_properties(cui_vterm PROPERTIES
    EXPORT_NAME vterm
    POSITION_INDEPENDENT_CODE ON)

target_link_libraries(cui_vterm
    PUBLIC cui::cui
    PRIVATE VTerm::VTerm Threads::Threads)

set(CUI_VTERM_PC_LIBS "")
if(UNIX AND NOT APPLE)
    include(CheckLibraryExists)
    check_library_exists(util forkpty "" CUI_VTERM_HAS_LIBUTIL)
    if(CUI_VTERM_HAS_LIBUTIL)
        target_link_libraries(cui_vterm PRIVATE util)
        set(CUI_VTERM_PC_LIBS "-lutil")
    endif()
endif()

target_compile_definitions(cui_vterm PRIVATE
    $<$<BOOL:${CUI_WITH_APP}>:CUI_VTERM_WITH_APP>
    $<$<BOOL:${CUI_TEXT_SHAPING}>:CUI_TEXT_SHAPING>)

if(MSVC)
    target_compile_options(cui_vterm PRIVATE /W4 /wd4100 /wd4244 /wd4267 /wd4996 /utf-8 /Gy /Gw)
    target_compile_definitions(cui_vterm PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(cui_vterm PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -ffunction-sections -fdata-sections)
endif()

include(GNUInstallDirs)
install(TARGETS cui_vterm EXPORT cuiVTermTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(EXPORT cuiVTermTargets NAMESPACE cui:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/cui)
configure_file(${PROJECT_SOURCE_DIR}/cmake/cui-vterm.pc.in ${PROJECT_BINARY_DIR}/cui-vterm.pc @ONLY)
install(FILES ${PROJECT_BINARY_DIR}/cui-vterm.pc DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
