/// @file
/// @brief Reads and parses source files, those of `std` and of packages once in a process.

#ifndef TULIA_LIB_DRIVER_PARSED_FILES_HPP
#define TULIA_LIB_DRIVER_PARSED_FILES_HPP

#include "tulia/diag/diagnostic.hpp"
#include "tulia/parser/parser.hpp"
#include "tulia/source/source_buffer.hpp"
#include "tulia/support/file_read.hpp"
#include "tulia/support/logger.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>

namespace tulia::driver {

/// @brief Reads a whole file, enforcing @p max_bytes (`0` = unlimited).
/// @param path File to open.
/// @param max_bytes Maximum file size in bytes.
/// @return Its bytes, or why it could not be read.
[[nodiscard]] std::expected<std::string, std::string>
read_file_contents(const std::string& path,
                   std::uintmax_t max_bytes = support::kDefaultFileSizeLimit);

/// @brief A source file and its tree, which refers to the text.
struct ParsedFile {
  std::shared_ptr<const source::SourceBuffer> text; ///< What the file contains.
  std::shared_ptr<const parser::ParseResult> tree;  ///< Its tree, with the memory it is in.
};

/// @brief Parses the text of a file.
/// @param path Its name in messages.
/// @param text What it contains.
/// @param file_id Number in its locations.
/// @param diag Receives what the parser reports.
/// @param logger Receives trace messages; may be null.
/// @return The file with its tree.
[[nodiscard]] ParsedFile parse_text(std::string path, std::string text, std::uint32_t file_id,
                                    diag::DiagnosticEngine& diag, support::Logger* logger);

/// @brief Reads and parses a file.
/// @param path File to open.
/// @param file_id Number that locations in the file get.
/// @param diag Receives the errors in the text.
/// @param logger Receives trace messages; may be null.
/// @param max_bytes Maximum file size in bytes (`0` = unlimited).
/// @return The file, or why it could not be read.
[[nodiscard]] std::expected<ParsedFile, std::string>
parse_file(const std::filesystem::path& path, std::uint32_t file_id, diag::DiagnosticEngine& diag,
           support::Logger* logger, std::uintmax_t max_bytes = support::kDefaultFileSizeLimit);

/// @brief Like parse_file(), but keeps the result, and gives it again while the file has not
///        changed. For `std` and packages, which one process may load for many programs.
/// @param path File to open.
/// @param file_id Number that locations in the file get. The same file with another number is
///        parsed again, since the tree holds locations.
/// @param diag Receives the errors in the text. A file with errors is not kept.
/// @param logger Receives trace messages; may be null.
/// @param max_bytes Maximum file size in bytes.
/// @return The file, or why it could not be read.
/// @note Threads may call this at the same time.
[[nodiscard]] std::expected<ParsedFile, std::string>
parse_foreign_file(const std::filesystem::path& path, std::uint32_t file_id,
                   diag::DiagnosticEngine& diag, support::Logger* logger,
                   std::uintmax_t max_bytes = support::kDefaultFileSizeLimit);

} // namespace tulia::driver

#endif // TULIA_LIB_DRIVER_PARSED_FILES_HPP
