/// @file
/// @brief Implementation of tulia::driver::ReplSession backed by a persistent session child.

#include "tulia/driver/repl.hpp"

#include "module_loader.hpp"
#include "module_search.hpp"
#include "module_snapshot.hpp"
#include "repl_commands.hpp"
#include "repl_decls.hpp"
#include "repl_history.hpp"
#include "repl_screen.hpp"
#include "repl_session.hpp"
#include "repl_tui.hpp"

#include "tulia/ast/ast_printer.hpp"
#include "tulia/ast/import_path.hpp"
#include "tulia/codegen/ir_emitter.hpp"
#include "tulia/codegen/llvm_context.hpp"
#include "tulia/codegen/object_emitter.hpp"
#include "tulia/codegen/pass_pipeline.hpp"
#include "tulia/diag/codes.hpp"
#include "tulia/diag/diagnostic.hpp"
#include "tulia/hir/drop_info.hpp"
#include "tulia/hir/hir_printer.hpp"
#include "tulia/hir/module.hpp"
#include "tulia/lexer/lexer.hpp"
#include "tulia/lexer/token.hpp"
#include "tulia/module/module_graph.hpp"
#include "tulia/module/tulia_mod_io.hpp"
#include "tulia/parser/parser.hpp"
#include "tulia/sema/sema.hpp"
#include "tulia/source/source_buffer.hpp"
#include "tulia/support/file_read.hpp"
#include "tulia/support/format.hpp"
#include "tulia/support/logger.hpp"
#include "tulia/support/terminal.hpp"

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <poll.h>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

namespace tulia::driver {

namespace {

std::atomic<int> g_sigint_write_fd{-1};

void repl_sigint_handler(int /*sig*/) noexcept {
  const int fd = g_sigint_write_fd.load(std::memory_order_relaxed);
  if (fd >= 0) {
    const char byte = 1;
    const ssize_t ignored = ::write(fd, &byte, 1);
    (void)ignored;
  }
}

/// @brief RAII self-pipe and `SIGINT` handler for interactive REPL Ctrl-C delivery.
class ScopedSigintPipe {
public:
  ScopedSigintPipe() {
    int fds[2]{-1, -1};
    if (::pipe(fds) != 0)
      return;
    for (int fd : fds) {
      const int fl = ::fcntl(fd, F_GETFL);
      if (fl >= 0)
        (void)::fcntl(fd, F_SETFL, fl | O_NONBLOCK);
      const int fdfl = ::fcntl(fd, F_GETFD);
      if (fdfl >= 0)
        (void)::fcntl(fd, F_SETFD, fdfl | FD_CLOEXEC);
    }
    read_fd_ = fds[0];
    write_fd_ = fds[1];
    prev_write_fd_ = g_sigint_write_fd.exchange(write_fd_, std::memory_order_acq_rel);
    struct sigaction sa{};
    sa.sa_handler = &repl_sigint_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; // Do not set SA_RESTART so poll/read wakes promptly.
    if (::sigaction(SIGINT, &sa, &prev_action_) == 0)
      installed_ = true;
  }

  ~ScopedSigintPipe() {
    if (installed_)
      (void)::sigaction(SIGINT, &prev_action_, nullptr);
    g_sigint_write_fd.store(prev_write_fd_, std::memory_order_release);
    if (read_fd_ >= 0)
      ::close(read_fd_);
    if (write_fd_ >= 0)
      ::close(write_fd_);
  }

  ScopedSigintPipe(const ScopedSigintPipe&) = delete;
  ScopedSigintPipe& operator=(const ScopedSigintPipe&) = delete;

  [[nodiscard]] int read_fd() const noexcept {
    return read_fd_;
  }

private:
  int read_fd_ = -1;
  int write_fd_ = -1;
  int prev_write_fd_ = -1;
  bool installed_ = false;
  struct sigaction prev_action_{};
};

/// @brief Human-readable wait reason for numeric `WaitKind`.
/// @param kind Numeric `WaitKind` value.
/// @return Static label.
std::string_view wait_kind_label(std::uint8_t kind) noexcept {
  switch (kind) {
  case 0:
    return "task";
  case 1:
    return "task (timeout)";
  case 2:
    return "any task";
  case 3:
    return "channel send";
  case 4:
    return "channel recv";
  case 5:
    return "select";
  case 6:
    return "Mutex";
  case 7:
    return "RwLock";
  case 8:
    return "Semaphore";
  case 9:
    return "WaitGroup";
  case 10:
    return "timer";
  case 11:
    return "I/O";
  default:
    return "wait";
  }
}

/// @brief Formats one live task line for `@tasks`.
/// @param t Task snapshot.
/// @return Formatted single-line summary ending in `\n`.
std::string format_task_line(const repl::TaskSnapshot& t) {
  std::string state_str;
  if (t.cancel_requested) {
    state_str = "cancelling";
  } else if (t.is_waiting || t.state == 3) {
    state_str = "waiting";
  } else if (t.state == 0) {
    state_str = "queued";
  } else if (t.state == 4) {
    state_str = "done";
  } else {
    state_str = "running";
  }
  std::string line = support::format("#{}  {}  {}", t.id, t.function_name, state_str);
  if (t.is_waiting) {
    const std::int64_t secs = t.wait_duration_ms / 1000;
    line += support::format(" ({}, since {} s)", wait_kind_label(t.wait_kind), secs);
  }
  if (t.spawn_line > 0)
    line += support::format("  [line {}]", t.spawn_line);
  line.push_back('\n');
  return line;
}

/// @brief Parses a positive task ID argument (with optional leading `#`).
/// @param raw Argument text.
/// @return Parsed ID, or `std::nullopt` if malformed.
std::optional<std::uint64_t> parse_task_id(std::string_view raw) noexcept {
  while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front())) != 0)
    raw.remove_prefix(1);
  while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back())) != 0)
    raw.remove_suffix(1);
  if (!raw.empty() && raw.front() == '#')
    raw.remove_prefix(1);
  if (raw.empty())
    return std::nullopt;
  std::uint64_t val = 0;
  for (const char c : raw) {
    if (std::isdigit(static_cast<unsigned char>(c)) == 0)
      return std::nullopt;
    const auto digit = static_cast<std::uint64_t>(c - '0');
    if (val > (UINT64_MAX - digit) / 10)
      return std::nullopt;
    val = val * 10 + digit;
  }
  return val > 0 ? std::optional<std::uint64_t>(val) : std::nullopt;
}

/// @brief Trims leading and trailing ASCII whitespace from @p sv.
/// @param sv Input view.
/// @return Trimmed view.
std::string_view trim_ws(std::string_view sv) noexcept {
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0)
    sv.remove_prefix(1);
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0)
    sv.remove_suffix(1);
  return sv;
}

/// @brief Returns `true` if @p sv starts with keyword @p kw followed by whitespace or delimiter.
/// @param sv Trimmed input snippet.
/// @param kw Keyword prefix.
/// @return `true` if @p sv starts with @p kw as a whole token.
bool starts_with_kw(std::string_view sv, std::string_view kw) noexcept {
  if (!sv.starts_with(kw))
    return false;
  if (sv.size() == kw.size())
    return true;
  const auto next = static_cast<unsigned char>(sv[kw.size()]);
  return std::isalnum(next) == 0 && next != '_';
}

/// @brief Checks if a source snippet is a top-level declaration (`pub`, `struct`, `enum`,
///        `interface`, `type`, `fun`, or `@[...]`).
/// @param sv Trimmed input snippet.
/// @return `true` for top-level declarations.
bool is_top_decl(std::string_view sv) noexcept {
  if (sv.starts_with("@[")) {
    const std::size_t close = sv.find(']');
    if (close == std::string_view::npos)
      return false;
    const std::string_view after = trim_ws(sv.substr(close + 1));
    return !after.empty() && !after.starts_with('{') && is_top_decl(after);
  }
  return starts_with_kw(sv, "pub") || starts_with_kw(sv, "struct") || starts_with_kw(sv, "enum") ||
         starts_with_kw(sv, "interface") || starts_with_kw(sv, "type") ||
         starts_with_kw(sv, "fun") || starts_with_kw(sv, "extern");
}

/// @brief Checks if a source snippet should be executed as a statement rather than a bare
///        expression.
/// @param sv Trimmed input snippet.
/// @return `true` if statement-like.
bool is_stmt_like(std::string_view sv) noexcept {
  if (starts_with_kw(sv, "var") || starts_with_kw(sv, "const") || starts_with_kw(sv, "for") ||
      starts_with_kw(sv, "select") || starts_with_kw(sv, "region") ||
      starts_with_kw(sv, "return") || sv.starts_with('{') || (!sv.empty() && sv.back() == ';')) {
    return true;
  }
  // Labeled loop or block (`:outer for ...`).
  if (sv.starts_with(':')) {
    std::size_t i = 1;
    while (i < sv.size() && (std::isalnum(static_cast<unsigned char>(sv[i])) != 0 || sv[i] == '_'))
      ++i;
    const std::string_view rest = trim_ws(sv.substr(i));
    if (starts_with_kw(rest, "for") || rest.starts_with('{'))
      return true;
  }
  return false;
}

/// @brief Checks if @p sv is a simple identifier (`[A-Za-z_][A-Za-z0-9_]*`).
/// @param sv Trimmed input view.
/// @return `true` if @p sv is a single identifier.
bool is_simple_ident(std::string_view sv) noexcept {
  if (sv.empty())
    return false;
  const auto first = static_cast<unsigned char>(sv.front());
  if (std::isalpha(first) == 0 && first != '_')
    return false;
  for (std::size_t i = 1; i < sv.size(); ++i) {
    const auto c = static_cast<unsigned char>(sv[i]);
    if (std::isalnum(c) == 0 && c != '_')
      return false;
  }
  return true;
}

/// @brief Resolves the path to the `tulia` binary used to launch `--repl-session`.
/// @param explicit_path Caller-provided executable override, or empty.
/// @return Resolved executable path.
std::filesystem::path resolve_session_executable(const std::filesystem::path& explicit_path) {
  std::error_code ec;
  if (!explicit_path.empty())
    return explicit_path;
  if (const char* env_bin = std::getenv("TULIA_REPL_BIN"); env_bin != nullptr && *env_bin != '\0')
    return std::filesystem::path(env_bin);
  auto self = std::filesystem::read_symlink("/proc/self/exe", ec);
  if (!ec && !self.empty()) {
    const std::string fname = self.filename().string();
    if (!fname.starts_with("test_"))
      return self;
    // Running inside Catch2 test binary (e.g. `<build>/tests/test_driver`): locate `tulia`.
    auto sibling = self.parent_path().parent_path() / "tools" / "tulia" / "tulia";
    if (std::filesystem::exists(sibling, ec))
      return sibling;
    auto beside = self.parent_path() / "tulia";
    if (std::filesystem::exists(beside, ec))
      return beside;
  }
  return "tulia";
}

/// @brief Computes 1-based `(line, column)` for byte offset @p off within @p text.
/// @param text Source text.
/// @param off Byte offset clamped to `text.size()`.
/// @return Pair of 1-based line and column numbers.
std::pair<std::uint32_t, std::uint32_t> offset_to_line_col(std::string_view text,
                                                           std::size_t off) noexcept {
  off = std::min(off, text.size());
  std::uint32_t line = 1;
  std::uint32_t col = 1;
  for (std::size_t i = 0; i < off; ++i) {
    if (text[i] == '\n') {
      ++line;
      col = 1;
    } else {
      ++col;
    }
  }
  return {line, col};
}

/// @brief Remaps a diagnostic emitted on synthetic wrapper source back to the user's input buffer.
/// @param d Original diagnostic.
/// @param user_buf Buffer holding only what the user typed (named `input N`).
/// @param user_offset Byte offset where the user's text begins in the wrapper buffer.
/// @param wrapper The wrapper source.
/// @return Remapped diagnostic suitable for rendering against @p user_buf.
diag::Diagnostic remap_to_user(const diag::Diagnostic& d, const source::SourceBuffer& user_buf,
                               std::size_t user_offset, std::string_view wrapper) {
  diag::Diagnostic out = d;
  const std::string_view utext = user_buf.content();
  std::size_t rel = utext.size();
  if (d.span.start.offset >= user_offset && d.span.start.offset <= user_offset + utext.size()) {
    rel = d.span.start.offset - user_offset;
  } else if (d.span.start.offset < user_offset) {
    rel = 0;
  }
  const auto [line, col] = offset_to_line_col(utext, rel);
  out.span.start.file = 0;
  out.span.start.line = line;
  out.span.start.column = col;
  out.span.start.offset = rel;
  if (rel < utext.size()) {
    const std::size_t max_len = utext.size() - rel;
    out.span.length = std::min<std::size_t>(std::max<std::size_t>(d.span.length, 1), max_len);
  } else {
    out.span.length = 0;
  }
  for (diag::RelatedSpan& related : out.related) {
    if (!related.span || related.span->start.file != 0)
      continue;
    const std::size_t at = related.span->start.offset;
    if (at >= user_offset && at < user_offset + utext.size()) {
      const auto [related_line, related_col] = offset_to_line_col(utext, at - user_offset);
      related.span->start.line = related_line;
      related.span->start.column = related_col;
      related.span->start.offset = at - user_offset;
      continue;
    }
    // Written in an earlier input, which has no place to point at any more.
    const std::string_view before = wrapper.substr(0, std::min(at, wrapper.size()));
    const std::size_t start = before.rfind('\n') + 1;
    related.message += support::format(", in an earlier input: {}",
                                       wrapper.substr(start, wrapper.find('\n', start) - start));
    related.span.reset();
  }
  return out;
}

/// @brief Splits a loaded `.tul` script into `import` lines, top-level declarations, and
///        top-level statements using the real compiler lexer for exact delimiter/string tracking.
struct LoadedScriptParts {
  std::vector<std::string> imports; ///< Top-level `import ...;` lines.
  std::vector<std::string> decls;   ///< Top-level declarations (`fun`, `struct`, `enum`, ...).
  std::vector<std::string> stmts;   ///< Top-level executable statements (`var`, `const`, ...).
};

/// @brief Splits @p content into imports, declarations, and statements.
/// @param content Full file text.
/// @return Structured parts in source order within each category.
LoadedScriptParts split_repl_script(std::string_view content) {
  LoadedScriptParts parts;
  const source::SourceBuffer buf("<load>", std::string(content));
  diag::DiagnosticEngine diags;
  lexer::Lexer lex(buf, diags);

  int brace = 0;
  int paren = 0;
  int bracket = 0;
  std::size_t chunk_start = 0;
  bool has_token = false;

  const auto flush_chunk = [&](std::size_t end_off) {
    if (!has_token || end_off <= chunk_start || end_off > content.size()) {
      chunk_start = end_off;
      has_token = false;
      return;
    }
    const std::string_view raw = trim_ws(content.substr(chunk_start, end_off - chunk_start));
    chunk_start = end_off;
    has_token = false;
    if (raw.empty())
      return;
    if (starts_with_kw(raw, "import")) {
      std::string imp(raw);
      if (!imp.ends_with(';'))
        imp.push_back(';');
      parts.imports.push_back(std::move(imp));
    } else if (is_top_decl(raw)) {
      parts.decls.emplace_back(raw);
    } else {
      parts.stmts.emplace_back(raw);
    }
  };

  while (true) {
    const lexer::Token tok = lex.next_token();
    if (tok.kind == lexer::TokenKind::EndOfFile) {
      flush_chunk(content.size());
      break;
    }
    if (!has_token) {
      chunk_start = tok.span.start.offset;
      has_token = true;
    }
    const std::size_t tok_end = tok.span.start.offset + tok.span.length;
    switch (tok.kind) {
    case lexer::TokenKind::LBrace:
    case lexer::TokenKind::DotLBrace:
      ++brace;
      break;
    case lexer::TokenKind::RBrace:
      if (brace > 0)
        --brace;
      if (brace == 0 && paren == 0 && bracket == 0) {
        const std::string_view chunk = trim_ws(content.substr(chunk_start, tok_end - chunk_start));
        // Keep `type`/`const`/struct declarations closing with `}` as standalone chunks.
        if (is_top_decl(chunk) || starts_with_kw(chunk, "for") || starts_with_kw(chunk, "region") ||
            starts_with_kw(chunk, "select") || chunk.starts_with('{') || chunk.starts_with(':')) {
          flush_chunk(tok_end);
        }
      }
      break;
    case lexer::TokenKind::LParen:
      ++paren;
      break;
    case lexer::TokenKind::RParen:
      if (paren > 0)
        --paren;
      break;
    case lexer::TokenKind::LBracket:
    case lexer::TokenKind::GenericOpen:
      ++bracket;
      break;
    case lexer::TokenKind::RBracket:
      if (bracket > 0)
        --bracket;
      break;
    case lexer::TokenKind::Semicolon:
      if (brace == 0 && paren == 0 && bracket == 0)
        flush_chunk(tok_end);
      break;
    default:
      break;
    }
  }
  return parts;
}

/// @brief Writes @p data to @p path, refusing to overwrite when @p force is `false`.
/// @param path Destination file path.
/// @param data Bytes to write.
/// @param force When `true`, truncates existing files; when `false`, fails with `O_EXCL`.
/// @return Empty expected on success, or a human-readable error message.
std::expected<void, std::string> write_save_file(const std::string& path, std::string_view data,
                                                 bool force) {
  const int flags = O_WRONLY | O_CREAT | O_CLOEXEC | (force ? O_TRUNC : O_EXCL);
  const int fd = ::open(path.c_str(), flags, 0644);
  if (fd < 0) {
    if (!force && errno == EEXIST) {
      return std::unexpected(
          support::format("'{}' already exists; use '@save! {}' to overwrite", path, path));
    }
    return std::unexpected(
        support::format("cannot open '{}' for writing: {}", path, std::strerror(errno)));
  }
  const char* ptr = data.data();
  std::size_t rem = data.size();
  while (rem > 0) {
    const ssize_t n = ::write(fd, ptr, rem);
    if (n > 0) {
      ptr += n;
      rem -= static_cast<std::size_t>(n);
    } else if (n < 0 && errno == EINTR) {
      continue;
    } else {
      const std::string err = std::strerror(errno);
      ::close(fd);
      return std::unexpected(support::format("failed writing '{}': {}", path, err));
    }
  }
  if (::close(fd) != 0)
    return std::unexpected(support::format("failed closing '{}': {}", path, std::strerror(errno)));
  return {};
}

/// @brief Tee screen wrapper recording plain-text transcript entries for `@save work.txt`.
class TranscriptScreen final : public repl::ReplScreen {
public:
  TranscriptScreen(repl::ReplScreen& inner, std::string& transcript)
      : inner_(inner), transcript_(transcript) {}

  [[nodiscard]] std::optional<repl::InputLine> read_line(bool continuation) override {
    return inner_.read_line(continuation);
  }

  void emit(const repl::ReplEvent& event) override {
    std::visit(
        [this](const auto& ev) {
          using T = std::decay_t<decltype(ev)>;
          if constexpr (std::is_same_v<T, repl::ResultEvent>) {
            append(ev.value + " : " + ev.type + "\n");
          } else if constexpr (std::is_same_v<T, repl::ProgramOutputEvent>) {
            append(ev.text);
          } else if constexpr (std::is_same_v<T, repl::DiagnosticEvent>) {
            append(ev.rendered);
          } else if constexpr (std::is_same_v<T, repl::TaskEvent>) {
            append(ev.summary + "\n");
          } else if constexpr (std::is_same_v<T, repl::NoticeEvent>) {
            append(ev.text);
          }
        },
        event);
    inner_.emit(event);
  }

private:
  static constexpr std::size_t kMaxTranscriptBytes = 16ULL * 1024ULL * 1024ULL;
  repl::ReplScreen& inner_;
  std::string& transcript_;

  void append(std::string_view text) {
    if (transcript_.size() >= kMaxTranscriptBytes)
      return;
    const std::size_t take = std::min(text.size(), kMaxTranscriptBytes - transcript_.size());
    transcript_.append(text.substr(0, take));
  }
};

/// @brief One accepted REPL statement tracked for `@save work.tul`.
struct SavedStatement {
  std::string source;                  ///< Accepted statement source text.
  std::set<std::size_t> defined_slots; ///< Variable slot IDs exported by this statement.
  std::set<std::size_t> used_slots;    ///< Variable slot IDs imported by this statement.
};

/// @brief Writes one line of a notice about several names.
/// @param label What happened to them, such as `restored`.
/// @param names The names.
/// @return The line, or nothing without names.
std::string notice_line(std::string_view label, const std::vector<std::string>& names) {
  std::string line;
  for (const std::string& name : names)
    line += support::format("{}{}", line.empty() ? "" : ", ", name);
  return names.empty() ? line : support::format("{}: {}\n", label, line);
}

/// @brief Writes the line about declarations that no longer compile.
/// @param invalidated Their names, each with the reason.
/// @return The line, or nothing without declarations.
std::string invalidated_line(const std::vector<std::pair<std::string, std::string>>& invalidated) {
  std::vector<std::string> names;
  names.reserve(invalidated.size());
  for (const auto& [name, reason] : invalidated)
    names.push_back(support::format("{} ({})", name, reason));
  return notice_line("invalidated", names);
}

/// @brief Tells whether a declaration makes a type.
/// @param kind Its kind.
/// @return `true` if so.
bool is_type_kind(repl::DeclKind kind) noexcept {
  return kind == repl::DeclKind::Struct || kind == repl::DeclKind::Enum ||
         kind == repl::DeclKind::Interface || kind == repl::DeclKind::TypeAlias;
}

/// @brief What to do with diagnostics during compilation.
enum class Errors : std::uint8_t {
  Show,       ///< Render errors and warnings to the screen.
  Hide,       ///< Suppress all output (used for probing).
  ShowUnused, ///< Ignore `S0037` unused-value errors (used for `@ast`/`@hir`/`@ir`).
};

/// @brief Metadata for one persistent REPL session variable.
struct ReplVar {
  std::size_t slot_id = 0;           ///< Monotonic slot ID.
  std::string name;                  ///< User variable name.
  std::string type_str;              ///< Canonical type spelling.
  std::string external_symbol;       ///< Storage symbol (`__repl_var_<id>`).
  std::string external_alive_symbol; ///< 1-byte alive flag symbol (`__repl_alive_<id>`).
  bool is_const = false;             ///< `true` for `const`, `false` for `var`.
  bool moved = false;                ///< `true` if moved out on an earlier line.
  bool shadowed = false;             ///< `true` if shadowed by a newer binding of the same name.
  bool needs_drop = false;           ///< `true` if the session must run its destructor.
  /// Reserved for Phase 67 (live references across lines): slot IDs borrowed by this variable.
  std::vector<std::size_t> loaned_from = {};
};

} // namespace

/// @brief Private state and implementation of ReplSession.
struct ReplSession::Impl {
  /// @brief An imported module as machine code.
  struct CompiledUnit {
    std::uint64_t hash = 0;        ///< See ModuleState::hash.
    std::vector<std::byte> object; ///< Bytes of the object file.
  };

  /// @brief An imported module as the running session knows it.
  struct LoadedUnit {
    std::uint64_t hash = 0; ///< See ModuleState::hash.
    bool has_code = false;  ///< Whether its object was loaded; one with only types has none.
  };

  /// @brief An imported module as a line was checked with it.
  struct ModuleState {
    std::string name; ///< Canonical name.
    /// Hash of its source and of all that it imports, however indirectly: its machine code also
    /// holds the layouts and constants of those.
    std::uint64_t hash = 0;
  };

  support::Logger* logger = nullptr;        ///< Optional compiler logger.
  std::filesystem::path session_executable; ///< Optional override path to the `tulia` binary.
  std::string std_path;                     ///< Optional override for the standard library dir.
  std::filesystem::path root; ///< Where the project is looked for; empty for the current directory.
  std::uintmax_t file_size_limit = support::kDefaultFileSizeLimit; ///< Max bytes for loaded files.

  std::vector<std::string> imports;        ///< Accumulated `import` lines.
  std::vector<repl::ReplDecl> decls;       ///< Structured top-level declarations & consts.
  std::set<std::string> const_names;       ///< Names of accumulated compile-time constants.
  std::vector<ReplVar> vars;               ///< Session variables (live, moved, and shadowed).
  std::vector<SavedStatement> saved_stmts; ///< Accepted runtime statements for `@save work.tul`.
  std::set<std::size_t> dropped_slot_ids;  ///< Slot IDs removed by `@forget` or type replacement.
  std::string transcript;                  ///< Recorded plain-text transcript for `@save work.txt`.
  std::size_t eval_counter = 1; ///< 1-based input counter for diagnostics and line names.
  std::size_t next_slot_id = 0; ///< Monotonic slot ID for fixed-address session vars.
  repl::ReplChildProcess child; ///< Active persistent session child process.
  /// Imported modules that lines run by `child` used, by canonical name.
  std::map<std::string, LoadedUnit> loaded_units;
  /// Sources of the modules as the session read them first; `@reload` reads them again.
  ModuleSnapshot modules;
  /// Hash of each module in `modules` that a line was checked with; see ModuleState::hash.
  std::map<std::string, std::uint64_t, std::less<>> module_hashes;
  std::set<std::string> reported_changes; ///< Changed modules that the user was told about.
  /// How often each type of the session was replaced, by name.
  std::map<std::string, std::uint64_t, std::less<>> type_replacements;
  /// Objects of imported modules, kept here so that a session restart does not emit them again.
  std::map<std::string, CompiledUnit> unit_cache;
  int interrupt_fd = -1;               ///< Optional non-blocking pipe fd delivering Ctrl-C bytes.
  int exec_poll_fd = -1;               ///< Optional extra poll fd for responsive full-screen exec.
  repl::ExecPollCallback exec_poll_cb; ///< Optional callback run during `run_line`.

  /// @brief Returns `true` if an active variable or compile-time constant named @p name exists.
  /// @param name Identifier to check.
  /// @return `true` when @p name refers to an active session variable or constant.
  [[nodiscard]] bool has_live_var(std::string_view name) const noexcept {
    if (const_names.contains(std::string(name)))
      return true;
    for (const ReplVar& v : vars) {
      if (!v.shadowed && v.name == name)
        return true;
    }
    return false;
  }

  /// @brief Writes a canonical type so that it can be parsed.
  /// @param type Canonical spelling, such as `std/collections.Vec![i64]`.
  /// @param names Receives an identifier for each module. Few canonical names can be written in a
  ///        type, and one that can, such as `acme`, may name another module in the session.
  /// @return The type with these identifiers, such as `__ReplMod0.Vec![i64]`.
  static std::string writable_type(std::string_view type,
                                   std::map<std::string, std::string, std::less<>>& names) {
    std::string out;
    while (!type.empty()) {
      const auto end = std::ranges::find_if_not(type, ast::is_import_path_char);
      std::string_view name = type.substr(0, static_cast<std::size_t>(end - type.begin()));
      type.remove_prefix(name.size());
      // The dots of `...` belong to no name.
      const std::size_t dots = std::min(name.find_first_not_of('.'), name.size());
      out += name.substr(0, dots);
      name.remove_prefix(dots);
      if (const auto dot = name.find('.'); dot != std::string_view::npos) {
        const std::string_view module = name.substr(0, dot);
        name.remove_prefix(module.size());
        auto known = std::ranges::find(
            names, module, [](const auto& entry) -> std::string_view { return entry.second; });
        if (known == names.end())
          known = names.emplace(support::format("__ReplMod{}", names.size()), module).first;
        out += known->first;
      }
      out += name;
      if (!type.empty()) {
        out += type.front();
        type.remove_prefix(1);
      }
    }
    return out;
  }

  /// @brief Builds the preamble containing imports, valid declarations (except those in @p skip),
  ///        and synthetic type aliases for active session variables.
  /// @param sema_ctx Output context populated with active session variables, or null.
  /// @param skip Indices in `decls` to exclude from the preamble.
  /// @return Preamble source text.
  [[nodiscard]] std::string build_preamble_excluding(sema::ReplSemaContext* sema_ctx,
                                                     const std::set<std::size_t>& skip) const {
    std::string out;
    for (const auto& imp : imports) {
      out += imp;
      out.push_back('\n');
    }
    for (std::size_t i = 0; i < decls.size(); ++i) {
      if (!decls[i].valid || skip.contains(i))
        continue;
      out += decls[i].source;
      out.push_back('\n');
    }
    if (sema_ctx != nullptr) {
      sema_ctx->existing_vars.clear();
      sema_ctx->module_names.clear();
      sema_ctx->next_slot_id = next_slot_id;
      for (const ReplVar& v : vars) {
        if (v.shadowed)
          continue;
        const std::string alias = support::format("__ReplTy{}", v.slot_id);
        out += support::format("type {} = {};\n", alias,
                               writable_type(v.type_str, sema_ctx->module_names));
        sema_ctx->existing_vars.push_back(sema::ReplExternalVar{
            .name = v.name,
            .type_alias = alias,
            .external_symbol = v.external_symbol,
            .external_alive_symbol = v.external_alive_symbol,
            .is_const = v.is_const,
            .moved = v.moved,
        });
      }
    }
    return out;
  }

  /// @brief Builds the preamble containing imports, valid declarations, and synthetic type aliases
  ///        for active session variables.
  /// @param sema_ctx Output context populated with active session variables.
  /// @return Preamble source text.
  [[nodiscard]] std::string build_preamble(sema::ReplSemaContext* sema_ctx) const {
    return build_preamble_excluding(sema_ctx, {});
  }

  /// @brief Drops all session variables matching @p pred in reverse creation order via `DropSlot`.
  /// @param pred Predicate returning `true` for variables to drop and remove.
  /// @param screen Screen receiving any destructor output or trap restart notice.
  /// @param child_died Optional output flag set to `true` if a destructor trapped/killed the child.
  /// @return Names of active (unshadowed, unmoved) variables that were cleared.
  template <typename Pred>
  std::vector<std::string> drop_vars_matching(const Pred& pred, repl::ReplScreen& screen,
                                              bool* child_died = nullptr) {
    const auto on_output = [&screen](bool is_stderr, std::string_view chunk) {
      screen.emit(repl::ProgramOutputEvent{.is_stderr = is_stderr, .text = std::string(chunk)});
    };
    std::vector<std::string> cleared;
    std::vector<std::size_t> to_remove;
    for (std::size_t i = vars.size(); i-- > 0;) {
      if (!pred(vars[i]))
        continue;
      to_remove.push_back(i);
      dropped_slot_ids.insert(vars[i].slot_id);
      if (!vars[i].shadowed && !vars[i].moved)
        cleared.push_back(vars[i].name);
      if (child.is_running() && !vars[i].moved) {
        auto res = child.drop_slot(vars[i].external_symbol, on_output);
        if (res && res->child_died) {
          if (child_died != nullptr)
            *child_died = true;
          handle_child_exit(res->exit_info, screen);
          return cleared;
        }
      }
    }
    for (const std::size_t idx : to_remove)
      vars.erase(vars.begin() + static_cast<std::ptrdiff_t>(idx));
    std::ranges::reverse(cleared);
    return cleared;
  }

  /// @brief Ensures the session child process is running, starting it if needed.
  /// @return Empty expected on success, or an OS error message.
  [[nodiscard]] std::expected<void, std::string> ensure_child() {
    if (child.is_running())
      return {};
    loaded_units.clear();
    return child.start(resolve_session_executable(session_executable));
  }

  /// @brief Reports a session child termination and restarts a fresh session preserving
  ///        imports, declarations, and compile-time constants.
  /// @param info Details of how the child exited.
  /// @param screen Screen receiving restart notices.
  /// @param interrupted `true` when triggered by a double Ctrl-C forced restart.
  void handle_child_exit(const repl::ChildExitInfo& info, repl::ReplScreen& screen,
                         bool interrupted = false) {
    std::string notice;
    if (interrupted) {
      notice = "session interrupted; restarting\n";
    } else {
      switch (info.kind) {
      case repl::ChildExitKind::CleanExit:
        notice = support::format("session exited with status {}\n", info.exit_code);
        break;
      case repl::ChildExitKind::Trap:
        notice = "session trapped; restarting\n";
        break;
      case repl::ChildExitKind::Signal: {
        const char* sig_name = ::strsignal(info.signal_num);
        notice = support::format("session terminated by signal {} ({}); restarting\n",
                                 info.signal_num, sig_name != nullptr ? sig_name : "unknown");
        break;
      }
      case repl::ChildExitKind::None:
        return;
      }
    }

    std::vector<std::string> cleared;
    for (const ReplVar& v : vars) {
      if (!v.shadowed && !v.moved)
        cleared.push_back(v.name);
    }
    if (!cleared.empty()) {
      notice += "cleared variables: ";
      for (std::size_t i = 0; i < cleared.size(); ++i) {
        if (i > 0)
          notice += ", ";
        notice += cleared[i];
      }
      notice.push_back('\n');
    }

    vars.clear();
    loaded_units.clear();
    screen.emit(repl::DiagnosticEvent{.is_error = true, .rendered = notice});
    if (auto restarted = ensure_child(); !restarted) {
      screen.emit(repl::DiagnosticEvent{
          .is_error = true,
          .rendered =
              support::format("error[repl]: failed to restart session: {}\n", restarted.error()),
      });
    }
  }

  /// @brief Compiled HIR module together with its imported source buffers (for DWARF line tables).
  struct CompiledHir {
    hir::HirModule mod;                                             ///< Lowered HIR module.
    std::vector<std::shared_ptr<const source::SourceBuffer>> files; ///< Imported buffers (1..N).
    std::vector<ModuleState> modules; ///< Imported modules; one comes after its own imports.
  };

  /// @brief Hashes every imported module.
  /// @param modules The loaded modules.
  /// @return The modules in the order in which they were loaded.
  static std::vector<ModuleState> hash_modules(const LoadedModules& modules) {
    std::vector<ModuleState> states;
    std::map<std::string_view, std::uint64_t> hashes;
    for (const sema::ImportedModule& imported : modules.imports) {
      const std::string& name = imported.canonical_name;
      std::string text;
      for (const std::uint32_t file : modules.module_files.at(name)) {
        text += modules.buffers.at(file - 1)->content();
        text += '\0';
      }
      for (const std::string& import : modules.direct_imports.at(name))
        text += support::format("{}={};", import, hashes.at(import));
      const std::uint64_t hash = module::compute_source_hash(text);
      hashes.emplace(name, hash);
      states.push_back(ModuleState{.name = name, .hash = hash});
    }
    return states;
  }

  /// @brief Compiles @p wrapper_src with clean diagnostic remapping back to @p user_buf.
  /// @param user_buf Buffer holding only the user's input.
  /// @param wrapper_src Full wrapper source text to parse and analyze.
  /// @param user_offset Byte offset of user text inside @p wrapper_src.
  /// @param screen Screen receiving remapped diagnostics.
  /// @param repl_ctx Optional REPL semantic context.
  /// @param errors Diagnostic visibility policy.
  /// @return Lowered HIR module and imported source buffers, or `std::nullopt` on error.
  [[nodiscard]] std::optional<CompiledHir>
  compile_to_hir(const source::SourceBuffer& user_buf, std::string_view wrapper_src,
                 std::size_t user_offset, repl::ReplScreen& screen, sema::ReplSemaContext* repl_ctx,
                 Errors errors = Errors::Show) {
    const source::SourceBuffer buf{std::string(user_buf.name()), std::string(wrapper_src)};
    diag::DiagnosticEngine diags;
    LoadedModules loaded;
    ModuleSnapshot snapshot = modules;
    const auto file_of_module = [&loaded](std::uint32_t file) -> const source::SourceBuffer* {
      return file == 0 || file > loaded.buffers.size() ? nullptr : loaded.buffers[file - 1].get();
    };
    const auto emit_diags = [&] {
      bool any_err = false;
      for (const auto& d : diags.diagnostics()) {
        if (errors == Errors::ShowUnused && d.code == diag::Code::S0037)
          continue;
        if (d.severity == diag::DiagnosticSeverity::Error)
          any_err = true;
        if (errors == Errors::Hide)
          continue;
        std::ostringstream rendered;
        const std::uint32_t file = d.span.start.file;
        if (file == 0) {
          const diag::Diagnostic mapped = remap_to_user(d, user_buf, user_offset, wrapper_src);
          diag::render_diagnostic(mapped, user_buf, rendered, 1, file_of_module);
        } else {
          diag::render_diagnostic(d, *loaded.buffers.at(file - 1), rendered, 1, file_of_module);
        }
        screen.emit(repl::DiagnosticEvent{
            .is_error = d.severity == diag::DiagnosticSeverity::Error,
            .rendered = rendered.str(),
        });
        if (d.code == diag::Code::S0006) {
          for (const repl::ReplDecl& rd : decls) {
            if (!rd.valid && d.message.contains(support::format("'{}'", rd.name))) {
              screen.emit(repl::DiagnosticEvent{
                  .is_error = false,
                  .rendered =
                      support::format("note: '{}' was invalidated ({}); re-enter it to restore\n",
                                      rd.name, rd.invalid_reason),
              });
              break;
            }
          }
        }
      }
      return any_err;
    };

    parser::Parser p(buf, diags, logger);
    const auto parsed = p.parse_program();
    if (!diags.has_errors())
      load_imported_modules(parsed.program, {}, root, std_path, logger, diags, loaded, &snapshot);
    if (diags.has_errors()) {
      (void)emit_diags();
      return std::nullopt;
    }

    sema::SemanticAnalyzer sa(diags, logger);
    const std::array programs{&parsed.program};
    auto hir_mod = sa.analyze_with_imports("repl", programs, loaded.imports, {}, repl_ctx);
    if (emit_diags())
      return std::nullopt;
    auto states = hash_modules(loaded);
    // Only now: after an error, the corrected files are to be read.
    modules = std::move(snapshot);
    for (const ModuleState& state : states)
      module_hashes.insert_or_assign(state.name, state.hash);
    return CompiledHir{.mod = std::move(hir_mod),
                       .files = std::move(loaded.buffers),
                       .modules = std::move(states)};
  }

  /// @brief Loads the imported modules that the session does not have yet.
  /// @param compiled Lowered HIR module with the imported modules.
  /// @return Nothing, or why a module cannot be loaded.
  [[nodiscard]] std::expected<void, std::string> load_units(const CompiledHir& compiled) {
    std::set<std::string_view> with_code;
    for (const auto& fn : compiled.mod.functions) {
      if (!fn.module.empty() && fn.body != nullptr)
        with_code.insert(fn.module);
    }
    for (const ModuleState& state : compiled.modules) {
      LoadedUnit& unit =
          loaded_units.try_emplace(state.name, LoadedUnit{.hash = state.hash}).first->second;
      if (unit.has_code || !with_code.contains(state.name))
        continue;
      auto cached = unit_cache.find(state.name);
      if (cached == unit_cache.end() || cached->second.hash != state.hash) {
        auto object = emit_unit(compiled.mod, state.name);
        if (!object)
          return std::unexpected(std::move(object.error()));
        cached = unit_cache
                     .insert_or_assign(
                         state.name, CompiledUnit{.hash = state.hash, .object = *std::move(object)})
                     .first;
      }
      if (auto loaded = child.load_object(state.name, cached->second.object, ""); !loaded)
        return std::unexpected(loaded.error());
      unit.has_code = true;
    }
    return {};
  }

  /// @brief Lists the versions of all modules and replaced types, for the tags of `Any` values.
  /// @return A number for each name; see codegen::EmitOptions::type_versions.
  [[nodiscard]] std::map<std::string, std::uint64_t, std::less<>> type_versions() const {
    auto versions = module_hashes;
    versions.insert(type_replacements.begin(), type_replacements.end());
    return versions;
  }

  /// @brief Forgets the modules, so that the next line reads them from the disk.
  void forget_modules() {
    loaded_units.clear();
    modules = {};
    module_hashes.clear();
    reported_changes.clear();
    type_replacements.clear();
  }

  /// @brief Tells where `@self` is, which depends on where the session was started.
  /// @return The notice for the start of a session.
  [[nodiscard]] std::string self_notice() const {
    std::error_code ec;
    const auto dir = module::package_root(build_search_config(root, std_path));
    const auto path = std::filesystem::weakly_canonical(dir.empty() ? "." : dir, ec);
    return support::format("modules: '@self' is {}\n", path.string());
  }

  /// @brief Tells the user once about each module whose files are no longer those in use.
  /// @param screen Receives the notices.
  void report_changed_modules(repl::ReplScreen& screen) {
    std::set<std::string> changed;
    for (const ChangedModule& module : modules.changed_modules()) {
      changed.insert(module.name);
      if (reported_changes.contains(module.name))
        continue;
      screen.emit(repl::NoticeEvent{
          .text = module.is_gone
                      ? support::format("note: the files of '{}' are gone; the session keeps its "
                                        "copy until '@reload'\n",
                                        module.name)
                      : support::format("note: '{}' changed on disk; '@reload' uses the new "
                                        "version\n",
                                        module.name)});
    }
    reported_changes = std::move(changed);
  }

  /// @brief Removes the imports whose module is not there any more.
  /// @param names Receives the names that these modules had in the session.
  /// @return A line for each, with the reason.
  [[nodiscard]] std::string drop_missing_imports(std::set<std::string>& names) {
    std::string notice;
    const auto config = build_search_config(root, std_path);
    std::vector<std::string> kept;
    for (const std::string& line : imports) {
      for (repl::ReplImport& import : repl::inspect_repl_imports(line)) {
        if (const auto dir = module::resolve_import_directory(import.path, config); !dir) {
          notice += support::format("dropped '{}': {}\n", import.source, dir.error());
          names.insert(std::move(import.name));
        } else {
          kept.push_back(std::move(import.source));
        }
      }
    }
    imports = std::move(kept);
    return notice;
  }

  /// @brief Reads all modules from the disk again, and clears what depends on the changed ones.
  ///
  /// Everything else keeps its value, with the machine code it was made with. With an error in a
  /// module, the session stays as it is.
  /// @param screen Receives the errors, or what was done.
  /// @return `0` on success, `1` on error.
  [[nodiscard]] int reload_modules(repl::ReplScreen& screen) {
    const auto old_imports = imports;
    const auto old_modules = std::exchange(modules, {});
    const auto old_hashes = std::exchange(module_hashes, {});

    std::set<std::string> roots;
    std::string notice = drop_missing_imports(roots);
    std::string source;
    for (const std::string& import : imports)
      source += import + "\n";
    sema::ReplSemaContext ctx;
    ctx.line_fn_name = "__repl_reload_check";
    if (!compile_to_hir(source::SourceBuffer("imports", source),
                        source + "fun __repl_reload_check() -> i64 { return 0; }\n", 0, screen,
                        &ctx)) {
      imports = old_imports;
      modules = old_modules;
      module_hashes = old_hashes;
      screen.emit(repl::DiagnosticEvent{
          .is_error = true, .rendered = "error: nothing was reloaded; the session is unchanged\n"});
      return 1;
    }
    reported_changes.clear();

    std::set<std::string, std::less<>> changed;
    std::vector<std::string> reloaded;
    for (const auto& [name, hash] : old_hashes) {
      const auto now = module_hashes.find(name);
      if (now != module_hashes.end() && now->second == hash)
        continue;
      changed.insert(name);
      if (now != module_hashes.end())
        reloaded.push_back(name);
    }
    if (changed.empty() && roots.empty()) {
      screen.emit(repl::NoticeEvent{.text = "nothing changed\n"});
      return 0;
    }
    notice.insert(0, notice_line("reloaded", reloaded));
    for (const std::string& line : imports) {
      for (const repl::ReplImport& import : repl::inspect_repl_imports(line)) {
        if (changed.contains(import.path))
          roots.insert(import.name);
      }
    }

    const std::vector<std::size_t> dependents = repl::transitive_dependents(decls, roots);
    std::set<std::string, std::less<>> types;
    for (const std::size_t i : dependents) {
      if (is_type_kind(decls[i].kind)) {
        types.insert(decls[i].name);
        ++type_replacements[decls[i].name];
      }
    }
    // The destructors run before the new code is loaded.
    const auto cleared = drop_vars_matching(
        [&](const ReplVar& var) {
          return std::ranges::any_of(ast::full_names_in(var.type_str),
                                     [&](const ast::FullName& name) {
                                       return name.module.empty() ? types.contains(name.declaration)
                                                                  : changed.contains(name.module);
                                     });
        },
        screen);
    notice += notice_line("cleared variables", cleared);

    const auto replaced =
        std::erase_if(loaded_units, [&](const auto& unit) { return changed.contains(unit.first); });
    if (replaced != 0 && child.is_running()) {
      if (auto begun = child.begin_layer(); !begun) {
        screen.emit(repl::DiagnosticEvent{
            .is_error = true, .rendered = support::format("error[repl]: {}\n", begun.error())});
        return 1;
      }
    }

    std::vector<std::string> updated;
    std::vector<std::string> restored;
    std::vector<std::pair<std::string, std::string>> invalidated;
    recheck_dependents(dependents, updated, restored, invalidated);
    notice += notice_line("restored", restored);
    notice += invalidated_line(invalidated);
    screen.emit(repl::NoticeEvent{.text = std::move(notice)});
    return 0;
  }

  /// @brief Compiles one imported module to an object.
  /// @param mod Lowered HIR module that has it.
  /// @param name Canonical name of the imported module.
  /// @return The bytes of the object, or an error message.
  [[nodiscard]] std::expected<std::vector<std::byte>, std::string>
  emit_unit(const hir::HirModule& mod, const std::string& name) {
    codegen::LlvmBackendContext backend(logger);
    codegen::EmitOptions options;
    options.unit = name;
    // Any line can then call functions that wait directly from its coroutine.
    options.force_coro = true;
    options.type_versions = type_versions();
    auto ir = codegen::emit_llvm_ir(backend, mod, options, logger);
    if (!ir)
      return std::unexpected(support::format("codegen({}): {}", name, ir.error()));
    if (auto opt = codegen::run_optimization_pipeline(**ir, codegen::OptLevel::O0, logger); !opt)
      return std::unexpected(support::format("opt({}): {}", name, opt.error()));
    auto object = codegen::emit_object_buffer(**ir, codegen::OptLevel::O0, logger);
    if (!object)
      return std::unexpected(support::format("obj({}): {}", name, object.error()));
    return std::move(*object);
  }

  /// @brief Emits and loads any imported modules that are not yet in the child's `MainJITDylib`,
  /// then
  ///        emits, loads, and runs the REPL line object in a per-line `JITDylib`.
  /// @param compiled Lowered HIR module and imported source buffers.
  /// @param fn_name Line wrapper function name.
  /// @param capture_str When `true`, captures `{:r}` output string.
  /// @param screen Screen receiving asynchronous program output.
  /// @param source_buf Optional source buffer for file 0 DWARF line tables in trap traces.
  /// @return Execution outcome or an error message.
  [[nodiscard]] std::expected<repl::RunLineOutcome, std::string>
  execute_hir(const CompiledHir& compiled, const std::string& fn_name, bool capture_str,
              repl::ReplScreen& screen, const source::SourceBuffer* source_buf = nullptr) {
    const hir::HirModule& hir_mod = compiled.mod;
    if (auto ok = ensure_child(); !ok)
      return std::unexpected(ok.error());

    const auto on_output = [&screen](bool is_stderr, std::string_view chunk) {
      screen.emit(repl::ProgramOutputEvent{.is_stderr = is_stderr, .text = std::string(chunk)});
    };

    // Detect external child death (e.g. SIGKILL) before sending new work.
    if (const auto died = child.poll_exit(on_output); died.kind != repl::ChildExitKind::None) {
      handle_child_exit(died, screen);
      if (!child.is_running())
        return std::unexpected("session process is not running");
    }

    if (auto ok = load_units(compiled); !ok)
      return std::unexpected(ok.error());

    // Emit the REPL line unit itself.
    std::vector<codegen::ReplSlotLayout> new_slots;
    codegen::LlvmBackendContext backend(logger);
    codegen::EmitOptions emit_opts;
    emit_opts.repl_entry = fn_name;
    emit_opts.repl_slots_out = &new_slots;
    emit_opts.overflow_checks = true;
    emit_opts.emit_line_tables = true;
    emit_opts.type_versions = type_versions();
    if (source_buf != nullptr) {
      emit_opts.sources.reserve(1 + compiled.files.size());
      emit_opts.sources.push_back(source_buf);
      for (const auto& f : compiled.files)
        emit_opts.sources.push_back(f.get());
    }
    emit_opts.unit = std::string("");

    auto llvm_mod = codegen::emit_llvm_ir(backend, hir_mod, emit_opts, logger);
    if (!llvm_mod)
      return std::unexpected(support::format("codegen: {}", llvm_mod.error()));
    if (auto opt = codegen::run_optimization_pipeline(**llvm_mod, codegen::OptLevel::O0, logger);
        !opt) {
      return std::unexpected(support::format("opt: {}", opt.error()));
    }
    auto obj = codegen::emit_object_buffer(**llvm_mod, codegen::OptLevel::O0, logger);
    if (!obj)
      return std::unexpected(support::format("obj: {}", obj.error()));

    // Allocate fixed heap slots in the session before loading the line object.
    for (const auto& slot : new_slots) {
      if (auto r = child.alloc_slot(slot.external_symbol, slot.external_alive_symbol, slot.size,
                                    slot.align);
          !r) {
        return std::unexpected(r.error());
      }
    }

    const std::string& dylib_name = fn_name;
    if (auto loaded = child.load_object(fn_name, *obj, dylib_name); !loaded)
      return std::unexpected(loaded.error());

    for (const auto& slot : new_slots) {
      if (!slot.dtor_symbol.empty()) {
        if (auto r = child.bind_slot_dtor(slot.external_symbol, slot.dtor_symbol, dylib_name); !r)
          return std::unexpected(r.error());
      }
    }

    const auto on_notice = [&screen](std::string_view text) {
      screen.emit(repl::DiagnosticEvent{.is_error = true, .rendered = std::string(text)});
    };
    (void)child.set_line(eval_counter);
    const std::string entry_sym = capture_str ? (fn_name + "$run_str") : (fn_name + "$run");
    return child.run_line(entry_sym, capture_str, on_output, dylib_name, interrupt_fd, on_notice,
                          exec_poll_fd, exec_poll_cb);
  }

  /// @brief Reconstructs a clean reloadable `.tul` script from active imports, valid declarations,
  ///        and surviving accepted statements (omitting forgotten/superseded items).
  /// @return Reloadable Tulia script text.
  [[nodiscard]] std::string reconstruct_tul_script() const {
    std::string out;
    for (const std::string& imp : imports) {
      out += imp;
      out.push_back('\n');
    }
    if (!imports.empty() && (!decls.empty() || !saved_stmts.empty()))
      out.push_back('\n');
    for (const repl::ReplDecl& d : decls) {
      if (!d.valid)
        continue;
      out += d.source;
      if (!d.source.ends_with('\n'))
        out.push_back('\n');
    }
    bool any_stmt = false;
    for (const SavedStatement& st : saved_stmts) {
      bool dropped = false;
      for (const std::size_t sid : st.defined_slots) {
        if (dropped_slot_ids.contains(sid)) {
          dropped = true;
          break;
        }
      }
      if (!dropped) {
        for (const std::size_t sid : st.used_slots) {
          if (dropped_slot_ids.contains(sid)) {
            dropped = true;
            break;
          }
        }
      }
      if (dropped)
        continue;
      if (!any_stmt && !out.empty() && !out.ends_with("\n\n"))
        out.push_back('\n');
      any_stmt = true;
      out += st.source;
      if (!st.source.ends_with('\n'))
        out.push_back('\n');
    }
    return out;
  }

  /// @brief Commits newly exported variables and moved-out states from a successfully executed
  ///        HIR function into the session table.
  /// @param hir_mod Lowered HIR module.
  /// @param fn_name Line wrapper function name.
  /// @param new_next_slot_id Updated monotonic slot counter from semantic analysis.
  /// @param stmt_src Original statement text when recording for `@save work.tul`, else empty.
  void commit_line_vars(const hir::HirModule& hir_mod, std::string_view fn_name,
                        std::size_t new_next_slot_id, std::string_view stmt_src = {}) {
    const hir::HirFunction* line_fn = nullptr;
    for (const auto& fn : hir_mod.functions) {
      if (fn.name == fn_name) {
        line_fn = &fn;
        break;
      }
    }
    if (line_fn == nullptr)
      return;

    constexpr std::string_view kPrefix = "__repl_var_";
    std::set<std::size_t> used_slots;
    std::set<std::size_t> defined_slots;

    // Update moved state on existing imported variables.
    for (const hir::HirLocal& loc : line_fn->locals) {
      if (!loc.is_repl_import)
        continue;
      for (ReplVar& v : vars) {
        if (v.external_symbol == loc.external_symbol) {
          v.moved = loc.repl_moved_out;
          used_slots.insert(v.slot_id);
          break;
        }
      }
    }

    // Append newly exported variables (marking any earlier same-named binding as shadowed).
    for (const hir::HirLocal& loc : line_fn->locals) {
      if (!loc.is_repl_export)
        continue;
      for (ReplVar& v : vars) {
        if (!v.shadowed && v.name == loc.name)
          v.shadowed = true;
      }
      // Parse slot_id from `__repl_var_<id>`.
      std::size_t slot_id = next_slot_id;
      if (loc.external_symbol.starts_with(kPrefix))
        slot_id = std::stoull(loc.external_symbol.substr(kPrefix.size()));
      defined_slots.insert(slot_id);
      vars.push_back(ReplVar{
          .slot_id = slot_id,
          .name = loc.name,
          .type_str = hir_mod.types.to_string(loc.type),
          .external_symbol = loc.external_symbol,
          .external_alive_symbol = loc.external_alive_symbol,
          .is_const = loc.is_const,
          .moved = loc.repl_moved_out,
          .shadowed = false,
          .needs_drop = hir::type_needs_drop(hir_mod, loc.type),
      });
    }
    if (!stmt_src.empty()) {
      saved_stmts.push_back(SavedStatement{
          .source = std::string(stmt_src),
          .defined_slots = std::move(defined_slots),
          .used_slots = std::move(used_slots),
      });
    }
    next_slot_id = new_next_slot_id;
  }

  /// @brief Evaluates the type query command on @p expr without executing code (sema only).
  /// @param expr Expression to type-check.
  /// @param screen Screen receiving the inferred type or diagnostics.
  /// @return `0` on success, `1` on error.
  [[nodiscard]] int eval_type_command(std::string_view expr, repl::ReplScreen& screen) {
    const source::SourceBuffer user_buf(support::format("input {}", eval_counter),
                                        std::string(expr));
    sema::ReplSemaContext ctx;
    ctx.line_fn_name = "__repl_type";
    const std::string preamble = build_preamble(&ctx);

    // Probe via `(expr).&` first so bare `String`/`Vec` variables borrow instead of moving.
    std::string ref_src = preamble;
    ref_src += "fun __repl_type() -> i64 {\nconst __repl_t = (";
    const std::size_t ref_off = ref_src.size();
    ref_src += expr;
    ref_src += ").&;\nreturn 0;\n}\n";

    if (auto hir_mod = compile_to_hir(user_buf, ref_src, ref_off, screen, &ctx, Errors::Hide)) {
      for (const auto& fn : hir_mod->mod.functions) {
        if (fn.name == "__repl_type") {
          for (const auto& loc : fn.locals) {
            if (loc.name == "__repl_t") {
              hir::TypeId ty = loc.type;
              if (const auto* pt = std::get_if<hir::PointerType>(&hir_mod->mod.types.get(ty).kind))
                ty = pt->pointee;
              screen.emit(repl::NoticeEvent{.text = hir_mod->mod.types.to_string(ty) + "\n"});
              return 0;
            }
          }
        }
      }
    }

    // Fallback: direct `const __repl_t = (expr);` (shows real diagnostics on error).
    std::string src = preamble;
    src += "fun __repl_type() -> i64 {\nconst __repl_t = (";
    const std::size_t off = src.size();
    src += expr;
    src += ");\nreturn 0;\n}\n";
    auto hir_mod = compile_to_hir(user_buf, src, off, screen, &ctx, Errors::Show);
    if (!hir_mod)
      return 1;
    for (const auto& fn : hir_mod->mod.functions) {
      if (fn.name == "__repl_type") {
        for (const auto& loc : fn.locals) {
          if (loc.name == "__repl_t") {
            screen.emit(repl::NoticeEvent{.text = hir_mod->mod.types.to_string(loc.type) + "\n"});
            return 0;
          }
        }
      }
    }
    return 1;
  }

  /// @brief Evaluates AST, HIR, or IR inspection on @p code without executing it.
  /// @param kind Inspection command kind.
  /// @param code Code snippet to inspect.
  /// @param screen Screen receiving dumped representation or diagnostics.
  /// @return `0` on success, `1` on error.
  [[nodiscard]] int eval_inspect_command(repl::CommandKind kind, std::string_view code,
                                         repl::ReplScreen& screen) {
    const source::SourceBuffer user_buf(support::format("input {}", eval_counter),
                                        std::string(code));
    sema::ReplSemaContext ctx;
    ctx.line_fn_name = "__repl_inspect";
    std::string src = build_preamble(&ctx);
    std::size_t off = 0;
    if (is_top_decl(code)) {
      off = src.size();
      src += code;
      src.push_back('\n');
    } else {
      src += "fun __repl_inspect() -> i64 {\n";
      off = src.size();
      src += code;
      if (!code.ends_with(';') && !code.ends_with('}'))
        src.push_back(';');
      src += "\nreturn 0;\n}\n";
    }

    if (kind == repl::CommandKind::Ast) {
      const source::SourceBuffer buf(std::string(user_buf.name()), src);
      diag::DiagnosticEngine diags;
      parser::Parser p(buf, diags, logger);
      const auto parsed = p.parse_program();
      if (diags.has_errors()) {
        for (const auto& d : diags.diagnostics()) {
          std::ostringstream rendered;
          diag::render_diagnostic(remap_to_user(d, user_buf, off, src), user_buf, rendered, 1);
          screen.emit(repl::DiagnosticEvent{.is_error = true, .rendered = rendered.str()});
        }
        return 1;
      }
      std::ostringstream ast_out;
      ast::print_ast(parsed.program, ast_out);
      screen.emit(repl::NoticeEvent{.text = ast_out.str()});
      return 0;
    }

    const auto hir_mod = compile_to_hir(user_buf, src, off, screen, &ctx, Errors::ShowUnused);
    if (!hir_mod)
      return 1;
    if (kind == repl::CommandKind::Hir) {
      std::ostringstream hir_out;
      hir::print_hir(hir_mod->mod, hir_out);
      screen.emit(repl::NoticeEvent{.text = hir_out.str()});
      return 0;
    }
    codegen::LlvmBackendContext backend(logger);
    auto llvm_mod = codegen::emit_llvm_ir(backend, hir_mod->mod, logger);
    if (!llvm_mod) {
      screen.emit(repl::DiagnosticEvent{
          .is_error = true,
          .rendered = support::format("error[codegen]: {}\n", llvm_mod.error()),
      });
      return 1;
    }
    screen.emit(repl::NoticeEvent{.text = backend.emit_ir_string(**llvm_mod)});
    return 0;
  }

  /// @brief Re-checks dependent declarations in @p dep_indices against the current declaration
  ///        table, updating `valid`, `summary`, and `invalid_reason`.
  /// @param dep_indices Declaration indices to re-check in dependency order.
  /// @param updated Output list of previously valid dependents that remain valid.
  /// @param restored Output list of previously invalid dependents that became valid again.
  /// @param invalidated Output list of `(name, reason)` pairs for dependents that failed checks.
  void recheck_dependents(const std::vector<std::size_t>& dep_indices,
                          std::vector<std::string>& updated, std::vector<std::string>& restored,
                          std::vector<std::pair<std::string, std::string>>& invalidated) {
    // Exclude all unchecked dependents first so a broken earlier dependent does not poison later
    // checks, then enable each one as it passes.
    std::set<std::size_t> remaining(dep_indices.begin(), dep_indices.end());
    for (const std::size_t dep_idx : dep_indices)
      decls[dep_idx].valid = false;
    for (const std::size_t dep_idx : dep_indices) {
      remaining.erase(dep_idx);
      const source::SourceBuffer dep_buf("<repl:recheck>", decls[dep_idx].source);
      sema::ReplSemaContext ctx;
      ctx.line_fn_name = "__repl_dep_check";
      std::string src = build_preamble_excluding(nullptr, remaining);
      src += decls[dep_idx].source;
      src += "\nfun __repl_dep_check() -> i64 { return 0; }\n";

      // Capture diagnostics locally so we can summarize the first error cleanly.
      const source::SourceBuffer buf(std::string(dep_buf.name()), src);
      diag::DiagnosticEngine diags;
      LoadedModules loaded;
      parser::Parser p(buf, diags, logger);
      const auto parsed = p.parse_program();
      if (!diags.has_errors())
        load_imported_modules(parsed.program, {}, root, std_path, logger, diags, loaded, &modules);
      std::optional<hir::HirModule> hir_mod;
      if (!diags.has_errors()) {
        sema::SemanticAnalyzer sa(diags, logger);
        const std::array programs{&parsed.program};
        hir_mod = sa.analyze_with_imports("repl", programs, loaded.imports, {}, &ctx);
      }
      if (!diags.has_errors() && hir_mod) {
        const bool was_invalid = !decls[dep_idx].invalid_reason.empty();
        decls[dep_idx].valid = true;
        decls[dep_idx].invalid_reason.clear();
        if (decls[dep_idx].kind == repl::DeclKind::Fun && !decls[dep_idx].is_generic)
          decls[dep_idx].summary = repl::extract_fn_summary(*hir_mod, decls[dep_idx].name);
        if (was_invalid)
          restored.push_back(decls[dep_idx].name);
        else
          updated.push_back(decls[dep_idx].name);
      } else {
        std::string reason = "compile error";
        for (const auto& d : diags.diagnostics()) {
          if (d.severity == diag::DiagnosticSeverity::Error) {
            reason = support::format("{}: {}", diag::to_string(d.code), d.message);
            break;
          }
        }
        decls[dep_idx].valid = false;
        decls[dep_idx].invalid_reason = reason;
        invalidated.emplace_back(decls[dep_idx].name, std::move(reason));
      }
    }
  }

  /// @brief Checks the invalid declarations again that depend on names which are known now.
  /// @param names The new names.
  /// @param screen Receives the names of the declarations that work again.
  void restore_dependents(const std::set<std::string>& names, repl::ReplScreen& screen) {
    auto invalid = repl::transitive_dependents(decls, names);
    std::erase_if(invalid, [this](std::size_t i) { return decls[i].valid; });
    std::vector<std::string> updated;
    std::vector<std::string> restored;
    std::vector<std::pair<std::string, std::string>> invalidated;
    recheck_dependents(invalid, updated, restored, invalidated);
    if (!restored.empty())
      screen.emit(repl::NoticeEvent{.text = notice_line("restored", restored)});
  }

  /// @brief Installs a new top-level declaration or replaces an existing one with dependency
  ///        re-checking and transitive type invalidation.
  /// @param trimmed Trimmed declaration source.
  /// @param user_buf Buffer holding the user's input.
  /// @param screen Screen receiving diagnostics and replacement notices.
  /// @param dry_run_only When `true`, validates without committing changes.
  /// @return `0` on success, `1` on error.
  [[nodiscard]] int install_or_replace_decl(std::string_view trimmed,
                                            const source::SourceBuffer& user_buf,
                                            repl::ReplScreen& screen, bool dry_run_only) {
    auto parsed_decl = repl::inspect_repl_decl(trimmed);
    std::optional<std::size_t> existing_idx;
    if (parsed_decl) {
      for (std::size_t i = 0; i < decls.size(); ++i) {
        if (decls[i].name == parsed_decl->name) {
          existing_idx = i;
          break;
        }
      }
    }

    if (!existing_idx) {
      sema::ReplSemaContext ctx;
      ctx.line_fn_name = "__repl_decl_check";
      std::string src = build_preamble_excluding(nullptr, {});
      const std::size_t off = src.size();
      src += trimmed;
      src += "\nfun __repl_decl_check() -> i64 { return 0; }\n";
      auto hir_mod = compile_to_hir(user_buf, src, off, screen, &ctx, Errors::Show);
      if (!hir_mod)
        return 1;
      if (!dry_run_only) {
        repl::ReplDecl entry;
        if (parsed_decl)
          entry = std::move(*parsed_decl);
        else
          entry.source = std::string(trimmed);
        if (entry.kind == repl::DeclKind::Fun && !entry.is_generic)
          entry.summary = repl::extract_fn_summary(hir_mod->mod, entry.name);
        const std::string added_name = entry.name;
        decls.push_back(std::move(entry));
        if (!added_name.empty()) {
          restore_dependents({added_name}, screen);
        }
        ++eval_counter;
      }
      return 0;
    }

    // Replacing an existing declaration: validate the new declaration excluding itself and its
    // transitive dependents first, so a broken dependent never blocks a valid replacement.
    if (!parsed_decl)
      return 1;
    repl::ReplDecl new_decl = std::move(*parsed_decl);
    const std::size_t idx = *existing_idx;
    const std::string target_name = new_decl.name;
    const std::vector<std::size_t> dep_indices = repl::transitive_dependents(decls, {target_name});
    std::set<std::size_t> skip(dep_indices.begin(), dep_indices.end());
    skip.insert(idx);

    sema::ReplSemaContext ctx;
    ctx.line_fn_name = "__repl_decl_check";
    std::string src = build_preamble_excluding(nullptr, skip);
    const std::size_t off = src.size();
    src += trimmed;
    src += "\nfun __repl_decl_check() -> i64 { return 0; }\n";
    auto hir_mod = compile_to_hir(user_buf, src, off, screen, &ctx, Errors::Show);
    if (!hir_mod)
      return 1;
    if (dry_run_only)
      return 0;

    const repl::DeclKind old_kind = decls[idx].kind;
    new_decl.valid = true;
    new_decl.invalid_reason.clear();
    if (new_decl.kind == repl::DeclKind::Fun && !new_decl.is_generic)
      new_decl.summary = repl::extract_fn_summary(hir_mod->mod, new_decl.name);
    decls[idx] = std::move(new_decl);

    // If a type (`struct`, `enum`, `interface`, `type`) was replaced, drop any live or shadowed
    // variables whose type transitively depends on it before removing them.
    std::vector<std::string> cleared_vars;
    if (is_type_kind(old_kind)) {
      std::set<std::string> affected_types{target_name};
      for (const std::size_t dep_idx : dep_indices) {
        if (is_type_kind(decls[dep_idx].kind))
          affected_types.insert(decls[dep_idx].name);
      }
      for (const std::string& type : affected_types)
        ++type_replacements[type];
      cleared_vars = drop_vars_matching(
          [&affected_types](const ReplVar& v) {
            return repl::type_mentions_any(v.type_str, affected_types);
          },
          screen);
    }

    std::vector<std::string> updated;
    std::vector<std::string> restored;
    std::vector<std::pair<std::string, std::string>> invalidated;
    if (!dep_indices.empty())
      recheck_dependents(dep_indices, updated, restored, invalidated);

    std::string notice = support::format("replaced {}", target_name);
    if (!updated.empty()) {
      notice += "; ";
      for (std::size_t i = 0; i < updated.size(); ++i) {
        if (i > 0)
          notice += ", ";
        notice += updated[i];
      }
      notice += updated.size() == 1 ? " now uses the new one" : " now use the new one";
    }
    notice.push_back('\n');
    notice += notice_line("restored", restored);
    notice += notice_line("cleared variables", cleared_vars);
    notice += invalidated_line(invalidated);
    screen.emit(repl::NoticeEvent{.text = std::move(notice)});
    ++eval_counter;
    return 0;
  }

  /// @brief Evaluates a Tulia snippet (import, top-level decl, compile-time const, statement, or
  ///        bare expression).
  /// @param trimmed Trimmed snippet text.
  /// @param screen Screen receiving output, results, and diagnostics.
  /// @param dry_run_only When `true`, only compiles and validates without executing or committing.
  /// @return `0` on success, `1` on error.
  [[nodiscard]] int eval_tulia_code(std::string_view trimmed, repl::ReplScreen& screen,
                                    bool dry_run_only = false) {
    const source::SourceBuffer user_buf(support::format("input {}", eval_counter),
                                        std::string(trimmed));

    // 1. `import ...;`
    if (starts_with_kw(trimmed, "import")) {
      std::string line(trimmed);
      if (!line.ends_with(';'))
        line.push_back(';');
      sema::ReplSemaContext ctx;
      ctx.line_fn_name = "__repl_imp_check";
      std::string src;
      for (const auto& imp : imports) {
        src += imp;
        src.push_back('\n');
      }
      const std::size_t off = src.size();
      src += line;
      src.push_back('\n');
      for (const auto& d : decls) {
        if (!d.valid)
          continue;
        src += d.source;
        src.push_back('\n');
      }
      src += "fun __repl_imp_check() -> i64 { return 0; }\n";
      if (!compile_to_hir(user_buf, src, off, screen, &ctx, Errors::Show))
        return 1;
      if (!dry_run_only) {
        std::set<std::string> names;
        for (const repl::ReplImport& import : repl::inspect_repl_imports(line))
          names.insert(import.name);
        imports.push_back(std::move(line));
        restore_dependents(names, screen);
        ++eval_counter;
      }
      return 0;
    }

    // 2. Top-level declaration (`struct`, `enum`, `interface`, `type`, `fun`, `pub`, `@[...]`)
    if (is_top_decl(trimmed)) {
      return install_or_replace_decl(trimmed, user_buf, screen, dry_run_only);
    }

    // 2b. Compile-time `const NAME = ...;` (preserved across session restarts if constant-folded).
    if (starts_with_kw(trimmed, "const")) {
      const std::string_view after_const = trim_ws(trimmed.substr(5));
      if (!after_const.starts_with('(')) {
        std::string stmt(trimmed);
        if (!stmt.ends_with(';'))
          stmt.push_back(';');
        auto parsed_decl = repl::inspect_repl_decl(stmt);
        std::optional<std::size_t> existing_idx;
        if (parsed_decl) {
          for (std::size_t i = 0; i < decls.size(); ++i) {
            if (decls[i].name == parsed_decl->name) {
              existing_idx = i;
              break;
            }
          }
        }
        std::set<std::size_t> skip;
        if (existing_idx)
          skip.insert(*existing_idx);
        sema::ReplSemaContext ctx;
        ctx.line_fn_name = "__repl_const_check";
        std::string src = build_preamble_excluding(&ctx, skip);
        const std::size_t off = src.size();
        src += stmt;
        src += "\nfun __repl_const_check() -> i64 { return 0; }\n";
        if (compile_to_hir(user_buf, src, off, screen, &ctx, Errors::Hide).has_value()) {
          if (!dry_run_only) {
            if (parsed_decl) {
              const_names.insert(parsed_decl->name);
              for (ReplVar& v : vars) {
                if (!v.shadowed && v.name == parsed_decl->name)
                  v.shadowed = true;
              }
              if (existing_idx) {
                decls[*existing_idx] = std::move(*parsed_decl);
                screen.emit(repl::NoticeEvent{
                    .text = support::format("replaced {}\n", decls[*existing_idx].name)});
              } else {
                decls.push_back(std::move(*parsed_decl));
              }
            }
            ++eval_counter;
          }
          return 0;
        }
      }
    }

    const std::string fn_name = support::format("__repl_line_{}", eval_counter);

    // 3. Statement-like input (`var`, runtime `const`, `for`, `region`, `return`, `:label`, or `;`)
    if (is_stmt_like(trimmed)) {
      std::string stmt(trimmed);
      if (!stmt.ends_with(';') && !stmt.ends_with('}'))
        stmt.push_back(';');
      sema::ReplSemaContext ctx;
      ctx.line_fn_name = fn_name;
      std::string src = build_preamble(&ctx);
      src += support::format("fun {}() -> i64 {{\n", fn_name);
      const std::size_t off = src.size();
      src += stmt;
      src += "\nreturn 0;\n}\n";

      auto hir_mod = compile_to_hir(user_buf, src, off, screen, &ctx, Errors::Show);
      if (!hir_mod)
        return 1;
      if (dry_run_only)
        return 0;

      auto outcome = execute_hir(*hir_mod, fn_name, /*capture_str=*/false, screen, &user_buf);
      if (!outcome) {
        screen.emit(repl::DiagnosticEvent{
            .is_error = true,
            .rendered = support::format("error[repl]: {}\n", outcome.error()),
        });
        return 1;
      }
      if (outcome->child_died) {
        handle_child_exit(outcome->exit_info, screen, outcome->interrupted_kill);
        ++eval_counter;
        return 1;
      }
      if (outcome->cancelled) {
        screen.emit(repl::DiagnosticEvent{.is_error = true, .rendered = "tulia: interrupted\n"});
        ++eval_counter;
        return 1;
      }
      commit_line_vars(hir_mod->mod, fn_name, ctx.next_slot_id, stmt);
      ++eval_counter;
      return 0;
    }

    // 4. Bare expression: probe its type by borrowing `(expr).&` so owned variables are not moved.
    sema::ReplSemaContext probe_ctx;
    probe_ctx.line_fn_name = "__repl_probe";
    const std::string preamble = build_preamble(&probe_ctx);

    std::string probe_src = preamble;
    probe_src += "fun __repl_probe() -> i64 {\nconst __repl_p = (";
    const std::size_t probe_off = probe_src.size();
    probe_src += trimmed;
    probe_src += ").&;\nreturn 0;\n}\n";

    std::string type_str;
    bool is_void = false;
    if (auto probe_hir =
            compile_to_hir(user_buf, probe_src, probe_off, screen, &probe_ctx, Errors::Hide)) {
      for (const auto& fn : probe_hir->mod.functions) {
        if (fn.name == "__repl_probe") {
          for (const auto& loc : fn.locals) {
            if (loc.name == "__repl_p") {
              hir::TypeId ty = loc.type;
              if (const auto* pt =
                      std::get_if<hir::PointerType>(&probe_hir->mod.types.get(ty).kind))
                ty = pt->pointee;
              is_void = (ty == probe_hir->mod.types.void_ty());
              type_str = probe_hir->mod.types.to_string(ty);
              break;
            }
          }
        }
      }
    } else {
      is_void = true;
    }

    // Try `{:r}` formatting when non-void.
    if (!is_void && !type_str.empty()) {
      sema::ReplSemaContext fmt_ctx;
      fmt_ctx.line_fn_name = fn_name;
      std::string fmt_src = build_preamble(&fmt_ctx);
      fmt_src += support::format("fun {}() -> String {{\nreturn f\"{{(", fn_name);
      const std::size_t fmt_off = fmt_src.size();
      fmt_src += trimmed;
      fmt_src += "):r}\";\n}\n";

      if (auto hir_mod =
              compile_to_hir(user_buf, fmt_src, fmt_off, screen, &fmt_ctx, Errors::Hide)) {
        if (dry_run_only)
          return 0;
        auto outcome = execute_hir(*hir_mod, fn_name, /*capture_str=*/true, screen, &user_buf);
        if (!outcome) {
          screen.emit(repl::DiagnosticEvent{
              .is_error = true,
              .rendered = support::format("error[repl]: {}\n", outcome.error()),
          });
          return 1;
        }
        if (outcome->child_died) {
          handle_child_exit(outcome->exit_info, screen, outcome->interrupted_kill);
          ++eval_counter;
          return 1;
        }
        if (outcome->cancelled) {
          screen.emit(repl::DiagnosticEvent{.is_error = true, .rendered = "tulia: interrupted\n"});
          ++eval_counter;
          return 1;
        }
        commit_line_vars(hir_mod->mod, fn_name, fmt_ctx.next_slot_id);
        screen.emit(repl::ResultEvent{.value = std::move(outcome->display_text), .type = type_str});
        ++eval_counter;
        return 0;
      }

      // Non-formattable / opaque type (e.g. `File`, `TcpStream`): if it's a bare existing variable,
      // print `<Type>` without moving it; otherwise evaluate it for side effects & drop.
      if (is_simple_ident(trimmed) && has_live_var(trimmed)) {
        if (!dry_run_only) {
          screen.emit(
              repl::ResultEvent{.value = support::format("<{}>", type_str), .type = type_str});
          ++eval_counter;
        }
        return 0;
      }
      sema::ReplSemaContext opaque_ctx;
      opaque_ctx.line_fn_name = fn_name;
      std::string opaque_src = build_preamble(&opaque_ctx);
      opaque_src += support::format("fun {}() -> i64 {{\n_ = (", fn_name);
      const std::size_t opaque_off = opaque_src.size();
      opaque_src += trimmed;
      opaque_src += ");\nreturn 0;\n}\n";
      auto hir_mod =
          compile_to_hir(user_buf, opaque_src, opaque_off, screen, &opaque_ctx, Errors::Show);
      if (!hir_mod)
        return 1;
      if (dry_run_only)
        return 0;
      auto outcome = execute_hir(*hir_mod, fn_name, /*capture_str=*/false, screen, &user_buf);
      if (!outcome) {
        screen.emit(repl::DiagnosticEvent{
            .is_error = true,
            .rendered = support::format("error[repl]: {}\n", outcome.error()),
        });
        return 1;
      }
      if (outcome->child_died) {
        handle_child_exit(outcome->exit_info, screen, outcome->interrupted_kill);
        ++eval_counter;
        return 1;
      }
      if (outcome->cancelled) {
        screen.emit(repl::DiagnosticEvent{.is_error = true, .rendered = "tulia: interrupted\n"});
        ++eval_counter;
        return 1;
      }
      commit_line_vars(hir_mod->mod, fn_name, opaque_ctx.next_slot_id);
      screen.emit(repl::ResultEvent{.value = support::format("<{}>", type_str), .type = type_str});
      ++eval_counter;
      return 0;
    }

    // Void expression or real compile error.
    sema::ReplSemaContext void_ctx;
    void_ctx.line_fn_name = fn_name;
    std::string void_src = build_preamble(&void_ctx);
    void_src += support::format("fun {}() -> i64 {{\n", fn_name);
    const std::size_t void_off = void_src.size();
    void_src += trimmed;
    void_src += ";\nreturn 0;\n}\n";
    auto hir_mod = compile_to_hir(user_buf, void_src, void_off, screen, &void_ctx, Errors::Show);
    if (!hir_mod)
      return 1;
    if (dry_run_only)
      return 0;
    auto outcome = execute_hir(*hir_mod, fn_name, /*capture_str=*/false, screen, &user_buf);
    if (!outcome) {
      screen.emit(repl::DiagnosticEvent{
          .is_error = true,
          .rendered = support::format("error[repl]: {}\n", outcome.error()),
      });
      return 1;
    }
    if (outcome->child_died) {
      handle_child_exit(outcome->exit_info, screen, outcome->interrupted_kill);
      ++eval_counter;
      return 1;
    }
    if (outcome->cancelled) {
      screen.emit(repl::DiagnosticEvent{.is_error = true, .rendered = "tulia: interrupted\n"});
      ++eval_counter;
      return 1;
    }
    commit_line_vars(hir_mod->mod, fn_name, void_ctx.next_slot_id);
    ++eval_counter;
    return 0;
  }

  /// @brief Evaluates one complete input line (commands, chained Tulia code, or plain Tulia code).
  /// @param input Complete input line.
  /// @param screen Screen receiving events.
  /// @return `0` on success, `1` on error, or `-1` on quit.
  [[nodiscard]] int eval_with_screen(std::string_view input, repl::ReplScreen& screen) {
    // Drain any asynchronous output from background tasks and detect background traps first.
    if (child.is_running()) {
      const auto on_output = [&screen](bool is_stderr, std::string_view chunk) {
        screen.emit(repl::ProgramOutputEvent{.is_stderr = is_stderr, .text = std::string(chunk)});
      };
      child.drain_output(on_output);
      if (const auto died = child.poll_exit(on_output); died.kind != repl::ChildExitKind::None)
        handle_child_exit(died, screen);
    }

    const std::string_view trimmed = trim_ws(input);
    if (trimmed.empty())
      return 0;

    // Bare `exit` quits only when no live variable named `exit` exists.
    if (trimmed == "exit" && !has_live_var("exit")) {
      const auto on_output = [&screen](bool is_stderr, std::string_view chunk) {
        screen.emit(repl::ProgramOutputEvent{.is_stderr = is_stderr, .text = std::string(chunk)});
      };
      const std::string summary = child.shutdown(on_output);
      if (!summary.empty())
        screen.emit(repl::NoticeEvent{.text = summary});
      return -1;
    }

    // Legacy `:` command migration hints (leaves `:label for ...` untouched).
    if (auto hint = repl::legacy_colon_hint(trimmed)) {
      screen.emit(repl::DiagnosticEvent{.is_error = true,
                                        .rendered = support::format("error: {}\n", *hint)});
      return 1;
    }

    // Parse leading `@` commands and optional chained Tulia code.
    auto parsed = repl::parse_repl_line(trimmed);
    if (!parsed) {
      screen.emit(repl::DiagnosticEvent{
          .is_error = true, .rendered = support::format("error: {}\n", parsed.error())});
      return 1;
    }

    // Record input lines in the transcript for `@save work.txt` (skip `@save` itself).
    const bool is_save_cmd = !parsed->commands.empty() &&
                             (parsed->commands.front().kind == repl::CommandKind::Save ||
                              parsed->commands.front().kind == repl::CommandKind::SaveForce);
    if (!is_save_cmd && transcript.size() < 16ULL * 1024ULL * 1024ULL) {
      transcript += "> ";
      transcript += trimmed;
      transcript.push_back('\n');
    }
    TranscriptScreen tscreen(screen, transcript);

    // It changes the session at once, so nothing that could be rolled back may come before it.
    if (!parsed->commands.empty() && parsed->commands.front().kind == repl::CommandKind::Reload) {
      if (reload_modules(tscreen) != 0)
        return 1;
      parsed->commands.erase(parsed->commands.begin());
      if (parsed->commands.empty() && parsed->trailing_code.empty())
        return 0;
    }

    if (parsed->commands.empty()) {
      report_changed_modules(tscreen);
      return eval_tulia_code(parsed->trailing_code, tscreen);
    }

    // If a chained Tulia statement follows commands, validate it against staged state so that a
    // compile error rolls back the preceding commands cleanly.
    const bool has_trailing = !parsed->trailing_code.empty();
    const auto saved_imports = imports;
    const auto saved_decls = decls;
    const auto saved_consts = const_names;
    const auto saved_vars = vars;
    const auto saved_stmts_copy = saved_stmts;
    const auto saved_dropped_copy = dropped_slot_ids;
    const std::size_t saved_eval_counter = eval_counter;
    const std::size_t saved_slot_id = next_slot_id;
    const auto saved_modules = modules;
    const auto saved_hashes = module_hashes;
    const auto saved_replacements = type_replacements;
    bool staged_reset = false;
    std::vector<std::string> staged_forget_names;
    std::vector<std::string> load_notices;

    const auto rollback = [&] {
      imports = saved_imports;
      decls = saved_decls;
      const_names = saved_consts;
      vars = saved_vars;
      saved_stmts = saved_stmts_copy;
      dropped_slot_ids = saved_dropped_copy;
      eval_counter = saved_eval_counter;
      next_slot_id = saved_slot_id;
      // Otherwise the session may have run code of a module that was new, and keeps its source.
      if (staged_reset) {
        modules = saved_modules;
        module_hashes = saved_hashes;
        type_replacements = saved_replacements;
      }
    };

    for (const repl::ParsedCommand& cmd : parsed->commands) {
      switch (cmd.kind) {
      case repl::CommandKind::Help:
        if (!has_trailing)
          screen.emit(repl::NoticeEvent{.text = std::string(repl::repl_help_text())});
        break;
      case repl::CommandKind::Quit: {
        const auto on_output = [&screen](bool is_stderr, std::string_view chunk) {
          screen.emit(repl::ProgramOutputEvent{.is_stderr = is_stderr, .text = std::string(chunk)});
        };
        const std::string summary = child.shutdown(on_output);
        if (!summary.empty())
          screen.emit(repl::NoticeEvent{.text = summary});
        return -1;
      }
      case repl::CommandKind::Tasks: {
        if (!child.is_running()) {
          if (cmd.arg.empty()) {
            screen.emit(repl::NoticeEvent{.text = "no running tasks\n"});
          } else {
            screen.emit(repl::DiagnosticEvent{
                .is_error = true,
                .rendered = support::format("error: task #{} is not running\n", cmd.arg),
            });
            rollback();
            return 1;
          }
          break;
        }
        if (cmd.arg.empty()) {
          auto tasks = child.list_tasks();
          if (!tasks) {
            screen.emit(repl::DiagnosticEvent{
                .is_error = true,
                .rendered = support::format("error[repl]: {}\n", tasks.error()),
            });
            rollback();
            return 1;
          }
          if (tasks->empty()) {
            screen.emit(repl::NoticeEvent{.text = "no running tasks\n"});
          } else {
            constexpr std::size_t kMaxShown = 50;
            const std::size_t shown = std::min(tasks->size(), kMaxShown);
            std::string text;
            for (std::size_t i = 0; i < shown; ++i)
              text += format_task_line((*tasks)[i]);
            if (tasks->size() > shown) {
              text += support::format("... and {} more ({} total)\n", tasks->size() - shown,
                                      tasks->size());
            }
            screen.emit(repl::NoticeEvent{.text = std::move(text)});
          }
        } else {
          const auto id = parse_task_id(cmd.arg);
          if (!id) {
            screen.emit(repl::DiagnosticEvent{
                .is_error = true,
                .rendered = support::format("error: invalid task id '{}'\n", cmd.arg),
            });
            rollback();
            return 1;
          }
          auto info = child.inspect_task(*id);
          if (!info) {
            screen.emit(repl::DiagnosticEvent{
                .is_error = true,
                .rendered = support::format("error[repl]: {}\n", info.error()),
            });
            rollback();
            return 1;
          }
          if (!*info) {
            screen.emit(repl::DiagnosticEvent{
                .is_error = true,
                .rendered = support::format("error: task #{} is not running\n", *id),
            });
            rollback();
            return 1;
          }
          std::string text = format_task_line(**info);
          if (!(*info)->detail.empty())
            text += (*info)->detail;
          screen.emit(repl::NoticeEvent{.text = std::move(text)});
        }
        break;
      }
      case repl::CommandKind::Cancel: {
        const auto id = parse_task_id(cmd.arg);
        if (!id) {
          screen.emit(repl::DiagnosticEvent{
              .is_error = true,
              .rendered = support::format("error: invalid task id '{}'\n", cmd.arg),
          });
          rollback();
          return 1;
        }
        if (!child.is_running()) {
          screen.emit(repl::DiagnosticEvent{
              .is_error = true,
              .rendered = support::format("error: task #{} is not running\n", *id),
          });
          rollback();
          return 1;
        }
        auto ok = child.cancel_task(*id);
        if (!ok) {
          screen.emit(repl::DiagnosticEvent{
              .is_error = true,
              .rendered = support::format("error[repl]: {}\n", ok.error()),
          });
          rollback();
          return 1;
        }
        if (!*ok) {
          screen.emit(repl::DiagnosticEvent{
              .is_error = true,
              .rendered = support::format("error: task #{} is not running\n", *id),
          });
          rollback();
          return 1;
        }
        load_notices.push_back(support::format("cancelled task #{}\n", *id));
        break;
      }
      case repl::CommandKind::Vars: {
        std::string out_text;
        for (const ReplVar& v : vars) {
          if (v.shadowed || v.moved)
            continue;
          out_text +=
              support::format("{} {}: {}\n", v.is_const ? "const" : "var", v.name, v.type_str);
        }
        if (out_text.empty())
          out_text = "no live variables\n";
        screen.emit(repl::NoticeEvent{.text = std::move(out_text)});
        break;
      }
      case repl::CommandKind::Type:
        if (eval_type_command(cmd.arg, screen) != 0) {
          rollback();
          return 1;
        }
        break;
      case repl::CommandKind::Ast:
      case repl::CommandKind::Hir:
      case repl::CommandKind::Ir:
        if (eval_inspect_command(cmd.kind, cmd.arg, screen) != 0) {
          rollback();
          return 1;
        }
        break;
      case repl::CommandKind::Load: {
        auto content = support::read_file_bounded(cmd.arg, file_size_limit);
        if (!content) {
          rollback();
          tscreen.emit(repl::DiagnosticEvent{
              .is_error = true,
              .rendered = support::format("error: {}\n", content.error()),
          });
          return 1;
        }
        const LoadedScriptParts parts = split_repl_script(*content);

        // Validate imports and declarations together first.
        const std::size_t prev_imp_size = imports.size();
        for (const auto& imp : parts.imports) {
          if (!std::ranges::contains(imports, imp))
            imports.push_back(imp);
        }
        std::string combined_decls;
        for (const auto& d : parts.decls) {
          combined_decls += d;
          combined_decls.push_back('\n');
        }
        if (!combined_decls.empty()) {
          const source::SourceBuffer file_buf(cmd.arg, *content);
          sema::ReplSemaContext ctx;
          ctx.line_fn_name = "__repl_load_check";
          std::string test_src = build_preamble(&ctx);
          const std::size_t off = test_src.size();
          test_src += combined_decls;
          test_src += "\nfun __repl_load_check() -> i64 { return 0; }\n";
          if (!compile_to_hir(file_buf, test_src, off, tscreen, &ctx, Errors::Show)) {
            imports.resize(prev_imp_size);
            rollback();
            return 1;
          }
          for (const auto& d : parts.decls) {
            auto parsed_d = repl::inspect_repl_decl(d);
            if (parsed_d) {
              decls.push_back(std::move(*parsed_d));
            } else {
              repl::ReplDecl raw;
              raw.source = d;
              decls.push_back(std::move(raw));
            }
          }
        } else if (!parts.imports.empty()) {
          // Validate newly added imports even when the file has no declarations.
          const source::SourceBuffer file_buf(cmd.arg, *content);
          sema::ReplSemaContext ctx;
          ctx.line_fn_name = "__repl_load_check";
          std::string test_src = build_preamble(&ctx);
          test_src += "\nfun __repl_load_check() -> i64 { return 0; }\n";
          if (!compile_to_hir(file_buf, test_src, 0, tscreen, &ctx, Errors::Show)) {
            imports.resize(prev_imp_size);
            rollback();
            return 1;
          }
        }

        // Execute any top-level statements in order.
        for (const auto& st : parts.stmts) {
          if (eval_tulia_code(st, tscreen, /*dry_run_only=*/false) != 0) {
            rollback();
            return 1;
          }
        }
        load_notices.push_back(support::format("loaded '{}'\n", cmd.arg));
        break;
      }
      case repl::CommandKind::Save:
      case repl::CommandKind::SaveForce: {
        const bool force = (cmd.kind == repl::CommandKind::SaveForce);
        const bool as_tul = cmd.arg.ends_with(".tul");
        const std::string payload = as_tul ? reconstruct_tul_script() : transcript;
        if (auto saved = write_save_file(cmd.arg, payload, force); !saved) {
          rollback();
          screen.emit(repl::DiagnosticEvent{
              .is_error = true,
              .rendered = support::format("error: {}\n", saved.error()),
          });
          return 1;
        }
        load_notices.push_back(support::format("saved '{}'\n", cmd.arg));
        break;
      }
      case repl::CommandKind::Forget: {
        auto names = repl::parse_forget_names(cmd.arg);
        if (!names) {
          rollback();
          screen.emit(repl::DiagnosticEvent{
              .is_error = true,
              .rendered = support::format("error: {}\n", names.error()),
          });
          return 1;
        }
        // Validate every target exists before mutating anything.
        for (const std::string& target : *names) {
          const bool in_decls =
              std::ranges::any_of(decls, [&](const repl::ReplDecl& d) { return d.name == target; });
          const bool in_vars = std::ranges::any_of(
              vars, [&](const ReplVar& v) { return !v.shadowed && v.name == target; });
          if (!in_decls && !in_vars) {
            rollback();
            screen.emit(repl::DiagnosticEvent{
                .is_error = true,
                .rendered = support::format("error: '{}' is not defined in this session\n", target),
            });
            return 1;
          }
        }
        if (has_trailing) {
          staged_forget_names.insert(staged_forget_names.end(), names->begin(), names->end());
          // Stage removal in decls/vars/const_names so the chained Tulia dry-run sees the new
          // state; actual `drop_slot` runs only after the chained code compiles cleanly.
          const std::set<std::string> root_set(names->begin(), names->end());
          const auto dep_indices = repl::transitive_dependents(decls, root_set);
          for (const std::size_t dep_idx : dep_indices) {
            decls[dep_idx].valid = false;
            decls[dep_idx].invalid_reason = "forgotten dependency";
          }
          std::erase_if(decls, [&](const repl::ReplDecl& d) { return root_set.contains(d.name); });
          for (const std::string& target : root_set)
            const_names.erase(target);
          for (const ReplVar& v : vars) {
            if (root_set.contains(v.name))
              dropped_slot_ids.insert(v.slot_id);
          }
          std::erase_if(vars, [&](const ReplVar& v) { return root_set.contains(v.name); });
        } else {
          const std::set<std::string> root_set(names->begin(), names->end());
          const auto dep_indices = repl::transitive_dependents(decls, root_set);
          std::set<std::string> affected_types;
          for (const repl::ReplDecl& d : decls) {
            if (root_set.contains(d.name) &&
                (d.kind == repl::DeclKind::Struct || d.kind == repl::DeclKind::Enum ||
                 d.kind == repl::DeclKind::Interface || d.kind == repl::DeclKind::TypeAlias)) {
              affected_types.insert(d.name);
            }
          }
          std::vector<std::string> invalidated_decls;
          for (const std::size_t dep_idx : dep_indices) {
            decls[dep_idx].valid = false;
            decls[dep_idx].invalid_reason = "forgotten dependency";
            invalidated_decls.push_back(decls[dep_idx].name);
            const auto dk = decls[dep_idx].kind;
            if (dk == repl::DeclKind::Struct || dk == repl::DeclKind::Enum ||
                dk == repl::DeclKind::Interface || dk == repl::DeclKind::TypeAlias) {
              affected_types.insert(decls[dep_idx].name);
            }
          }
          bool dtor_died = false;
          const auto cleared_vars = drop_vars_matching(
              [&](const ReplVar& v) {
                return root_set.contains(v.name) ||
                       repl::type_mentions_any(v.type_str, affected_types);
              },
              screen, &dtor_died);
          if (dtor_died)
            return 1;
          std::erase_if(decls, [&](const repl::ReplDecl& d) { return root_set.contains(d.name); });
          for (const std::string& target : root_set)
            const_names.erase(target);

          std::string notice = "forgot ";
          for (std::size_t i = 0; i < names->size(); ++i) {
            if (i > 0)
              notice += ", ";
            notice += (*names)[i];
          }
          notice.push_back('\n');
          if (!invalidated_decls.empty()) {
            notice += "invalidated: ";
            for (std::size_t i = 0; i < invalidated_decls.size(); ++i) {
              if (i > 0)
                notice += ", ";
              notice += invalidated_decls[i];
            }
            notice.push_back('\n');
          }
          if (!cleared_vars.empty()) {
            // Only print cleared variables that weren't directly named in `@forget`.
            std::vector<std::string> extra;
            for (const std::string& cv : cleared_vars) {
              if (!root_set.contains(cv))
                extra.push_back(cv);
            }
            if (!extra.empty()) {
              notice += "cleared variables: ";
              for (std::size_t i = 0; i < extra.size(); ++i) {
                if (i > 0)
                  notice += ", ";
                notice += extra[i];
              }
              notice.push_back('\n');
            }
          }
          load_notices.push_back(std::move(notice));
        }
        break;
      }
      case repl::CommandKind::Reload:
        rollback();
        screen.emit(repl::DiagnosticEvent{
            .is_error = true,
            .rendered = "error: '@reload' must be the first command of a line\n"});
        return 1;
      case repl::CommandKind::Reset:
        if (has_trailing) {
          staged_reset = true;
          modules = {};
          module_hashes.clear();
          type_replacements.clear();
          imports.clear();
          decls.clear();
          const_names.clear();
          vars.clear();
          saved_stmts.clear();
          dropped_slot_ids.clear();
          eval_counter = 1;
          next_slot_id = 0;
        } else {
          const auto on_output = [&screen](bool is_stderr, std::string_view chunk) {
            screen.emit(
                repl::ProgramOutputEvent{.is_stderr = is_stderr, .text = std::string(chunk)});
          };
          const std::string summary = child.shutdown(on_output);
          if (!summary.empty())
            screen.emit(repl::NoticeEvent{.text = summary});
          imports.clear();
          decls.clear();
          const_names.clear();
          vars.clear();
          saved_stmts.clear();
          dropped_slot_ids.clear();
          forget_modules();
          eval_counter = 1;
          next_slot_id = 0;
          screen.emit(repl::NoticeEvent{.text = "session reset.\n"});
        }
        break;
      }
    }

    if (has_trailing) {
      // Dry-run compile trailing Tulia code first so a compile error rolls back `@load`/`@reset`.
      if (eval_tulia_code(parsed->trailing_code, screen, /*dry_run_only=*/true) != 0) {
        rollback();
        return 1;
      }
      if (staged_reset) {
        const auto on_output = [&screen](bool is_stderr, std::string_view chunk) {
          screen.emit(repl::ProgramOutputEvent{.is_stderr = is_stderr, .text = std::string(chunk)});
        };
        const std::string summary = child.shutdown(on_output);
        if (!summary.empty())
          screen.emit(repl::NoticeEvent{.text = summary});
        loaded_units.clear();
        screen.emit(repl::NoticeEvent{.text = "session reset.\n"});
      }
      if (!staged_forget_names.empty()) {
        // Now that the chained code validated, run destructors on the forgotten slots from the
        // pre-staged snapshot.
        const std::set<std::string> root_set(staged_forget_names.begin(),
                                             staged_forget_names.end());
        const auto on_output = [&screen](bool is_stderr, std::string_view chunk) {
          screen.emit(repl::ProgramOutputEvent{.is_stderr = is_stderr, .text = std::string(chunk)});
        };
        for (std::size_t i = saved_vars.size(); i-- > 0;) {
          if (root_set.contains(saved_vars[i].name) && child.is_running() && !saved_vars[i].moved) {
            auto res = child.drop_slot(saved_vars[i].external_symbol, on_output);
            if (res && res->child_died) {
              handle_child_exit(res->exit_info, screen);
              return 1;
            }
          }
        }
      }
      for (const auto& msg : load_notices)
        screen.emit(repl::NoticeEvent{.text = msg});
      return eval_tulia_code(parsed->trailing_code, screen, /*dry_run_only=*/false);
    }

    for (const auto& msg : load_notices)
      screen.emit(repl::NoticeEvent{.text = msg});
    return 0;
  }
};

ReplSession::ReplSession(support::Logger* logger, std::filesystem::path session_executable,
                         std::string std_path, std::uintmax_t file_size_limit,
                         std::filesystem::path root)
    : impl_(std::make_unique<Impl>()) {
  impl_->logger = logger;
  impl_->session_executable = std::move(session_executable);
  impl_->std_path = std::move(std_path);
  impl_->file_size_limit = file_size_limit;
  impl_->root = std::move(root);
}

ReplSession::~ReplSession() = default;

void ReplSession::reset() {
  impl_->child.shutdown();
  impl_->imports.clear();
  impl_->decls.clear();
  impl_->const_names.clear();
  impl_->vars.clear();
  impl_->saved_stmts.clear();
  impl_->dropped_slot_ids.clear();
  impl_->transcript.clear();
  impl_->forget_modules();
  impl_->eval_counter = 1;
  impl_->next_slot_id = 0;
}

pid_t ReplSession::session_pid() const noexcept {
  return impl_->child.pid();
}

void ReplSession::set_interrupt_fd(int fd) noexcept {
  impl_->interrupt_fd = fd;
}

void ReplSession::drain_background_output(std::ostream& out, std::ostream& err) {
  if (!impl_->child.is_running())
    return;
  std::istringstream unused_in;
  repl::PlainReplScreen screen(unused_in, out, err, /*interactive=*/false);
  const auto on_output = [&screen](bool is_stderr, std::string_view chunk) {
    screen.emit(repl::ProgramOutputEvent{.is_stderr = is_stderr, .text = std::string(chunk)});
  };
  impl_->child.drain_output(on_output);
  if (const auto died = impl_->child.poll_exit(on_output); died.kind != repl::ChildExitKind::None)
    impl_->handle_child_exit(died, screen);
}

int ReplSession::eval_line(std::string_view input, std::ostream& out, std::ostream& err) {
  std::istringstream unused_in;
  repl::PlainReplScreen screen(unused_in, out, err, /*interactive=*/false);
  return impl_->eval_with_screen(input, screen);
}

int ReplSession::run(std::istream& in, std::ostream& out, std::ostream& err, bool interactive,
                     bool plain, bool no_history) {
  std::optional<std::string_view> term_env;
  if (const char* t = std::getenv("TERM"); t != nullptr)
    term_env = t;
  const bool use_fullscreen =
      (&in == &std::cin) && (&out == &std::cout) &&
      support::should_use_fullscreen(interactive, support::is_terminal_fd(STDOUT_FILENO), plain,
                                     term_env);

  std::filesystem::path hist_path;
  std::string hist_fallback_notice;
  if (!no_history && interactive) {
    if (auto p = repl::default_history_path())
      hist_path = std::move(*p);
    else
      hist_fallback_notice = "history disabled (neither XDG_STATE_HOME nor HOME is set)\n";
  }
  repl::ReplHistory history(hist_path);
  if (!no_history && interactive)
    (void)history.load();

  std::optional<ScopedSigintPipe> sigint_pipe;
  const int prev_interrupt_fd = impl_->interrupt_fd;
  const int prev_exec_poll_fd = impl_->exec_poll_fd;
  const auto prev_exec_poll_cb = impl_->exec_poll_cb;
  const bool use_stdin_poll = interactive && (&in == &std::cin);
  if (use_stdin_poll) {
    sigint_pipe.emplace();
    impl_->interrupt_fd = sigint_pipe->read_fd();
  }

  struct RestoreState {
    int& int_slot;
    int prev_int;
    int& poll_slot;
    int prev_poll;
    repl::ExecPollCallback& cb_slot;
    repl::ExecPollCallback prev_cb;

    RestoreState(int& is, int pi, int& ps, int pp, repl::ExecPollCallback& cs,
                 repl::ExecPollCallback pc)
        : int_slot(is), prev_int(pi), poll_slot(ps), prev_poll(pp), cb_slot(cs),
          prev_cb(std::move(pc)) {}

    RestoreState(const RestoreState&) = delete;
    RestoreState& operator=(const RestoreState&) = delete;

    ~RestoreState() {
      int_slot = prev_int;
      poll_slot = prev_poll;
      cb_slot = std::move(prev_cb);
    }
  } restore_state(impl_->interrupt_fd, prev_interrupt_fd, impl_->exec_poll_fd, prev_exec_poll_fd,
                  impl_->exec_poll_cb, prev_exec_poll_cb);

  if (use_fullscreen) {
    const bool allow_color = support::should_use_color(STDOUT_FILENO);
    repl::FullscreenReplScreen screen(STDIN_FILENO, STDOUT_FILENO, history, allow_color,
                                      &ReplSession::is_input_complete);
    if (screen.is_active()) {
      if (!hist_fallback_notice.empty())
        screen.emit(repl::DiagnosticEvent{.is_error = false, .rendered = hist_fallback_notice});
      screen.emit(repl::NoticeEvent{.text = impl_->self_notice()});
      const auto on_output = [&screen](bool is_stderr, std::string_view chunk) {
        screen.emit(repl::ProgramOutputEvent{.is_stderr = is_stderr, .text = std::string(chunk)});
      };
      screen.set_interrupt_handler([] {
        const int fd = g_sigint_write_fd.load(std::memory_order_relaxed);
        if (fd >= 0) {
          const char byte = 1;
          const ssize_t ignored = ::write(fd, &byte, 1);
          (void)ignored;
        }
      });
      screen.set_live_hooks(
          [&] {
            if (!impl_->child.is_running())
              return;
            impl_->child.drain_output(on_output);
            if (const auto died = impl_->child.poll_exit(on_output);
                died.kind != repl::ChildExitKind::None) {
              impl_->handle_child_exit(died, screen);
            }
          },
          [&]() -> std::vector<repl::TaskSnapshot> {
            if (!impl_->child.is_running())
              return {};
            auto tasks = impl_->child.list_tasks();
            return tasks ? std::move(*tasks) : std::vector<repl::TaskSnapshot>{};
          },
          {});

      impl_->exec_poll_fd = STDIN_FILENO;
      impl_->exec_poll_cb = [&screen](bool readable, bool hup) {
        screen.poll_input_during_exec(readable, hup);
      };

      while (true) {
        screen.set_child_fds(
            {impl_->child.stdout_fd(), impl_->child.stderr_fd(), impl_->child.proto_read_fd()});
        auto line = screen.read_line(/*continuation=*/false);
        if (!line) {
          const std::string summary = impl_->child.shutdown(on_output);
          if (!summary.empty())
            screen.emit(repl::NoticeEvent{.text = summary});
          break;
        }
        const int rc = impl_->eval_with_screen(line->text, screen);
        if (rc < 0)
          break;
      }
      return 0;
    }
  }

  repl::PlainReplScreen screen(in, out, err, interactive);
  if (interactive)
    screen.emit(repl::NoticeEvent{.text = impl_->self_notice()});
  const auto on_output = [&screen](bool is_stderr, std::string_view chunk) {
    screen.emit(repl::ProgramOutputEvent{.is_stderr = is_stderr, .text = std::string(chunk)});
  };

  std::string pending;
  while (true) {
    std::optional<repl::InputLine> line;
    if (use_stdin_poll) {
      out << (pending.empty() ? "> " : "... ") << std::flush;
      std::string buf;
      bool got_line = false;
      bool got_eof = false;
      bool got_sigint = false;
      while (!got_line && !got_eof && !got_sigint) {
        struct pollfd pfds[5]{};
        nfds_t n = 0;
        pfds[n].fd = STDIN_FILENO;
        pfds[n].events = POLLIN;
        ++n;
        const int sig_fd = sigint_pipe ? sigint_pipe->read_fd() : -1;
        const nfds_t sig_idx = n;
        if (sig_fd >= 0) {
          pfds[n].fd = sig_fd;
          pfds[n].events = POLLIN;
          ++n;
        }
        const int out_fd = impl_->child.stdout_fd();
        const nfds_t out_idx = n;
        if (out_fd >= 0) {
          pfds[n].fd = out_fd;
          pfds[n].events = POLLIN;
          ++n;
        }
        const int err_fd = impl_->child.stderr_fd();
        const nfds_t err_idx = n;
        if (err_fd >= 0) {
          pfds[n].fd = err_fd;
          pfds[n].events = POLLIN;
          ++n;
        }
        const int proto_fd = impl_->child.proto_read_fd();
        const nfds_t proto_idx = n;
        if (proto_fd >= 0) {
          pfds[n].fd = proto_fd;
          pfds[n].events = POLLIN;
          ++n;
        }

        const int pr = ::poll(pfds, n, -1);
        if (pr < 0) {
          if (errno == EINTR)
            continue;
          break;
        }

        bool bg_printed = false;
        const auto bg_on_output = [&](bool is_stderr, std::string_view chunk) {
          if (!bg_printed) {
            out << '\n' << std::flush;
            bg_printed = true;
          }
          on_output(is_stderr, chunk);
        };
        if (out_fd >= 0 && (pfds[out_idx].revents & (POLLIN | POLLHUP)) != 0)
          impl_->child.drain_output(bg_on_output);
        if (err_fd >= 0 && (pfds[err_idx].revents & (POLLIN | POLLHUP)) != 0)
          impl_->child.drain_output(bg_on_output);
        if (proto_fd >= 0 && (pfds[proto_idx].revents & (POLLHUP | POLLERR)) != 0) {
          if (const auto died = impl_->child.poll_exit(bg_on_output);
              died.kind != repl::ChildExitKind::None) {
            if (!bg_printed) {
              out << '\n' << std::flush;
              bg_printed = true;
            }
            impl_->handle_child_exit(died, screen);
          }
        }
        if (bg_printed)
          out << (pending.empty() ? "> " : "... ") << std::flush;

        if (sig_fd >= 0 && (pfds[sig_idx].revents & POLLIN) != 0) {
          char drain[64];
          while (::read(sig_fd, drain, sizeof(drain)) > 0) {}
          got_sigint = true;
          break;
        }

        if ((pfds[0].revents & (POLLIN | POLLHUP)) != 0) {
          if (!std::getline(in, buf)) {
            got_eof = true;
          } else {
            got_line = true;
          }
        }
      }
      if (got_sigint) {
        pending.clear();
        out << "\ntulia: use @quit or Ctrl-D to exit\n" << std::flush;
        continue;
      }
      if (got_line)
        line = repl::InputLine{.text = std::move(buf)};
    } else {
      line = screen.read_line(/*continuation=*/!pending.empty());
    }

    if (!line) {
      int rc = 0;
      if (!pending.empty()) {
        rc = impl_->eval_with_screen(pending, screen);
        if (rc < 0)
          rc = 0;
      }
      const std::string summary = impl_->child.shutdown(on_output);
      if (!summary.empty())
        screen.emit(repl::NoticeEvent{.text = summary});
      return rc;
    }

    if (!pending.empty())
      pending.push_back('\n');
    pending += line->text;

    if (!is_input_complete(pending))
      continue;

    const int rc = impl_->eval_with_screen(pending, screen);
    pending.clear();
    if (rc < 0)
      break;
  }
  return 0;
}

} // namespace tulia::driver
