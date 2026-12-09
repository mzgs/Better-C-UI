find_package(Threads REQUIRED)

set(CUI_VTERM_LIBVTERM_SOURCES
    libvterm/src/encoding.c
    libvterm/src/keyboard.c
    libvterm/src/mouse.c
    libvterm/src/parser.c
    libvterm/src/pen.c
    libvterm/src/screen.c
    libvterm/src/state.c
    libvterm/src/unicode.c
    libvterm/src/vterm.c)

add_library(cui_vterm STATIC
    cui_vterm.c
    cui_vterm_pty.c
    ${CUI_VTERM_LIBVTERM_SOURCES})
add_library(cui::vterm ALIAS cui_vterm)
set_target_properties(cui_vterm PROPERTIES
    EXPORT_NAME vterm
    POSITION_INDEPENDENT_CODE ON)

target_include_directories(cui_vterm PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/libvterm/include")

target_link_libraries(cui_vterm
    PUBLIC cui::cui
    PRIVATE Threads::Threads)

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
    set_source_files_properties(${CUI_VTERM_LIBVTERM_SOURCES} PROPERTIES COMPILE_OPTIONS "/W0")
else()
    target_compile_options(cui_vterm PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -ffunction-sections -fdata-sections)
    set_source_files_properties(${CUI_VTERM_LIBVTERM_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")
endif()

include(GNUInstallDirs)
install(TARGETS cui_vterm EXPORT cuiVTermTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(EXPORT cuiVTermTargets NAMESPACE cui:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/cui)
configure_file(${PROJECT_SOURCE_DIR}/cmake/cui-vterm.pc.in ${PROJECT_BINARY_DIR}/cui-vterm.pc @ONLY)
install(FILES ${PROJECT_BINARY_DIR}/cui-vterm.pc DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
