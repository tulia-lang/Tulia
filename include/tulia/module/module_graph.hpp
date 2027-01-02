/// @file
/// @brief Directory-as-module discovery and acyclic import DAG resolution.

#ifndef TULIA_MODULE_MODULE_GRAPH_HPP
#define TULIA_MODULE_MODULE_GRAPH_HPP

#include "tulia/module/lockfile.hpp"
#include "tulia/module/manifest.hpp"
#include "tulia/module/version.hpp"

#include <expected>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace tulia::module {

/// @brief Single module node representing a directory of `.tul` files sharing one namespace.
struct ModuleNode {
  std::string name = {}; ///< Slash-separated canonical module path (e.g. `"@self/math"`).
  std::filesystem::path directory = {}; ///< Directory containing the module's `.tul` files.
  std::vector<std::filesystem::path> files =
      {};                                ///< Sorted list of `.tul` source files in `directory`.
  std::vector<std::string> imports = {}; ///< Direct imported module names.
};

/// @brief An import that makes it impossible to order the modules.
struct ImportError {
  std::string message; ///< What is wrong.
  std::string from;    ///< Module with the import.
  std::string to;      ///< Module it names.
};

/// @brief Resolved acyclic dependency graph of modules in topological compile order.
struct ModuleGraph {
  std::map<std::string, ModuleNode> modules; ///< All discovered modules keyed by canonical name.
  std::vector<std::string> topo_order;       ///< Leaves-first topological compilation order.
};

/// @brief Returns whether a file holds tests, which only `tulia test` compiles.
/// @param file Path or name of a file.
/// @return `true` for `*_test.tul`.
[[nodiscard]] bool is_test_file(const std::filesystem::path& file);

/// @brief Lists the `.tul` files directly inside @p dir, sorted.
/// @param dir Module directory to scan.
/// @param with_tests Whether to list test files too.
/// @return Sorted file paths on success, or a filesystem error message.
[[nodiscard]] std::expected<std::vector<std::filesystem::path>, std::string>
discover_module_files(const std::filesystem::path& dir, bool with_tests = false);

/// @brief Computes a leaves-first topological order for @p modules and rejects circular imports.
/// @param modules Map of canonical module name to ModuleNode (with `imports` populated).
/// @return Topological compile order on success, or the import that closes a cycle or names an
/// unknown module.
[[nodiscard]] std::expected<std::vector<std::string>, ImportError>
resolve_module_order(const std::map<std::string, ModuleNode>& modules);

/// @brief Configuration roots and manifests used to locate imported modules.
struct ModuleSearchConfig {
  std::filesystem::path std_root = {};     ///< Root directory containing `std/` packages.
  std::filesystem::path project_root = {}; ///< Directory containing `tulia.toml` / `tulia.lock`.
  Manifest manifest = {};                  ///< Parsed `tulia.toml` manifest.
  Lockfile lockfile = {};                  ///< Parsed `tulia.lock` third-party package map.
};

/// @brief Finds the program of a project, or the directory that has it.
/// @param cfg Project root and manifest.
/// @return What `entry` names; without it `src` if there is one, else the root. Need not exist.
[[nodiscard]] std::filesystem::path entry_of(const ModuleSearchConfig& cfg);

/// @brief Finds the directory that `@self` means.
/// @param cfg Project root and manifest.
/// @return The directory of the entry. Without a `tulia.toml` that is the project root, even if a
///         folder `src` stands beside the program.
[[nodiscard]] std::filesystem::path package_root(const ModuleSearchConfig& cfg);

/// @brief Resolves a slash-separated import path (`std/fs`, `@self/math`, `acme-crypto/hash`,
///        `@acme/my-http`) to its module directory on disk by explicit namespace:
///        `std/...` -> `<std_root>`, `@self` / `@self/...` -> current package root,
///        everything else -> packages of `tulia.lock`. `[paths] roots` hold more modules of
///        `@self`, and no other directory does. A second name for a module is an error.
/// @param import_path Slash-separated import path.
/// @param cfg Search roots, manifest, and lockfile configuration.
/// @return Existing module directory path on success, or a diagnostic error string.
[[nodiscard]] std::expected<std::filesystem::path, std::string>
resolve_import_directory(std::string_view import_path, const ModuleSearchConfig& cfg);

/// @brief A project or dependency written for an older pre-1.0 Tulia release.
struct OlderManifestNotice {
  std::string package_name; ///< Empty for the root project; dependency name otherwise.
  TuliaVersion required;    ///< Declared `[package] tulia` version.
};

/// @brief Locates the `tulia.toml` manifest of a dependency recorded in `tulia.lock`.
///
/// Checks `<root>/tulia.toml`, and when `<root>` ends in `src`, also checks `<root>/../tulia.toml`
/// so lockfiles pointing at a package's source directory still find its manifest.
/// @param pkg Lockfile package entry.
/// @param project_root Root directory of the consuming project.
/// @return Path to the manifest if found, or `std::nullopt`.
[[nodiscard]] std::optional<std::filesystem::path>
find_dependency_manifest(const LockPackage& pkg, const std::filesystem::path& project_root);

/// @brief Validates the running compiler version against the root manifest and all dependency
///        manifests referenced in `tulia.lock`.
/// @param cfg Loaded project configuration (root, manifest, lockfile).
/// @param compiler_version Version of the running `tulia` compiler.
/// @return List of manifests written for an older pre-1.0 release (used only if compilation fails),
///         or an error message if any manifest requires a newer compiler or fails to parse.
[[nodiscard]] std::expected<std::vector<OlderManifestNotice>, std::string>
check_manifest_versions(const ModuleSearchConfig& cfg, const TuliaVersion& compiler_version);

/// @brief Returns the name under which other modules import a directory.
/// @param dir Existing directory.
/// @param cfg Search roots, manifest, and lockfile.
/// @return Such as `std/io`, `@self/math` or `acme/hash`; `@self` for the directory that it stands
///         for. A directory that no import reaches is `@self/` and its path in the project.
[[nodiscard]] std::string module_name_of(const std::filesystem::path& dir,
                                         const ModuleSearchConfig& cfg);

} // namespace tulia::module

#endif // TULIA_MODULE_MODULE_GRAPH_HPP
