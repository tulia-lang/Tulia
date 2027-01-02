/// @file
/// @brief Implementation of directory-as-module discovery and acyclic DAG sort.

#include "tulia/module/module_graph.hpp"

#include "tulia/ast/import_path.hpp"
#include "tulia/support/format.hpp"

#include <algorithm>
#include <map>
#include <system_error>

namespace tulia::module {

namespace {

/// @brief 3-color DFS state for topological sorting and cycle reporting.
enum class VisitState : std::uint8_t {
  Unvisited,
  Visiting,
  Visited
};

/// @brief Recursive DFS helper detecting circular module imports.
/// @param name Current module name.
/// @param modules Complete module table.
/// @param state Per-module visit color table.
/// @param stack Active DFS path for formatting cycle diagnostics.
/// @param out Output topological order (leaves first).
/// @return Empty expected on success, or the import that closes a cycle or is missing.
std::expected<void, ImportError> dfs_visit(const std::string& name,
                                           const std::map<std::string, ModuleNode>& modules,
                                           std::map<std::string, VisitState>& state,
                                           std::vector<std::string>& stack,
                                           std::vector<std::string>& out) {
  const auto mod_it = modules.find(name);
  if (mod_it == modules.end())
    return std::unexpected(ImportError{
        .message = support::format("unknown imported module '{}'", name),
        .from = stack.empty() ? std::string{} : stack.back(),
        .to = name,
    });

  state[name] = VisitState::Visiting;
  stack.push_back(name);

  for (const std::string& dep : mod_it->second.imports) {
    const auto dep_state = state.contains(dep) ? state[dep] : VisitState::Unvisited;
    if (dep_state == VisitState::Visiting) {
      if (dep == name)
        return std::unexpected(ImportError{
            .message = support::format("the module '{}' imports itself", name),
            .from = name,
            .to = dep,
        });
      std::string cycle;
      const auto start_it = std::ranges::find(stack, dep);
      for (auto it = start_it; it != stack.end(); ++it) {
        cycle += *it;
        cycle += " -> ";
      }
      cycle += dep;
      return std::unexpected(ImportError{
          .message = support::format("modules import each other: {}", cycle),
          .from = name,
          .to = dep,
      });
    }
    if (dep_state == VisitState::Unvisited) {
      auto res = dfs_visit(dep, modules, state, stack, out);
      if (!res)
        return res;
    }
  }

  stack.pop_back();
  state[name] = VisitState::Visited;
  out.push_back(name);
  return {};
}

/// @brief Finds the directory that `@self` means.
/// @param cfg Project root and manifest.
/// @return The directory of the entry. Without a `tulia.toml` that is the project root, even if a
///         folder `src` stands beside the program.
std::filesystem::path self_root(const ModuleSearchConfig& cfg) {
  if (cfg.manifest.package_name.empty() && cfg.manifest.entry.empty())
    return cfg.project_root;
  auto entry = entry_of(cfg);
  std::error_code ec;
  return std::filesystem::is_regular_file(entry, ec) ? entry.parent_path() : entry;
}

/// @brief Lists the directories that hold a project's own modules.
/// @param cfg Project root and manifest.
/// @return Roots in the order in which they are searched: that of `@self`, then the search paths of
///         the manifest.
std::vector<std::filesystem::path> local_roots(const ModuleSearchConfig& cfg) {
  std::vector<std::filesystem::path> roots;
  if (!cfg.project_root.empty())
    roots.push_back(self_root(cfg));
  for (const auto& path : cfg.manifest.search_paths) {
    std::filesystem::path root = path;
    if (root.is_relative() && !cfg.project_root.empty())
      root = cfg.project_root / root;
    roots.push_back(std::move(root));
  }
  return roots;
}

/// @brief Tells whether a directory is a module that can be imported.
/// @param dir The directory, which may be missing.
/// @return `true` if it holds a `.tul` file that is not a test.
bool has_tul_files(const std::filesystem::path& dir) {
  std::error_code ec;
  if (!std::filesystem::is_directory(dir, ec))
    return false;
  for (std::filesystem::directory_iterator it(dir, ec);
       !ec && it != std::filesystem::directory_iterator{}; it.increment(ec)) {
    if (it->is_regular_file(ec) && it->path().extension() == ".tul" && !is_test_file(it->path()))
      return true;
  }
  return false;
}

/// @brief Looks a module of the project up, root by root.
/// @param below_root Path of its directory below a root; empty for `@self`, which is only the root
///        of the package.
/// @param cfg Project root and manifest.
/// @return The first directory that is a module.
std::optional<std::filesystem::path> find_local(const std::filesystem::path& below_root,
                                                const ModuleSearchConfig& cfg) {
  for (const auto& root : local_roots(cfg)) {
    if (below_root.empty())
      return has_tul_files(root) ? std::optional(root) : std::nullopt;
    if (auto dir = root / below_root; has_tul_files(dir))
      return dir;
  }
  return std::nullopt;
}

/// @brief Writes a path relative to a root.
/// @param dir A canonical path.
/// @param root The root, which need not exist.
/// @return The path, `.` for the root itself, or empty when it is not below the root.
std::filesystem::path path_below(const std::filesystem::path& dir,
                                 const std::filesystem::path& root) {
  std::error_code ec;
  auto rel = dir.lexically_relative(std::filesystem::weakly_canonical(root, ec));
  return rel.empty() || *rel.begin() == ".." ? std::filesystem::path{} : rel;
}

/// @brief Finds the one name by which a directory is imported.
///
/// A directory may be reached from several roots, or lie in a package or in `std` as well. Loaded
/// under two names, it would be two modules with different types.
/// @param dir An existing directory.
/// @param cfg Search roots, manifest, and lockfile.
/// @return Its name; nothing when no import reaches it, or only one through a symbolic link.
std::optional<std::string> name_by_import(const std::filesystem::path& dir,
                                          const ModuleSearchConfig& cfg) {
  std::error_code ec;
  const auto path = std::filesystem::canonical(dir, ec);
  if (ec)
    return std::nullopt;
  if (!cfg.std_root.empty()) {
    if (const auto rel = path_below(path, cfg.std_root); !rel.empty() && rel != ".")
      return "std/" + rel.generic_string();
  }
  // Of packages inside each other, the inner one has the shorter path. One around the whole project
  // does not own its modules.
  std::optional<std::string> name;
  std::size_t fewest = 0;
  const auto offer = [&](const std::filesystem::path& rel, std::string_view package) {
    const auto parts =
        rel == "." ? std::size_t{0} : static_cast<std::size_t>(std::ranges::distance(rel));
    if (name && parts >= fewest)
      return;
    fewest = parts;
    name =
        parts == 0 ? std::string(package) : support::format("{}/{}", package, rel.generic_string());
  };
  const auto project = std::filesystem::weakly_canonical(cfg.project_root, ec);
  for (const LockPackage& package : cfg.lockfile.packages) {
    const auto root = cfg.project_root / package.root; // an absolute one stays as it is
    if (const auto rel = path_below(path, root); !rel.empty() && path_below(project, root).empty())
      offer(rel, package.name);
  }
  if (name)
    return name;
  for (const auto& root : local_roots(cfg)) {
    const auto rel = path_below(path, root);
    if (rel.empty())
      continue;
    // A root before this one may have another directory of that name, which then hides this one.
    const auto found = find_local(rel == "." ? std::filesystem::path{} : rel, cfg);
    if (found && std::filesystem::equivalent(*found, path, ec))
      offer(rel, ast::kSelfPackage);
  }
  return name;
}

} // namespace

std::filesystem::path entry_of(const ModuleSearchConfig& cfg) {
  if (!cfg.manifest.entry.empty())
    return (cfg.project_root / cfg.manifest.entry).lexically_normal();
  std::error_code ec;
  auto usual = cfg.project_root / "src";
  return std::filesystem::is_directory(usual, ec) ? usual : cfg.project_root;
}

std::expected<std::vector<std::filesystem::path>, std::string>
discover_module_files(const std::filesystem::path& dir, bool with_tests) {
  std::error_code ec;
  if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
    return std::unexpected(support::format("module directory '{}' does not exist", dir.string()));
  }

  std::vector<std::filesystem::path> files;
  for (std::filesystem::directory_iterator it(dir, ec);
       !ec && it != std::filesystem::directory_iterator{}; it.increment(ec)) {
    if (it->is_regular_file(ec) && it->path().extension() == ".tul" &&
        (with_tests || !is_test_file(it->path())))
      files.push_back(it->path());
  }
  if (ec) {
    return std::unexpected(
        support::format("failed scanning module directory '{}': {}", dir.string(), ec.message()));
  }

  std::ranges::sort(files);
  return files;
}

std::expected<std::vector<std::string>, ImportError>
resolve_module_order(const std::map<std::string, ModuleNode>& modules) {
  std::map<std::string, VisitState> state;
  std::vector<std::string> stack;
  std::vector<std::string> order;
  order.reserve(modules.size());

  for (const auto& [name, _] : modules) {
    if (!state.contains(name) || state[name] == VisitState::Unvisited) {
      auto res = dfs_visit(name, modules, state, stack, order);
      if (!res)
        return std::unexpected(res.error());
    }
  }
  return order;
}

bool is_test_file(const std::filesystem::path& file) {
  return file.filename().string().ends_with("_test.tul");
}

std::string module_name_of(const std::filesystem::path& dir, const ModuleSearchConfig& cfg) {
  if (auto name = name_by_import(dir, cfg))
    return *std::move(name);
  std::error_code ec;
  const auto path = std::filesystem::canonical(dir, ec);
  // Without files that can be imported, the root of the package is still `@self`.
  if (!cfg.project_root.empty() && path == std::filesystem::weakly_canonical(self_root(cfg), ec))
    return std::string(ast::kSelfPackage);
  std::filesystem::path shortest;
  auto roots = local_roots(cfg);
  roots.push_back(cfg.project_root);
  for (const auto& root : roots) {
    const auto rel = path_below(path, root);
    if (!rel.empty() && rel != "." &&
        (shortest.empty() || std::ranges::distance(rel) < std::ranges::distance(shortest)))
      shortest = rel;
  }
  return "@self/" + (shortest.empty() ? path.filename() : shortest).generic_string();
}

std::expected<std::filesystem::path, std::string>
resolve_import_directory(std::string_view import_path, const ModuleSearchConfig& cfg) {
  if (const auto problem = ast::find_import_path_problem(import_path))
    return std::unexpected(support::format("invalid import path '{}': {}; {}", import_path,
                                           problem->message, problem->hint));
  const std::string pkg_name(ast::package_of_import(import_path));
  // Path of the module's directory below the root of its package.
  const std::filesystem::path below_root(
      import_path.substr(std::min(import_path.size(), pkg_name.size() + 1)));

  // 1. `std/...`: the standard library
  if (pkg_name == "std") {
    if (cfg.std_root.empty()) {
      return std::unexpected(
          support::format("cannot resolve '{}': std library root not configured", import_path));
    }
    if (below_root.empty())
      return std::unexpected(std::string("'std' is not a module itself: name one, e.g. 'std/io'"));
    auto dir = cfg.std_root / below_root;
    if (has_tul_files(dir))
      return dir;
    return std::unexpected(
        support::format("std module '{}' not found at '{}'", import_path, dir.string()));
  }

  // 2. `@self` and `@self/...`: this package, never an external one
  if (pkg_name == ast::kSelfPackage) {
    const auto dir = find_local(below_root, cfg);
    if (!dir) {
      const auto beside = cfg.project_root / below_root;
      if (!below_root.empty() && has_tul_files(beside))
        return std::unexpected(support::format(
            "local module '{}' not found in project: '{}' is outside of the package root '{}'; "
            "move it there, or name the directory that holds it in '[paths] roots' of tulia.toml",
            import_path, beside.lexically_relative(cfg.project_root).generic_string(),
            self_root(cfg).lexically_relative(cfg.project_root).generic_string()));
      return std::unexpected(
          support::format("local module '{}' not found in project", import_path));
    }
    if (const auto name = name_by_import(*dir, cfg); name && *name != import_path)
      return std::unexpected(support::format("'{}' is another name for the module '{}'; write '{}'",
                                             import_path, *name, *name));
    return *dir;
  }

  // 3. Packages in `tulia.lock`
  const auto pkg = std::ranges::find(cfg.lockfile.packages, pkg_name, &LockPackage::name);
  if (pkg != cfg.lockfile.packages.end()) {
    if (!cfg.manifest.deps.empty() && !cfg.manifest.deps.contains(pkg_name)) {
      return std::unexpected(support::format(
          "package '{}' in tulia.lock is not declared in tulia.toml [dependencies]", pkg_name));
    }
    std::filesystem::path dir = pkg->root;
    if (dir.is_relative() && !cfg.project_root.empty())
      dir = cfg.project_root / dir;
    if (!below_root.empty())
      dir /= below_root;
    if (has_tul_files(dir))
      return dir;
    return std::unexpected(support::format("module '{}' in package '{}' not found at '{}'",
                                           import_path, pkg_name, dir.string()));
  }

  // A module of this package without its `@self/` is not found, but the message can say so. It is
  // not loaded, as it would then exist twice, under two names.
  if (const auto dir = find_local(import_path, cfg)) {
    const auto name = name_by_import(*dir, cfg);
    return std::unexpected(support::format(
        "no package '{}' for '{}'; for the module of this project, write 'import \"{}\";'",
        pkg_name, import_path, name ? *name : support::format("@self/{}", import_path)));
  }
  return std::unexpected(support::format("unresolved module import '{}'", import_path));
}

std::optional<std::filesystem::path>
find_dependency_manifest(const LockPackage& pkg, const std::filesystem::path& project_root) {
  std::filesystem::path root = pkg.root;
  if (root.is_relative() && !project_root.empty())
    root = project_root / root;
  std::error_code ec;
  auto direct = root / "tulia.toml";
  if (std::filesystem::exists(direct, ec))
    return direct;
  if (root.filename() == "src" && root.has_parent_path()) {
    auto parent = root.parent_path() / "tulia.toml";
    if (std::filesystem::exists(parent, ec))
      return parent;
  }
  return std::nullopt;
}

std::expected<std::vector<OlderManifestNotice>, std::string>
check_manifest_versions(const ModuleSearchConfig& cfg, const TuliaVersion& compiler_version) {
  std::vector<OlderManifestNotice> older;
  if (cfg.manifest.tulia_version) {
    const TuliaVersion& req = *cfg.manifest.tulia_version;
    if (is_compiler_older(compiler_version, req)) {
      return std::unexpected(
          support::format("this project requires Tulia {}, but this compiler is {}",
                          req.to_string(), compiler_version.to_string()));
    }
    if (is_newer_breaking_release(compiler_version, req)) {
      older.push_back(OlderManifestNotice{.package_name = {}, .required = req});
    }
  }

  for (const LockPackage& pkg : cfg.lockfile.packages) {
    const auto dep_toml = find_dependency_manifest(pkg, cfg.project_root);
    if (!dep_toml)
      continue;
    auto dep_manifest = load_manifest_file(*dep_toml);
    if (!dep_manifest) {
      return std::unexpected(
          support::format("dependency '{}': {}", pkg.name, dep_manifest.error()));
    }
    if (!dep_manifest->tulia_version)
      continue;
    const TuliaVersion& req = *dep_manifest->tulia_version;
    if (is_compiler_older(compiler_version, req)) {
      return std::unexpected(
          support::format("dependency '{}' requires Tulia {}, but this compiler is {}", pkg.name,
                          req.to_string(), compiler_version.to_string()));
    }
    if (is_newer_breaking_release(compiler_version, req)) {
      older.push_back(OlderManifestNotice{.package_name = pkg.name, .required = req});
    }
  }
  return older;
}

} // namespace tulia::module
