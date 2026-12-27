add_library(
    tulia_lexer
    STATIC
    lexer.cpp
    numbers.cpp
    text.cpp
    token.cpp
    unicode.cpp
)
target_link_libraries(
    tulia_lexer
    PUBLIC tulia_source tulia_diag tulia_support
    PRIVATE tulia_compiler_options
)
target_include_directories(tulia_lexer PUBLIC ${PROJECT_SOURCE_DIR}/include)
