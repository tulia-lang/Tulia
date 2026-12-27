add_library(
    tulia_parser
    STATIC
    control_flow.cpp
    declarations.cpp
    expressions.cpp
    literals.cpp
    loops.cpp
    parser.cpp
    statements.cpp
    type_declarations.cpp
    types.cpp
)

target_include_directories(tulia_parser PUBLIC "${PROJECT_SOURCE_DIR}/include")

target_link_libraries(
    tulia_parser
    PUBLIC tulia_ast tulia_lexer tulia_diag tulia_support
    PRIVATE tulia_compiler_options
)
