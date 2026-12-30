# Install step: copies the shared libraries that tulia needs beside its runtime archives.
#
# cmake/install.cmake sets:
#   TULIA_BUNDLE_EXECUTABLE  the built tulia, whose dependencies are followed
#   TULIA_BUNDLE_PATCHELF    patchelf
#
# glibc belongs to the system, and libstdc++ and libgcc_s to the C++ compiler that links programs.
# An older copy of these in the archive could break newer libraries of the system.

file(
    GET_RUNTIME_DEPENDENCIES
    EXECUTABLES "${TULIA_BUNDLE_EXECUTABLE}"
    RESOLVED_DEPENDENCIES_VAR _tulia_libraries
    UNRESOLVED_DEPENDENCIES_VAR _tulia_missing
    PRE_EXCLUDE_REGEXES
        "^ld-linux"
        "^linux-vdso"
        "^lib(c|m|dl|rt|pthread|resolv)\\.so"
        "^libstdc\\+\\+\\.so"
        "^libgcc_s\\.so"
)
if(_tulia_missing)
    message(FATAL_ERROR "libraries of tulia not found: ${_tulia_missing}")
endif()

set(_tulia_library_dir "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/lib/tulia")
foreach(_tulia_library IN LISTS _tulia_libraries)
    file(
        INSTALL "${_tulia_library}"
        DESTINATION "${CMAKE_INSTALL_PREFIX}/lib/tulia"
        TYPE
        SHARED_LIBRARY
        FOLLOW_SYMLINK_CHAIN
    )
    # The search path of tulia does not hold for what its libraries load, so each gets its own.
    file(REAL_PATH "${_tulia_library}" _tulia_real)
    get_filename_component(_tulia_name "${_tulia_real}" NAME)
    execute_process(
        COMMAND
            "${TULIA_BUNDLE_PATCHELF}" --set-rpath "\$ORIGIN" "${_tulia_library_dir}/${_tulia_name}"
        COMMAND_ERROR_IS_FATAL ANY
    )
endforeach()
