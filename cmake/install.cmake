include_guard(GLOBAL)

# What `cmake --install <build folder> --prefix <folder>` copies. tulia finds the rest from where it
# is itself, so the folder can be moved:
#
#   bin/tulia
#   lib/tulia/std/          the standard library, as source
#   lib/tulia/libtulia_*.a  what programs are linked with
#   lib/tulia/libLLVM.so.*  when TULIA_BUNDLE_LLVM is ON (relocatable release archives)

option(
    TULIA_BUNDLE_LLVM
    "Copy the linked shared libLLVM next to the runtime and use $ORIGIN RPATH"
    OFF
)

if(TULIA_BUNDLE_LLVM AND NOT TULIA_STATIC_LLVM)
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

if(TULIA_BUNDLE_LLVM AND NOT TULIA_STATIC_LLVM AND TARGET LLVM)
    get_target_property(_tulia_llvm_so LLVM IMPORTED_LOCATION)
    if(NOT _tulia_llvm_so)
        get_target_property(_tulia_llvm_so LLVM IMPORTED_LOCATION_RELEASE)
    endif()
    if(NOT _tulia_llvm_so)
        get_target_property(_tulia_llvm_so LLVM IMPORTED_LOCATION_RELWITHDEBINFO)
    endif()
    if(_tulia_llvm_so AND EXISTS "${_tulia_llvm_so}")
        install(
            CODE
                "
                get_filename_component(_real \"${_tulia_llvm_so}\" REALPATH)
                get_filename_component(_soname \"${_tulia_llvm_so}\" NAME)
                file(INSTALL DESTINATION \"\${CMAKE_INSTALL_PREFIX}/lib/tulia\" TYPE FILE FILES \"\${_real}\")
                get_filename_component(_real_name \"\${_real}\" NAME)
                if(NOT _real_name STREQUAL _soname)
                    file(CREATE_LINK \"\${_real_name}\" \"\${CMAKE_INSTALL_PREFIX}/lib/tulia/\${_soname}\" SYMBOLIC)
                endif()
                "
            COMPONENT tulia
        )
    endif()
endif()

install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" DESTINATION share/doc/tulia COMPONENT tulia)
