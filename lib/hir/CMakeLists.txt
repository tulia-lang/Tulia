add_library(
    tulia_hir
    STATIC
    drop_info.cpp
    hir_nodes.cpp
    hir_printer.cpp
    packed.cpp
    param_captures.cpp
    types.cpp
    verifier.cpp
    verifier_expressions.cpp
    walk.cpp
    work_bounds.cpp
)

target_include_directories(tulia_hir PUBLIC "${PROJECT_SOURCE_DIR}/include")

target_link_libraries(
    tulia_hir
    PUBLIC tulia_ast tulia_bigint tulia_source tulia_support
    PRIVATE tulia_compiler_options
)
