/// @file
/// @brief Sources of modules as a REPL session read them first.

#ifndef TULIA_LIB_DRIVER_MODULE_SNAPSHOT_HPP
#define TULIA_LIB_DRIVER_MODULE_SNAPSHOT_HPP

#include "parsed_files.hpp"

#include "tulia/diag/diagnostic.hpp"
#include "tulia/support/logger.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tulia::driver {

/// @brief A module that differs from its files on disk.
struct ChangedModule {
  std::string name;     ///< Canonical name.
  bool is_gone = false; ///< Whether its directory has no source file any more.
};

/// @brief Keeps the sources of modules, so that all lines of a session see the same ones.
///
/// The session holds machine code and values of the modules. Files that are edited, renamed, or
/// removed meanwhile would not fit to them.
/// @note A copy is cheap: it shares the modules.
class ModuleSnapshot {
public:
  /// @brief One kept module.
  class Module {
  public:
    /// @brief Keeps a module whose files were parsed without an error.
    /// @param dir Its directory.
    /// @param files Its files, in order.
    /// @param foreign Whether it belongs to `std` or a package.
    Module(std::filesystem::path dir, const std::vector<ParsedFile>& files, bool foreign);

    /// @brief Returns its directory, which may be gone.
    /// @return The path.
    [[nodiscard]] const std::filesystem::path& directory() const noexcept {
      return directory_;
    }

    /// @brief Tells whether it belongs to `std` or a package.
    /// @return `true` if so.
    [[nodiscard]] bool is_foreign() const noexcept {
      return is_foreign_;
    }

    /// @brief Returns how many files it has.
    /// @return The number.
    [[nodiscard]] std::size_t file_count() const noexcept {
      return files_.size();
    }

    /// @brief Returns a file, which is parsed once for each number.
    /// @param index Which file, below file_count().
    /// @param file_id Number in its locations.
    /// @param diag Receives what the parser reports, which is no error.
    /// @param logger Receives trace messages; may be null.
    /// @return The parsed file.
    [[nodiscard]] ParsedFile file(std::size_t index, std::uint32_t file_id,
                                  diag::DiagnosticEngine& diag, support::Logger* logger);

    /// @brief Compares the module with the disk.
    /// @param name Its canonical name.
    /// @return What is different, or nothing.
    [[nodiscard]] std::optional<ChangedModule> compare_with_disk(std::string_view name) const;

  private:
    std::filesystem::path directory_;
    /// Each file by its number in locations; no map is empty.
    std::vector<std::map<std::uint32_t, ParsedFile>> files_;
    bool is_foreign_ = false;
  };

  /// @brief Finds a module.
  /// @param name Canonical name.
  /// @return The module, or null when it is not kept.
  [[nodiscard]] Module* find(std::string_view name) const;

  /// @brief Keeps a module.
  /// @param name Canonical name.
  /// @param module The module.
  void keep(std::string name, Module module);

  /// @brief Lists the modules whose files on disk are no longer the kept ones, without `std`.
  /// @return The modules, by name.
  [[nodiscard]] std::vector<ChangedModule> changed_modules() const;

private:
  std::map<std::string, std::shared_ptr<Module>, std::less<>> modules_;
};

} // namespace tulia::driver

#endif // TULIA_LIB_DRIVER_MODULE_SNAPSHOT_HPP
