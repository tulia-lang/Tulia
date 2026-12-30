/// @file
/// @brief Parsing and comparison of Tulia release versions (`"0.1"`, `"0.1.2"`).

#ifndef TULIA_MODULE_VERSION_HPP
#define TULIA_MODULE_VERSION_HPP

#include <compare>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace tulia::module {

/// @brief Parsed Tulia version (`major.minor` or `major.minor.patch`).
struct TuliaVersion {
  std::uint32_t major = 0; ///< Major version component.
  std::uint32_t minor = 0; ///< Minor version component.
  std::uint32_t patch = 0; ///< Patch version component (`0` when omitted).
  bool has_patch = false;  ///< `true` when the source spelling included `.patch`.

  /// @brief Formats the version back to text (`"0.1"` or `"0.1.2"`).
  /// @return Canonical string representation preserving whether a patch was specified.
  [[nodiscard]] std::string to_string() const;

  /// @brief Compares numeric version components (`0.10` is greater than `0.9`).
  /// @param other Right-hand version.
  /// @return Strong ordering over `(major, minor, patch)`.
  [[nodiscard]] constexpr std::strong_ordering
  operator<=>(const TuliaVersion& other) const noexcept {
    if (const auto c = major <=> other.major; c != 0)
      return c;
    if (const auto c = minor <=> other.minor; c != 0)
      return c;
    return patch <=> other.patch;
  }

  /// @brief Checks numeric equality over `(major, minor, patch)`.
  /// @param other Right-hand version.
  /// @return `true` when major, minor, and patch match.
  [[nodiscard]] constexpr bool operator==(const TuliaVersion& other) const noexcept {
    return major == other.major && minor == other.minor && patch == other.patch;
  }
};

/// @brief Parses a Tulia version string of the form `major.minor` or `major.minor.patch`.
/// @param text Raw version string (e.g. `"0.1"` or `"0.1.2"`).
/// @return Parsed TuliaVersion, or an explanation of what is malformed.
[[nodiscard]] std::expected<TuliaVersion, std::string> parse_tulia_version(std::string_view text);

/// @brief Reports whether @p compiler is older than the requirement @p required.
/// @param compiler Running compiler version.
/// @param required Version written in a project's `tulia.toml`.
/// @return `true` when @p compiler cannot satisfy @p required.
[[nodiscard]] constexpr bool is_compiler_older(const TuliaVersion& compiler,
                                               const TuliaVersion& required) noexcept {
  return compiler < required;
}

/// @brief Reports whether @p compiler is a newer release than @p required in a pre-1.0 series where
///        breaking changes may have occurred.
/// @param compiler Running compiler version.
/// @param required Version written in a project's `tulia.toml`.
/// @return `true` when a diagnostic note should mention the project's declared Tulia version.
[[nodiscard]] constexpr bool is_newer_breaking_release(const TuliaVersion& compiler,
                                                       const TuliaVersion& required) noexcept {
  if (required.major == 0)
    return compiler.major > 0 || compiler.minor > required.minor;
  return false;
}

} // namespace tulia::module

#endif // TULIA_MODULE_VERSION_HPP
