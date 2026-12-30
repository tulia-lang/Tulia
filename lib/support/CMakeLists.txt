add_library(
    tulia_support
    STATIC
    file_read.cpp
    format.cpp
    logger.cpp
    oom.cpp
    process.cpp
    spelling.cpp
    target_features.cpp
    terminal.cpp
    utf8.cpp
)
target_link_libraries(tulia_support PRIVATE tulia_compiler_options)
target_include_directories(tulia_support PUBLIC ${PROJECT_SOURCE_DIR}/include)
