/// @file
/// @brief Implementation of the persistent REPL session child process and parent IPC controller.

#include "repl_session.hpp"

#include "../runtime/trace/symbol_names.hpp"
#include "repl_protocol.hpp"

#include "tulia/codegen/jit_engine.hpp"
#include "tulia/runtime/rt_coro.h"
#include "tulia/runtime/rt_process.h"
#include "tulia/runtime/rt_repl.h"
#include "tulia/runtime/rt_string.h"
#include "tulia/support/format.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <new>
#include <poll.h>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace tulia::driver::repl {

namespace {

/// @brief Ignores `SIGPIPE` once so writes to a crashed child pipe return `EPIPE` cleanly.
void ignore_sigpipe_once() noexcept {
  static const bool kIgnored = [] {
    (void)::signal(SIGPIPE, SIG_IGN);
    return true;
  }();
  (void)kIgnored;
}

/// @brief Sets `FD_CLOEXEC` on @p fd.
/// @param fd File descriptor.
void set_cloexec(int fd) noexcept {
  if (fd < 0)
    return;
  const int flags = ::fcntl(fd, F_GETFD);
  if (flags >= 0)
    (void)::fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
}

/// @brief Clears `FD_CLOEXEC` on @p fd so it survives `execv`.
/// @param fd File descriptor.
void clear_cloexec(int fd) noexcept {
  if (fd < 0)
    return;
  const int flags = ::fcntl(fd, F_GETFD);
  if (flags >= 0)
    (void)::fcntl(fd, F_SETFD, flags & ~FD_CLOEXEC);
}

/// @brief Sets `O_NONBLOCK` on @p fd.
/// @param fd File descriptor.
void set_nonblock(int fd) noexcept {
  if (fd < 0)
    return;
  const int flags = ::fcntl(fd, F_GETFL);
  if (flags >= 0)
    (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

/// @brief Closes @p fd and resets it to `-1`.
/// @param fd Reference to descriptor.
void close_fd(int& fd) noexcept {
  if (fd >= 0) {
    ::close(fd);
    fd = -1;
  }
}

/// @brief Reads all currently available bytes from a non-blocking pipe.
/// @param fd Non-blocking pipe read descriptor.
/// @param is_stderr Whether @p fd is stderr.
/// @param on_output Output callback.
/// @param stderr_capture Optional buffer appending stderr text.
/// @return `true` if EOF was reached.
bool drain_one_nonblock(int fd, bool is_stderr, const OutputCallback& on_output,
                        std::string* stderr_capture) {
  if (fd < 0)
    return true;
  char buf[4096];
  while (true) {
    const ssize_t n = ::read(fd, buf, sizeof(buf));
    if (n > 0) {
      const std::string_view chunk(buf, static_cast<std::size_t>(n));
      if (is_stderr && stderr_capture != nullptr)
        stderr_capture->append(chunk);
      if (on_output)
        on_output(is_stderr, chunk);
      continue;
    }
    if (n == 0)
      return true;
    if (errno == EINTR)
      continue;
    if (errno == EAGAIN)
      return false;
    return true;
  }
}

/// @brief Persistent heap slot managed inside the session child process.
struct SessionSlot {
  std::string storage_sym;
  void* storage = nullptr;
  std::size_t align = alignof(std::max_align_t);
  std::uint8_t* alive = nullptr;
  void (*dtor)(void*) = nullptr;
};

/// @brief Destroys all live session slots in reverse creation order and frees their memory.
/// @param slots Active slot list.
void destroy_slots_reverse(std::vector<SessionSlot>& slots) {
  for (std::size_t i = slots.size(); i-- > 0;) {
    SessionSlot& s = slots[i];
    if (s.alive != nullptr && *s.alive != 0 && s.dtor != nullptr) {
      *s.alive = 0;
      s.dtor(s.storage);
    }
    if (s.storage != nullptr) {
      ::operator delete(s.storage, std::align_val_t{s.align});
      s.storage = nullptr;
    }
    delete s.alive;
    s.alive = nullptr;
  }
  slots.clear();
  (void)tulia_rt_stdout_flush();
  std::fflush(stdout);
  std::fflush(stderr);
}

/// @brief Sends an `Err` frame back to the parent.
/// @param write_fd Protocol write descriptor.
/// @param msg Error message.
void send_err(int write_fd, std::string_view msg) {
  Writer w;
  w.write_str(msg);
  (void)send_frame(write_fd, MsgKind::Err, w.bytes());
}

} // namespace

ReplChildProcess::~ReplChildProcess() {
  shutdown();
}

void ReplChildProcess::close_fds() noexcept {
  close_fd(proto_write_fd_);
  close_fd(proto_read_fd_);
  close_fd(ctrl_write_fd_);
  close_fd(ctrl_read_fd_);
  close_fd(stdout_fd_);
  close_fd(stderr_fd_);
}

std::expected<void, std::string> ReplChildProcess::start(const std::filesystem::path& executable) {
  ignore_sigpipe_once();
  if (is_running())
    (void)shutdown();

  int p2c[2]{-1, -1};
  int c2p[2]{-1, -1};
  int ctrl_p2c[2]{-1, -1};
  int ctrl_c2p[2]{-1, -1};
  int out_pipe[2]{-1, -1};
  int err_pipe[2]{-1, -1};

  const auto cleanup_pipes = [&] {
    for (int fd : {p2c[0], p2c[1], c2p[0], c2p[1], ctrl_p2c[0], ctrl_p2c[1], ctrl_c2p[0],
                   ctrl_c2p[1], out_pipe[0], out_pipe[1], err_pipe[0], err_pipe[1]}) {
      if (fd >= 0)
        ::close(fd);
    }
  };

  if (::pipe(p2c) != 0 || ::pipe(c2p) != 0 || ::pipe(ctrl_p2c) != 0 || ::pipe(ctrl_c2p) != 0 ||
      ::pipe(out_pipe) != 0 || ::pipe(err_pipe) != 0) {
    const std::string err = std::strerror(errno);
    cleanup_pipes();
    return std::unexpected(support::format("failed to create REPL session pipes: {}", err));
  }

  for (int fd : {p2c[0], p2c[1], c2p[0], c2p[1], ctrl_p2c[0], ctrl_p2c[1], ctrl_c2p[0], ctrl_c2p[1],
                 out_pipe[0], out_pipe[1], err_pipe[0], err_pipe[1]}) {
    set_cloexec(fd);
  }

  const std::string exe_str = executable.string();
  const std::string rfd_str = std::to_string(p2c[0]);
  const std::string wfd_str = std::to_string(c2p[1]);
  const std::string crfd_str = std::to_string(ctrl_p2c[0]);
  const std::string cwfd_str = std::to_string(ctrl_c2p[1]);

  const pid_t child = ::fork();
  if (child < 0) {
    const std::string err = std::strerror(errno);
    cleanup_pipes();
    return std::unexpected(support::format("failed to fork REPL session: {}", err));
  }

  if (child == 0) {
    // Child process: redirect stdin to /dev/null, stdout/stderr to pipes, keep protocol fds.
    const int devnull = ::open("/dev/null", O_RDONLY);
    if (devnull >= 0) {
      (void)::dup2(devnull, STDIN_FILENO);
      if (devnull > STDERR_FILENO)
        ::close(devnull);
    }
    (void)::dup2(out_pipe[1], STDOUT_FILENO);
    (void)::dup2(err_pipe[1], STDERR_FILENO);

    clear_cloexec(p2c[0]);
    clear_cloexec(c2p[1]);
    clear_cloexec(ctrl_p2c[0]);
    clear_cloexec(ctrl_c2p[1]);

    char* const argv[] = {
        const_cast<char*>(exe_str.c_str()),
        const_cast<char*>("--repl-session"),
        const_cast<char*>(rfd_str.c_str()),
        const_cast<char*>(wfd_str.c_str()),
        const_cast<char*>(crfd_str.c_str()),
        const_cast<char*>(cwfd_str.c_str()),
        nullptr,
    };
    ::execv(exe_str.c_str(), argv);
    _exit(127);
  }

  // Parent process.
  ::close(p2c[0]);
  ::close(c2p[1]);
  ::close(ctrl_p2c[0]);
  ::close(ctrl_c2p[1]);
  ::close(out_pipe[1]);
  ::close(err_pipe[1]);

  pid_ = child;
  proto_write_fd_ = p2c[1];
  proto_read_fd_ = c2p[0];
  ctrl_write_fd_ = ctrl_p2c[1];
  ctrl_read_fd_ = ctrl_c2p[0];
  stdout_fd_ = out_pipe[0];
  stderr_fd_ = err_pipe[0];
  set_nonblock(stdout_fd_);
  set_nonblock(stderr_fd_);
  return {};
}

void ReplChildProcess::drain_pipes(const OutputCallback& on_output, std::string* stderr_capture,
                                   bool until_eof) {
  if (!until_eof) {
    (void)drain_one_nonblock(stdout_fd_, false, on_output, stderr_capture);
    (void)drain_one_nonblock(stderr_fd_, true, on_output, stderr_capture);
    return;
  }
  bool out_eof = stdout_fd_ < 0;
  bool err_eof = stderr_fd_ < 0;
  while (!out_eof || !err_eof) {
    struct pollfd pfds[2]{};
    nfds_t count = 0;
    if (!out_eof) {
      pfds[count].fd = stdout_fd_;
      pfds[count].events = POLLIN;
      ++count;
    }
    if (!err_eof) {
      pfds[count].fd = stderr_fd_;
      pfds[count].events = POLLIN;
      ++count;
    }
    if (count == 0)
      break;
    const int pr = ::poll(pfds, count, 100);
    if (pr < 0) {
      if (errno == EINTR)
        continue;
      break;
    }
    if (!out_eof && drain_one_nonblock(stdout_fd_, false, on_output, stderr_capture))
      out_eof = true;
    if (!err_eof && drain_one_nonblock(stderr_fd_, true, on_output, stderr_capture))
      err_eof = true;
    if (pr == 0)
      break;
  }
}

ChildExitInfo ReplChildProcess::reap_child(const OutputCallback& on_output,
                                           std::string captured_stderr) {
  drain_pipes(on_output, &captured_stderr, /*until_eof=*/true);
  int status = 0;
  if (pid_ > 0) {
    while (::waitpid(pid_, &status, 0) < 0 && errno == EINTR) {}
    pid_ = 0;
  }
  close_fds();

  ChildExitInfo info;
  info.stderr_tail = std::move(captured_stderr);
  if (WIFEXITED(status)) {
    info.kind = ChildExitKind::CleanExit;
    info.exit_code = WEXITSTATUS(status);
  } else if (WIFSIGNALED(status)) {
    info.signal_num = WTERMSIG(status);
    if (info.signal_num == SIGABRT && info.stderr_tail.contains("panic["))
      info.kind = ChildExitKind::Trap;
    else
      info.kind = ChildExitKind::Signal;
  } else {
    info.kind = ChildExitKind::Signal;
  }
  return info;
}

ChildExitInfo ReplChildProcess::poll_exit(const OutputCallback& on_output) {
  if (pid_ <= 0)
    return {};
  int status = 0;
  const pid_t r = ::waitpid(pid_, &status, WNOHANG);
  if (r <= 0)
    return {};
  std::string captured_stderr;
  drain_pipes(on_output, &captured_stderr, /*until_eof=*/true);
  pid_ = 0;
  close_fds();

  ChildExitInfo info;
  info.stderr_tail = std::move(captured_stderr);
  if (WIFEXITED(status)) {
    info.kind = ChildExitKind::CleanExit;
    info.exit_code = WEXITSTATUS(status);
  } else if (WIFSIGNALED(status)) {
    info.signal_num = WTERMSIG(status);
    info.kind = (info.signal_num == SIGABRT && info.stderr_tail.contains("panic["))
                    ? ChildExitKind::Trap
                    : ChildExitKind::Signal;
  }
  return info;
}

std::expected<void, std::string> ReplChildProcess::alloc_slot(std::string_view storage_sym,
                                                              std::string_view alive_sym,
                                                              std::size_t size, std::size_t align) {
  Writer w;
  w.write_str(storage_sym);
  w.write_str(alive_sym);
  w.write_u64(size);
  w.write_u64(align);
  if (auto r = send_frame(proto_write_fd_, MsgKind::AllocSlot, w.bytes()); !r)
    return r;
  auto reply = recv_frame(proto_read_fd_);
  if (!reply)
    return std::unexpected(reply.error());
  if (reply->kind == MsgKind::Ok)
    return {};
  if (reply->kind == MsgKind::Err) {
    Reader rd(reply->payload);
    return std::unexpected(rd.read_str().value_or("alloc_slot failed"));
  }
  return std::unexpected("unexpected IPC response to AllocSlot");
}

std::expected<void, std::string> ReplChildProcess::load_object(std::string_view name,
                                                               std::span<const std::byte> obj,
                                                               std::string_view dylib_name) {
  Writer w;
  w.write_str(name);
  w.write_str(dylib_name);
  w.write_bytes(obj);
  if (auto r = send_frame(proto_write_fd_, MsgKind::LoadObject, w.bytes()); !r)
    return r;
  auto reply = recv_frame(proto_read_fd_);
  if (!reply)
    return std::unexpected(reply.error());
  if (reply->kind == MsgKind::Ok)
    return {};
  if (reply->kind == MsgKind::Err) {
    Reader rd(reply->payload);
    return std::unexpected(rd.read_str().value_or("load_object failed"));
  }
  return std::unexpected("unexpected IPC response to LoadObject");
}

std::expected<void, std::string> ReplChildProcess::begin_layer() {
  if (auto r = send_frame(proto_write_fd_, MsgKind::BeginLayer); !r)
    return r;
  auto reply = recv_frame(proto_read_fd_);
  if (!reply)
    return std::unexpected(reply.error());
  if (reply->kind == MsgKind::Ok)
    return {};
  if (reply->kind == MsgKind::Err) {
    Reader rd(reply->payload);
    return std::unexpected(rd.read_str().value_or("begin_layer failed"));
  }
  return std::unexpected("unexpected IPC response to BeginLayer");
}

std::expected<void, std::string> ReplChildProcess::bind_slot_dtor(std::string_view storage_sym,
                                                                  std::string_view dtor_sym,
                                                                  std::string_view dylib_name) {
  Writer w;
  w.write_str(storage_sym);
  w.write_str(dtor_sym);
  w.write_str(dylib_name);
  if (auto r = send_frame(proto_write_fd_, MsgKind::BindSlotDtor, w.bytes()); !r)
    return r;
  auto reply = recv_frame(proto_read_fd_);
  if (!reply)
    return std::unexpected(reply.error());
  if (reply->kind == MsgKind::Ok)
    return {};
  if (reply->kind == MsgKind::Err) {
    Reader rd(reply->payload);
    return std::unexpected(rd.read_str().value_or("bind_slot_dtor failed"));
  }
  return std::unexpected("unexpected IPC response to BindSlotDtor");
}

std::expected<void, std::string> ReplChildProcess::set_line(std::uint64_t line_number) {
  Writer w;
  w.write_u64(line_number);
  if (auto r = send_frame(proto_write_fd_, MsgKind::SetLine, w.bytes()); !r)
    return r;
  auto reply = recv_frame(proto_read_fd_);
  if (!reply)
    return std::unexpected(reply.error());
  if (reply->kind == MsgKind::Ok)
    return {};
  if (reply->kind == MsgKind::Err) {
    Reader rd(reply->payload);
    return std::unexpected(rd.read_str().value_or("set_line failed"));
  }
  return std::unexpected("unexpected IPC response to SetLine");
}

std::expected<bool, std::string> ReplChildProcess::cancel_running_line() {
  if (ctrl_write_fd_ < 0 || ctrl_read_fd_ < 0)
    return std::unexpected("control channel not connected");
  if (auto r = send_frame(ctrl_write_fd_, MsgKind::CancelLine); !r)
    return std::unexpected(r.error());
  auto reply = recv_frame(ctrl_read_fd_);
  if (!reply)
    return std::unexpected(reply.error());
  if (reply->kind == MsgKind::Ok) {
    Reader rd(reply->payload);
    return rd.read_u8().value_or(0) != 0;
  }
  return std::unexpected("unexpected IPC response to CancelLine");
}

std::expected<std::vector<TaskSnapshot>, std::string> ReplChildProcess::list_tasks() {
  if (ctrl_write_fd_ < 0 || ctrl_read_fd_ < 0)
    return std::unexpected("control channel not connected");
  if (auto r = send_frame(ctrl_write_fd_, MsgKind::ListTasks); !r)
    return std::unexpected(r.error());
  auto reply = recv_frame(ctrl_read_fd_);
  if (!reply)
    return std::unexpected(reply.error());
  if (reply->kind != MsgKind::TaskList)
    return std::unexpected("unexpected IPC response to ListTasks");
  Reader rd(reply->payload);
  auto count = rd.read_u64();
  if (!count)
    return std::unexpected("malformed TaskList count");
  std::vector<TaskSnapshot> out;
  out.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(*count, 4096)));
  for (std::uint64_t i = 0; i < *count; ++i) {
    auto id = rd.read_u64();
    auto line = rd.read_u64();
    auto fn = rd.read_str();
    auto state = rd.read_u32();
    auto cancel = rd.read_u8();
    auto waiting = rd.read_u8();
    auto wkind = rd.read_u8();
    auto wms = rd.read_i64();
    if (!id || !line || !fn || !state || !cancel || !waiting || !wkind || !wms)
      return std::unexpected("malformed TaskList entry");
    out.push_back(TaskSnapshot{
        .id = *id,
        .spawn_line = *line,
        .function_name = std::move(*fn),
        .state = *state,
        .cancel_requested = *cancel != 0,
        .is_waiting = *waiting != 0,
        .wait_kind = *wkind,
        .wait_duration_ms = *wms,
        .detail = {},
    });
  }
  return out;
}

std::expected<std::optional<TaskSnapshot>, std::string>
ReplChildProcess::inspect_task(std::uint64_t task_id) {
  if (ctrl_write_fd_ < 0 || ctrl_read_fd_ < 0)
    return std::unexpected("control channel not connected");
  Writer w;
  w.write_u64(task_id);
  if (auto r = send_frame(ctrl_write_fd_, MsgKind::InspectTask, w.bytes()); !r)
    return std::unexpected(r.error());
  auto reply = recv_frame(ctrl_read_fd_);
  if (!reply)
    return std::unexpected(reply.error());
  if (reply->kind != MsgKind::TaskDetail)
    return std::unexpected("unexpected IPC response to InspectTask");
  Reader rd(reply->payload);
  auto found = rd.read_u8();
  if (!found)
    return std::unexpected("malformed TaskDetail");
  if (*found == 0)
    return std::nullopt;
  auto id = rd.read_u64();
  auto line = rd.read_u64();
  auto fn = rd.read_str();
  auto state = rd.read_u32();
  auto cancel = rd.read_u8();
  auto waiting = rd.read_u8();
  auto wkind = rd.read_u8();
  auto wms = rd.read_i64();
  auto detail = rd.read_str();
  if (!id || !line || !fn || !state || !cancel || !waiting || !wkind || !wms || !detail)
    return std::unexpected("malformed TaskDetail payload");
  return TaskSnapshot{
      .id = *id,
      .spawn_line = *line,
      .function_name = std::move(*fn),
      .state = *state,
      .cancel_requested = *cancel != 0,
      .is_waiting = *waiting != 0,
      .wait_kind = *wkind,
      .wait_duration_ms = *wms,
      .detail = std::move(*detail),
  };
}

std::expected<bool, std::string> ReplChildProcess::cancel_task(std::uint64_t task_id) {
  if (ctrl_write_fd_ < 0 || ctrl_read_fd_ < 0)
    return std::unexpected("control channel not connected");
  Writer w;
  w.write_u64(task_id);
  if (auto r = send_frame(ctrl_write_fd_, MsgKind::CancelTask, w.bytes()); !r)
    return std::unexpected(r.error());
  auto reply = recv_frame(ctrl_read_fd_);
  if (!reply)
    return std::unexpected(reply.error());
  if (reply->kind == MsgKind::Ok) {
    Reader rd(reply->payload);
    return rd.read_u8().value_or(0) != 0;
  }
  return std::unexpected("unexpected IPC response to CancelTask");
}

void ReplChildProcess::drain_output(const OutputCallback& on_output) {
  drain_pipes(on_output, nullptr, /*until_eof=*/false);
}

ChildExitInfo ReplChildProcess::kill_and_reap(const OutputCallback& on_output) {
  if (pid_ > 0)
    (void)::kill(pid_, SIGKILL);
  return reap_child(on_output, {});
}

std::expected<RunLineOutcome, std::string>
ReplChildProcess::run_line(std::string_view entry_sym, bool capture_str,
                           const OutputCallback& on_output, std::string_view dylib_name,
                           int interrupt_fd, const NoticeCallback& on_notice, int extra_poll_fd,
                           const ExecPollCallback& on_extra_poll) {
  Writer w;
  w.write_str(entry_sym);
  w.write_str(dylib_name);
  w.write_u8(capture_str ? 1U : 0U);
  std::string stderr_capture;
  if (auto r = send_frame(proto_write_fd_, MsgKind::RunLine, w.bytes()); !r) {
    RunLineOutcome out;
    out.child_died = true;
    out.exit_info = reap_child(on_output, std::move(stderr_capture));
    return out;
  }

  bool cancel_sent = false;
  bool warned_non_yielding = false;
  std::chrono::steady_clock::time_point cancel_sent_at{};

  while (true) {
    struct pollfd pfds[5]{};
    pfds[0].fd = proto_read_fd_;
    pfds[0].events = POLLIN;
    pfds[1].fd = stdout_fd_;
    pfds[1].events = POLLIN;
    pfds[2].fd = stderr_fd_;
    pfds[2].events = POLLIN;
    nfds_t nfds = 3;
    nfds_t int_idx = 0;
    if (interrupt_fd >= 0) {
      int_idx = nfds;
      pfds[nfds].fd = interrupt_fd;
      pfds[nfds].events = POLLIN;
      ++nfds;
    }
    nfds_t extra_idx = 0;
    if (extra_poll_fd >= 0) {
      extra_idx = nfds;
      pfds[nfds].fd = extra_poll_fd;
      pfds[nfds].events = POLLIN;
      ++nfds;
    }

    int timeout_ms = (extra_poll_fd >= 0 && on_extra_poll) ? 16 : -1;
    if (cancel_sent && !warned_non_yielding) {
      const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - cancel_sent_at)
                               .count();
      const int cancel_wait = elapsed >= 200 ? 0 : static_cast<int>(200 - elapsed);
      timeout_ms = timeout_ms < 0 ? cancel_wait : std::min(timeout_ms, cancel_wait);
    }

    const int pr = ::poll(pfds, nfds, timeout_ms);
    if (pr < 0) {
      if (errno == EINTR) {
        if (extra_poll_fd >= 0 && on_extra_poll)
          on_extra_poll(false, false);
        continue;
      }
      return std::unexpected(support::format("poll failed: {}", std::strerror(errno)));
    }

    if ((pfds[1].revents & (POLLIN | POLLHUP)) != 0)
      (void)drain_one_nonblock(stdout_fd_, false, on_output, &stderr_capture);
    if ((pfds[2].revents & (POLLIN | POLLHUP)) != 0)
      (void)drain_one_nonblock(stderr_fd_, true, on_output, &stderr_capture);

    if (extra_poll_fd >= 0 && on_extra_poll) {
      const bool ex_read = (pfds[extra_idx].revents & POLLIN) != 0;
      const bool ex_hup = (pfds[extra_idx].revents & POLLHUP) != 0;
      if (pr == 0 || ex_read || ex_hup)
        on_extra_poll(ex_read, ex_hup);
    }

    if (interrupt_fd >= 0 && (pfds[int_idx].revents & POLLIN) != 0) {
      char buf[64];
      std::size_t sigs = 0;
      while (true) {
        const ssize_t n = ::read(interrupt_fd, buf, sizeof(buf));
        if (n > 0)
          sigs += static_cast<std::size_t>(n);
        else
          break;
      }
      if (sigs > 0) {
        if (!cancel_sent) {
          cancel_sent = true;
          cancel_sent_at = std::chrono::steady_clock::now();
          (void)cancel_running_line();
          if (sigs > 1) {
            if (pid_ > 0)
              (void)::kill(pid_, SIGKILL);
            RunLineOutcome out;
            out.child_died = true;
            out.interrupted_kill = true;
            out.exit_info = reap_child(on_output, std::move(stderr_capture));
            return out;
          }
        } else {
          if (pid_ > 0)
            (void)::kill(pid_, SIGKILL);
          RunLineOutcome out;
          out.child_died = true;
          out.interrupted_kill = true;
          out.exit_info = reap_child(on_output, std::move(stderr_capture));
          return out;
        }
      }
    }

    if (cancel_sent && !warned_non_yielding &&
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                              cancel_sent_at)
                .count() >= 200) {
      warned_non_yielding = true;
      if (on_notice) {
        on_notice(
            "tulia: line is not yielding to cancel; press Ctrl-C again to restart the session\n");
      }
    }

    if ((pfds[0].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      auto reply = recv_frame(proto_read_fd_);
      if (!reply) {
        RunLineOutcome out;
        out.child_died = true;
        out.exit_info = reap_child(on_output, std::move(stderr_capture));
        return out;
      }
      // Drain any output flushed right before the child wrote LineResult.
      drain_pipes(on_output, &stderr_capture, /*until_eof=*/false);

      if (reply->kind == MsgKind::LineResult) {
        Reader rd(reply->payload);
        auto status = rd.read_i64();
        auto text = rd.read_str();
        const bool was_cancelled = rd.read_u8().value_or(0) != 0;
        if (!status || !text)
          return std::unexpected("malformed LineResult frame");
        return RunLineOutcome{
            .child_died = false,
            .cancelled = was_cancelled,
            .interrupted_kill = false,
            .status = *status,
            .display_text = std::move(*text),
            .exit_info = {},
        };
      }
      if (reply->kind == MsgKind::Err) {
        Reader rd(reply->payload);
        return std::unexpected(rd.read_str().value_or("session execution error"));
      }
      return std::unexpected("unexpected IPC response to RunLine");
    }
  }
}

std::expected<RunLineOutcome, std::string>
ReplChildProcess::drop_slot(std::string_view storage_sym, const OutputCallback& on_output) {
  Writer w;
  w.write_str(storage_sym);
  std::string stderr_capture;
  if (auto r = send_frame(proto_write_fd_, MsgKind::DropSlot, w.bytes()); !r) {
    RunLineOutcome out;
    out.child_died = true;
    out.exit_info = reap_child(on_output, std::move(stderr_capture));
    return out;
  }
  while (true) {
    struct pollfd pfds[3]{};
    pfds[0].fd = proto_read_fd_;
    pfds[0].events = POLLIN;
    pfds[1].fd = stdout_fd_;
    pfds[1].events = POLLIN;
    pfds[2].fd = stderr_fd_;
    pfds[2].events = POLLIN;

    const int pr = ::poll(pfds, 3, -1);
    if (pr < 0) {
      if (errno == EINTR)
        continue;
      return std::unexpected(support::format("poll failed: {}", std::strerror(errno)));
    }
    if ((pfds[1].revents & (POLLIN | POLLHUP)) != 0)
      (void)drain_one_nonblock(stdout_fd_, false, on_output, &stderr_capture);
    if ((pfds[2].revents & (POLLIN | POLLHUP)) != 0)
      (void)drain_one_nonblock(stderr_fd_, true, on_output, &stderr_capture);

    if ((pfds[0].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      auto reply = recv_frame(proto_read_fd_);
      if (!reply) {
        RunLineOutcome out;
        out.child_died = true;
        out.exit_info = reap_child(on_output, std::move(stderr_capture));
        return out;
      }
      drain_pipes(on_output, &stderr_capture, /*until_eof=*/false);
      if (reply->kind == MsgKind::Ok)
        return RunLineOutcome{};
      if (reply->kind == MsgKind::Err) {
        Reader rd(reply->payload);
        return std::unexpected(rd.read_str().value_or("drop_slot failed"));
      }
      return std::unexpected("unexpected IPC response to DropSlot");
    }
  }
}

std::string ReplChildProcess::shutdown(const OutputCallback& on_output) {
  std::string summary;
  if (pid_ <= 0) {
    close_fds();
    return summary;
  }
  // Close the control channel first so the child's control thread exits promptly.
  close_fd(ctrl_write_fd_);
  close_fd(ctrl_read_fd_);
  if (proto_write_fd_ >= 0) {
    if (send_frame(proto_write_fd_, MsgKind::Shutdown).has_value()) {
      // Wait for ShutdownAck while draining task/destructor output (up to ExitWait).
      while (true) {
        struct pollfd pfds[3]{};
        pfds[0].fd = proto_read_fd_;
        pfds[0].events = POLLIN;
        pfds[1].fd = stdout_fd_;
        pfds[1].events = POLLIN;
        pfds[2].fd = stderr_fd_;
        pfds[2].events = POLLIN;
        const int pr = ::poll(pfds, 3, 60000);
        if (pr < 0) {
          if (errno == EINTR)
            continue;
          break;
        }
        if (pr == 0)
          break;
        if ((pfds[1].revents & (POLLIN | POLLHUP)) != 0)
          (void)drain_one_nonblock(stdout_fd_, false, on_output, nullptr);
        if ((pfds[2].revents & (POLLIN | POLLHUP)) != 0)
          (void)drain_one_nonblock(stderr_fd_, true, on_output, nullptr);
        if ((pfds[0].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
          if (auto ack = recv_frame(proto_read_fd_); ack && ack->kind == MsgKind::ShutdownAck) {
            Reader rd(ack->payload);
            (void)rd.read_u8();
            summary = rd.read_str().value_or("");
          }
          break;
        }
      }
    }
  }
  drain_pipes(on_output, nullptr, /*until_eof=*/true);
  close_fds();
  int status = 0;
  while (::waitpid(pid_, &status, 0) < 0 && errno == EINTR) {}
  pid_ = 0;
  return summary;
}

namespace {

/// @brief Formats a human-readable function name from a raw runtime symbol name.
std::string format_task_fn(const char* raw) {
  if (raw == nullptr || *raw == '\0')
    return "<anonymous>";
  std::string name = tulia::rt::source_name(raw);
  return name.empty() ? std::string(raw) : name;
}

/// @brief Runs the dedicated REPL control loop handling `@tasks`, `@cancel`, and Ctrl-C.
void run_control_loop(int ctrl_read_fd, int ctrl_write_fd) {
  while (true) {
    auto frame = recv_frame(ctrl_read_fd);
    if (!frame)
      return;
    Reader rd(frame->payload);
    switch (frame->kind) {
    case MsgKind::CancelLine: {
      const int32_t cancelled = tulia_rt_repl_cancel_main_task();
      Writer w;
      w.write_u8(cancelled != 0 ? 1U : 0U);
      (void)send_frame(ctrl_write_fd, MsgKind::Ok, w.bytes());
      break;
    }
    case MsgKind::ListTasks: {
      struct CollectCtx {
        std::vector<TaskSnapshot> items;
      } ctx;

      tulia_rt_repl_list_tasks(
          [](const TuliaReplTaskInfo* info, void* user) {
            auto* c = static_cast<CollectCtx*>(user);
            const std::int64_t wait_ms = (info->is_waiting != 0 && info->wait_since_ns > 0 &&
                                          info->now_ns >= info->wait_since_ns)
                                             ? (info->now_ns - info->wait_since_ns) / 1'000'000
                                             : 0;
            c->items.push_back(TaskSnapshot{
                .id = info->id,
                .spawn_line = info->spawn_line,
                .function_name = format_task_fn(info->entry_function),
                .state = info->state,
                .cancel_requested = info->cancel_requested != 0,
                .is_waiting = info->is_waiting != 0,
                .wait_kind = info->wait_kind,
                .wait_duration_ms = wait_ms,
                .detail = {},
            });
          },
          &ctx);
      Writer w;
      w.write_u64(ctx.items.size());
      for (const TaskSnapshot& item : ctx.items) {
        w.write_u64(item.id);
        w.write_u64(item.spawn_line);
        w.write_str(item.function_name);
        w.write_u32(item.state);
        w.write_u8(item.cancel_requested ? 1U : 0U);
        w.write_u8(item.is_waiting ? 1U : 0U);
        w.write_u8(item.wait_kind);
        w.write_i64(item.wait_duration_ms);
      }
      (void)send_frame(ctrl_write_fd, MsgKind::TaskList, w.bytes());
      break;
    }
    case MsgKind::InspectTask: {
      auto id = rd.read_u64();
      if (!id) {
        send_err(ctrl_write_fd, "malformed InspectTask");
        break;
      }
      TuliaReplTaskInfo info{};
      char detail_buf[4096]{};
      const int32_t found = tulia_rt_repl_inspect_task(*id, &info, detail_buf, sizeof(detail_buf));
      Writer w;
      w.write_u8(found != 0 ? 1U : 0U);
      if (found != 0) {
        const std::int64_t wait_ms =
            (info.is_waiting != 0 && info.wait_since_ns > 0 && info.now_ns >= info.wait_since_ns)
                ? (info.now_ns - info.wait_since_ns) / 1'000'000
                : 0;
        w.write_u64(info.id);
        w.write_u64(info.spawn_line);
        w.write_str(format_task_fn(info.entry_function));
        w.write_u32(info.state);
        w.write_u8(info.cancel_requested ? 1U : 0U);
        w.write_u8(info.is_waiting ? 1U : 0U);
        w.write_u8(info.wait_kind);
        w.write_i64(wait_ms);
        w.write_str(detail_buf);
      }
      (void)send_frame(ctrl_write_fd, MsgKind::TaskDetail, w.bytes());
      break;
    }
    case MsgKind::CancelTask: {
      auto id = rd.read_u64();
      if (!id) {
        send_err(ctrl_write_fd, "malformed CancelTask");
        break;
      }
      const int32_t ok = tulia_rt_repl_cancel_task(*id);
      Writer w;
      w.write_u8(ok != 0 ? 1U : 0U);
      (void)send_frame(ctrl_write_fd, MsgKind::Ok, w.bytes());
      break;
    }
    default:
      send_err(ctrl_write_fd, "unknown control IPC message kind");
      break;
    }
  }
}

} // namespace

int run_repl_session_child(int read_fd, int write_fd, int ctrl_read_fd, int ctrl_write_fd) {
  ignore_sigpipe_once();
  // Parent handles SIGINT and sends CancelLine (first Ctrl-C) or SIGKILL (second Ctrl-C).
  (void)::signal(SIGINT, SIG_IGN);

  const bool has_ctrl = ctrl_read_fd >= 0 && ctrl_write_fd >= 0;
  tulia_rt_repl_init_session(has_ctrl ? 1U : 0U);
  std::thread ctrl_thread;
  if (has_ctrl)
    ctrl_thread = std::thread(run_control_loop, ctrl_read_fd, ctrl_write_fd);

  auto stop_ctrl = [&] {
    if (ctrl_thread.joinable())
      ctrl_thread.join();
    if (ctrl_read_fd >= 0)
      ::close(ctrl_read_fd);
    if (ctrl_write_fd >= 0)
      ::close(ctrl_write_fd);
  };

  auto jit = codegen::JitEngine::create(nullptr, /*traces=*/true);
  if (!jit) {
    send_err(write_fd, jit.error());
    if (ctrl_thread.joinable())
      ctrl_thread.detach();
    return 1;
  }

  std::vector<SessionSlot> slots;
  while (true) {
    auto frame = recv_frame(read_fd);
    if (!frame) {
      char summary[4096]{};
      const int32_t all_stopped = tulia_rt_repl_shutdown_tasks(summary, sizeof(summary));
      if (all_stopped != 0) {
        destroy_slots_reverse(slots);
        (void)tulia_rt_tasks_finish();
        stop_ctrl();
        return 0;
      }
      if (ctrl_thread.joinable())
        ctrl_thread.detach();
      tulia_rt_process_exit(0);
    }

    Reader rd(frame->payload);
    switch (frame->kind) {
    case MsgKind::SetLine: {
      auto line = rd.read_u64();
      if (!line) {
        send_err(write_fd, "malformed SetLine");
        continue;
      }
      tulia_rt_repl_set_line(*line);
      (void)send_frame(write_fd, MsgKind::Ok);
      break;
    }
    case MsgKind::AllocSlot: {
      auto storage_sym = rd.read_str();
      auto alive_sym = rd.read_str();
      auto size = rd.read_u64();
      auto align = rd.read_u64();
      if (!storage_sym || !alive_sym || !size || !align) {
        send_err(write_fd, "malformed AllocSlot");
        continue;
      }
      const std::size_t alloc_align = std::max<std::size_t>(*align, alignof(std::max_align_t));
      const std::size_t alloc_size = std::max<std::size_t>(*size, 1);
      void* storage = ::operator new(alloc_size, std::align_val_t{alloc_align});
      std::memset(storage, 0, alloc_size);
      auto* alive = new std::uint8_t(0);

      if (auto r = (*jit)->define_absolute_symbol(*storage_sym, storage); !r) {
        ::operator delete(storage, std::align_val_t{alloc_align});
        delete alive;
        send_err(write_fd, r.error());
        continue;
      }
      if (auto r = (*jit)->define_absolute_symbol(*alive_sym, alive); !r) {
        ::operator delete(storage, std::align_val_t{alloc_align});
        delete alive;
        send_err(write_fd, r.error());
        continue;
      }
      slots.push_back(SessionSlot{
          .storage_sym = std::move(*storage_sym),
          .storage = storage,
          .align = alloc_align,
          .alive = alive,
          .dtor = nullptr,
      });
      (void)send_frame(write_fd, MsgKind::Ok);
      break;
    }
    case MsgKind::LoadObject: {
      auto name = rd.read_str();
      auto dylib = rd.read_str();
      auto obj = rd.read_bytes();
      if (!name || !dylib || !obj) {
        send_err(write_fd, "malformed LoadObject");
        continue;
      }
      if (auto r = (*jit)->add_object_buffer(*obj, *name, *dylib); !r) {
        send_err(write_fd, r.error());
        continue;
      }
      (void)send_frame(write_fd, MsgKind::Ok);
      break;
    }
    case MsgKind::BeginLayer: {
      if (auto r = (*jit)->begin_layer(); !r) {
        send_err(write_fd, r.error());
        continue;
      }
      (void)send_frame(write_fd, MsgKind::Ok);
      break;
    }
    case MsgKind::BindSlotDtor: {
      auto storage_sym = rd.read_str();
      auto dtor_sym = rd.read_str();
      auto dylib = rd.read_str();
      if (!storage_sym || !dtor_sym || !dylib) {
        send_err(write_fd, "malformed BindSlotDtor");
        continue;
      }
      auto addr = (*jit)->lookup_address(*dtor_sym, *dylib);
      if (!addr) {
        send_err(write_fd, addr.error());
        continue;
      }
      using DtorFn = void (*)(void*);
      // NOLINTNEXTLINE(performance-no-int-to-ptr): LLVM ORC returns addresses as integers
      auto dtor_fn = reinterpret_cast<DtorFn>(*addr);
      for (SessionSlot& s : slots) {
        if (s.storage_sym == *storage_sym) {
          s.dtor = dtor_fn;
          break;
        }
      }
      (void)send_frame(write_fd, MsgKind::Ok);
      break;
    }
    case MsgKind::RunLine: {
      auto entry_sym = rd.read_str();
      auto dylib = rd.read_str();
      auto capture_str = rd.read_u8();
      if (!entry_sym || !dylib || !capture_str) {
        send_err(write_fd, "malformed RunLine");
        continue;
      }
      Writer reply;
      if (*capture_str != 0) {
        auto text = (*jit)->run_str(*entry_sym, *dylib);
        (void)tulia_rt_stdout_flush();
        std::fflush(stdout);
        std::fflush(stderr);
        if (!text) {
          send_err(write_fd, text.error());
          continue;
        }
        const bool was_cancelled = tulia_rt_repl_last_line_was_cancelled() != 0;
        reply.write_i64(was_cancelled ? 130 : 0);
        reply.write_str(was_cancelled ? "" : *text);
        reply.write_u8(was_cancelled ? 1U : 0U);
      } else {
        auto status = (*jit)->run_i64(*entry_sym, *dylib);
        (void)tulia_rt_stdout_flush();
        std::fflush(stdout);
        std::fflush(stderr);
        if (!status) {
          send_err(write_fd, status.error());
          continue;
        }
        const bool was_cancelled = tulia_rt_repl_last_line_was_cancelled() != 0;
        reply.write_i64(*status);
        reply.write_str("");
        reply.write_u8(was_cancelled ? 1U : 0U);
      }
      (void)send_frame(write_fd, MsgKind::LineResult, reply.bytes());
      break;
    }
    case MsgKind::DropSlot: {
      auto storage_sym = rd.read_str();
      if (!storage_sym) {
        send_err(write_fd, "malformed DropSlot");
        continue;
      }
      for (SessionSlot& s : slots) {
        if (s.storage_sym == *storage_sym) {
          if (s.alive != nullptr && *s.alive != 0) {
            *s.alive = 0;
            if (s.dtor != nullptr)
              s.dtor(s.storage);
          }
          break;
        }
      }
      (void)tulia_rt_stdout_flush();
      std::fflush(stdout);
      std::fflush(stderr);
      (void)send_frame(write_fd, MsgKind::Ok);
      break;
    }
    case MsgKind::Shutdown: {
      char summary[4096]{};
      const int32_t all_stopped = tulia_rt_repl_shutdown_tasks(summary, sizeof(summary));
      if (all_stopped != 0)
        destroy_slots_reverse(slots);
      (void)tulia_rt_stdout_flush();
      std::fflush(stdout);
      std::fflush(stderr);
      Writer ack;
      ack.write_u8(all_stopped != 0 ? 1U : 0U);
      ack.write_str(summary);
      (void)send_frame(write_fd, MsgKind::ShutdownAck, ack.bytes());
      if (all_stopped != 0) {
        (void)tulia_rt_tasks_finish();
        stop_ctrl();
        return 0;
      }
      if (ctrl_thread.joinable())
        ctrl_thread.detach();
      tulia_rt_process_exit(0);
    }
    default:
      send_err(write_fd, "unknown IPC message kind");
      break;
    }
  }
}

} // namespace tulia::driver::repl
