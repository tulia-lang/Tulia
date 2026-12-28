/// @file
/// @brief The functions of rt_net.h.

#include "io_handle.hpp"
#include "system_net.hpp"

#include "tulia/runtime/rt_net.h"

#include <cstdint>
#include <span>

namespace {

using namespace tulia::rt;

IoHandle* unwrap(TuliaIo* io) noexcept {
  return reinterpret_cast<IoHandle*>(io);
}

TuliaIo* wrap(IoHandle* handle) noexcept {
  return reinterpret_cast<TuliaIo*>(handle);
}

} // namespace

// Documented in rt_net.h.
/// @cond
extern "C" {

int32_t tulia_rt_net_tcp_listen(const TuliaSockAddr* addr, int32_t backlog, TuliaIo** out_io) {
  int fd = -1;
  const std::int32_t err = net_tcp_listen(*addr, backlog, fd);
  if (err != 0)
    return err;
  *out_io = wrap(new IoHandle(fd));
  return 0;
}

int32_t tulia_rt_net_tcp_try_accept(TuliaIo* listener, TuliaIo** out_client,
                                    TuliaSockAddr* out_peer, uint32_t* seen) {
  *seen = unwrap(listener)->changes(Side::Read);
  int cfd = -1;
  const std::int32_t rc = net_tcp_try_accept(unwrap(listener)->fd(), cfd, out_peer);
  if (rc != 0)
    return rc;
  *out_client = wrap(new IoHandle(cfd));
  return 0;
}

int32_t tulia_rt_net_tcp_connect_start(const TuliaSockAddr* addr, TuliaIo** out_io,
                                       int32_t* out_connected) {
  int fd = -1;
  bool connected = false;
  const std::int32_t err = net_tcp_connect_start(*addr, fd, connected);
  if (err != 0)
    return err;
  *out_io = wrap(new IoHandle(fd));
  *out_connected = connected ? 1 : 0;
  return 0;
}

int32_t tulia_rt_net_tcp_connect_result(TuliaIo* io, uint32_t* seen) {
  *seen = unwrap(io)->changes(Side::Write);
  return net_tcp_connect_result(unwrap(io)->fd());
}

int32_t tulia_rt_net_shutdown(TuliaIo* io, int32_t how) {
  return net_shutdown(unwrap(io)->fd(), how);
}

int32_t tulia_rt_net_local_addr(TuliaIo* io, TuliaSockAddr* out_addr) {
  return net_local_addr(unwrap(io)->fd(), *out_addr);
}

int32_t tulia_rt_net_peer_addr(TuliaIo* io, TuliaSockAddr* out_addr) {
  return net_peer_addr(unwrap(io)->fd(), *out_addr);
}

int32_t tulia_rt_net_set_option(TuliaIo* io, int32_t option, int32_t value) {
  return net_set_option(unwrap(io)->fd(), option, value);
}

int32_t tulia_rt_net_udp_bind(const TuliaSockAddr* addr, TuliaIo** out_io) {
  int fd = -1;
  const std::int32_t err = net_udp_bind(*addr, fd);
  if (err != 0)
    return err;
  *out_io = wrap(new IoHandle(fd));
  return 0;
}

int32_t tulia_rt_net_udp_connect(TuliaIo* io, const TuliaSockAddr* addr) {
  return net_udp_connect(unwrap(io)->fd(), *addr);
}

int64_t tulia_rt_net_udp_try_send(TuliaIo* io, const uint8_t* buf, int64_t len, uint32_t* seen) {
  *seen = unwrap(io)->changes(Side::Write);
  const auto count = static_cast<std::size_t>(len > 0 ? len : 0);
  return net_udp_try_send(unwrap(io)->fd(), {buf, count});
}

int64_t tulia_rt_net_udp_try_recv(TuliaIo* io, uint8_t* buf, int64_t len, int32_t* out_truncated,
                                  uint32_t* seen) {
  *seen = unwrap(io)->changes(Side::Read);
  const auto count = static_cast<std::size_t>(len > 0 ? len : 0);
  return net_udp_try_recv(unwrap(io)->fd(), {buf, count}, out_truncated);
}

int64_t tulia_rt_net_udp_try_send_to(TuliaIo* io, const uint8_t* buf, int64_t len,
                                     const TuliaSockAddr* addr, uint32_t* seen) {
  *seen = unwrap(io)->changes(Side::Write);
  const auto count = static_cast<std::size_t>(len > 0 ? len : 0);
  return net_udp_try_send_to(unwrap(io)->fd(), {buf, count}, *addr);
}

int64_t tulia_rt_net_udp_try_recv_from(TuliaIo* io, uint8_t* buf, int64_t len,
                                       TuliaSockAddr* out_peer, int32_t* out_truncated,
                                       uint32_t* seen) {
  *seen = unwrap(io)->changes(Side::Read);
  const auto count = static_cast<std::size_t>(len > 0 ? len : 0);
  return net_udp_try_recv_from(unwrap(io)->fd(), {buf, count}, out_peer, out_truncated);
}

} // extern "C"
/// @endcond
