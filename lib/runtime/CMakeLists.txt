set(sources
    aligned_memory.cpp
    fault_inject.cpp
    rt_panic.cpp
    rt_format.cpp
    rt_output.cpp
    rt_bigint.cpp
    rt_region.cpp
    rt_shared.cpp
    rt_stack.cpp
    rt_profile.cpp
    rt_os.cpp
    program_start.cpp
    rt_arguments.cpp
    rt_built_with.cpp
    rt_cpu_features.cpp
    rt_memory.cpp
    rt_text.cpp
    rt_test.cpp
    rt_trace.cpp
    coro/call_places.cpp
    coro/channel.cpp
    coro/coroutine_memory.cpp
    coro/deadlock.cpp
    coro/descriptor.cpp
    coro/detached_tasks.cpp
    coro/epoll_poller.cpp
    coro/exit_wait.cpp
    coro/frame_memory.cpp
    coro/io_abi.cpp
    coro/io_handle.cpp
    coro/lock_order.cpp
    coro/monitor.cpp
    coro/mutex.cpp
    coro/net_abi.cpp
    coro/outside_events.cpp
    coro/program.cpp
    coro/posix_io.cpp
    coro/posix_net.cpp
    coro/posix_process.cpp
    coro/process_abi.cpp
    coro/process_threads.cpp
    coro/program_settings.cpp
    coro/race_view.cpp
    coro/ready_queue.cpp
    coro/real_sync.cpp
    coro/running_calls.cpp
    coro/runtime_abi.cpp
    coro/rw_lock.cpp
    coro/scheduler.cpp
    coro/select.cpp
    coro/semaphore.cpp
    coro/sleep.cpp
    coro/task.cpp
    coro/task_fiber.cpp
    coro/task_join.cpp
    coro/task_registry.cpp
    coro/timer_heap.cpp
    coro/turn_hooks.cpp
    coro/usable_cores.cpp
    coro/wait_group.cpp
    coro/worker.cpp
    coro/worker_pool.cpp
    trace/elf_image.cpp
    trace/line_table.cpp
    trace/program_symbols.cpp
    trace/symbol_names.cpp
)
add_library(tulia_rt STATIC ${sources})

target_include_directories(tulia_rt PUBLIC "${PROJECT_SOURCE_DIR}/include")

target_link_libraries(tulia_rt PUBLIC tulia_bigint PRIVATE tulia_compiler_options)

# Linked into compiled programs too, which must not depend on LTO of this build
set_target_properties(tulia_rt PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# tests/runtime/simulator/CMakeLists.txt says what this prevents
set_target_properties(tulia_rt PROPERTIES INTERFACE_TULIA_SYNC_LAYER real)
set_target_properties(tulia_rt PROPERTIES COMPATIBLE_INTERFACE_STRING TULIA_SYNC_LAYER)

# tulia_add_runtime_variant(<target>)
#
# Declares the runtime and its big numbers once more, in one archive. What makes it different is up
# to the caller.
function(tulia_add_runtime_variant name)
    get_target_property(bigint_sources tulia_bigint SOURCES)
    list(TRANSFORM bigint_sources PREPEND ${PROJECT_SOURCE_DIR}/lib/bigint/)
    list(TRANSFORM sources PREPEND ${PROJECT_SOURCE_DIR}/lib/runtime/)
    add_library(${name} STATIC EXCLUDE_FROM_ALL ${sources} ${bigint_sources})
    target_include_directories(${name} PUBLIC ${PROJECT_SOURCE_DIR}/include)
    set_target_properties(${name} PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
endfunction()

# tulia_add_sanitized_runtime(<target> <sanitizer>)
#
# Builds the runtime and its big numbers once more, in one archive, for programs made with `tulia
# build --asan` or `--race`. Without the sanitizer's library there is no archive, and tulia says
# so.
function(tulia_add_sanitized_runtime name sanitizer)
    tulia_supported_sanitizers(supported ${sanitizer})
    if(NOT supported)
        message(STATUS "No ${name}: -fsanitize=${sanitizer} does not work here")
        return()
    endif()
    tulia_add_runtime_variant(${name})
    target_link_libraries(${name} PRIVATE tulia_base_options)
    target_compile_definitions(${name} PRIVATE TULIA_SANITIZED_RUNTIME)
    # Line numbers and frame pointers make the reports readable
    target_compile_options(${name} PRIVATE -fsanitize=${sanitizer} -g1 -O1 -fno-omit-frame-pointer)
    add_dependencies(tulia_rt ${name})
endfunction()

tulia_add_sanitized_runtime(tulia_rt_asan address)
if(TARGET tulia_rt_asan)
    target_compile_definitions(
        tulia_rt_asan
        PRIVATE TULIA_REGION_BLOCKS_ON_HEAP=1 TULIA_RT_BUILT_WITH=tulia_rt_built_with_asan
    )
endif()
tulia_add_sanitized_runtime(tulia_rt_tsan thread)
if(TARGET tulia_rt_tsan)
    target_compile_definitions(
        tulia_rt_tsan
        PRIVATE
            TULIA_RT_RACE_DETECTOR=1
            TULIA_REGION_BLOCKS_ON_HEAP=1
            TULIA_RT_BUILT_WITH=tulia_rt_built_with_race
    )
endif()

# As on systems whose malloc aligns to 8 bytes, such as 32-bit ARM. Only a test uses it.
tulia_add_runtime_variant(tulia_rt_malloc8)
target_link_libraries(tulia_rt_malloc8 PRIVATE tulia_compiler_options)
target_compile_definitions(tulia_rt_malloc8 PUBLIC TULIA_MALLOC_ALIGN=8)

# Deterministic fault-injection runtimes for resource-exhaustion tests. Normal runtimes do not
# define TULIA_RT_FAULT_INJECT and carry zero overhead.
tulia_add_runtime_variant(tulia_rt_fault)
target_link_libraries(tulia_rt_fault PRIVATE tulia_base_options)
target_compile_definitions(tulia_rt_fault PRIVATE TULIA_RT_FAULT_INJECT=1)
if(TARGET tulia_rt_asan)
    tulia_add_runtime_variant(tulia_rt_fault_asan)
    target_link_libraries(tulia_rt_fault_asan PRIVATE tulia_base_options)
    target_compile_definitions(
        tulia_rt_fault_asan
        PRIVATE
            TULIA_RT_FAULT_INJECT=1
            TULIA_SANITIZED_RUNTIME
            TULIA_REGION_BLOCKS_ON_HEAP=1
            TULIA_RT_BUILT_WITH=tulia_rt_built_with_asan
    )
    target_compile_options(
        tulia_rt_fault_asan
        PRIVATE -fsanitize=address -g1 -O1 -fno-omit-frame-pointer
    )
endif()
