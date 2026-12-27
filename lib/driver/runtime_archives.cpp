/// @file
/// @brief Implementation of the search for the runtime library.

#include "runtime_archives.hpp"

#include "module_search.hpp"

#include "tulia/codegen/target_cpu.hpp"
#include "tulia/support/format.hpp"

#include <cstdlib>
#include <system_error>
#include <utility>

namespace tulia::driver {

namespace {

namespace fs = std::filesystem;

/// @brief Names the archives of one kind of runtime.
/// @param sanitizer What the program is checked with.
/// @return Paths below the library directory of a build.
std::vector<fs::path> archive_names(codegen::Sanitizer sanitizer) {
  switch (sanitizer) {
  case codegen::Sanitizer::Address:
    return {"runtime/libtulia_rt_asan.a"};
  case codegen::Sanitizer::Thread:
    return {"runtime/libtulia_rt_tsan.a"};
  case codegen::Sanitizer::None:
    break;
  }
  return {"runtime/libtulia_rt.a", "bigint/libtulia_bigint.a"};
}

/// @brief Lists the directories that may hold archives.
/// @param target As for find_runtime_archives().
/// @return The directories, the preferred ones first.
std::vector<fs::path> search_directories(const std::string& target) {
  std::vector<fs::path> bases;
  if (const char* const chosen = std::getenv("TULIA_LIB_DIR"))
    bases.emplace_back(chosen);
  if (const auto exe_dir = get_self_exe_dir(); !exe_dir.empty()) {
    bases.push_back(exe_dir / "../../lib");
    bases.push_back(exe_dir / "../lib");
    bases.push_back(exe_dir / kInstalledFiles);
  }
  if (target.empty())
    return bases;

  std::vector<fs::path> below;
  for (const auto& base : bases) {
    below.push_back(base / target);
    below.push_back(base / codegen::target_triple());
  }
  return below;
}

/// @brief Looks for archives in one directory, sorted as in a build or side by side.
/// @param directory Where to look.
/// @param names What archive_names() returns.
/// @return All of them, or none.
std::vector<fs::path> find_in(const fs::path& directory, const std::vector<fs::path>& names) {
  for (const bool is_flat : {false, true}) {
    std::vector<fs::path> found;
    for (const auto& name : names) {
      auto path = directory / (is_flat ? name.filename() : name);
      std::error_code ec;
      if (fs::exists(path, ec))
        found.push_back(std::move(path));
    }
    if (found.size() == names.size())
      return found;
  }
  return {};
}

} // namespace

std::expected<std::vector<fs::path>, std::string>
find_runtime_archives(codegen::Sanitizer sanitizer, const std::string& target) {
  const auto names = archive_names(sanitizer);
  for (const auto& directory : search_directories(target)) {
    if (auto found = find_in(directory, names); !found.empty())
      return found;
  }

  std::string missing;
  for (const auto& name : names)
    missing += (missing.empty() ? "" : " and ") + name.filename().string();
  if (target.empty())
    return std::unexpected(support::format("cannot find {} (set TULIA_LIB_DIR)", missing));
  return std::unexpected(support::format(
      "cannot find {0} for {1}; copy them from a build of Tulia on such a system into a "
      "directory named {1}, and set TULIA_LIB_DIR to the directory that holds it",
      missing, target));
}

} // namespace tulia::driver
