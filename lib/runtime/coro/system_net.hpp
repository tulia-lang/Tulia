/// @file
/// @brief System-specific socket operations implemented in `posix_net.cpp`.
#ifndef TULIA_RUNTIME_CORO_SYSTEM_NET_HPP
#define TULIA_RUNTIME_CORO_SYSTEM_NET_HPP

#include "tulia/runtime/rt_net.h"

#include <cstdint>
#include <span>

namespace tulia::rt {

/// @brief Creates a non-blocking listening TCP socket bound to @p addr.
/// @param addr Local address.
/// @param backlog Listen backlog.
/// @param out_fd Receives the listening descriptor on success.
/// @return `0` on success, or `-errno`.
[[nodiscard]] std::int32_t net_tcp_listen(const TuliaSockAddr& addr, std::int32_t backlog,
                                          int& out_fd) noexcept;

/// @brief Tries to accept a pending TCP connection without blocking.
/// @param fd Listening descriptor.
/// @param out_fd Receives the accepted non-blocking client descriptor on success.
/// @param out_peer Optional output for the peer address.
/// @return `0` on success, `1` when no connection is ready yet, or `-errno`.
[[nodiscard]] std::int32_t net_tcp_try_accept(int fd, int& out_fd,
                                              TuliaSockAddr* out_peer) noexcept;

/// @brief Creates a non-blocking TCP socket and starts connecting to @p addr.
/// @param addr Target remote address.
/// @param out_fd Receives the descriptor on success or in-progress connect.
/// @param out_connected Receives `true` if connected immediately, `false` if in progress.
/// @return `0` on success or in-progress connect, or `-errno`.
[[nodiscard]] std::int32_t net_tcp_connect_start(const TuliaSockAddr& addr, int& out_fd,
                                                 bool& out_connected) noexcept;

/// @brief Checks completion of a non-blocking TCP connect on @p fd.
/// @param fd Connecting socket descriptor.
/// @return `0` if connected, `1` if still in progress, or `-errno`.
[[nodiscard]] std::int32_t net_tcp_connect_result(int fd) noexcept;

/// @brief Shuts down one or both sides of socket @p fd.
/// @param fd Socket descriptor.
/// @param how `TULIA_NET_SHUT_RD`, `TULIA_NET_SHUT_WR`, or `TULIA_NET_SHUT_RDWR`.
/// @return `0` on success, or `-errno`.
[[nodiscard]] std::int32_t net_shutdown(int fd, std::int32_t how) noexcept;

/// @brief Queries the local address of socket @p fd.
/// @param fd Socket descriptor.
/// @param out_addr Receives the local address.
/// @return `0` on success, or `-errno`.
[[nodiscard]] std::int32_t net_local_addr(int fd, TuliaSockAddr& out_addr) noexcept;

/// @brief Queries the remote peer address of socket @p fd.
/// @param fd Socket descriptor.
/// @param out_addr Receives the remote address.
/// @return `0` on success, or `-errno`.
[[nodiscard]] std::int32_t net_peer_addr(int fd, TuliaSockAddr& out_addr) noexcept;

/// @brief Sets a socket option using our `TULIA_NET_OPT_*` enum.
/// @param fd Socket descriptor.
/// @param option Option identifier.
/// @param value Option value.
/// @return `0` on success, or `-errno`.
[[nodiscard]] std::int32_t net_set_option(int fd, std::int32_t option, std::int32_t value) noexcept;

/// @brief Creates a non-blocking UDP socket bound to @p addr.
/// @param addr Local address.
/// @param out_fd Receives the bound descriptor on success.
/// @return `0` on success, or `-errno`.
[[nodiscard]] std::int32_t net_udp_bind(const TuliaSockAddr& addr, int& out_fd) noexcept;

/// @brief Connects a UDP socket @p fd to a default remote peer @p addr.
/// @param fd UDP descriptor.
/// @param addr Remote address.
/// @return `0` on success, or `-errno`.
[[nodiscard]] std::int32_t net_udp_connect(int fd, const TuliaSockAddr& addr) noexcept;

/// @brief Tries to send a datagram on a connected UDP socket without blocking.
/// @param fd Connected UDP descriptor.
/// @param data Payload bytes.
/// @return Bytes sent (`>= 0`), `TULIA_IO_NOT_NOW`, or `-errno`.
[[nodiscard]] std::int64_t net_udp_try_send(int fd, std::span<const std::uint8_t> data) noexcept;

/// @brief Tries to receive a datagram on a connected UDP socket without blocking.
/// @param fd UDP descriptor.
/// @param into Destination buffer.
/// @param out_truncated Optional output set to `1` if the datagram was truncated.
/// @return Bytes copied into @p into (`>= 0`), `TULIA_IO_NOT_NOW`, or `-errno`.
[[nodiscard]] std::int64_t net_udp_try_recv(int fd, std::span<std::uint8_t> into,
                                            std::int32_t* out_truncated) noexcept;

/// @brief Tries to send a datagram to @p addr without blocking.
/// @param fd UDP descriptor.
/// @param data Payload bytes.
/// @param addr Destination address.
/// @return Bytes sent (`>= 0`), `TULIA_IO_NOT_NOW`, or `-errno`.
[[nodiscard]] std::int64_t net_udp_try_send_to(int fd, std::span<const std::uint8_t> data,
                                               const TuliaSockAddr& addr) noexcept;

/// @brief Tries to receive a datagram and its sender address without blocking.
/// @param fd UDP descriptor.
/// @param into Destination buffer.
/// @param out_peer Optional output for the sender's address.
/// @param out_truncated Optional output set to `1` if the datagram was truncated.
/// @return Bytes copied into @p into (`>= 0`), `TULIA_IO_NOT_NOW`, or `-errno`.
[[nodiscard]] std::int64_t net_udp_try_recv_from(int fd, std::span<std::uint8_t> into,
                                                 TuliaSockAddr* out_peer,
                                                 std::int32_t* out_truncated) noexcept;

} // namespace tulia::rt

#endif // TULIA_RUNTIME_CORO_SYSTEM_NET_HPP
