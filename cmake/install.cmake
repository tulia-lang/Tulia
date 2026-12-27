include_guard(GLOBAL)

# What `cmake --install <build folder> --prefix <folder>` copies. tulia finds the rest from where it
# is itself, so the folder can be moved:
#
#   bin/tulia
#   lib/tulia/std/          the standard library, as source
#   lib/tulia/libtulia_*.a  what programs are linked with

# libLLVM is found where it was when tulia was built.
set_target_properties(tulia PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)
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
