/// @file
/// @brief Leaving one stack for another: the part of a fiber that each processor does its own way.
///
/// Purpose: a new architecture adds its registers in stack_switch.cpp and nothing else. Until then
/// TULIA_SIM_USE_UCONTEXT is defined, and fiber.cpp takes the slower functions of the system.
#ifndef TULIA_TESTS_SIMULATOR_STACK_SWITCH_HPP
#define TULIA_TESTS_SIMULATOR_STACK_SWITCH_HPP

#if !defined(__x86_64__) && !defined(__aarch64__) && !defined(TULIA_SIM_USE_UCONTEXT)
/// Defined where stack_switch.cpp has nothing. Define it to compare the two.
#define TULIA_SIM_USE_UCONTEXT
#endif

#if !defined(TULIA_SIM_USE_UCONTEXT)

/// @brief Saves the registers that a call keeps, changes the stack, restores them.
/// @param saved Receives the stack pointer of the fiber that is left.
/// @param next Stack pointer that an earlier call saved, or prepare_stack() made.
extern "C" void tulia_sim_switch_stack(void** saved, void* next);

namespace tulia::rt::sim {

/// @brief Writes to a new stack what tulia_sim_switch_stack() takes from it.
/// @param top End of the stack, a multiple of 16.
/// @param entry Runs with the first switch to it, and must never return.
/// @return The stack pointer for that switch.
[[nodiscard]] void* prepare_stack(void* top, void (*entry)());

} // namespace tulia::rt::sim

#endif

#endif // TULIA_TESTS_SIMULATOR_STACK_SWITCH_HPP
