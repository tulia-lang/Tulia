# tulia_add_simulated_runtime([<source>...])
#
# Builds tulia_rt_simulated: the simulator, and the given sources of lib/runtime (paths relative to
# it) with the simulated threading layer instead of the real one.
#
# A program that contains both layers would run some of the runtime's code past the simulator.
# TULIA_SYNC_LAYER therefore differs between tulia_rt_simulated and tulia_rt, and CMake refuses to
# link a target with both.
function(tulia_add_simulated_runtime)
    list(TRANSFORM ARGN PREPEND ${PROJECT_SOURCE_DIR}/lib/runtime/)
    add_library(
        tulia_rt_simulated
        STATIC
        EXCLUDE_FROM_ALL
        ${ARGN}
        crash_note.cpp
        exhaustive_strategy.cpp
        explore.cpp
        fiber.cpp
        random_strategy.cpp
        simulated_sync.cpp
        simulation.cpp
        simulation_findings.cpp
        stack_switch.cpp
    )
    target_include_directories(
        tulia_rt_simulated
        PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}
            ${PROJECT_SOURCE_DIR}/lib/runtime/coro
            ${PROJECT_SOURCE_DIR}/include
    )
    target_compile_definitions(tulia_rt_simulated PUBLIC TULIA_RT_SIMULATED)
    target_link_libraries(tulia_rt_simulated PUBLIC Catch2::Catch2 PRIVATE tulia_compiler_options)
    set_target_properties(
        tulia_rt_simulated
        PROPERTIES INTERFACE_TULIA_SYNC_LAYER simulated COMPATIBLE_INTERFACE_STRING TULIA_SYNC_LAYER
    )
endfunction()

# The runtime's sources that the simulator runs. Add each new module here.
tulia_add_simulated_runtime(
    aligned_memory.cpp
    coro/call_places.cpp
    coro/channel.cpp
    coro/coroutine_memory.cpp
    coro/deadlock.cpp
    coro/descriptor.cpp
    coro/detached_tasks.cpp
    coro/exit_wait.cpp
    coro/frame_memory.cpp
    coro/lock_order.cpp
    coro/monitor.cpp
    coro/mutex.cpp
    coro/outside_events.cpp
    coro/ready_queue.cpp
    coro/rw_lock.cpp
    coro/scheduler.cpp
    coro/select.cpp
    coro/semaphore.cpp
    coro/sleep.cpp
    coro/task.cpp
    coro/task_join.cpp
    coro/task_registry.cpp
    coro/timer_heap.cpp
    coro/wait_group.cpp
    coro/worker.cpp
    coro/worker_pool.cpp
)
