/// @file
/// @brief Implementation of length-prefixed binary IPC framing for the REPL session.

#include "repl_protocol.hpp"

#include "tulia/support/format.hpp"

#include <cerrno>
#include <cstring>
#include <unistd.h>

namespace tulia::driver::repl {

namespace {

/// @brief Maximum accepted frame payload size (64 MiB).
constexpr std::uint32_t kMaxFrameBytes = 64U * 1024U * 1024U;

/// @brief Writes exactly @p len bytes to @p fd, retrying on `EINTR`.
/// @param fd Destination file descriptor.
/// @param buf Source bytes.
/// @param len Byte count.
/// @return Empty expected on success, or an error string.
std::expected<void, std::string> write_exact(int fd, const void* buf, std::size_t len) {
  const auto* p = static_cast<const std::uint8_t*>(buf);
  std::size_t done = 0;
  while (done < len) {
    const ssize_t n = ::write(fd, p + done, len - done);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      return std::unexpected(support::format("ipc write failed: {}", std::strerror(errno)));
    }
    if (n == 0)
      return std::unexpected("ipc write returned 0");
    done += static_cast<std::size_t>(n);
  }
  return {};
}

/// @brief Reads exactly @p len bytes from @p fd, retrying on `EINTR`.
/// @param fd Source file descriptor.
/// @param buf Destination buffer.
/// @param len Byte count.
/// @param eof_at_start If `true`, reaching EOF before reading any byte returns `"eof"`.
/// @return Empty expected on success, or an error string.
std::expected<void, std::string> read_exact(int fd, void* buf, std::size_t len, bool eof_at_start) {
  auto* p = static_cast<std::uint8_t*>(buf);
  std::size_t done = 0;
  while (done < len) {
    const ssize_t n = ::read(fd, p + done, len - done);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      return std::unexpected(support::format("ipc read failed: {}", std::strerror(errno)));
    }
    if (n == 0) {
      if (done == 0 && eof_at_start)
        return std::unexpected("eof");
      return std::unexpected("ipc peer closed mid-frame");
    }
    done += static_cast<std::size_t>(n);
  }
  return {};
}

} // namespace

void Writer::write_u8(std::uint8_t v) {
  buf_.push_back(static_cast<std::byte>(v));
}

void Writer::write_u32(std::uint32_t v) {
  for (int i = 0; i < 4; ++i)
    buf_.push_back(static_cast<std::byte>((v >> (i * 8)) & 0xFFU));
}

void Writer::write_u64(std::uint64_t v) {
  for (int i = 0; i < 8; ++i)
    buf_.push_back(static_cast<std::byte>((v >> (i * 8)) & 0xFFU));
}

void Writer::write_i64(std::int64_t v) {
  write_u64(static_cast<std::uint64_t>(v));
}

void Writer::write_str(std::string_view s) {
  write_u32(static_cast<std::uint32_t>(s.size()));
  const std::size_t old = buf_.size();
  buf_.resize(old + s.size());
  if (!s.empty())
    std::memcpy(buf_.data() + old, s.data(), s.size());
}

void Writer::write_bytes(std::span<const std::byte> data) {
  write_u32(static_cast<std::uint32_t>(data.size()));
  const std::size_t old = buf_.size();
  buf_.resize(old + data.size());
  if (!data.empty())
    std::memcpy(buf_.data() + old, data.data(), data.size());
}

std::expected<std::uint8_t, std::string> Reader::read_u8() {
  if (pos_ + 1 > data_.size())
    return std::unexpected("ipc frame truncated (u8)");
  return static_cast<std::uint8_t>(data_[pos_++]);
}

std::expected<std::uint32_t, std::string> Reader::read_u32() {
  if (pos_ + 4 > data_.size())
    return std::unexpected("ipc frame truncated (u32)");
  std::uint32_t v = 0;
  for (int i = 0; i < 4; ++i)
    v |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(data_[pos_++])) << (i * 8);
  return v;
}

std::expected<std::uint64_t, std::string> Reader::read_u64() {
  if (pos_ + 8 > data_.size())
    return std::unexpected("ipc frame truncated (u64)");
  std::uint64_t v = 0;
  for (int i = 0; i < 8; ++i)
    v |= static_cast<std::uint64_t>(static_cast<std::uint8_t>(data_[pos_++])) << (i * 8);
  return v;
}

std::expected<std::int64_t, std::string> Reader::read_i64() {
  auto u = read_u64();
  if (!u)
    return std::unexpected(u.error());
  return static_cast<std::int64_t>(*u);
}

std::expected<std::string, std::string> Reader::read_str() {
  auto len = read_u32();
  if (!len)
    return std::unexpected(len.error());
  if (*len > data_.size() - pos_)
    return std::unexpected("ipc frame truncated (str)");
  std::string s(*len, '\0');
  if (*len > 0)
    std::memcpy(s.data(), data_.data() + pos_, *len);
  pos_ += *len;
  return s;
}

std::expected<std::vector<std::byte>, std::string> Reader::read_bytes() {
  auto len = read_u32();
  if (!len)
    return std::unexpected(len.error());
  if (*len > data_.size() - pos_)
    return std::unexpected("ipc frame truncated (bytes)");
  std::vector<std::byte> out(*len);
  if (*len > 0)
    std::memcpy(out.data(), data_.data() + pos_, *len);
  pos_ += *len;
  return out;
}

std::expected<void, std::string> send_frame(int fd, MsgKind kind,
                                            std::span<const std::byte> payload) {
  if (payload.size() > kMaxFrameBytes)
    return std::unexpected("ipc frame exceeds maximum size");
  std::uint8_t header[5];
  const auto len = static_cast<std::uint32_t>(payload.size());
  header[0] = static_cast<std::uint8_t>(len & 0xFFU);
  header[1] = static_cast<std::uint8_t>((len >> 8U) & 0xFFU);
  header[2] = static_cast<std::uint8_t>((len >> 16U) & 0xFFU);
  header[3] = static_cast<std::uint8_t>((len >> 24U) & 0xFFU);
  header[4] = static_cast<std::uint8_t>(kind);
  if (auto r = write_exact(fd, header, sizeof(header)); !r)
    return r;
  if (!payload.empty()) {
    if (auto r = write_exact(fd, payload.data(), payload.size()); !r)
      return r;
  }
  return {};
}

std::expected<Frame, std::string> recv_frame(int fd) {
  std::uint8_t header[5];
  if (auto r = read_exact(fd, header, sizeof(header), /*eof_at_start=*/true); !r)
    return std::unexpected(r.error());
  const std::uint32_t len = static_cast<std::uint32_t>(header[0]) |
                            (static_cast<std::uint32_t>(header[1]) << 8U) |
                            (static_cast<std::uint32_t>(header[2]) << 16U) |
                            (static_cast<std::uint32_t>(header[3]) << 24U);
  if (len > kMaxFrameBytes)
    return std::unexpected("ipc frame exceeds maximum size");
  Frame frame;
  frame.kind = static_cast<MsgKind>(header[4]);
  frame.payload.resize(len);
  if (len > 0) {
    if (auto r = read_exact(fd, frame.payload.data(), len, /*eof_at_start=*/false); !r)
      return std::unexpected(r.error());
  }
  return frame;
}

} // namespace tulia::driver::repl
