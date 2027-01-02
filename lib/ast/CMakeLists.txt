add_library(
    tulia_ast
    STATIC
    ast_printer.cpp
    ast_printer_expressions.cpp
    ast_printer_statements.cpp
    import_path.cpp
)

target_include_directories(tulia_ast PUBLIC "${PROJECT_SOURCE_DIR}/include")

target_link_libraries(
    tulia_ast
    PUBLIC tulia_bigint tulia_source
    PRIVATE tulia_support tulia_compiler_options
)
