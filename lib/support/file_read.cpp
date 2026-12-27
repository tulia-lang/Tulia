/// @file
/// @brief Implementation of bounded, pre-sized file and stream reading.

#include "tulia/support/file_read.hpp"

#include "tulia/support/format.hpp"
#include "tulia/support/oom.hpp"

#include <array>
#include <charconv>
#include <climits>
#include <cstddef>
#include <fstream>
#include <system_error>

namespace tulia::support {

namespace {

/// @brief Formats an error message when a file or stream exceeds `max_bytes`.
/// @param label File path or stream name.
/// @param actual_bytes Observed byte count (or lower bound when streaming).
/// @param max_bytes Configured limit in bytes.
/// @param exact Whether @p actual_bytes is the exact file size.
/// @return Actionable error message naming `--file-size-limit`.
std::string too_large_message(std::string_view label, std::uintmax_t actual_bytes,
                              std::uintmax_t max_bytes, bool exact) {
  if (exact)
    return format("'{}' is {} bytes, exceeding the file-size limit of {} bytes "
                  "(pass '--file-size-limit=<size>' to raise it)",
                  label, actual_bytes, max_bytes);
  return format("'{}' exceeds the file-size limit of {} bytes "
                "(pass '--file-size-limit=<size>' to raise it)",
                label, max_bytes);
}

} // namespace

std::optional<std::uintmax_t> parse_byte_size(std::string_view text) noexcept {
  if (text.empty())
    return std::nullopt;
  std::uintmax_t unit = 1;
  switch (text.back()) {
  case 'K':
    unit = 1ULL << 10U;
    break;
  case 'M':
    unit = 1ULL << 20U;
    break;
  case 'G':
    unit = 1ULL << 30U;
    break;
  case 'T':
    unit = 1ULL << 40U;
    break;
  default:
    break;
  }
  if (unit != 1)
    text.remove_suffix(1);
  std::uintmax_t number = 0;
  const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), number);
  if (ec != std::errc() || end != text.data() + text.size() || text.empty() ||
      number > UINTMAX_MAX / unit)
    return std::nullopt;
  return number * unit;
}

std::expected<std::string, std::string>
read_stream_bounded(std::istream& in, std::string_view label, std::uintmax_t max_bytes) {
  const ScopedOomContext oom("reading", label);
  std::string content;
  std::array<char, 65536> chunk{};
  while (in) {
    in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    const auto got = static_cast<std::size_t>(in.gcount());
    if (got == 0)
      break;
    if (max_bytes > 0 && (got > max_bytes || content.size() > max_bytes - got))
      return std::unexpected(too_large_message(label, content.size() + got, max_bytes, false));
    content.append(chunk.data(), got);
  }
  if (in.bad())
    return std::unexpected(format("failed to read '{}'", label));
  return content;
}

std::expected<std::string, std::string> read_file_bounded(const std::filesystem::path& path,
                                                          std::uintmax_t max_bytes) {
  const std::string path_str = path.string();
  const ScopedOomContext oom("reading", path_str);

  // Reading a directory as a stream fails with an exception or badbit.
  std::error_code ec;
  if (std::filesystem::is_directory(path, ec))
    return std::unexpected(format("'{}' is a directory; name a .tul file in it", path_str));

  std::ifstream file(path, std::ios::binary);
  if (!file)
    return std::unexpected(format("failed to open '{}'", path_str));

  std::error_code size_ec;
  const bool is_reg = std::filesystem::is_regular_file(path, size_ec) && !size_ec;
  if (is_reg) {
    const std::uintmax_t size = std::filesystem::file_size(path, size_ec);
    if (!size_ec) {
      if (max_bytes > 0 && size > max_bytes)
        return std::unexpected(too_large_message(path_str, size, max_bytes, true));
      if (size == 0)
        return std::string{};
      std::string content(static_cast<std::size_t>(size), '\0');
      file.read(content.data(), static_cast<std::streamsize>(size));
      if (file.bad())
        return std::unexpected(format("failed to read '{}'", path_str));
      content.resize(static_cast<std::size_t>(file.gcount()));
      return content;
    }
  }
  return read_stream_bounded(file, path_str, max_bytes);
}

} // namespace tulia::support
