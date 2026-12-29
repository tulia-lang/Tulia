add_library(
    tulia_module
    STATIC
    lockfile.cpp
    manifest.cpp
    module_graph.cpp
    tulia_mod_io.cpp
    version.cpp
)

target_include_directories(tulia_module PUBLIC "${PROJECT_SOURCE_DIR}/include")

target_link_libraries(tulia_module PUBLIC tulia_hir tulia_support PRIVATE tulia_compiler_options)
