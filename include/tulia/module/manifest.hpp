/// @file
/// @brief Zero-dependency `tulia.toml` project manifest parser.

#ifndef TULIA_MODULE_MANIFEST_HPP
#define TULIA_MODULE_MANIFEST_HPP

#include "tulia/module/version.hpp"

#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// @brief Project manifests, directory-as-module discovery, and `.tulia.mod` caches.
namespace tulia::module {

/// @brief Options that change the code, as `[build]` or a `[profile.<name>]` sets them.
struct BuildSettings {
  std::optional<std::string> target_cpu; ///< `target-cpu`.
  std::optional<int> opt_level;          ///< `opt-level`, 0 to 3.
  std::optional<std::string> trace;      ///< `trace`: none, names, or lines.
  std::optional<bool> overflow_checks;   ///< `overflow-checks`.
  std::optional<bool> frame_pointers;    ///< `frame-pointers`.
  std::string inherits;                  ///< `inherits`, profiles only; empty for none.
};

/// @brief Parsed contents of a `tulia.toml` workspace/package manifest.
struct Manifest {
  std::string package_name; ///< `[package] name` identifier.
  /// Optional `[package] tulia` version the project was written for (e.g. `"0.1"` or `"0.1.2"`).
  std::optional<TuliaVersion> tulia_version;
  /// `[package] entry`: the program or its directory, relative to the manifest; empty for none.
  std::string entry;
  std::vector<std::string> search_paths; ///< `[paths] roots = [...]`: more places for `@self/...`.
  std::map<std::string, std::string> deps; ///< `[dependencies] name = "path_or_ver"`.
  std::string cache_dir;   ///< `[cache] dir`, relative to the manifest; empty for none.
  std::string cache_limit; ///< `[cache] limit`, such as `2G`; empty for none.
  BuildSettings build;     ///< `[build]`: defaults for every command and profile.
  std::map<std::string, BuildSettings> profiles; ///< `[profile.<name>]`, by name.
};

/// @brief Parses a `tulia.toml` document from an in-memory string.
/// @param content Raw TOML source text.
/// @return Parsed Manifest on success, or a line-annotated error message.
[[nodiscard]] std::expected<Manifest, std::string> parse_manifest(std::string_view content);

/// @brief Loads and parses a `tulia.toml` file from disk without throwing exceptions.
/// @param path Path to `tulia.toml`.
/// @return Parsed Manifest on success, or an I/O / parse error message.
[[nodiscard]] std::expected<Manifest, std::string>
load_manifest_file(const std::filesystem::path& path);

} // namespace tulia::module

#endif // TULIA_MODULE_MANIFEST_HPP
