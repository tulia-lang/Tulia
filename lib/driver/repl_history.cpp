/// @file
/// @brief Implementation of concurrent-safe framed REPL history with companion lockfile.

#include "repl_history.hpp"

#include "tulia/support/format.hpp"
#include "tulia/support/utf8.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace tulia::driver::repl {

namespace {

std::atomic<std::uint64_t> g_tmp_seq{0};

/// @brief RAII file descriptor wrapper closing on scope exit.
struct ScopedFd {
  int fd = -1;

  explicit ScopedFd(int f) noexcept : fd(f) {}

  ~ScopedFd() {
    if (fd >= 0)
      ::close(fd);
  }

  ScopedFd(const ScopedFd&) = delete;
  ScopedFd& operator=(const ScopedFd&) = delete;
};

/// @brief Writes all bytes to @p fd, retrying on `EINTR` and partial writes.
bool write_all_fd(int fd, std::string_view data) noexcept {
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
      return false;
    }
  }
  return true;
}

/// @brief Reads an entire file descriptor into a string.
std::expected<std::string, std::string> read_all_fd(int fd) {
  std::string out;
  char buf[8192];
  while (true) {
    const ssize_t n = ::read(fd, buf, sizeof(buf));
    if (n > 0) {
      out.append(buf, static_cast<std::size_t>(n));
    } else if (n == 0) {
      break;
    } else if (errno == EINTR) {
      continue;
    } else {
      return std::unexpected(std::strerror(errno));
    }
  }
  return out;
}

/// @brief Returns `true` when @p s contains only ASCII whitespace.
bool is_all_ws(std::string_view s) noexcept {
  return std::ranges::all_of(
      s, [](char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; });
}

/// @brief Ensures the parent directory exists with mode `0700` when newly created.
std::expected<void, std::string> ensure_parent_dir(const std::filesystem::path& file_path) {
  const auto parent = file_path.parent_path();
  if (parent.empty())
    return {};
  std::error_code ec;
  if (std::filesystem::exists(parent, ec)) {
    if (!std::filesystem::is_directory(parent, ec))
      return std::unexpected(support::format("'{}' is not a directory", parent.string()));
    return {};
  }
  if (!std::filesystem::create_directories(parent, ec) && ec)
    return std::unexpected(
        support::format("cannot create '{}': {}", parent.string(), ec.message()));
  (void)::chmod(parent.c_str(), 0700);
  return {};
}

/// @brief Parses all valid history lines from raw file bytes, skipping damaged records cleanly.
std::vector<std::string> parse_history_lines(std::string_view raw) {
  std::vector<std::string> out;
  std::size_t pos = 0;
  while (pos < raw.size()) {
    const std::size_t nl = raw.find('\n', pos);
    if (nl == std::string_view::npos) {
      // Truncated final line without newline delimiter is dropped cleanly.
      break;
    }
    const std::string_view line = raw.substr(pos, nl - pos);
    if (!line.empty()) {
      if (auto decoded = decode_history_entry(line))
        out.push_back(std::move(*decoded));
    }
    pos = nl + 1;
  }
  return out;
}

} // namespace

std::optional<std::filesystem::path> default_history_path() {
  if (const char* xdg = std::getenv("XDG_STATE_HOME"); xdg != nullptr && *xdg != '\0')
    return std::filesystem::path(xdg) / "tulia" / "repl_history";
  if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0')
    return std::filesystem::path(home) / ".local" / "state" / "tulia" / "repl_history";
  return std::nullopt;
}

std::string encode_history_entry(std::string_view entry) {
  std::string out;
  out.reserve(entry.size() + 8);
  for (const char c : entry) {
    switch (c) {
    case '\\':
      out += "\\\\";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\0':
      out += "\\0";
      break;
    default:
      out.push_back(c);
      break;
    }
  }
  return out;
}

std::optional<std::string> decode_history_entry(std::string_view line) {
  std::string out;
  out.reserve(line.size());
  for (std::size_t i = 0; i < line.size(); ++i) {
    if (line[i] == '\\') {
      if (i + 1 >= line.size())
        return std::nullopt;
      const char esc = line[++i];
      switch (esc) {
      case '\\':
        out.push_back('\\');
        break;
      case 'n':
        out.push_back('\n');
        break;
      case 'r':
        out.push_back('\r');
        break;
      case '0':
        out.push_back('\0');
        break;
      default:
        return std::nullopt;
      }
    } else if (line[i] == '\r' || line[i] == '\n') {
      return std::nullopt;
    } else {
      out.push_back(line[i]);
    }
  }
  if (support::find_invalid_utf8(out).has_value())
    return std::nullopt;
  return out;
}

ReplHistory::ReplHistory(std::filesystem::path path, std::size_t max_entries)
    : path_(std::move(path)), max_entries_(std::max<std::size_t>(1, max_entries)) {
  if (!path_.empty()) {
    lock_path_ = path_;
    lock_path_ += ".lock";
    persistent_ = true;
  }
}

void ReplHistory::disable_with_notice(std::string msg) {
  persistent_ = false;
  if (!notice_emitted_) {
    notice_emitted_ = true;
    pending_notice_ = std::move(msg);
  }
}

std::string ReplHistory::take_notice() {
  std::string out = std::move(pending_notice_);
  pending_notice_.clear();
  return out;
}

std::expected<int, std::string> ReplHistory::lock_companion() {
  if (auto dir_ok = ensure_parent_dir(path_); !dir_ok)
    return std::unexpected(dir_ok.error());
  const int lfd = ::open(lock_path_.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (lfd < 0)
    return std::unexpected(support::format("cannot open history lock '{}': {}", lock_path_.string(),
                                           std::strerror(errno)));
  (void)::fchmod(lfd, 0600);
  while (::flock(lfd, LOCK_EX) != 0) {
    if (errno == EINTR)
      continue;
    const std::string err = std::strerror(errno);
    ::close(lfd);
    return std::unexpected(
        support::format("cannot lock history '{}': {}", lock_path_.string(), err));
  }
  return lfd;
}

std::expected<void, std::string> ReplHistory::load() {
  if (!persistent_)
    return {};
  auto lfd_res = lock_companion();
  if (!lfd_res) {
    disable_with_notice(support::format("history disabled ({})\n", lfd_res.error()));
    return std::unexpected(lfd_res.error());
  }
  ScopedFd lock_fd(*lfd_res);

  const int fd = ::open(path_.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    if (errno == ENOENT)
      return {};
    const std::string err =
        support::format("cannot read history '{}': {}", path_.string(), std::strerror(errno));
    disable_with_notice(support::format("history disabled ({})\n", err));
    return std::unexpected(err);
  }
  ScopedFd hist_fd(fd);
  auto content = read_all_fd(fd);
  if (!content) {
    const std::string err =
        support::format("cannot read history '{}': {}", path_.string(), content.error());
    disable_with_notice(support::format("history disabled ({})\n", err));
    return std::unexpected(err);
  }

  entries_ = parse_history_lines(*content);
  if (entries_.size() > max_entries_)
    entries_.erase(entries_.begin(),
                   entries_.begin() + static_cast<std::ptrdiff_t>(entries_.size() - max_entries_));
  return {};
}

std::expected<void, std::string> ReplHistory::compact_locked() {
  const int fd = ::open(path_.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return {};
  std::expected<std::string, std::string> content;
  {
    ScopedFd hist_fd(fd);
    content = read_all_fd(fd);
  }
  if (!content)
    return std::unexpected(content.error());

  auto all = parse_history_lines(*content);
  if (all.size() <= max_entries_)
    return {};

  all.erase(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(all.size() - max_entries_));
  std::string payload;
  for (const std::string& item : all) {
    payload += encode_history_entry(item);
    payload.push_back('\n');
  }

  const std::uint64_t seq = g_tmp_seq.fetch_add(1, std::memory_order_relaxed);
  std::filesystem::path tmp_path = path_;
  tmp_path += support::format(".tmp.{}.{}", ::getpid(), seq);
  const int tfd = ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (tfd < 0)
    return std::unexpected(support::format("cannot create temp history '{}': {}", tmp_path.string(),
                                           std::strerror(errno)));
  bool ok = false;
  {
    ScopedFd tmp_fd(tfd);
    (void)::fchmod(tfd, 0600);
    ok = write_all_fd(tfd, payload);
  }
  if (!ok) {
    std::error_code ec;
    std::filesystem::remove(tmp_path, ec);
    return std::unexpected("failed writing compacted history file");
  }
  if (::rename(tmp_path.c_str(), path_.c_str()) != 0) {
    const std::string err = std::strerror(errno);
    std::error_code ec;
    std::filesystem::remove(tmp_path, ec);
    return std::unexpected(support::format("failed renaming history file: {}", err));
  }
  return {};
}

std::expected<void, std::string> ReplHistory::append(std::string_view entry) {
  if (entry.empty() || is_all_ws(entry) || entry.front() == ' ')
    return {};

  if (entries_.empty() || entries_.back() != entry) {
    entries_.emplace_back(entry);
    if (entries_.size() > max_entries_)
      entries_.erase(entries_.begin());
  }

  if (!persistent_)
    return {};

  auto lfd_res = lock_companion();
  if (!lfd_res) {
    disable_with_notice(support::format("history disabled ({})\n", lfd_res.error()));
    return std::unexpected(lfd_res.error());
  }
  ScopedFd lock_fd(*lfd_res);

  const int fd = ::open(path_.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
  if (fd < 0) {
    const std::string err =
        support::format("cannot write history '{}': {}", path_.string(), std::strerror(errno));
    disable_with_notice(support::format("history disabled ({})\n", err));
    return std::unexpected(err);
  }
  (void)::fchmod(fd, 0600);

  std::string line = encode_history_entry(entry);
  line.push_back('\n');
  bool write_ok = false;
  {
    ScopedFd hist_fd(fd);
    write_ok = write_all_fd(fd, line);
  }
  if (!write_ok) {
    const std::string err = support::format("failed appending to history '{}'", path_.string());
    disable_with_notice(support::format("history disabled ({})\n", err));
    return std::unexpected(err);
  }

  // Re-read & atomically compact under the same companion lock whenever the file exceeds the cap.
  if (auto c = compact_locked(); !c) {
    disable_with_notice(support::format("history compaction failed ({})\n", c.error()));
    return std::unexpected(c.error());
  }
  return {};
}

std::optional<std::size_t> ReplHistory::search_backward(std::string_view query,
                                                        std::size_t start_index) const noexcept {
  if (entries_.empty())
    return std::nullopt;
  const std::size_t last = std::min(start_index, entries_.size() - 1);
  for (std::size_t i = last + 1; i-- > 0;) {
    if (query.empty() || entries_[i].contains(query))
      return i;
  }
  return std::nullopt;
}

} // namespace tulia::driver::repl
