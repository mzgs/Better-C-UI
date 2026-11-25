# Find libvterm (https://www.leonerd.org.uk/code/libvterm/).
# If the parent project already defined VTerm::VTerm (for example via FetchContent),
# keep it as-is.
if(TARGET VTerm::VTerm)
    set(VTerm_FOUND TRUE)
    return()
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(PC_VTERM QUIET vterm)
endif()

find_path(VTERM_INCLUDE_DIR
    NAMES vterm.h
    HINTS ${PC_VTERM_INCLUDE_DIRS}
    PATHS /opt/homebrew/include /usr/local/include)
find_library(VTERM_LIBRARY
    NAMES vterm libvterm
    HINTS ${PC_VTERM_LIBRARY_DIRS}
    PATHS /opt/homebrew/lib /usr/local/lib)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(VTerm REQUIRED_VARS VTERM_INCLUDE_DIR VTERM_LIBRARY)
mark_as_advanced(VTERM_INCLUDE_DIR VTERM_LIBRARY)

if(VTerm_FOUND AND NOT TARGET VTerm::VTerm)
    add_library(VTerm::VTerm UNKNOWN IMPORTED GLOBAL)
    set_target_properties(VTerm::VTerm PROPERTIES
        IMPORTED_LOCATION "${VTERM_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${VTERM_INCLUDE_DIR}")
endif()
