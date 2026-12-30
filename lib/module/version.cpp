/// @file
/// @brief Implementation of Tulia release version parsing and formatting.

#include "tulia/module/version.hpp"

#include "tulia/support/format.hpp"

#include <charconv>

namespace tulia::module {

namespace {

/// @brief Parses one non-negative decimal version component without leading zeros.
/// @param part Component slice.
/// @param out Destination integer.
/// @return Empty expected on success, or an error message.
std::expected<void, std::string> parse_part(std::string_view part, std::uint32_t& out) {
  if (part.empty())
    return std::unexpected(std::string("empty version component"));
  for (char c : part) {
    if (c < '0' || c > '9')
      return std::unexpected(support::format("expected digits, got '{}'", part));
  }
  if (part.size() > 1 && part.front() == '0')
    return std::unexpected(support::format("leading zero in '{}'", part));
  const auto [ptr, ec] = std::from_chars(part.data(), part.data() + part.size(), out);
  if (ec != std::errc{} || ptr != part.data() + part.size())
    return std::unexpected(support::format("version number '{}' is out of range", part));
  return {};
}

} // namespace

std::string TuliaVersion::to_string() const {
  if (has_patch)
    return support::format("{}.{}.{}", major, minor, patch);
  return support::format("{}.{}", major, minor);
}

std::expected<TuliaVersion, std::string> parse_tulia_version(std::string_view text) {
  if (text.empty())
    return std::unexpected(std::string("version cannot be empty; write e.g. \"0.1\""));

  const std::size_t dot1 = text.find('.');
  if (dot1 == std::string_view::npos)
    return std::unexpected(
        support::format("expected 'major.minor' or 'major.minor.patch', got '{}'", text));

  TuliaVersion ver;
  if (auto ok = parse_part(text.substr(0, dot1), ver.major); !ok)
    return std::unexpected(ok.error());

  const std::size_t dot2 = text.find('.', dot1 + 1);
  if (dot2 == std::string_view::npos) {
    if (auto ok = parse_part(text.substr(dot1 + 1), ver.minor); !ok)
      return std::unexpected(ok.error());
    return ver;
  }

  if (text.find('.', dot2 + 1) != std::string_view::npos) {
    return std::unexpected(
        support::format("expected 'major.minor' or 'major.minor.patch', got '{}'", text));
  }

  if (auto ok = parse_part(text.substr(dot1 + 1, dot2 - dot1 - 1), ver.minor); !ok)
    return std::unexpected(ok.error());
  if (auto ok = parse_part(text.substr(dot2 + 1), ver.patch); !ok)
    return std::unexpected(ok.error());
  ver.has_patch = true;
  return ver;
}

} // namespace tulia::module
