/// @file
/// @brief Finds the project, its packages, and `std`, where imports are looked up.

#ifndef TULIA_LIB_DRIVER_MODULE_SEARCH_HPP
#define TULIA_LIB_DRIVER_MODULE_SEARCH_HPP

#include "tulia/module/module_graph.hpp"

#include <filesystem>
#include <string_view>

namespace tulia::driver {

/// @brief Folder with `std` and the runtime of an installed `tulia`, seen from the one that
///        `tulia` is in. As in `cmake/install.cmake`.
inline constexpr std::string_view kInstalledFiles = "../lib/tulia";

/// @brief Returns the directory of the running `tulia`.
/// @return The directory, or an empty path when the system does not tell.
[[nodiscard]] std::filesystem::path get_self_exe_dir();

/// @brief Finds `tulia.toml`, `tulia.lock`, and std for a program.
/// @param entry_dir Directory of the entry file.
/// @param std_override Value of `--std-path`, or empty.
/// @return Where imports are looked up.
[[nodiscard]] module::ModuleSearchConfig build_search_config(const std::filesystem::path& entry_dir,
                                                             std::string_view std_override);

/// @brief Tells whether a module directory belongs to `std` or a package.
/// @param dir Directory of the module.
/// @param cfg Where imports are looked up.
/// @return `true` when it lies below the root of either.
[[nodiscard]] bool is_foreign(const std::filesystem::path& dir,
                              const module::ModuleSearchConfig& cfg);

} // namespace tulia::driver

#endif // TULIA_LIB_DRIVER_MODULE_SEARCH_HPP
