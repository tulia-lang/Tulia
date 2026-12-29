/// @file
/// @brief Binary `.tulia.mod` module interface cache serializer and deserializer.

#ifndef TULIA_MODULE_TULIA_MOD_IO_HPP
#define TULIA_MODULE_TULIA_MOD_IO_HPP

#include "tulia/hir/fwd.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace tulia::module {

/// @brief Exported function signature metadata stored inside a `.tulia.mod` binary cache.
struct TuliaModFunction {
  std::string name = {};                ///< Canonical symbol name.
  std::vector<std::string> params = {}; ///< Parameter type spellings.
  std::string ret_type = {};            ///< Return type spelling.
  bool allocates = false;               ///< `true` when function receives implicit `Region*`.
  bool is_suspending = false;           ///< `true` when dual `$sync`/`$coro` entry exists.
  bool waits = false;                   ///< Waits on some path, not only in unknown functions.
  bool has_loop = false;     ///< `true` when `cor` can start a `$coro` copy because of a loop.
  bool hides_region = false; ///< `true` when return value may hide a region allocation.
  bool hides_one_coroutine = false; ///< `true` when return value may hide a single-coroutine value.
  bool hides_destructor = false;    ///< Return value may hide a destructor that uses references.
  /// Bit `i` is set when pointer parameter `i` is proven never to escape the call.
  std::uint64_t no_capture_params = 0;
};

/// @brief Exported struct signature metadata stored inside a `.tulia.mod` binary cache.
struct TuliaModStruct {
  std::string name = {};                                        ///< Canonical struct name.
  bool is_packed = false;                                       ///< Bit-packed layout flag.
  bool implements_drop = false;                                 ///< `Drop` implementation flag.
  std::vector<std::pair<std::string, std::string>> fields = {}; ///< `(name, type)` pairs.
};

/// @brief Current binary schema version for `.tulia.mod` artifacts.
inline constexpr std::uint32_t kTuliaModFormatVersion = 1;

/// @brief Compact binary interface artifact (`.tulia.mod`) for partial and incremental builds.
struct TuliaModArtifact {
  std::uint32_t format_version = kTuliaModFormatVersion; ///< Binary schema version.
  std::string module_name = {};                          ///< Canonical module identifier.
  std::uint64_t source_hash = 0;                         ///< FNV-1a 64-bit hash of module sources.
  std::vector<TuliaModStruct> structs = {};              ///< Public exported structs.
  std::vector<TuliaModFunction> functions = {};          ///< Public exported functions.
};

/// @brief Computes a deterministic 64-bit FNV-1a hash of @p text for incremental `.tulia.mod`
/// invalidation.
/// @param text Concatenated source bytes.
/// @return 64-bit FNV-1a digest.
[[nodiscard]] std::uint64_t compute_source_hash(std::string_view text) noexcept;

/// @brief Extracts public module interface metadata from a verified Typed hir::HirModule.
/// @param mod Lowered HirModule.
/// @param source_hash 64-bit source digest.
/// @return Populated TuliaModArtifact.
[[nodiscard]] TuliaModArtifact extract_tulia_mod(const hir::HirModule& mod,
                                                 std::uint64_t source_hash);

/// @brief Extracts a per-module sema summary (all non-generic functions of @p module_name) for
///        caching foreign (`std`/package) module effects across compilations.
/// @param mod Verified HirModule containing @p module_name.
/// @param module_name Canonical module name (e.g. `"std.core"`).
/// @param source_hash 64-bit source digest of @p module_name and its direct imports.
/// @return Populated TuliaModArtifact.
[[nodiscard]] TuliaModArtifact extract_tulia_mod_summary(const hir::HirModule& mod,
                                                         std::string_view module_name,
                                                         std::uint64_t source_hash);

/// @brief Serializes @p artifact into a compact binary `.tulia.mod` file on disk.
/// @param artifact Module interface metadata to write.
/// @param path Destination `.tulia.mod` file path.
/// @return Empty expected on success, or an I/O error message.
[[nodiscard]] std::expected<void, std::string>
write_tulia_mod_file(const TuliaModArtifact& artifact, const std::filesystem::path& path);

/// @brief Loads and validates a binary `.tulia.mod` interface artifact from disk.
/// @param path Source `.tulia.mod` file path.
/// @return Deserialized TuliaModArtifact on success, or a format/I/O error message.
[[nodiscard]] std::expected<TuliaModArtifact, std::string>
read_tulia_mod_file(const std::filesystem::path& path);

} // namespace tulia::module

#endif // TULIA_MODULE_TULIA_MOD_IO_HPP
