/// @file
/// @brief Rules for the quoted path of an `import`.

#include "tulia/ast/import_path.hpp"

#include "tulia/support/format.hpp"

#include <algorithm>

namespace tulia::ast {

namespace {

/// Characters that no path may hold: some mark instances, members, and symbols inside the compiler,
/// and the others cannot be part of a file name on every system.
/// A `.` is not allowed either, but has messages of its own.
constexpr std::string_view kForbidden = "!\"#$%&'()*,:;<=>?[\\]^`{|}";

constexpr std::string_view kExample = "write a quoted module path, e.g. 'import \"std/io\";'";

/// @brief Tells whether a byte is ASCII white space or a control character.
/// @param c The byte.
/// @return `true` for those.
bool is_blank_or_control(char c) noexcept {
  const auto byte = static_cast<unsigned char>(c);
  return byte <= 0x20U || byte == 0x7FU;
}

/// @brief Describes a `/` at one end of a path.
/// @param where `start` or `end`.
/// @param trimmed The path without it.
/// @return The mistake.
ImportPathProblem slash_at(std::string_view where, std::string_view trimmed) {
  return {.message = support::format("import path cannot {} with '/'", where),
          .hint = trimmed.empty() ? std::string(kExample)
                                  : support::format("write 'import \"{}\";'", trimmed)};
}

/// @brief Checks the characters of a path.
/// @param path The path.
/// @return The first mistake, if any.
std::optional<ImportPathProblem> find_bad_character(std::string_view path) {
  if (path.contains('\0'))
    return ImportPathProblem{.message = "import path cannot contain NUL bytes",
                             .hint = "remove the '\\0' from the import path"};
  if (std::ranges::any_of(path, is_blank_or_control))
    return ImportPathProblem{.message =
                                 "import path cannot contain whitespace or control characters",
                             .hint = "remove spaces, tabs, and newlines from the import path"};
  if (const auto at = path.find_first_of(kForbidden); at != std::string_view::npos)
    return ImportPathProblem{.message =
                                 support::format("import path cannot contain '{}'", path[at]),
                             .hint = "separate the parts of the path with '/'"};
  return std::nullopt;
}

/// @brief Checks for first segments that are kept free because they look like the real ones.
/// @param path A path whose segments are right.
/// @return The mistake, if any.
std::optional<ImportPathProblem> find_reserved_prefix(std::string_view path) {
  const std::string_view first = path.substr(0, path.find('/'));
  const std::string_view rest = path.substr(std::min(path.size(), first.size() + 1));
  const auto reserved = [&](std::string hint) {
    return ImportPathProblem{.message = support::format("reserved import prefix '{}'", first),
                             .hint = std::move(hint)};
  };
  if (first == "self")
    return reserved(rest.empty() ? "write 'import \"@self\" as app;' for the root of this package"
                                 : support::format("write 'import \"@self/{}\";'", rest));
  if (first == "@std")
    return reserved(rest.empty() ? std::string(kExample)
                                 : support::format("write 'import \"std/{}\";'", rest));
  if (first == "@core")
    return reserved("write 'import \"std/core\";'");
  if (first.starts_with("std.")) {
    std::string slashed(path);
    std::ranges::replace(slashed, '.', '/');
    return ImportPathProblem{.message = "import path separates its parts with '/', not '.'",
                             .hint = support::format("write 'import \"{}\";'", slashed)};
  }
  return std::nullopt;
}

} // namespace

bool is_import_path_char(char c) noexcept {
  return !is_blank_or_control(c) && !kForbidden.contains(c);
}

std::vector<FullName> full_names_in(std::string_view type) {
  std::vector<FullName> names;
  while (!type.empty()) {
    const auto end = std::ranges::find_if_not(type, is_import_path_char);
    std::string_view name = type.substr(0, static_cast<std::size_t>(end - type.begin()));
    type.remove_prefix(std::min(type.size(), name.size() + 1));
    // The dots of `...` belong to no name.
    name.remove_prefix(std::min(name.find_first_not_of('.'), name.size()));
    if (name.empty())
      continue;
    const auto dot = name.find('.');
    if (dot == std::string_view::npos)
      names.push_back({.module = {}, .declaration = name});
    else
      names.push_back({.module = name.substr(0, dot), .declaration = name.substr(dot + 1)});
  }
  return names;
}

std::optional<ImportPathProblem> find_import_path_problem(std::string_view path) {
  if (path.empty())
    return ImportPathProblem{.message = "import path cannot be empty",
                             .hint = std::string(kExample)};
  if (auto problem = find_bad_character(path))
    return problem;
  if (path.front() == '/')
    return slash_at("start", path.substr(std::min(path.size(), path.find_first_not_of('/'))));
  if (path.back() == '/')
    return slash_at("end", path.substr(0, path.find_last_not_of('/') + 1));
  if (path.contains("//"))
    return ImportPathProblem{.message = "import path cannot contain empty segments ('//')",
                             .hint = "use a single '/' between path segments"};
  for (std::string_view rest = path; !rest.empty();) {
    const std::string_view segment = rest.substr(0, rest.find('/'));
    if (segment == "." || segment == "..")
      return ImportPathProblem{
          .message = "import path cannot contain '.' or '..' segments",
          .hint = "start from the root of the package, as in 'import \"@self/...\";'"};
    rest.remove_prefix(std::min(rest.size(), segment.size() + 1));
  }
  if (auto problem = find_reserved_prefix(path))
    return problem;
  // In a full name such as `@self/shapes.area`, the first `.` ends the module.
  if (path.contains('.'))
    return ImportPathProblem{
        .message = "import path cannot contain '.'",
        .hint = "separate the parts of the path with '/'; a directory with a '.' in its name "
                "cannot be a module"};
  if (path.starts_with('@') && package_of_import(path) != kSelfPackage) {
    if (path.starts_with("@/"))
      return ImportPathProblem{.message = "import path has no scope after '@'",
                               .hint = "write 'import \"@scope/package\" as name;'"};
    if (!path.contains('/'))
      return ImportPathProblem{
          .message = support::format("'{}' is the scope of packages, not a package", path),
          .hint = support::format("name the package too: 'import \"{}/package\";'", path)};
  }
  return std::nullopt;
}

std::string_view last_import_segment(std::string_view path) noexcept {
  return path.substr(path.rfind('/') + 1); // `npos + 1` is 0
}

std::string_view package_of_import(std::string_view path) noexcept {
  auto end = path.find('/');
  if (path.starts_with('@') && end != std::string_view::npos && path.substr(0, end) != kSelfPackage)
    end = path.find('/', end + 1);
  return path.substr(0, end);
}

std::string canonical_import(std::string_view path, std::string_view importer) {
  if (importer.empty() || package_of_import(path) != kSelfPackage)
    return std::string(path);
  return std::string(package_of_import(importer)) + std::string(path.substr(kSelfPackage.size()));
}

} // namespace tulia::ast
