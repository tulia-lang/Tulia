/// @file
/// @brief Non-blocking TCP and UDP sockets. Waiting for them is in rt_io.h.

#ifndef TULIA_RUNTIME_RT_NET_H
#define TULIA_RUNTIME_RT_NET_H

#include "tulia/runtime/rt_io.h"
#include "tulia/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Socket address exchanged across the C ABI (`@[layout(C)]` in `std/net`).
typedef struct TuliaSockAddr {
  uint8_t family;    ///< `4` for IPv4, `6` for IPv6.
  uint8_t reserved;  ///< Padding, always `0`.
  uint16_t port;     ///< Port number in host byte order.
  uint32_t scope_id; ///< IPv6 scope identifier (`0` for IPv4).
  uint8_t addr[16];  ///< IPv4 in bytes `[0..3]` (network order), IPv6 in `[0..15]`.
} TuliaSockAddr;

/// @brief Socket option constants for tulia_rt_net_set_option().
enum {
  TULIA_NET_OPT_REUSEADDR = 1, ///< `SO_REUSEADDR` (boolean `0`/`1`).
  TULIA_NET_OPT_NODELAY = 2,   ///< `TCP_NODELAY` (boolean `0`/`1`).
  TULIA_NET_OPT_REUSEPORT = 3, ///< `SO_REUSEPORT` (boolean `0`/`1`).
  TULIA_NET_OPT_V6ONLY = 4,    ///< `IPV6_V6ONLY` (boolean `0`/`1`).
};

/// @brief Shutdown directions for tulia_rt_net_shutdown().
enum {
  TULIA_NET_SHUT_RD = 0,   ///< Stop receiving further data.
  TULIA_NET_SHUT_WR = 1,   ///< Send FIN / stop sending further data.
  TULIA_NET_SHUT_RDWR = 2, ///< Stop both receiving and sending.
};

/// @brief Creates a non-blocking listening TCP socket bound to @p addr.
///
/// Sets `SO_REUSEADDR` and, for IPv6, `IPV6_V6ONLY`.
/// @param addr Local address and port (`0` for ephemeral).
/// @param backlog Listen backlog (`<= 0` uses a default of `128`).
/// @param out_io Receives the new `TuliaIo` handle on success.
/// @return `0` on success, or `-errno` on failure.
int32_t tulia_rt_net_tcp_listen(const TuliaSockAddr* addr, int32_t backlog, TuliaIo** out_io);

/// @brief Tries to accept a pending TCP connection without blocking.
/// @param listener Listening socket handle.
/// @param out_client Receives the accepted client `TuliaIo` handle on success.
/// @param out_peer Optional output for the remote peer's address.
/// @param seen Receives the read readiness count before the try; pass to `tulia_rt_io_wait*`.
/// @return `0` on success, `1` when no connection is ready yet, or `-errno` on failure.
int32_t tulia_rt_net_tcp_try_accept(TuliaIo* listener, TuliaIo** out_client,
                                    TuliaSockAddr* out_peer, uint32_t* seen);

/// @brief Starts a non-blocking TCP connection to @p addr.
/// @param addr Remote address and port.
/// @param out_io Receives the new `TuliaIo` handle on success (even when still connecting).
/// @param out_connected Receives `1` if connected immediately, or `0` if still in progress.
/// @return `0` on success or in-progress connect, or `-errno` on immediate failure.
int32_t tulia_rt_net_tcp_connect_start(const TuliaSockAddr* addr, TuliaIo** out_io,
                                       int32_t* out_connected);

/// @brief Checks whether a pending non-blocking TCP connection has completed.
/// @param io Socket handle from tulia_rt_net_tcp_connect_start().
/// @param seen Receives the write readiness count before the check; pass to `tulia_rt_io_wait*`.
/// @return `0` if connected, `1` if still in progress (wait for write again), or `-errno` on error.
int32_t tulia_rt_net_tcp_connect_result(TuliaIo* io, uint32_t* seen);

/// @brief Shuts down one or both halves of a socket.
/// @param io Socket handle.
/// @param how One of `TULIA_NET_SHUT_RD`, `TULIA_NET_SHUT_WR`, or `TULIA_NET_SHUT_RDWR`.
/// @return `0` on success, or `-errno` on failure.
int32_t tulia_rt_net_shutdown(TuliaIo* io, int32_t how);

/// @brief Queries the local bound address of @p io.
/// @param io Socket handle.
/// @param out_addr Receives the local address.
/// @return `0` on success, or `-errno` on failure.
int32_t tulia_rt_net_local_addr(TuliaIo* io, TuliaSockAddr* out_addr);

/// @brief Queries the remote peer address of connected socket @p io.
/// @param io Socket handle.
/// @param out_addr Receives the remote address.
/// @return `0` on success, or `-errno` on failure.
int32_t tulia_rt_net_peer_addr(TuliaIo* io, TuliaSockAddr* out_addr);

/// @brief Sets a boolean/integer socket option on @p io.
/// @param io Socket handle.
/// @param option One of the `TULIA_NET_OPT_*` constants.
/// @param value Option value (`0` or `1` for boolean options).
/// @return `0` on success, or `-errno` on failure.
int32_t tulia_rt_net_set_option(TuliaIo* io, int32_t option, int32_t value);

/// @brief Creates a non-blocking UDP socket bound to @p addr.
///
/// Sets `IPV6_V6ONLY` for IPv6 addresses.
/// @param addr Local address and port (`0` for ephemeral).
/// @param out_io Receives the new `TuliaIo` handle on success.
/// @return `0` on success, or `-errno` on failure.
int32_t tulia_rt_net_udp_bind(const TuliaSockAddr* addr, TuliaIo** out_io);

/// @brief Associates a UDP socket @p io with a default remote peer @p addr.
/// @param io UDP socket handle.
/// @param addr Remote address and port.
/// @return `0` on success, or `-errno` on failure.
int32_t tulia_rt_net_udp_connect(TuliaIo* io, const TuliaSockAddr* addr);

/// @brief Tries to send a datagram on a connected UDP socket without blocking.
/// @param io Connected UDP socket handle.
/// @param buf Payload bytes.
/// @param len Payload length (`>= 0`).
/// @param seen Receives the write readiness count before the try.
/// @return Bytes sent (`>= 0`), `TULIA_IO_NOT_NOW`, or `-errno`.
int64_t tulia_rt_net_udp_try_send(TuliaIo* io, const uint8_t* buf, int64_t len, uint32_t* seen)
    TULIA_ACCESS(read_only, 2, 3);

/// @brief Tries to receive a datagram on a connected UDP socket without blocking.
/// @param io UDP socket handle.
/// @param buf Destination buffer.
/// @param len Buffer capacity (`>= 0`).
/// @param out_truncated Optional output set to `1` if the datagram was larger than @p len.
/// @param seen Receives the read readiness count before the try.
/// @return Bytes copied into @p buf (`>= 0`), `TULIA_IO_NOT_NOW`, or `-errno`.
int64_t tulia_rt_net_udp_try_recv(TuliaIo* io, uint8_t* buf, int64_t len, int32_t* out_truncated,
                                  uint32_t* seen) TULIA_ACCESS(write_only, 2, 3);

/// @brief Tries to send a datagram to @p addr without blocking.
/// @param io UDP socket handle.
/// @param buf Payload bytes.
/// @param len Payload length (`>= 0`).
/// @param addr Destination address.
/// @param seen Receives the write readiness count before the try.
/// @return Bytes sent (`>= 0`), `TULIA_IO_NOT_NOW`, or `-errno`.
int64_t tulia_rt_net_udp_try_send_to(TuliaIo* io, const uint8_t* buf, int64_t len,
                                     const TuliaSockAddr* addr, uint32_t* seen)
    TULIA_ACCESS(read_only, 2, 3);

/// @brief Tries to receive a datagram and its source address without blocking.
/// @param io UDP socket handle.
/// @param buf Destination buffer.
/// @param len Buffer capacity (`>= 0`).
/// @param out_peer Optional output for the sender's address.
/// @param out_truncated Optional output set to `1` if the datagram was larger than @p len.
/// @param seen Receives the read readiness count before the try.
/// @return Bytes copied into @p buf (`>= 0`), `TULIA_IO_NOT_NOW`, or `-errno`.
int64_t tulia_rt_net_udp_try_recv_from(TuliaIo* io, uint8_t* buf, int64_t len,
                                       TuliaSockAddr* out_peer, int32_t* out_truncated,
                                       uint32_t* seen) TULIA_ACCESS(write_only, 2, 3);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // TULIA_RUNTIME_RT_NET_H
