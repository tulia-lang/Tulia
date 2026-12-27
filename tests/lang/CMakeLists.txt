# Programs that say in comments what must happen, and the runner that checks them
find_program(
    TULIA_FILECHECK
    NAMES FileCheck-${LLVM_VERSION_MAJOR} FileCheck
    HINTS ${LLVM_TOOLS_BINARY_DIR}
    DOC "Checks the LLVM IR of tests/lang/**.ir.tul"
)

add_library(
    tulia_lang_test
    STATIC
    runner/batch_worker.cpp
    runner/book.cpp
    runner/consistency.cpp
    runner/examples.cpp
    runner/matrix.cpp
    runner/read_test.cpp
    runner/run_test.cpp
    runner/text.cpp
)
target_include_directories(tulia_lang_test PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/runner)
target_link_libraries(
    tulia_lang_test
    PUBLIC tulia_support tulia_diag
    PRIVATE tulia_compiler_options
)
target_compile_definitions(
    tulia_lang_test
    PUBLIC
        TULIA_TEST_COMPILER="$<TARGET_FILE:tulia>"
        TULIA_TEST_FILECHECK="${TULIA_FILECHECK}"
        TULIA_TEST_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
)

add_executable(tulia_lang_tests runner.cpp)
target_link_libraries(
    tulia_lang_tests
    PRIVATE tulia_lang_test tulia_compiler_options tulia_sanitizer_options
)
add_dependencies(tulia_lang_tests tulia)

tulia_add_test(
    test_lang_runner
    SOURCES
        runner/test_lang_test.cpp
        runner/test_matrix.cpp
        runner/test_consistency.cpp
        runner/test_book.cpp
    LIBRARIES tulia_lang_test
)
add_dependencies(test_lang_runner tulia)

# One test for each directory. Give each half the cores (at least 1) so two can run side by side
# under CTest instead of waiting for all other tests to finish.
cmake_host_system_information(RESULT cores QUERY NUMBER_OF_LOGICAL_CORES)
math(EXPR half_cores "${cores} / 2")
if(half_cores LESS 1)
    set(half_cores 1)
endif()
file(GLOB entries LIST_DIRECTORIES true CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*)
foreach(entry IN LISTS entries)
    get_filename_component(name ${entry} NAME)
    if(IS_DIRECTORY ${entry} AND NOT name STREQUAL "runner")
        add_test(
            NAME lang.${name}
            COMMAND tulia_lang_tests -j${half_cores} tests/lang/${name}
            WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
        )
        set_tests_properties(lang.${name} PROPERTIES PROCESSORS ${half_cores})
    endif()
endforeach()
set_tests_properties(lang.coroutines PROPERTIES LABELS timing)
if(TEST lang.interactions)
    set_tests_properties(lang.interactions PROPERTIES LABELS timing)
endif()
if(TEST lang.programs)
    set_tests_properties(lang.programs PROPERTIES LABELS timing)
endif()

# The tests of std, in its own files; std has no warnings either
add_test(
    NAME std.tests
    COMMAND tulia test --deny-warnings --jobs ${half_cores} std
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
)
set_tests_properties(std.tests PROPERTIES PROCESSORS ${half_cores} LABELS timing)

# Some mistakes only show in optimised code.
add_test(
    NAME std.tests.optimised
    COMMAND tulia test --deny-warnings -O3 --jobs ${half_cores} std
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
)
set_tests_properties(std.tests.optimised PROPERTIES PROCESSORS ${half_cores} LABELS timing)

# The examples in the documents, such as the page of every error, and in the comments of std,
# sharded 4 ways so all cores stay busy from second 0.
foreach(shard RANGE 0 3)
    add_test(
        NAME docs.examples.${shard}
        COMMAND tulia_lang_tests -j1 --shard=${shard}/4 --examples docs std README.md
        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
    )
    set_tests_properties(docs.examples.${shard} PROPERTIES PROCESSORS 1 COST 200)
endforeach()
