/// @file
/// @brief `system_net.hpp` for systems with POSIX sockets.

#include "../fault_inject.hpp"
#include "system_net.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

namespace tulia::rt {

namespace {

/// @brief Converts a `TuliaSockAddr` into a POSIX `sockaddr_storage`.
/// @param in Tulia socket address (`family` 4 or 6).
/// @param out Receives the populated POSIX socket address.
/// @param out_len Receives the byte length of the populated address.
/// @return `true` if @p in has a valid family, `false` otherwise.
bool to_posix_addr(const TuliaSockAddr& in, sockaddr_storage& out, socklen_t& out_len) noexcept {
  std::memset(&out, 0, sizeof(out));
  if (in.family == 4) {
    auto* v4 = reinterpret_cast<sockaddr_in*>(&out);
    v4->sin_family = AF_INET;
    v4->sin_port = htons(in.port);
    std::memcpy(&v4->sin_addr, in.addr, 4);
    out_len = sizeof(sockaddr_in);
    return true;
  }
  if (in.family == 6) {
    auto* v6 = reinterpret_cast<sockaddr_in6*>(&out);
    v6->sin6_family = AF_INET6;
    v6->sin6_port = htons(in.port);
    v6->sin6_scope_id = in.scope_id;
    std::memcpy(&v6->sin6_addr, in.addr, 16);
    out_len = sizeof(sockaddr_in6);
    return true;
  }
  return false;
}

/// @brief Converts a POSIX `sockaddr_storage` into a `TuliaSockAddr`.
/// @param in POSIX socket address.
/// @param out Receives the converted Tulia socket address.
/// @return `true` if @p in is IPv4 or IPv6, `false` otherwise.
bool from_posix_addr(const sockaddr_storage& in, TuliaSockAddr& out) noexcept {
  std::memset(&out, 0, sizeof(out));
  if (in.ss_family == AF_INET) {
    const auto* v4 = reinterpret_cast<const sockaddr_in*>(&in);
    out.family = 4;
    out.port = ntohs(v4->sin_port);
    std::memcpy(out.addr, &v4->sin_addr, 4);
    return true;
  }
  if (in.ss_family == AF_INET6) {
    const auto* v6 = reinterpret_cast<const sockaddr_in6*>(&in);
    out.family = 6;
    out.port = ntohs(v6->sin6_port);
    out.scope_id = v6->sin6_scope_id;
    std::memcpy(out.addr, &v6->sin6_addr, 16);
    return true;
  }
  return false;
}

#if !defined(__linux__) || !defined(SOCK_NONBLOCK) || !defined(SOCK_CLOEXEC)
/// @brief Sets `O_NONBLOCK` and `FD_CLOEXEC` on platforms without `SOCK_NONBLOCK`/`accept4`.
/// @param fd Socket descriptor.
void ensure_nonblock_cloexec(int fd) noexcept {
  const int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags >= 0 && (flags & O_NONBLOCK) == 0)
    (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  const int fdflags = ::fcntl(fd, F_GETFD, 0);
  if (fdflags >= 0 && (fdflags & FD_CLOEXEC) == 0)
    (void)::fcntl(fd, F_SETFD, fdflags | FD_CLOEXEC);
}
#endif

/// @brief Opens a non-blocking, close-on-exec socket of the given family and type.
/// @param family `4` for IPv4, `6` for IPv6.
/// @param type `SOCK_STREAM` or `SOCK_DGRAM`.
/// @return Non-negative descriptor, or `-errno`.
int open_socket(std::uint8_t family, int type) noexcept {
  if (fault::should_fail(fault::Kind::Fd))
    return -EMFILE;
  const int af = (family == 6) ? AF_INET6 : (family == 4 ? AF_INET : -1);
  if (af < 0)
    return -EINVAL;
#if defined(SOCK_NONBLOCK) && defined(SOCK_CLOEXEC)
  const int fd = ::socket(af, type | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  return fd < 0 ? -errno : fd;
#else
  const int fd = ::socket(af, type, 0);
  if (fd < 0)
    return -errno;
  ensure_nonblock_cloexec(fd);
  return fd;
#endif
}

/// @brief Applies an integer `setsockopt` helper.
/// @param fd Socket descriptor.
/// @param level Protocol level.
/// @param opt Option name.
/// @param val Option value.
/// @return `0` on success, or `-errno`.
std::int32_t set_int_opt(int fd, int level, int opt, int val) noexcept {
  return ::setsockopt(fd, level, opt, &val, sizeof(val)) < 0 ? -errno : 0;
}

/// @brief Shared `recvmsg` helper for connected and unconnected UDP receives.
/// @param fd UDP descriptor.
/// @param into Destination buffer.
/// @param out_peer Optional sender address output.
/// @param out_truncated Optional truncation flag (`1` if truncated, `0` otherwise).
/// @return Bytes copied into @p into (`>= 0`), `TULIA_IO_NOT_NOW`, or `-errno`.
std::int64_t recv_datagram(int fd, std::span<std::uint8_t> into, TuliaSockAddr* out_peer,
                           std::int32_t* out_truncated) noexcept {
  sockaddr_storage peer{};
  iovec iov{};
  std::uint8_t dummy = 0;
  iov.iov_base = into.empty() ? &dummy : into.data();
  iov.iov_len = into.size();

  msghdr msg{};
  if (out_peer != nullptr) {
    msg.msg_name = &peer;
    msg.msg_namelen = sizeof(peer);
  }
  msg.msg_iov = &iov;
  msg.msg_iovlen = 1;

  for (;;) {
    const ssize_t n = ::recvmsg(fd, &msg, 0);
    if (n >= 0) {
      if (out_truncated != nullptr)
        *out_truncated = (msg.msg_flags & MSG_TRUNC) != 0 ? 1 : 0;
      if (out_peer != nullptr) {
        if (!from_posix_addr(peer, *out_peer))
          return -EAFNOSUPPORT;
      }
      return static_cast<std::int64_t>(n);
    }
    if (errno == EINTR)
      continue;
    if (errno == EAGAIN) // on Linux and macOS, also EWOULDBLOCK
      return TULIA_IO_NOT_NOW;
    return -errno;
  }
}

/// @brief Flags for `send` / `sendto` to avoid `SIGPIPE`.
constexpr int kSendFlags =
#if defined(MSG_NOSIGNAL)
    MSG_NOSIGNAL;
#else
    0;
#endif

} // namespace

std::int32_t net_tcp_listen(const TuliaSockAddr& addr, std::int32_t backlog, int& out_fd) noexcept {
  sockaddr_storage sa{};
  socklen_t salen = 0;
  if (!to_posix_addr(addr, sa, salen))
    return -EINVAL;
  const int fd = open_socket(addr.family, SOCK_STREAM);
  if (fd < 0)
    return fd;
  (void)set_int_opt(fd, SOL_SOCKET, SO_REUSEADDR, 1);
  if (addr.family == 6) {
    if (const std::int32_t err = set_int_opt(fd, IPPROTO_IPV6, IPV6_V6ONLY, 1); err != 0) {
      (void)::close(fd);
      return err;
    }
  }
  if (::bind(fd, reinterpret_cast<const sockaddr*>(&sa), salen) < 0) {
    const int err = -errno;
    (void)::close(fd);
    return err;
  }
  if (::listen(fd, backlog > 0 ? backlog : 128) < 0) {
    const int err = -errno;
    (void)::close(fd);
    return err;
  }
  out_fd = fd;
  return 0;
}

std::int32_t net_tcp_try_accept(int fd, int& out_fd, TuliaSockAddr* out_peer) noexcept {
  if (fault::should_fail(fault::Kind::Fd))
    return -EMFILE;
  for (;;) {
    sockaddr_storage peer{};
    socklen_t len = sizeof(peer);
#if defined(__linux__)
    const int cfd =
        ::accept4(fd, reinterpret_cast<sockaddr*>(&peer), &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
#else
    const int cfd = ::accept(fd, reinterpret_cast<sockaddr*>(&peer), &len);
#endif
    if (cfd >= 0) {
#if !defined(__linux__)
      ensure_nonblock_cloexec(cfd);
#endif
      (void)set_int_opt(cfd, IPPROTO_TCP, TCP_NODELAY, 1);
      if (out_peer != nullptr) {
        if (!from_posix_addr(peer, *out_peer)) {
          (void)::close(cfd);
          return -EAFNOSUPPORT;
        }
      }
      out_fd = cfd;
      return 0;
    }
    if (errno == EINTR || errno == ECONNABORTED)
      continue;
    if (errno == EAGAIN) // on Linux and macOS, also EWOULDBLOCK
      return 1;
    return -errno;
  }
}

std::int32_t net_tcp_connect_start(const TuliaSockAddr& addr, int& out_fd,
                                   bool& out_connected) noexcept {
  sockaddr_storage sa{};
  socklen_t salen = 0;
  if (!to_posix_addr(addr, sa, salen))
    return -EINVAL;
  const int fd = open_socket(addr.family, SOCK_STREAM);
  if (fd < 0)
    return fd;
  (void)set_int_opt(fd, IPPROTO_TCP, TCP_NODELAY, 1);
  for (;;) {
    const int rc = ::connect(fd, reinterpret_cast<const sockaddr*>(&sa), salen);
    if (rc == 0) {
      out_fd = fd;
      out_connected = true;
      return 0;
    }
    if (errno == EINTR)
      continue;
    if (errno == EINPROGRESS) {
      out_fd = fd;
      out_connected = false;
      return 0;
    }
    const int err = -errno;
    (void)::close(fd);
    return err;
  }
}

std::int32_t net_tcp_connect_result(int fd) noexcept {
  int so_err = 0;
  socklen_t len = sizeof(so_err);
  if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &len) < 0)
    return -errno;
  if (so_err != 0)
    return -so_err;
  // Verify the peer is actually attached; a spurious write wakeup can see SO_ERROR == 0 early.
  sockaddr_storage peer{};
  socklen_t plen = sizeof(peer);
  if (::getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &plen) < 0) {
    if (errno == ENOTCONN)
      return 1;
    return -errno;
  }
  return 0;
}

std::int32_t net_shutdown(int fd, std::int32_t how) noexcept {
  int posix_how = SHUT_WR;
  if (how == TULIA_NET_SHUT_RD)
    posix_how = SHUT_RD;
  else if (how == TULIA_NET_SHUT_WR)
    posix_how = SHUT_WR;
  else if (how == TULIA_NET_SHUT_RDWR)
    posix_how = SHUT_RDWR;
  else
    return -EINVAL;
  return ::shutdown(fd, posix_how) < 0 ? -errno : 0;
}

std::int32_t net_local_addr(int fd, TuliaSockAddr& out_addr) noexcept {
  sockaddr_storage sa{};
  socklen_t len = sizeof(sa);
  if (::getsockname(fd, reinterpret_cast<sockaddr*>(&sa), &len) < 0)
    return -errno;
  return from_posix_addr(sa, out_addr) ? 0 : -EAFNOSUPPORT;
}

std::int32_t net_peer_addr(int fd, TuliaSockAddr& out_addr) noexcept {
  sockaddr_storage sa{};
  socklen_t len = sizeof(sa);
  if (::getpeername(fd, reinterpret_cast<sockaddr*>(&sa), &len) < 0)
    return -errno;
  return from_posix_addr(sa, out_addr) ? 0 : -EAFNOSUPPORT;
}

std::int32_t net_set_option(int fd, std::int32_t option, std::int32_t value) noexcept {
  const int v = value;
  switch (option) {
  case TULIA_NET_OPT_REUSEADDR:
    return set_int_opt(fd, SOL_SOCKET, SO_REUSEADDR, v);
  case TULIA_NET_OPT_NODELAY:
    return set_int_opt(fd, IPPROTO_TCP, TCP_NODELAY, v);
  case TULIA_NET_OPT_REUSEPORT:
    return set_int_opt(fd, SOL_SOCKET, SO_REUSEPORT, v);
  case TULIA_NET_OPT_V6ONLY:
    return set_int_opt(fd, IPPROTO_IPV6, IPV6_V6ONLY, v);
  default:
    return -EINVAL;
  }
}

std::int32_t net_udp_bind(const TuliaSockAddr& addr, int& out_fd) noexcept {
  sockaddr_storage sa{};
  socklen_t salen = 0;
  if (!to_posix_addr(addr, sa, salen))
    return -EINVAL;
  const int fd = open_socket(addr.family, SOCK_DGRAM);
  if (fd < 0)
    return fd;
  if (addr.family == 6) {
    if (const std::int32_t err = set_int_opt(fd, IPPROTO_IPV6, IPV6_V6ONLY, 1); err != 0) {
      (void)::close(fd);
      return err;
    }
  }
  if (::bind(fd, reinterpret_cast<const sockaddr*>(&sa), salen) < 0) {
    const int err = -errno;
    (void)::close(fd);
    return err;
  }
  out_fd = fd;
  return 0;
}

std::int32_t net_udp_connect(int fd, const TuliaSockAddr& addr) noexcept {
  sockaddr_storage sa{};
  socklen_t salen = 0;
  if (!to_posix_addr(addr, sa, salen))
    return -EINVAL;
  for (;;) {
    if (::connect(fd, reinterpret_cast<const sockaddr*>(&sa), salen) == 0)
      return 0;
    if (errno == EINTR)
      continue;
    return -errno;
  }
}

std::int64_t net_udp_try_send(int fd, std::span<const std::uint8_t> data) noexcept {
  const fault::WriteAction action = fault::check_write(data.size());
  if (action == fault::WriteAction::Fail)
    return -ENOSPC;
  const std::size_t count = action == fault::WriteAction::Partial ? data.size() / 2U : data.size();
  const std::uint8_t dummy = 0;
  const void* const ptr = data.empty() ? &dummy : data.data();
  for (;;) {
    const ssize_t n = ::send(fd, ptr, count, kSendFlags);
    if (n >= 0)
      return static_cast<std::int64_t>(n);
    if (errno == EINTR)
      continue;
    if (errno == EAGAIN)
      return TULIA_IO_NOT_NOW;
    return -errno;
  }
}

std::int64_t net_udp_try_recv(int fd, std::span<std::uint8_t> into,
                              std::int32_t* out_truncated) noexcept {
  return recv_datagram(fd, into, nullptr, out_truncated);
}

std::int64_t net_udp_try_send_to(int fd, std::span<const std::uint8_t> data,
                                 const TuliaSockAddr& addr) noexcept {
  sockaddr_storage sa{};
  socklen_t salen = 0;
  if (!to_posix_addr(addr, sa, salen))
    return -EINVAL;
  const fault::WriteAction action = fault::check_write(data.size());
  if (action == fault::WriteAction::Fail)
    return -ENOSPC;
  const std::size_t count = action == fault::WriteAction::Partial ? data.size() / 2U : data.size();
  const std::uint8_t dummy = 0;
  const void* const ptr = data.empty() ? &dummy : data.data();
  for (;;) {
    const ssize_t n =
        ::sendto(fd, ptr, count, kSendFlags, reinterpret_cast<const sockaddr*>(&sa), salen);
    if (n >= 0)
      return static_cast<std::int64_t>(n);
    if (errno == EINTR)
      continue;
    if (errno == EAGAIN)
      return TULIA_IO_NOT_NOW;
    return -errno;
  }
}

std::int64_t net_udp_try_recv_from(int fd, std::span<std::uint8_t> into, TuliaSockAddr* out_peer,
                                   std::int32_t* out_truncated) noexcept {
  return recv_datagram(fd, into, out_peer, out_truncated);
}

} // namespace tulia::rt
