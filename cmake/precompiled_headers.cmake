include_guard(GLOBAL)

# Headers that never change are parsed once per group of targets with the same flags. Sources must
# not rely on it: with -DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON each one has to compile on its own.

# tulia_add_pch(<name> <header> [<library>...])
#
# Declares a precompiled header; the libraries provide include directories.
function(tulia_add_pch name header)
    add_library(${name} OBJECT ${PROJECT_SOURCE_DIR}/lib/pch/empty.cpp)
    target_link_libraries(${name} PRIVATE tulia_compiler_options ${ARGN})
    target_precompile_headers(${name} PRIVATE ${header})
endfunction()

tulia_add_pch(tulia_pch_std "${PROJECT_SOURCE_DIR}/lib/pch/std.hpp")
tulia_add_pch(tulia_pch_llvm "${PROJECT_SOURCE_DIR}/lib/pch/llvm.hpp" tulia_llvm)
if(TULIA_ENABLE_TESTING)
    tulia_add_pch(tulia_pch_tests "${PROJECT_SOURCE_DIR}/tests/support/pch.hpp" Catch2::Catch2)
    # LLVM defines macros, and GCC only accepts a header built with the same ones
    tulia_add_pch(
        tulia_pch_tests_llvm
        "${PROJECT_SOURCE_DIR}/tests/support/pch.hpp"
        Catch2::Catch2
        tulia_llvm
    )
endif()

# tulia_use_pch(<pch> <target>...)
function(tulia_use_pch pch)
    if(CMAKE_DISABLE_PRECOMPILE_HEADERS)
        return()
    endif()
    foreach(target IN LISTS ARGN)
        target_precompile_headers(${target} REUSE_FROM ${pch})
    endforeach()
endfunction()
