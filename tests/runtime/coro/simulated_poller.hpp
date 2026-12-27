/// @file
/// @brief The Poller of the simulated tests: the scenario says what happens outside.
#ifndef TULIA_TESTS_RUNTIME_CORO_SIMULATED_POLLER_HPP
#define TULIA_TESTS_RUNTIME_CORO_SIMULATED_POLLER_HPP

#include "descriptor.hpp"

namespace tulia::rt::test {

/// @brief What the system does when a descriptor gets ready. Any simulated thread.
/// @param descriptor Descriptor of the running scheduler.
/// @param can_read Whether reading has changed.
/// @param can_write Whether writing has.
void descriptor_changes(Descriptor& descriptor, bool can_read, bool can_write);

} // namespace tulia::rt::test

#endif // TULIA_TESTS_RUNTIME_CORO_SIMULATED_POLLER_HPP
