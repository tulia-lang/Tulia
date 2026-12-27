/// @file
/// @brief Directory-as-module discovery and acyclic import DAG resolution.

#ifndef TULIA_MODULE_MODULE_GRAPH_HPP
#define TULIA_MODULE_MODULE_GRAPH_HPP

#include "tulia/module/lockfile.hpp"
#include "tulia/module/manifest.hpp"

#include <expected>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace tulia::module {

/// @brief Single module node representing a directory of `.tul` files sharing one namespace.
struct ModuleNode {
  std::string name = {}; ///< Dot-separated canonical module path (e.g. `"app.math"`).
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

/// @brief Resolves a dot-separated import path (`std.fs`, `app.math`, `acme_crypto.hash`) to its
///        module directory on disk in deterministic priority order:
///        `std.*` -> local project paths -> `tulia.lock` third-party packages.
/// @param import_path Dot-separated import path.
/// @param cfg Search roots, manifest, and lockfile configuration.
/// @return Existing module directory path on success, or a diagnostic error string.
[[nodiscard]] std::expected<std::filesystem::path, std::string>
resolve_import_directory(std::string_view import_path, const ModuleSearchConfig& cfg);

/// @brief Returns the name under which other modules import a directory.
/// @param dir Existing directory.
/// @param cfg Search roots and manifest.
/// @return Dot-separated name; for the root of a project, or a directory outside all roots, the
///         name of the directory itself.
[[nodiscard]] std::string module_name_of(const std::filesystem::path& dir,
                                         const ModuleSearchConfig& cfg);

} // namespace tulia::module

#endif // TULIA_MODULE_MODULE_GRAPH_HPP
