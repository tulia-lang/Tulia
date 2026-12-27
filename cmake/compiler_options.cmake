include_guard(GLOBAL)

include(CheckCXXCompilerFlag)
include(CheckCXXSourceCompiles)
include(CheckIPOSupported)
include(CheckLinkerFlag)

# Options are chosen by asking the compiler what it accepts, not by its name or version: GCC and
# Clang each find bugs the other misses, and both gain flags with every release. Code does the same
# with tulia/support/compiler.h.

option(TULIA_USE_FAST_LINKER "Prefer mold or lld over the default linker when available" ON)
option(TULIA_ENABLE_LTO "Link-time optimization in Release builds" ON)
option(
    TULIA_ENABLE_COVERAGE
    "Build with Clang source-based code coverage (-fprofile-instr-generate -fcoverage-mapping)"
    OFF
)
set(TULIA_SANITIZERS
    "all"
    CACHE STRING
    "Sanitizers of Debug builds: all, address (much faster to build), or none"
)

if(TULIA_ENABLE_LTO)
    check_ipo_supported(RESULT _tulia_lto_supported OUTPUT _tulia_lto_msg)
    if(_tulia_lto_supported)
        # Not ..._RELEASE ON: that would win over the targets that turn it off
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
        foreach(config IN ITEMS DEBUG RELWITHDEBINFO MINSIZEREL)
            set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_${config} OFF)
        endforeach()
    else()
        message(WARNING "LTO is not supported: ${_tulia_lto_msg}")
    endif()
endif()

set(_tulia_fast_linker_flag "")
if(TULIA_USE_FAST_LINKER)
    check_linker_flag(CXX "-fuse-ld=mold" _tulia_has_mold)
    if(_tulia_has_mold)
        set(_tulia_fast_linker_flag "-fuse-ld=mold")
    else()
        check_linker_flag(CXX "-fuse-ld=lld" _tulia_has_lld)
        if(_tulia_has_lld)
            set(_tulia_fast_linker_flag "-fuse-ld=lld")
        endif()
    endif()
    if(_tulia_fast_linker_flag)
        message(STATUS "Using fast linker flag: ${_tulia_fast_linker_flag}")
    endif()
endif()

# tulia_supported_flags(<out-var> <flag>...)
#
# Keeps the flags that the C++ compiler accepts.
function(tulia_supported_flags out_var)
    set(supported "")
    foreach(flag IN LISTS ARGN)
        string(MAKE_C_IDENTIFIER "TULIA_HAS${flag}" cache_var)
        check_cxx_compiler_flag("${flag}" ${cache_var})
        if(${cache_var})
            list(APPEND supported "${flag}")
        endif()
    endforeach()
    set(${out_var} "${supported}" PARENT_SCOPE)
endfunction()

# tulia_supported_sanitizers(<out-var> <name>...)
#
# Keeps the sanitizers that compile and link together with the ones before them, as a
# comma-separated list. Linking matters: the compiler may know a sanitizer whose library is not
# installed.
function(tulia_supported_sanitizers out_var)
    set(supported "")
    foreach(name IN LISTS ARGN)
        string(JOIN "," candidate ${supported} ${name})
        string(MAKE_C_IDENTIFIER "TULIA_HAS_SANITIZER_${name}" cache_var)
        set(CMAKE_REQUIRED_FLAGS "-Werror -fsanitize=${candidate}")
        check_cxx_source_compiles("int main() { return 0; }" ${cache_var})
        if(${cache_var})
            set(supported "${candidate}")
        endif()
    endforeach()
    set(${out_var} "${supported}" PARENT_SCOPE)
endfunction()

tulia_supported_flags(
    _tulia_warnings
    # Both compilers
    -Wall
    -Wextra
    -Wpedantic
    -Wformat=2
    -Wshadow
    -Wcast-align
    -Wcast-qual
    -Wextra-semi
    -Wimplicit-fallthrough
    -Wnon-virtual-dtor
    -Woverloaded-virtual
    -Wunused
    -Wvla
    # GCC
    -Wduplicated-branches
    -Wduplicated-cond
    -Wlogical-op
    # Clang
    -Wdocumentation
    -Wcomma
    -Wheader-hygiene
    -Wloop-analysis
    -Wunreachable-code-aggressive
    -Wassign-enum
    -Wthread-safety
)

# For configurations that look for bugs (Debug, RelWithDebInfo). Not pointer-compare and
# pointer-subtract: Clang reports correct code inside libstdc++, such as std::vector::back().
if(TULIA_SANITIZERS STREQUAL "all")
    tulia_supported_sanitizers(
        TULIA_ACTIVE_SANITIZERS
        address
        undefined
        float-divide-by-zero
        # Clang only
        implicit-integer-conversion
        local-bounds
        nullability
    )
elseif(TULIA_SANITIZERS STREQUAL "address")
    tulia_supported_sanitizers(TULIA_ACTIVE_SANITIZERS address)
elseif(NOT TULIA_SANITIZERS STREQUAL "none")
    message(FATAL_ERROR "TULIA_SANITIZERS is all, address or none")
endif()
set(_tulia_sanitize_extra_flags "")
if(TULIA_ACTIVE_SANITIZERS)
    tulia_supported_flags(
        _tulia_sanitize_extra_flags
        # UBSan otherwise prints a message and continues, and the test passes
        -fno-sanitize-recover=all
        -fsanitize-address-use-after-scope
        "-fsanitize-ignorelist=${CMAKE_CURRENT_LIST_DIR}/sanitizer_ignorelist.txt"
    )
endif()
tulia_supported_flags(
    _tulia_checked_flags
    # An uninitialized variable holds garbage every time, not zero by luck
    -ftrivial-auto-var-init=pattern
    -fstack-protector-strong
)
list(APPEND _tulia_checked_flags ${_tulia_sanitize_extra_flags})

# Release: fails at run time on overflows whose bounds the compiler knows. ASan does this better, so
# the configurations above don't use it.
tulia_supported_flags(_tulia_release_flags -fstack-protector-strong)

set(_tulia_is_checked "$<CONFIG:Debug,RelWithDebInfo>")
set(TULIA_SANITIZE_FLAG "")
if(TULIA_ACTIVE_SANITIZERS)
    set(TULIA_SANITIZE_FLAG "-fsanitize=${TULIA_ACTIVE_SANITIZERS}")
    message(STATUS "Sanitizers in checked builds: ${TULIA_ACTIVE_SANITIZERS}")
elseif(NOT TULIA_SANITIZERS STREQUAL "none")
    message(WARNING "No sanitizer works with this compiler; Debug finds fewer bugs")
endif()

# What all code is compiled with, also where the sanitizers are chosen apart
add_library(tulia_base_options INTERFACE)
target_compile_features(tulia_base_options INTERFACE cxx_std_23)
target_compile_options(tulia_base_options INTERFACE -fno-exceptions -Werror ${_tulia_warnings})

add_library(tulia_compiler_options INTERFACE)
target_link_libraries(tulia_compiler_options INTERFACE tulia_base_options)

target_compile_options(
    tulia_compiler_options
    INTERFACE
        "$<${_tulia_is_checked}:${TULIA_SANITIZE_FLAG};${_tulia_checked_flags}>"
        "$<$<CONFIG:Release>:${_tulia_release_flags}>"
        "$<$<CONFIG:Debug>:-Og>"
)

# The compiler tells the fuzzers which of its code an input reaches
if(TULIA_ENABLE_FUZZING)
    set(CMAKE_REQUIRED_FLAGS "-fsanitize=fuzzer")
    check_cxx_source_compiles(
        "#include <cstddef>
        extern \"C\" int LLVMFuzzerTestOneInput(const unsigned char*, std::size_t);
        int LLVMFuzzerTestOneInput(const unsigned char*, std::size_t) { return 0; }"
        TULIA_HAS_FUZZER
    )
    unset(CMAKE_REQUIRED_FLAGS)
    if(NOT TULIA_HAS_FUZZER)
        message(FATAL_ERROR "TULIA_ENABLE_FUZZING needs Clang's libFuzzer")
    endif()
    target_compile_options(tulia_compiler_options INTERFACE -fsanitize=fuzzer-no-link)
    target_link_options(tulia_compiler_options INTERFACE -fsanitize=fuzzer-no-link)
endif()

# Clang source-based code coverage for manual reach audits (not a percentage gate).
if(TULIA_ENABLE_COVERAGE)
    set(CMAKE_REQUIRED_FLAGS "-fprofile-instr-generate -fcoverage-mapping")
    check_cxx_source_compiles("int main() { return 0; }" TULIA_HAS_COVERAGE)
    unset(CMAKE_REQUIRED_FLAGS)
    if(NOT TULIA_HAS_COVERAGE)
        message(
            FATAL_ERROR
            "TULIA_ENABLE_COVERAGE needs Clang (-fprofile-instr-generate -fcoverage-mapping)"
        )
    endif()
    target_compile_options(
        tulia_compiler_options
        INTERFACE -fprofile-instr-generate -fcoverage-mapping
    )
    target_link_options(
        tulia_compiler_options
        INTERFACE -fprofile-instr-generate -fcoverage-mapping
    )
endif()

# _GLIBCXX_ASSERTIONS checks indexes and empty containers in libstdc++. Unlike _GLIBCXX_DEBUG it
# keeps the layout of types, so prebuilt LLVM and Catch2 fit.
target_compile_definitions(
    tulia_compiler_options
    INTERFACE "$<${_tulia_is_checked}:_GLIBCXX_ASSERTIONS>"
)
target_compile_options(
    tulia_compiler_options
    INTERFACE "$<$<CONFIG:Release>:-U_FORTIFY_SOURCE;-D_FORTIFY_SOURCE=3>"
)

target_link_options(
    tulia_compiler_options
    INTERFACE "$<${_tulia_is_checked}:${TULIA_SANITIZE_FLAG}>" ${_tulia_fast_linker_flag}
)
