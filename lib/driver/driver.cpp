/// @file
/// @brief Runs the commands of `tulia` from source text to result.

#include "tulia/driver/driver.hpp"

#include "build_cache.hpp"
#include "build_profile.hpp"
#include "compilation.hpp"
#include "module_loader.hpp"
#include "module_search.hpp"
#include "parsed_files.hpp"
#include "program_files.hpp"
#include "repl_session.hpp"
#include "test_command.hpp"
#include "unit_compiler.hpp"

#include "tulia/ast/ast_printer.hpp"
#include "tulia/codegen/ir_emitter.hpp"
#include "tulia/codegen/jit_engine.hpp"
#include "tulia/codegen/layout_report.hpp"
#include "tulia/codegen/llvm_context.hpp"
#include "tulia/codegen/object_emitter.hpp"
#include "tulia/codegen/target_cpu.hpp"
#include "tulia/codegen/thin_lto.hpp"
#include "tulia/diag/codes.hpp"
#include "tulia/diag/diagnostic.hpp"
#include "tulia/driver/repl.hpp"
#include "tulia/hir/hir_printer.hpp"
#include "tulia/lexer/lexer.hpp"
#include "tulia/module/manifest.hpp"
#include "tulia/module/module_graph.hpp"
#include "tulia/module/tulia_mod_io.hpp"
#include "tulia/module/version.hpp"
#include "tulia/parser/parser.hpp"
#include "tulia/runtime/runtime_abi.h"
#include "tulia/sema/sema.hpp"
#include "tulia/source/source_buffer.hpp"
#include "tulia/support/file_read.hpp"
#include "tulia/support/format.hpp"
#include "tulia/support/terminal.hpp"

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <span>
#include <sstream>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <variant>

namespace tulia::driver {

namespace {

/// @brief Finds what a command works on.
/// @param options Command line. Without a file, the project's program is taken.
/// @return The entry file of each program, `-` for standard input; a file without a `main` stands
///         for its folder as a module. Or why there is none.
std::expected<std::vector<std::string>, std::string> find_programs(const DriverOptions& options) {
  if (options.input_files.empty()) {
    return program_of_project(build_search_config({}, {}))
        .transform([](const std::filesystem::path& file) {
          return std::vector<std::string>{file.string()};
        });
  }
  std::vector<std::string> found;
  std::set<std::filesystem::path> modules; // Folders of the files without a `main`.
  std::error_code ec;
  for (const std::string& name : options.input_files) {
    if (name == "-" || options.alone || !std::filesystem::exists(name, ec)) {
      found.push_back(name);
      continue;
    }
    if (!std::filesystem::is_directory(name, ec)) {
      const auto text = read_file_contents(name);
      const auto folder = std::filesystem::canonical(name, ec).parent_path();
      // The files of a module are checked together, once.
      if (!text || declares_main(*text) || modules.insert(folder).second)
        found.push_back(name);
      continue;
    }
    if (options.command != Command::Check) {
      const auto program = only_program_in(name);
      if (!program)
        return std::unexpected(program.error());
      found.push_back(program->string());
      continue;
    }
    auto programs = programs_in(name);
    auto files = module::discover_module_files(name, false);
    if (!programs || !files)
      return std::unexpected(programs ? files.error() : programs.error());
    if (files->empty())
      return std::unexpected(support::format("'{}' has no '.tul' files", name));
    if (programs->empty() && modules.insert(std::filesystem::canonical(name, ec)).second)
      programs->push_back(files->front());
    for (const auto& program : *programs)
      found.push_back(program.string());
  }
  return found;
}

/// @brief Validates project and dependency manifests against the running compiler version and
///        applies `[build]` / `[profile]` settings.
/// @param options Command-line options, updated with manifest build settings.
/// @param[out] older Receives manifests written for an older pre-1.0 Tulia release.
/// @return Empty expected on success, or a manifest/version/profile error.
std::expected<void, std::string>
apply_project_settings(DriverOptions& options, std::vector<module::OlderManifestNotice>& older) {
  const std::filesystem::path dir =
      options.input_files.empty() || options.command == Command::Test
          ? std::filesystem::path()
          : std::filesystem::path(options.input_files.front()).parent_path();
  auto cfg = build_search_config(dir, options.std_path);
  std::error_code ec;
  const auto toml = cfg.project_root / "tulia.toml";
  if (cfg.project_root.empty() || !std::filesystem::exists(toml, ec))
    return apply_build_settings(options, nullptr);
  // Read again here, so that a mistake in it is reported.
  auto manifest = module::load_manifest_file(toml);
  if (!manifest)
    return std::unexpected(manifest.error());
  cfg.manifest = *manifest;
  const auto ver = module::parse_tulia_version(TULIA_VERSION);
  if (ver) {
    auto checked = module::check_manifest_versions(cfg, *ver);
    if (!checked)
      return std::unexpected(checked.error());
    older = std::move(*checked);
  }
  return apply_build_settings(options, &*manifest);
}

} // namespace

using detail::Compilation;

Driver::Driver(DriverOptions options) : options_(std::move(options)) {}

std::expected<void, std::string> Driver::settings_from_project() {
  std::vector<module::OlderManifestNotice> older;
  return apply_project_settings(options_, older);
}

int Driver::run(std::istream& in, std::ostream& out, std::ostream& err, std::ostream* log_sink) {
  support::Logger logger(
      support::LoggerConfig{
          .level = options_.log_level,
          .categories = options_.log_categories,
      },
      log_sink != nullptr ? log_sink : &err);

  support::ScopedPhaseTimer total_timer(&logger, support::LogCategory::Driver, "driver_run");

  if (options_.command == Command::ReplSession) {
    return repl::run_repl_session_child(options_.repl_read_fd, options_.repl_write_fd,
                                        options_.repl_ctrl_read_fd, options_.repl_ctrl_write_fd);
  }
  if (options_.command == Command::Batch) {
    std::string line;
    while (std::getline(in, line)) {
      if (!line.starts_with("REQ ")) {
        err << "error[batch]: invalid request header\n";
        return 2;
      }
      std::istringstream hs(line.substr(4));
      std::size_t cwd_len = 0;
      std::size_t argc = 0;
      if (!(hs >> cwd_len >> argc) || cwd_len > 65536 || argc > 1024) {
        err << "error[batch]: malformed request header\n";
        return 2;
      }
      std::string cwd(cwd_len, '\0');
      if (cwd_len > 0 && !in.read(cwd.data(), static_cast<std::streamsize>(cwd_len)))
        break;
      std::vector<std::string> arg_storage;
      arg_storage.reserve(argc);
      for (std::size_t i = 0; i < argc; ++i) {
        std::size_t alen = 0;
        if (!(in >> alen) || alen > (1U << 20U))
          return 2;
        in.get(); // consume '\n'
        std::string a(alen, '\0');
        if (alen > 0 && !in.read(a.data(), static_cast<std::streamsize>(alen)))
          return 2;
        arg_storage.push_back(std::move(a));
      }

      // Consume trailing newline if present before next REQ.
      if (in.peek() == '\n')
        in.get();

      std::error_code ec;
      const auto prev_cwd = std::filesystem::current_path(ec);
      if (!cwd.empty())
        std::filesystem::current_path(cwd, ec);

      std::vector<const char*> argv;
      argv.reserve(arg_storage.size());
      for (const std::string& s : arg_storage)
        argv.push_back(s.c_str());

      std::ostringstream req_out;
      std::ostringstream req_err;
      int status = 0;
      auto parsed = parse_cli_args(static_cast<int>(argv.size()), argv.data());
      if (!parsed) {
        req_err << "error: " << parsed.error() << '\n';
        status = 2;
      } else {
        std::istringstream empty_in;
        status = Driver(*parsed).run(empty_in, req_out, req_err);
      }

      if (!prev_cwd.empty())
        std::filesystem::current_path(prev_cwd, ec);

      const std::string out_str = req_out.str();
      const std::string err_str = req_err.str();
      out << "RES " << status << ' ' << out_str.size() << ' ' << err_str.size() << '\n';
      out.write(out_str.data(), static_cast<std::streamsize>(out_str.size()));
      out.write(err_str.data(), static_cast<std::streamsize>(err_str.size()));
      out.flush();
    }
    return 0;
  }
  if (options_.command == Command::Help) {
    print_usage(out, options_.help_topic);
    return 0;
  }
  if (options_.command == Command::Version) {
    out << version_text(options_.version_verbose) << '\n';
    return 0;
  }
  if (options_.command == Command::Explain)
    return diag::explain_codes(options_.input_files, out, err);
  std::vector<module::OlderManifestNotice> older_manifests;
  if (auto applied = apply_project_settings(options_, older_manifests); !applied) {
    err << "error: " << applied.error() << '\n';
    return 2;
  }
  if (auto target = select_code_target(options_); !target) {
    err << "error: " << target.error() << '\n';
    return 2;
  }
  if (codegen::support_level() == codegen::SupportLevel::Untried) {
    err << (options_.deny_warnings ? "error" : "warning") << ": nobody has tried programs for '"
        << options_.target << "' yet; tested is Linux on x86-64 and, less thoroughly, on aarch64\n";
    if (options_.deny_warnings)
      return 1;
  }

  // Read once, before anything is compiled, so that a wrong limit is reported even when the cache
  // is not needed.
  const std::filesystem::path first_dir =
      options_.input_files.empty() || options_.command == Command::Test
          ? std::filesystem::path()
          : std::filesystem::path(options_.input_files.front()).parent_path();
  auto cache = cache_settings(options_.cache_dir, options_.cache_limit,
                              build_search_config(first_dir, options_.std_path));
  if (!cache) {
    err << "error: " << cache.error() << '\n';
    return 1;
  }
  if (options_.command == Command::Cache)
    return cache_command(*cache, options_.cache_clean, options_.cache_trim, out, err);
  if (options_.command == Command::Repl) {
    if (std::error_code ec;
        !options_.repl_root.empty() && !std::filesystem::is_directory(options_.repl_root, ec)) {
      err << "error: '--root' takes a directory, not '" << options_.repl_root << "'\n";
      return 1;
    }
    ReplSession repl(&logger, {}, options_.std_path, options_.file_size_limit, options_.repl_root);
    const bool interactive = (&in == &std::cin) && support::is_terminal_fd(STDIN_FILENO);
    return repl.run(in, out, err, interactive, options_.repl_plain, options_.repl_no_history);
  }

  if (options_.command == Command::Test) {
    const source::SourceBuffer none("", "");
    return Compilation(options_, none, out, err, logger, *cache, older_manifests).run();
  }

  const auto files = find_programs(options_);
  if (!files) {
    err << "error: " << files.error() << '\n';
    return 1;
  }

  int status = 0;
  for (const auto& path : *files) {
    logger.info(support::LogCategory::Driver, support::format("processing '{}'", path));
    std::expected<std::string, std::string> content;
    if (path == "-") {
      content = support::read_stream_bounded(in, "<stdin>", options_.file_size_limit);
    } else {
      content = read_file_contents(path, options_.file_size_limit);
    }
    if (!content) {
      err << "error: " << content.error() << '\n';
      status = 1;
      continue;
    }
    const source::SourceBuffer buffer(path == "-" ? "<stdin>" : path, std::move(*content));
    const int result =
        Compilation(options_, buffer, out, err, logger, *cache, older_manifests).run();
    if (result != 0)
      status = result;
  }
  return status;
}

} // namespace tulia::driver
