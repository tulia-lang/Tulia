/// @file
/// @brief Bounded, pre-sized file and stream readers and binary size parser.

#ifndef SLANG_SUPPORT_FILE_READ_HPP
#define SLANG_SUPPORT_FILE_READ_HPP

#include <cstdint>
#include <expected>
#include <filesystem>
#include <istream>
#include <optional>
#include <string>
#include <string_view>

namespace slang::support {

/// Default maximum source file size accepted by `slangc` (100 MiB).
inline constexpr std::uintmax_t kDefaultFileSizeLimit = std::uintmax_t{100} << 20U;

/// @brief Parses a byte size with an optional binary suffix (`K`, `M`, `G`, `T`).
/// @param text Size string such as `"100M"`, `"2G"`, or `"0"`.
/// @return Size in bytes, or `std::nullopt` if malformed or overflowing `uintmax_t`.
[[nodiscard]] std::optional<std::uintmax_t> parse_byte_size(std::string_view text) noexcept;

/// @brief Reads a file into a string with exact pre-allocation and an optional size cap.
///
/// Checks `std::filesystem::file_size` before allocating when possible, and also enforces
/// @p max_bytes while streaming so special files (pipes, FIFOs, `/proc`) stay bounded.
/// @param path File path to open.
/// @param max_bytes Maximum allowed bytes (`0` means unlimited).
/// @return File contents, or a human-readable error message.
[[nodiscard]] std::expected<std::string, std::string>
read_file_bounded(const std::filesystem::path& path,
                  std::uintmax_t max_bytes = kDefaultFileSizeLimit);

/// @brief Reads an input stream in fixed chunks while enforcing an optional byte cap.
/// @param in Stream to read until EOF.
/// @param label Human-readable stream name used in error messages (e.g. `"<stdin>"`).
/// @param max_bytes Maximum allowed bytes (`0` means unlimited).
/// @return Stream contents, or a human-readable error message.
[[nodiscard]] std::expected<std::string, std::string>
read_stream_bounded(std::istream& in, std::string_view label,
                    std::uintmax_t max_bytes = kDefaultFileSizeLimit);

} // namespace slang::support

#endif // SLANG_SUPPORT_FILE_READ_HPP
