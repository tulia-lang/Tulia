# Checks of programs that nobody wrote. With TULIA_ENABLE_FUZZING (Clang only) they are
# fuzzers; the ordinary suite makes the same checks on the stored inputs and on a few random ones.

add_library(
    tulia_fuzz_targets
    STATIC
    generator.cpp
    generator_statements.cpp
    mistakes.cpp
    references.cpp
    specifiers.cpp
    targets.cpp
)
target_link_libraries(
    tulia_fuzz_targets
    PUBLIC tulia_driver tulia_support
    PRIVATE tulia_compiler_options
)
target_include_directories(tulia_fuzz_targets PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(
    tulia_fuzz_targets
    PRIVATE
        TULIA_FUZZ_COMPILER="$<TARGET_FILE:tulia>"
        TULIA_SOURCE_STD_DIR="${PROJECT_SOURCE_DIR}/std"
)
add_dependencies(tulia_fuzz_targets tulia)

if(TULIA_ENABLE_FUZZING)
    foreach(name IN ITEMS fuzz_programs fuzz_references fuzz_rejected fuzz_frontend)
        add_executable(${name} ${name}.cpp)
        target_link_libraries(${name} PRIVATE tulia_fuzz_targets tulia_compiler_options)
        target_link_options(${name} PRIVATE -fsanitize=fuzzer)
    endforeach()
endif()

add_executable(tulia_fuzz_replay replay.cpp)
target_link_libraries(
    tulia_fuzz_replay
    PRIVATE tulia_fuzz_targets tulia_compiler_options tulia_sanitizer_options
)
if(TULIA_ENABLE_TESTING)
    # Sharded so long fuzz runs start first (via COST) and fit well under the 600 s per-test timeout
    # even in debug-gcc.
    foreach(idx RANGE 0 5)
        add_test(
            NAME fuzz.references.${idx}
            COMMAND tulia_fuzz_replay references --seed=${idx} --random=1
        )
        set_tests_properties(
            fuzz.references.${idx}
            PROPERTIES TIMEOUT 600 COST 120 LABELS random
        )
    endforeach()

    foreach(idx RANGE 0 3)
        add_test(
            NAME fuzz.frontend.${idx}
            COMMAND
                tulia_fuzz_replay frontend --random=200 --shard=${idx}/4
                ${CMAKE_CURRENT_SOURCE_DIR}/corpus/frontend ${PROJECT_SOURCE_DIR}/tests/lang
        )
        set_tests_properties(
            fuzz.frontend.${idx}
            PROPERTIES TIMEOUT 600 COST 100 LABELS random
        )
    endforeach()

    foreach(idx RANGE 0 3)
        math(EXPR seed "${idx} * 25")
        add_test(
            NAME fuzz.rejected.${idx}
            COMMAND tulia_fuzz_replay rejected --seed=${seed} --random=25
        )
        set_tests_properties(
            fuzz.rejected.${idx}
            PROPERTIES TIMEOUT 600 COST 80 LABELS random
        )
    endforeach()

    foreach(idx RANGE 0 3)
        math(EXPR seed "${idx} * 6")
        add_test(
            NAME fuzz.programs.${idx}
            COMMAND tulia_fuzz_replay programs --seed=${seed} --random=6
        )
        set_tests_properties(
            fuzz.programs.${idx}
            PROPERTIES TIMEOUT 600 COST 60 LABELS random
        )
    endforeach()

    add_test(
        NAME fuzz.shard_parity
        COMMAND
            python3 ${CMAKE_CURRENT_SOURCE_DIR}/test_shards.py $<TARGET_FILE:tulia_fuzz_replay>
            ${CMAKE_CURRENT_SOURCE_DIR}/corpus/frontend ${PROJECT_SOURCE_DIR}/tests/lang
    )
    set_tests_properties(fuzz.shard_parity PROPERTIES TIMEOUT 60)

    add_test(
        NAME fuzz.programs_coverage
        COMMAND tulia_fuzz_replay programs --generate-only --random=150 --unused
    )
    set_tests_properties(fuzz.programs_coverage PROPERTIES TIMEOUT 60 LABELS random)

    add_test(
        NAME fuzz.rejected_coverage
        COMMAND tulia_fuzz_replay rejected --generate-only --random=500 --unused
    )
    set_tests_properties(fuzz.rejected_coverage PROPERTIES TIMEOUT 60 LABELS random)
endif()

# A fuzz target is built again when the part of std that it tests changes.
file(GLOB_RECURSE TULIA_STD_SOURCES CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/std/*.tul")

# tulia_add_network_fuzz_target(<name> <source_tul> <corpus_dir>)
#
# Compiles a `.tul` parser fuzz target with `--fuzz-entry=fuzz_target` into an object file and
# links both a libFuzzer binary (when TULIA_ENABLE_FUZZING is ON) and a deterministic CTest replay
# binary (when TULIA_ENABLE_TESTING is ON and `tulia_rt_asan` is available).
function(tulia_add_network_fuzz_target name source_tul corpus_dir)
    if(NOT TARGET tulia_rt_asan)
        return()
    endif()
    set(obj_file "${CMAKE_CURRENT_BINARY_DIR}/net_fuzz_${name}.o")
    add_custom_command(
        OUTPUT "${obj_file}"
        COMMAND
            $<TARGET_FILE:tulia> build --alone --emit=obj --asan -O1 --fuzz-entry=fuzz_target
            --std-path "${PROJECT_SOURCE_DIR}/std" "${source_tul}" -o "${obj_file}"
        DEPENDS tulia "${source_tul}" ${TULIA_STD_SOURCES}
        COMMENT "Building .tul fuzz target ${name}"
        VERBATIM
    )
    if(TULIA_ENABLE_FUZZING)
        add_executable(fuzz_net_${name} "${obj_file}")
        set_target_properties(fuzz_net_${name} PROPERTIES LINKER_LANGUAGE CXX)
        target_link_libraries(fuzz_net_${name} PRIVATE tulia_rt_asan pthread dl m)
        target_link_options(fuzz_net_${name} PRIVATE -fsanitize=fuzzer,address)
    endif()
    if(TULIA_ENABLE_TESTING)
        add_executable(replay_net_${name} network/replay_main.cpp "${obj_file}")
        target_link_libraries(
            replay_net_${name}
            PRIVATE tulia_rt_asan tulia_compiler_options pthread dl m
        )
        target_link_options(replay_net_${name} PRIVATE -fsanitize=address)
        add_test(NAME fuzz.net.${name} COMMAND replay_net_${name} "${corpus_dir}")
        set_tests_properties(fuzz.net.${name} PROPERTIES TIMEOUT 120)
    endif()
endfunction()

tulia_add_network_fuzz_target(
    socket_addr
    "${CMAKE_CURRENT_SOURCE_DIR}/network/socket_addr.tul"
    "${CMAKE_CURRENT_SOURCE_DIR}/corpus/network/socket_addr"
)

tulia_add_network_fuzz_target(
    crypto_ecdsa_verify
    "${CMAKE_CURRENT_SOURCE_DIR}/network/crypto_ecdsa_verify.tul"
    "${CMAKE_CURRENT_SOURCE_DIR}/corpus/network/crypto_ecdsa_verify"
)
