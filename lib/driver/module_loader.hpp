/// @file
/// @brief Finds, reads, and orders the modules that a program imports.

#ifndef TULIA_LIB_DRIVER_MODULE_LOADER_HPP
#define TULIA_LIB_DRIVER_MODULE_LOADER_HPP

#include "module_snapshot.hpp"
#include "program_files.hpp"
#include "test_command.hpp"

#include "tulia/ast/fwd.hpp"
#include "tulia/diag/diagnostic.hpp"
#include "tulia/module/module_graph.hpp"
#include "tulia/parser/parser.hpp"
#include "tulia/sema/sema.hpp"
#include "tulia/source/source_buffer.hpp"
#include "tulia/support/logger.hpp"

#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace tulia::driver {

/// @brief The modules that a program imports, with everything they refer to.
struct LoadedModules {
  /// Files; the one with `file_id()` N is at N - 1.
  std::vector<std::shared_ptr<const source::SourceBuffer>> buffers;
  std::vector<std::shared_ptr<const parser::ParseResult>> parsed; ///< Trees of the files.
  std::vector<const ast::Program*> own;                           ///< Files beside the entry file.
  std::vector<std::string> names_elsewhere;                       ///< See ProgramFiles.
  std::vector<sema::ImportedModule> imports; ///< A module comes after its own imports.
  /// Files of `std` and of packages, which the program's author did not write; their warnings are
  /// not shown. `std` counts as written when its tests are run.
  std::set<std::uint32_t> foreign_files;
  /// Modules that each module imports itself, by canonical name.
  std::map<std::string, std::vector<std::string>> direct_imports;
  /// Files of each module, by canonical name, as `file_id()`s.
  std::map<std::string, std::vector<std::uint32_t>> module_files;
};

/// @brief Reads and parses the other files of a program, and every module that it needs.
/// @param entry_prog Parsed entry file.
/// @param beside What belongs to the program besides that file.
/// @param entry_dir Directory of the entry file.
/// @param std_override Value of `--std-path`, or empty.
/// @param logger Receives trace messages; may be null.
/// @param diag Receives the errors, located in the files of @p out.
/// @param out Receives the modules; incomplete when there was an error.
/// @param kept Modules that are taken from here instead of the disk; those read from the disk
/// without
///        a mistake are added. May be null.
void load_imported_modules(const ast::Program& entry_prog, ProgramFiles beside,
                           const std::filesystem::path& entry_dir, std::string_view std_override,
                           support::Logger* logger, diag::DiagnosticEngine& diag,
                           LoadedModules& out, ModuleSnapshot* kept = nullptr);

/// @brief Reads and parses modules with their test files, and what they need.
/// @param tests Modules to test.
/// @param cfg Where imports are looked up.
/// @param logger Receives trace messages; may be null.
/// @param diag Receives the errors, located in the files of @p out.
/// @param out Receives the modules; incomplete when there was an error.
void load_test_modules(std::span<const TestModule> tests, const module::ModuleSearchConfig& cfg,
                       support::Logger* logger, diag::DiagnosticEngine& diag, LoadedModules& out);

} // namespace tulia::driver

#endif // TULIA_LIB_DRIVER_MODULE_LOADER_HPP
