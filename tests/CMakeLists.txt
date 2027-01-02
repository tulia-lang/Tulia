# Compiled once and linked into every test program
add_library(tulia_sanitizer_options OBJECT support/sanitizer_options.cpp)
target_include_directories(tulia_sanitizer_options PRIVATE ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(tulia_sanitizer_options PRIVATE tulia_compiler_options)

# Analyzes a test program together with std/core
add_library(tulia_test_core STATIC EXCLUDE_FROM_ALL support/core_module.cpp)
target_include_directories(tulia_test_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/support)
target_link_libraries(
    tulia_test_core
    PUBLIC tulia_parser tulia_sema tulia_hir tulia_diag tulia_source
    PRIVATE tulia_compiler_options
)
target_compile_definitions(tulia_test_core PRIVATE TULIA_SOURCE_STD_DIR="${PROJECT_SOURCE_DIR}/std")

# Builds made by tests keep their modules here, not in the user's cache
set(TULIA_TEST_ENVIRONMENT "TULIA_CACHE_DIR=${CMAKE_BINARY_DIR}/test-cache")

# tulia_add_test(<name> [USES_LLVM] SOURCES <file>... LIBRARIES <target>...)
function(tulia_add_test name)
    cmake_parse_arguments(PARSE_ARGV 1 arg "USES_LLVM" "" "SOURCES;LIBRARIES")
    add_executable(${name} ${arg_SOURCES})
    target_link_libraries(
        ${name}
        PRIVATE
            Catch2::Catch2WithMain
            tulia_compiler_options
            tulia_sanitizer_options
            ${arg_LIBRARIES}
    )
    # The macros that LLVM's headers need would not fit the other precompiled header. Clang lets that
    # pass, GCC does not.
    if("tulia_codegen" IN_LIST arg_LIBRARIES AND NOT arg_USES_LLVM)
        message(FATAL_ERROR "${name} links tulia_codegen, so it needs USES_LLVM")
    endif()
    if(arg_USES_LLVM)
        tulia_use_pch(tulia_pch_tests_llvm ${name})
    else()
        tulia_use_pch(tulia_pch_tests ${name})
    endif()
    # CTest knows the tags as labels. What `timing` and `random` are for is in docs/testing.md.
    catch_discover_tests(
        ${name}
        ADD_TAGS_AS_LABELS
        PROPERTIES ENVIRONMENT "${TULIA_TEST_ENVIRONMENT}"
    )
endfunction()

if(TULIA_ENABLE_TESTING)
    tulia_add_test(
        test_bigint
        SOURCES
            bigint/test_bigint_parse.cpp
            bigint/test_bigint_compare_shift.cpp
            bigint/test_bigint_add_sub.cpp
            bigint/test_bigint_mul.cpp
            bigint/test_bigint_div_pow.cpp
            bigint/test_bigint_bitwise_nt.cpp
            bigint/test_bigrat.cpp
            bigint/test_bigfloat.cpp
            bigint/test_rounding.cpp
        LIBRARIES tulia_bigint
    )
    tulia_add_test(test_source_reader SOURCES source/test_source_reader.cpp LIBRARIES tulia_source)
    tulia_add_test(test_lexer SOURCES lexer/test_lexer.cpp LIBRARIES tulia_lexer)
    target_compile_definitions(
        test_lexer
        PRIVATE
            TULIA_GRAMMAR="${PROJECT_SOURCE_DIR}/docs/Tulia.g4"
            TULIA_LEXER_GRAMMAR="${PROJECT_SOURCE_DIR}/docs/TuliaLexer.g4"
    )
    tulia_add_test(test_parser SOURCES parser/test_parser.cpp LIBRARIES tulia_parser tulia_module)
    tulia_add_test(
        test_sema_hir
        SOURCES
            sema/test_borrow.cpp
            sema/test_borrow_path.cpp
            sema/test_hir_verifier.cpp
            sema/test_names.cpp
            sema/test_sema_hir.cpp
            sema/test_work_bounds.cpp
        LIBRARIES tulia_test_core
    )
    target_include_directories(test_sema_hir PRIVATE ${PROJECT_SOURCE_DIR}/lib/sema)
    tulia_add_test(
        test_logger_and_diag
        SOURCES support/test_logger_and_diag.cpp
        LIBRARIES tulia_support tulia_diag tulia_source
    )
    tulia_add_test(test_portability SOURCES portability/test_sources.cpp)
    target_compile_definitions(
        test_portability
        PRIVATE TULIA_PROJECT_FOLDER="${PROJECT_SOURCE_DIR}"
    )
    tulia_add_test(
        test_driver
        USES_LLVM
        SOURCES
            driver/std_program.cpp
            driver/test_build_cache.cpp
            driver/test_command_line.cpp
            driver/test_driver.cpp
            driver/test_driver_build.cpp
            driver/test_repl.cpp
            driver/test_repl_recovery.cpp
            driver/test_repl_screen.cpp
            driver/test_repl_tasks.cpp
            driver/test_extreme_inputs.cpp
            driver/test_program_files.cpp
            driver/test_json.cpp
            driver/test_language.cpp
            driver/test_output.cpp
            driver/test_program_streams.cpp
            driver/test_sanitizers.cpp
            driver/test_std.cpp
            driver/test_test_command.cpp
            driver/test_trace.cpp
            driver/test_target_cpu.cpp
            driver/test_target.cpp
            driver/test_profiles.cpp
            driver/test_program_end.cpp
        LIBRARIES tulia_driver
    )
    add_dependencies(test_driver tulia)
    # The cache's settings are internal to the driver.
    target_include_directories(test_driver PRIVATE ${PROJECT_SOURCE_DIR}/lib/driver)
    tulia_add_test(
        test_resource_limits
        USES_LLVM
        SOURCES driver/test_resource_limits.cpp
        LIBRARIES tulia_driver
    )
    add_dependencies(test_resource_limits tulia_rt_fault tulia_bigint)
    target_compile_definitions(
        test_resource_limits
        PRIVATE
            TULIA_SOURCE_STD_DIR="${PROJECT_SOURCE_DIR}/std"
            TULIA_FAULT_RT_ARCHIVE="$<TARGET_FILE:tulia_rt_fault>"
            TULIA_BIGINT_ARCHIVE="$<TARGET_FILE:tulia_bigint>"
    )
    if(TARGET tulia_rt_fault_asan)
        add_dependencies(test_resource_limits tulia_rt_fault_asan)
        target_compile_definitions(
            test_resource_limits
            PRIVATE TULIA_FAULT_ASAN_RT_ARCHIVE="$<TARGET_FILE:tulia_rt_fault_asan>"
        )
    endif()
    tulia_add_test(
        test_llvm_smoke
        USES_LLVM
        SOURCES codegen/test_llvm_smoke.cpp
        LIBRARIES tulia_codegen
    )
    tulia_add_test(test_linker USES_LLVM SOURCES codegen/test_linker.cpp LIBRARIES tulia_codegen)
    tulia_add_test(
        test_runtime_functions
        USES_LLVM
        SOURCES codegen/test_runtime_functions.cpp
        LIBRARIES tulia_driver tulia_codegen
    )
    # The table of runtime functions is internal to the code generator.
    target_include_directories(test_runtime_functions PRIVATE ${PROJECT_SOURCE_DIR}/lib/codegen)
    tulia_add_test(
        test_targets
        USES_LLVM
        SOURCES
            codegen/test_clang_signatures.cpp
            codegen/test_target_programs.cpp
            codegen/test_targets.cpp
        LIBRARIES tulia_test_core tulia_codegen
    )
    # Only a test needs Clang, so a build with GCC alone works; the test then says that it is skipped.
    find_program(TULIA_CLANG NAMES clang-21 clang)
    target_compile_definitions(
        test_targets
        PRIVATE
            TULIA_LANGUAGE_TESTS="${PROJECT_SOURCE_DIR}/tests/lang"
            TULIA_INCLUDE_FOLDER="${PROJECT_SOURCE_DIR}/include"
            TULIA_SYSTEMS_PAGE="${PROJECT_SOURCE_DIR}/docs/reference/systems.md"
            TULIA_CLANG="$<$<BOOL:${TULIA_CLANG}>:${TULIA_CLANG}>"
    )
    # The table of architectures is internal to the code generator, and its twin to the runtime.
    target_include_directories(
        test_targets
        PRIVATE ${PROJECT_SOURCE_DIR}/lib/codegen ${PROJECT_SOURCE_DIR}/lib/runtime
    )
    tulia_add_test(
        test_wide_vectors
        USES_LLVM
        SOURCES codegen/test_wide_vectors.cpp
        LIBRARIES tulia_codegen
    )
    target_include_directories(test_wide_vectors PRIVATE ${PROJECT_SOURCE_DIR}/lib/codegen)
    tulia_add_test(
        test_loop_costs
        USES_LLVM
        SOURCES codegen/test_loop_costs.cpp
        LIBRARIES tulia_codegen
    )
    target_include_directories(test_loop_costs PRIVATE ${PROJECT_SOURCE_DIR}/lib/codegen)
    tulia_add_test(
        test_c_signatures
        USES_LLVM
        SOURCES codegen/test_c_signatures.cpp
        LIBRARIES tulia_codegen
    )
    target_include_directories(test_c_signatures PRIVATE ${PROJECT_SOURCE_DIR}/lib/codegen)
    tulia_add_test(
        test_codegen_e2e
        USES_LLVM
        SOURCES
            codegen/jit_support.cpp
            codegen/test_c_calls.cpp
            codegen/test_codegen_e2e.cpp
            codegen/test_codegen_values.cpp
            codegen/test_cpu_features.cpp
        LIBRARIES tulia_test_core tulia_codegen tulia_module tulia_rt
    )
    # The JIT finds the C functions of test_c_calls.cpp by their names.
    set_target_properties(test_codegen_e2e PROPERTIES ENABLE_EXPORTS ON)
    tulia_add_test(
        test_runtime
        SOURCES
            runtime/coro/test_program_settings.cpp
            runtime/test_aligned_memory.cpp
            runtime/test_trace.cpp
            runtime/test_utf8.cpp
            runtime/test_region_descriptors.cpp
            runtime/coro/test_layering.cpp
        LIBRARIES tulia_rt
    )
    set_property(
        SOURCE runtime/coro/test_layering.cpp
        PROPERTY
            COMPILE_DEFINITIONS TULIA_COROUTINE_SOURCES="${PROJECT_SOURCE_DIR}/lib/runtime/coro"
    )
    # The trace's helpers are internal to the runtime.
    target_include_directories(test_runtime PRIVATE ${PROJECT_SOURCE_DIR}/lib/runtime)
    # The same for a malloc that aligns to 8 bytes. Built and run by scripts/verify.sh only, since it
    # compiles the whole runtime again.
    add_executable(
        test_runtime_malloc8
        EXCLUDE_FROM_ALL
        runtime/test_aligned_memory.cpp
        runtime/test_region_descriptors.cpp
    )
    target_include_directories(test_runtime_malloc8 PRIVATE ${PROJECT_SOURCE_DIR}/lib/runtime)
    target_link_libraries(
        test_runtime_malloc8
        PRIVATE
            Catch2::Catch2WithMain
            tulia_compiler_options
            tulia_sanitizer_options
            tulia_rt_malloc8
    )
    add_subdirectory(runtime/race)
    # The concurrency runtime under simulated threads. Its sources are listed in
    # runtime/simulator/CMakeLists.txt; tulia_rt must not be linked here.
    add_subdirectory(runtime/simulator)
    tulia_add_test(
        test_concurrency
        SOURCES
            runtime/coro/scheduler_alone.cpp
            runtime/coro/simulated_poller.cpp
            runtime/coro/test_deadlock.cpp
            runtime/coro/test_exit_wait.cpp
            runtime/coro/test_descriptors.cpp
            runtime/coro/test_lock_order.cpp
            runtime/coro/test_mutex.cpp
            runtime/coro/test_scheduler.cpp
            runtime/coro/test_semaphore_rwlock.cpp
            runtime/coro/test_frame_memory.cpp
            runtime/coro/test_tasks.cpp
            runtime/coro/test_time.cpp
            runtime/coro/test_wait_sources.cpp
            runtime/simulator/test_planted_bugs.cpp
            runtime/simulator/test_replay.cpp
            runtime/simulator/test_simulated_sync.cpp
        LIBRARIES tulia_rt_simulated
    )
    target_include_directories(test_concurrency PRIVATE runtime/coro)
    # The benchmark programs keep compiling and give their known output on a small input: a language
    # change that breaks one fails the suite.
    add_test(
        NAME bench_bignum_runs
        COMMAND
            $<TARGET_FILE:tulia> run ${PROJECT_SOURCE_DIR}/benchmarks/kernels/tulia/bignum.tul -- 20
    )
    set_tests_properties(
        bench_bignum_runs
        PROPERTIES
            ENVIRONMENT "${TULIA_TEST_ENVIRONMENT}"
            PASS_REGULAR_EXPRESSION
                "bignum terms=20 pi_head=3\\.141592653589793238 harmonic_num_bits=13 mp_mod=383848568"
    )
    add_test(
        NAME bench_region_json_runs
        COMMAND
            $<TARGET_FILE:tulia> run ${PROJECT_SOURCE_DIR}/benchmarks/kernels/tulia/region_json.tul
            -- 300 ${CMAKE_CURRENT_BINARY_DIR}/bench_region_json.json
    )
    set_tests_properties(
        bench_region_json_runs
        PROPERTIES
            ENVIRONMENT "${TULIA_TEST_ENVIRONMENT}"
            PASS_REGULAR_EXPRESSION "region_json count=300 acc=[0-9a-f]+"
    )
    add_test(
        NAME bench_coro_runs
        COMMAND
            $<TARGET_FILE:tulia> run --deny-warnings
            ${PROJECT_SOURCE_DIR}/benchmarks/kernels/tulia/coro.tul -- 500
    )
    set_tests_properties(
        bench_coro_runs
        PROPERTIES
            ENVIRONMENT "${TULIA_TEST_ENVIRONMENT}"
            LABELS "timing"
            PASS_REGULAR_EXPRESSION
                "coro dispatched=500 tasks=500 checksum=cab45cd96239c8a2 xor=f9d17fce1b21f018"
    )
    add_test(
        NAME bench_pingpong_runs
        COMMAND
            $<TARGET_FILE:tulia> run --deny-warnings
            ${PROJECT_SOURCE_DIR}/benchmarks/kernels/tulia/pingpong.tul -- 2000
    )
    set_tests_properties(
        bench_pingpong_runs
        PROPERTIES
            ENVIRONMENT "${TULIA_TEST_ENVIRONMENT}"
            LABELS "timing"
            PASS_REGULAR_EXPRESSION "^2001000\n?$"
    )
    add_test(
        NAME bench_fan_runs
        COMMAND
            $<TARGET_FILE:tulia> run --deny-warnings
            ${PROJECT_SOURCE_DIR}/benchmarks/kernels/tulia/fan.tul -- 2000
    )
    set_tests_properties(
        bench_fan_runs
        PROPERTIES
            ENVIRONMENT "${TULIA_TEST_ENVIRONMENT}"
            LABELS "timing"
            PASS_REGULAR_EXPRESSION "^4000000\n?$"
    )
    add_test(
        NAME bench_locks_runs
        COMMAND
            $<TARGET_FILE:tulia> run --deny-warnings
            ${PROJECT_SOURCE_DIR}/benchmarks/kernels/tulia/locks.tul -- 2000
    )
    set_tests_properties(
        bench_locks_runs
        PROPERTIES
            ENVIRONMENT "${TULIA_TEST_ENVIRONMENT}"
            LABELS "timing"
            PASS_REGULAR_EXPRESSION "^2000\n?$"
    )
    add_test(
        NAME bench_idle_runs
        COMMAND
            $<TARGET_FILE:tulia> run --deny-warnings
            ${PROJECT_SOURCE_DIR}/benchmarks/kernels/tulia/idle.tul -- 500
    )
    set_tests_properties(
        bench_idle_runs
        PROPERTIES
            ENVIRONMENT "${TULIA_TEST_ENVIRONMENT}"
            LABELS "timing"
            PASS_REGULAR_EXPRESSION "^ok\n?$"
    )
    add_test(
        NAME install
        COMMAND
            ${CMAKE_COMMAND} -D BUILD_DIR=${PROJECT_BINARY_DIR} -D CONFIG=$<CONFIG> -P
            ${CMAKE_CURRENT_SOURCE_DIR}/install/check_install.cmake
    )
    find_program(TULIA_ANTLR4 NAMES antlr4 DOC "ANTLR4 tool for checking docs/Tulia.g4")
    find_program(TULIA_JAVA NAMES java DOC "Java runtime for checking docs/Tulia.g4")
    find_program(TULIA_JAVAC NAMES javac DOC "Java compiler for checking docs/Tulia.g4")
    set(TULIA_GRAMMAR_CMD
        python3
        ${PROJECT_SOURCE_DIR}/tests/grammar/check_grammar.py
        --repo
        ${PROJECT_SOURCE_DIR}
    )
    if(TULIA_ANTLR4)
        list(APPEND TULIA_GRAMMAR_CMD "--antlr4=${TULIA_ANTLR4}")
    endif()
    if(TULIA_JAVA)
        list(APPEND TULIA_GRAMMAR_CMD "--java=${TULIA_JAVA}")
    endif()
    if(TULIA_JAVAC)
        list(APPEND TULIA_GRAMMAR_CMD "--javac=${TULIA_JAVAC}")
    endif()
    add_test(NAME docs.grammar COMMAND ${TULIA_GRAMMAR_CMD} WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(docs.grammar PROPERTIES SKIP_REGULAR_EXPRESSION "^SKIP:")
    tulia_add_test(test_process SOURCES support/test_process.cpp LIBRARIES tulia_support)
    tulia_add_test(test_spelling SOURCES support/test_spelling.cpp LIBRARIES tulia_support)
    add_subdirectory(lang)
    add_subdirectory(crypto)
    target_compile_definitions(
        test_driver
        PRIVATE
            TULIA_SOURCE_STD_DIR="${PROJECT_SOURCE_DIR}/std"
            TULIA_EXECUTABLE="$<TARGET_FILE:tulia>"
    )
    add_dependencies(test_driver tulia)
    target_compile_definitions(
        test_runtime_functions
        PRIVATE TULIA_SOURCE_STD_DIR="${PROJECT_SOURCE_DIR}/std"
    )
endif()

if(TULIA_ENABLE_TESTING OR TULIA_ENABLE_FUZZING)
    add_subdirectory(fuzz)
endif()

# Every other test of this directory and the ones below it
function(tulia_set_test_environment directory)
    get_property(tests DIRECTORY ${directory} PROPERTY TESTS)
    if(tests)
        set_tests_properties(
            ${tests}
            DIRECTORY ${directory}
            PROPERTIES ENVIRONMENT "${TULIA_TEST_ENVIRONMENT}"
        )
    endif()
    get_property(children DIRECTORY ${directory} PROPERTY SUBDIRECTORIES)
    foreach(child IN LISTS children)
        tulia_set_test_environment(${child})
    endforeach()
endfunction()
tulia_set_test_environment(${CMAKE_CURRENT_SOURCE_DIR})

if(TULIA_ENABLE_BENCHMARKS)
    add_executable(tulia_benchmarks benchmarks/bench_compiler.cpp)
    target_link_libraries(
        tulia_benchmarks
        PRIVATE Catch2::Catch2WithMain tulia_compiler_options tulia_bigint tulia_lexer tulia_parser
    )
endif()
