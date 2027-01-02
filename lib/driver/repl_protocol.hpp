/// @file
/// @brief Length-prefixed binary IPC framing between the REPL compiler and session child process.

#ifndef TULIA_LIB_DRIVER_REPL_PROTOCOL_HPP
#define TULIA_LIB_DRIVER_REPL_PROTOCOL_HPP

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace tulia::driver::repl {

/// @brief Wire message tag for compiler <-> session IPC frames.
enum class MsgKind : std::uint8_t {
  AllocSlot = 1,    ///< Parent -> Child: allocate fixed heap storage & bind symbols.
  LoadObject = 2,   ///< Parent -> Child: load an in-memory `.o` buffer into `LLJIT`.
  BindSlotDtor = 3, ///< Parent -> Child: attach a JIT destructor symbol to an allocated slot.
  RunLine = 4,      ///< Parent -> Child: execute a compiled line entry on the `Scheduler`.
  Shutdown = 5,     ///< Parent -> Child: cancel tasks, run destructors, and exit cleanly.
  DropSlot = 6,     ///< Parent -> Child: immediately run a single slot's destructor and mark dead.
  SetLine = 7,      ///< Parent -> Child: set current REPL line number for task attribution.
  CancelLine = 8,   ///< Control Parent -> Child: cancel only the currently running line's task.
  ListTasks = 9,    ///< Control Parent -> Child: list all live tracked tasks.
  InspectTask = 10, ///< Control Parent -> Child: inspect one live tracked task by ID.
  CancelTask = 11,  ///< Control Parent -> Child: cancel one live tracked task by ID.
  BeginLayer = 12,  ///< Parent -> Child: modules loaded from now on replace older ones.
  Ok = 100,         ///< Child -> Parent: request succeeded with optional small payload.
  Err = 101,        ///< Child -> Parent: request failed with an error string.
  LineResult = 102, ///< Child -> Parent: line completed with status, display text, and cancel flag.
  ShutdownAck = 103, ///< Child -> Parent: session shutdown finished with optional task summary.
  TaskList = 104,    ///< Control Child -> Parent: serialized list of live tasks.
  TaskDetail = 105,  ///< Control Child -> Parent: serialized detail for one task.
};

/// @brief One decoded IPC frame.
struct Frame {
  MsgKind kind = MsgKind::Ok;     ///< Message tag.
  std::vector<std::byte> payload; ///< Raw payload bytes.
};

/// @brief Binary serializer for IPC frame payloads.
class Writer {
public:
  /// @brief Appends a single byte.
  /// @param v Byte value.
  void write_u8(std::uint8_t v);

  /// @brief Appends a little-endian 32-bit unsigned integer.
  /// @param v Integer value.
  void write_u32(std::uint32_t v);

  /// @brief Appends a little-endian 64-bit unsigned integer.
  /// @param v Integer value.
  void write_u64(std::uint64_t v);

  /// @brief Appends a little-endian 64-bit signed integer.
  /// @param v Integer value.
  void write_i64(std::int64_t v);

  /// @brief Appends a length-prefixed UTF-8 string.
  /// @param s String view.
  void write_str(std::string_view s);

  /// @brief Appends a length-prefixed byte span.
  /// @param data Raw bytes.
  void write_bytes(std::span<const std::byte> data);

  /// @brief Returns the accumulated payload bytes.
  /// @return View of serialized payload.
  [[nodiscard]] std::span<const std::byte> bytes() const noexcept {
    return buf_;
  }

  /// @brief Moves out the accumulated payload bytes.
  /// @return Owned payload buffer.
  [[nodiscard]] std::vector<std::byte> take() noexcept {
    return std::move(buf_);
  }

private:
  std::vector<std::byte> buf_;
};

/// @brief Bounds-checked binary deserializer for IPC frame payloads.
class Reader {
public:
  /// @brief Constructs a reader over @p data.
  /// @param data Payload bytes.
  explicit Reader(std::span<const std::byte> data) noexcept : data_(data) {}

  /// @brief Reads a single byte.
  /// @return Decoded byte, or an error if truncated.
  [[nodiscard]] std::expected<std::uint8_t, std::string> read_u8();

  /// @brief Reads a little-endian 32-bit unsigned integer.
  /// @return Decoded integer, or an error if truncated.
  [[nodiscard]] std::expected<std::uint32_t, std::string> read_u32();

  /// @brief Reads a little-endian 64-bit unsigned integer.
  /// @return Decoded integer, or an error if truncated.
  [[nodiscard]] std::expected<std::uint64_t, std::string> read_u64();

  /// @brief Reads a little-endian 64-bit signed integer.
  /// @return Decoded integer, or an error if truncated.
  [[nodiscard]] std::expected<std::int64_t, std::string> read_i64();

  /// @brief Reads a length-prefixed string.
  /// @return Decoded string, or an error if truncated.
  [[nodiscard]] std::expected<std::string, std::string> read_str();

  /// @brief Reads a length-prefixed byte vector.
  /// @return Decoded bytes, or an error if truncated.
  [[nodiscard]] std::expected<std::vector<std::byte>, std::string> read_bytes();

private:
  std::span<const std::byte> data_;
  std::size_t pos_ = 0;
};

/// @brief Writes a length-prefixed frame to file descriptor @p fd.
/// @param fd Destination pipe descriptor.
/// @param kind Message tag.
/// @param payload Serialized payload bytes.
/// @return Empty expected on success, or an I/O error message.
[[nodiscard]] std::expected<void, std::string> send_frame(int fd, MsgKind kind,
                                                          std::span<const std::byte> payload = {});

/// @brief Reads one length-prefixed frame from file descriptor @p fd.
/// @param fd Source pipe descriptor.
/// @return Decoded frame, or an error string (`"eof"` when the peer closed the pipe cleanly).
[[nodiscard]] std::expected<Frame, std::string> recv_frame(int fd);

} // namespace tulia::driver::repl

#endif // TULIA_LIB_DRIVER_REPL_PROTOCOL_HPP
