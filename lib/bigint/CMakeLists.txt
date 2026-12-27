set(sources
    bigint_core.cpp
    bigint_parse.cpp
    bigint_add_sub.cpp
    bigint_mul.cpp
    bigint_div_pow.cpp
    bigint_bitwise.cpp
    bigint_nt.cpp
    bigrat.cpp
    bigfloat.cpp
    rounding.cpp
)
add_library(tulia_bigint STATIC ${sources})
target_link_libraries(tulia_bigint PRIVATE tulia_compiler_options)
target_include_directories(tulia_bigint PUBLIC ${PROJECT_SOURCE_DIR}/include)

# Linked into compiled programs too, which must not depend on LTO of this build
set_target_properties(tulia_bigint PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
