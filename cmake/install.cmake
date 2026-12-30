include_guard(GLOBAL)

# What `cmake --install <build folder> --prefix <folder>` copies. tulia finds the rest from where it
# is itself, so the folder can be moved:
#
#   bin/tulia
#   lib/tulia/std/          the standard library, as source
#   lib/tulia/libtulia_*.a  what programs are linked with
#   lib/tulia/lib*.so.*     libLLVM and what it needs, with TULIA_BUNDLE_LIBRARIES (release archives)

option(
    TULIA_BUNDLE_LIBRARIES
    "Install the shared libraries that tulia needs with it (needs patchelf)"
    OFF
)

if(TULIA_BUNDLE_LIBRARIES)
    find_program(TULIA_PATCHELF NAMES patchelf REQUIRED)
    set_target_properties(
        tulia
        PROPERTIES BUILD_WITH_INSTALL_RPATH FALSE INSTALL_RPATH "\$ORIGIN/../lib/tulia"
    )
elseif(NOT TULIA_STATIC_LLVM)
    # libLLVM is found where it was when tulia was built.
    set_target_properties(tulia PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)
endif()

install(TARGETS tulia RUNTIME DESTINATION bin COMPONENT tulia)

install(TARGETS tulia_rt tulia_bigint ARCHIVE DESTINATION lib/tulia COMPONENT tulia)
foreach(runtime IN ITEMS tulia_rt_asan tulia_rt_tsan)
    if(TARGET ${runtime})
        install(TARGETS ${runtime} ARCHIVE DESTINATION lib/tulia COMPONENT tulia OPTIONAL)
    endif()
endforeach()

install(
    DIRECTORY "${PROJECT_SOURCE_DIR}/std"
    DESTINATION lib/tulia
    COMPONENT tulia
    FILES_MATCHING
    PATTERN "*.tul"
    PATTERN "*_test.tul" EXCLUDE
)

if(TULIA_BUNDLE_LIBRARIES)
    install(
        CODE
            "
            set(TULIA_BUNDLE_EXECUTABLE \"$<TARGET_FILE:tulia>\")
            set(TULIA_BUNDLE_PATCHELF \"${TULIA_PATCHELF}\")
            "
        COMPONENT tulia
    )
    install(SCRIPT "${PROJECT_SOURCE_DIR}/cmake/bundle_libraries.cmake" COMPONENT tulia)
endif()

install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" DESTINATION share/doc/tulia COMPONENT tulia)
