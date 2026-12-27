add_library(tulia_source STATIC source_buffer.cpp source_reader.cpp)
target_link_libraries(tulia_source PRIVATE tulia_compiler_options)
target_include_directories(tulia_source PUBLIC ${PROJECT_SOURCE_DIR}/include)
