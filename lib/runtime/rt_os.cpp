/// @file
/// @brief Files, the environment, clocks and random bytes: thin layers over system calls.

#include "tulia/runtime/rt_os.h"

#include "coro/descriptor.hpp"
#include "coro/sync_layer.hpp"
#include "coro/system_io.hpp"
#include "coro/worker.hpp"
#include "fault_inject.hpp"

#include "tulia/runtime/rt_string.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace {

/// @brief Copies a length-delimited string so that it can be passed as a C string.
/// @param p String bytes, not NUL-terminated.
/// @param len Byte length of @p p.
/// @return Owned copy, empty when there is nothing to copy.
std::string to_cstr(const char* p, int64_t len) {
  if (p == nullptr || len <= 0)
    return {};
  return std::string(p, static_cast<size_t>(len));
}

/// @brief Reports whether @p path holds a NUL byte, which would silently cut it short and make the
///        system call act on a different file.
/// @param path Path to check.
/// @return True when the path must be rejected with `EINVAL`.
bool has_nul(const std::string& path) noexcept {
  return path.contains('\0');
}

/// @brief Repeats a system call for as long as a signal interrupts it.
/// @param call Callable returning a negative value and setting `errno` on failure.
/// @return Non-negative result of @p call, or `-errno`.
template <typename Call> int64_t retry_eintr(Call call) noexcept {
  for (;;) {
    const auto rc = call();
    if (rc >= 0)
      return static_cast<int64_t>(rc);
    if (errno != EINTR)
      return -errno;
  }
}

/// @brief Like retry_eintr(), but waits where the call would have if another program had not told
///        the open file, such as a terminal, not to block.
/// @param fd Descriptor that @p call uses.
/// @param side Whether it reads or writes.
/// @param call As for retry_eintr().
/// @return Non-negative result of @p call, or `-errno`.
template <typename Call>
int64_t retry_until_ready(int fd, tulia::rt::Side side, Call call) noexcept {
  for (;;) {
    const int64_t result = retry_eintr(call);
    if (result != -EAGAIN) // on Linux and macOS, also EWOULDBLOCK
      return result;
    tulia::rt::wait_until_ready(fd, side);
  }
}

/// @brief Unpacks a `stat` result into the ABI's optional outputs.
/// @param st Filled `stat` structure.
/// @param out_size Optional output for the size in bytes.
/// @param out_mode Optional output for the permission bits.
/// @param out_kind Optional output: `1` directory, `2` regular file, `0` other.
/// @param out_mtime_ns Optional output for the modification time.
void fill_stat(const struct stat& st, int64_t* out_size, uint32_t* out_mode, int32_t* out_kind,
               int64_t* out_mtime_ns) noexcept {
  if (out_size != nullptr)
    *out_size = static_cast<int64_t>(st.st_size);
  if (out_mode != nullptr)
    *out_mode = static_cast<uint32_t>(st.st_mode & 07777U);
  if (out_kind != nullptr)
    *out_kind = S_ISDIR(st.st_mode) ? 1 : (S_ISREG(st.st_mode) ? 2 : (S_ISLNK(st.st_mode) ? 3 : 0));
  if (out_mtime_ns != nullptr)
    *out_mtime_ns = static_cast<int64_t>(st.st_mtim.tv_sec) * 1'000'000'000 +
                    static_cast<int64_t>(st.st_mtim.tv_nsec);
}

/// @brief Converts a POSIX return code to the ABI convention.
/// @param rc Return code of the call that just ran.
/// @return @p rc, or `-errno` when it is negative.
int32_t ret_errno(ssize_t rc) noexcept {
  if (rc < 0)
    return -errno;
  return static_cast<int32_t>(rc);
}

} // namespace

// Documented in rt_os.h.
/// @cond
extern "C" {

int32_t tulia_rt_os_open(const char* path, int64_t path_len, int32_t flags, uint32_t mode) {
  const std::string p = to_cstr(path, path_len);
  if (has_nul(p))
    return -EINVAL;
  const bool rd = (flags & 1) != 0;
  const bool wr = (flags & 2) != 0;
  int oflags = O_CLOEXEC;
  if (rd && wr)
    oflags |= O_RDWR;
  else if (wr)
    oflags |= O_WRONLY;
  else
    oflags |= O_RDONLY;
  if ((flags & 4) != 0)
    oflags |= O_CREAT;
  if ((flags & 8) != 0)
    oflags |= O_TRUNC;
  if ((flags & 16) != 0)
    oflags |= O_APPEND;
  if ((flags & 32) != 0)
    oflags |= O_EXCL;

  if (tulia::rt::fault::should_fail(tulia::rt::fault::Kind::Fd))
    return -EMFILE;
  const tulia::rt::BlockingScope makes_up_for_this_worker;
  return static_cast<int32_t>(
      retry_eintr([&] { return ::open(p.c_str(), oflags, static_cast<mode_t>(mode)); }));
}

int32_t tulia_rt_os_close(int32_t fd) {
  return ::close(fd) < 0 ? -errno : 0;
}

int32_t tulia_rt_os_error_kind(int32_t error) {
  switch (error) {
  case ENOENT:
    return 1;
  case EACCES:
  case EPERM:
    return 2;
  case EEXIST:
    return 3;
  case EAGAIN:
#if EWOULDBLOCK != EAGAIN
  case EWOULDBLOCK:
#endif
    return 4;
  case EPIPE:
    return 5;
  case EINVAL:
    return 6;
  case ECONNREFUSED:
    return 7;
  case ECONNRESET:
  case ECONNABORTED:
    return 8;
  case ENOTCONN:
    return 9;
  case EADDRINUSE:
    return 10;
  case EADDRNOTAVAIL:
    return 11;
  case ENETUNREACH:
  case EHOSTUNREACH:
    return 12;
  case ETIMEDOUT:
    return 13;
  case EMFILE:
  case ENFILE:
    return 14;
  default:
    return 0;
  }
}

int32_t tulia_rt_os_raise_open_file_limit(uint64_t to, uint64_t* out_limit) {
  struct rlimit rl{};
  if (::getrlimit(RLIMIT_NOFILE, &rl) < 0)
    return -errno;
  const rlim_t cur = rl.rlim_cur;
  const rlim_t max = rl.rlim_max;
  rlim_t target = cur;
  if (to == 0) {
    if (max != RLIM_INFINITY)
      target = max;
  } else {
    if (max != RLIM_INFINITY && to > static_cast<uint64_t>(max))
      return -EPERM;
    if (to > static_cast<uint64_t>(cur))
      target = static_cast<rlim_t>(to);
  }
  if (target > cur) {
    rl.rlim_cur = target;
    if (::setrlimit(RLIMIT_NOFILE, &rl) < 0)
      return -errno;
  }
  if (out_limit != nullptr)
    *out_limit = static_cast<uint64_t>(rl.rlim_cur);
  return 0;
}

int64_t tulia_rt_os_read(int32_t fd, uint8_t* buf, int64_t len) {
  if (len <= 0)
    return 0;
  const tulia::rt::BlockingScope makes_up_for_this_worker;
  return retry_until_ready(fd, tulia::rt::Side::Read,
                           [&] { return ::read(fd, buf, static_cast<size_t>(len)); });
}

int64_t tulia_rt_os_write(int32_t fd, const uint8_t* buf, int64_t len) {
  if (len <= 0)
    return 0;
  // What was printed before comes first.
  if (fd == STDOUT_FILENO || fd == STDERR_FILENO) {
    if (const int32_t error = tulia_rt_stdout_flush(); error != 0)
      return error;
  }
  const tulia::rt::fault::WriteAction action =
      tulia::rt::fault::check_write(static_cast<size_t>(len));
  if (action == tulia::rt::fault::WriteAction::Fail)
    return -ENOSPC;
  const size_t count = action == tulia::rt::fault::WriteAction::Partial
                           ? static_cast<size_t>(len) / 2U
                           : static_cast<size_t>(len);
  const tulia::rt::BlockingScope makes_up_for_this_worker;
  return retry_until_ready(fd, tulia::rt::Side::Write, [&] { return ::write(fd, buf, count); });
}

int64_t tulia_rt_os_pread(int32_t fd, uint8_t* buf, int64_t len, int64_t offset) {
  if (len <= 0)
    return 0;
  const tulia::rt::BlockingScope makes_up_for_this_worker;
  return retry_eintr(
      [&] { return ::pread(fd, buf, static_cast<size_t>(len), static_cast<off_t>(offset)); });
}

int64_t tulia_rt_os_pwrite(int32_t fd, const uint8_t* buf, int64_t len, int64_t offset) {
  if (len <= 0)
    return 0;
  const tulia::rt::fault::WriteAction action =
      tulia::rt::fault::check_write(static_cast<size_t>(len));
  if (action == tulia::rt::fault::WriteAction::Fail)
    return -ENOSPC;
  const size_t count = action == tulia::rt::fault::WriteAction::Partial
                           ? static_cast<size_t>(len) / 2U
                           : static_cast<size_t>(len);
  const tulia::rt::BlockingScope makes_up_for_this_worker;
  return retry_eintr([&] { return ::pwrite(fd, buf, count, static_cast<off_t>(offset)); });
}

int64_t tulia_rt_os_lseek(int32_t fd, int64_t offset, int32_t whence) {
  int w = SEEK_SET;
  if (whence == 1)
    w = SEEK_CUR;
  else if (whence == 2)
    w = SEEK_END;
  const off_t pos = ::lseek(fd, static_cast<off_t>(offset), w);
  return pos < 0 ? -errno : static_cast<int64_t>(pos);
}

int32_t tulia_rt_os_ftruncate(int32_t fd, int64_t length) {
  if (tulia::rt::fault::should_fail(tulia::rt::fault::Kind::Write))
    return -ENOSPC;
  return ::ftruncate(fd, static_cast<off_t>(length)) < 0 ? -errno : 0;
}

int32_t tulia_rt_os_fsync(int32_t fd) {
  return static_cast<int32_t>(retry_eintr([&] { return ::fsync(fd); }));
}

int32_t tulia_rt_os_rename(const char* old_p, int64_t old_len, const char* new_p, int64_t new_len) {
  const std::string op = to_cstr(old_p, old_len);
  const std::string np = to_cstr(new_p, new_len);
  if (has_nul(op) || has_nul(np))
    return -EINVAL;
  return ret_errno(::rename(op.c_str(), np.c_str()));
}

int32_t tulia_rt_os_unlink(const char* path, int64_t path_len) {
  const std::string p = to_cstr(path, path_len);
  if (has_nul(p))
    return -EINVAL;
  return ret_errno(::unlink(p.c_str()));
}

int32_t tulia_rt_os_mkdir(const char* path, int64_t path_len, uint32_t mode) {
  const std::string p = to_cstr(path, path_len);
  if (has_nul(p))
    return -EINVAL;
  return ret_errno(::mkdir(p.c_str(), static_cast<mode_t>(mode)));
}

int32_t tulia_rt_os_rmdir(const char* path, int64_t path_len) {
  const std::string p = to_cstr(path, path_len);
  if (has_nul(p))
    return -EINVAL;
  return ret_errno(::rmdir(p.c_str()));
}

int32_t tulia_rt_os_chmod(const char* path, int64_t path_len, uint32_t mode) {
  const std::string p = to_cstr(path, path_len);
  if (has_nul(p))
    return -EINVAL;
  return ret_errno(::chmod(p.c_str(), static_cast<mode_t>(mode)));
}

int32_t tulia_rt_os_fchmod(int32_t fd, uint32_t mode) {
  return ret_errno(::fchmod(fd, static_cast<mode_t>(mode)));
}

int32_t tulia_rt_os_stat(const char* path, int64_t path_len, int64_t* out_size, uint32_t* out_mode,
                         int32_t* out_kind, int64_t* out_mtime_ns) {
  const std::string p = to_cstr(path, path_len);
  if (has_nul(p))
    return -EINVAL;
  struct stat st{};
  if (::stat(p.c_str(), &st) < 0)
    return -errno;
  fill_stat(st, out_size, out_mode, out_kind, out_mtime_ns);
  return 0;
}

int32_t tulia_rt_os_fstat(int32_t fd, int64_t* out_size, uint32_t* out_mode, int32_t* out_kind,
                          int64_t* out_mtime_ns) {
  struct stat st{};
  if (::fstat(fd, &st) < 0)
    return -errno;
  fill_stat(st, out_size, out_mode, out_kind, out_mtime_ns);
  return 0;
}

int32_t tulia_rt_os_lstat(const char* path, int64_t path_len, int64_t* out_size, uint32_t* out_mode,
                          int32_t* out_kind, int64_t* out_mtime_ns) {
  const std::string p = to_cstr(path, path_len);
  if (has_nul(p))
    return -EINVAL;
  struct stat st{};
  if (::lstat(p.c_str(), &st) < 0)
    return -errno;
  fill_stat(st, out_size, out_mode, out_kind, out_mtime_ns);
  return 0;
}

int32_t tulia_rt_os_symlink(const char* target, int64_t target_len, const char* link_path,
                            int64_t link_len) {
  const std::string t = to_cstr(target, target_len);
  const std::string l = to_cstr(link_path, link_len);
  if (has_nul(t) || has_nul(l))
    return -EINVAL;
  return ret_errno(::symlink(t.c_str(), l.c_str()));
}

int64_t tulia_rt_os_readlink(const char* path, int64_t path_len, uint8_t* buf, int64_t cap) {
  if (buf == nullptr || cap <= 0)
    return -EINVAL;
  const std::string p = to_cstr(path, path_len);
  if (has_nul(p))
    return -EINVAL;
  const ssize_t n = ::readlink(p.c_str(), reinterpret_cast<char*>(buf), static_cast<size_t>(cap));
  if (n < 0)
    return -errno;
  if (n >= cap)
    return -ERANGE;
  return static_cast<int64_t>(n);
}

int32_t tulia_rt_os_opendir(const char* path, int64_t path_len, void** out_handle) {
  if (out_handle == nullptr)
    return -EINVAL;
  const std::string p = to_cstr(path, path_len);
  if (has_nul(p))
    return -EINVAL;
  DIR* dir = ::opendir(p.c_str());
  if (dir == nullptr)
    return -errno;
  *out_handle = dir;
  return 0;
}

int64_t tulia_rt_os_readdir(void* handle, uint8_t* buf, int64_t cap, int32_t* out_kind) {
  if (handle == nullptr || buf == nullptr || cap <= 0)
    return -EINVAL;
  auto* dir = static_cast<DIR*>(handle);
  for (;;) {
    errno = 0;
    struct dirent* ent = ::readdir(dir);
    if (ent == nullptr)
      return errno != 0 ? -errno : 0;
    const char* name = ent->d_name;
    if (std::strcmp(name, ".") == 0 || std::strcmp(name, "..") == 0)
      continue;
    const size_t nlen = std::strlen(name);
    if (std::cmp_greater(nlen, cap))
      return -ERANGE;
    std::copy_n(reinterpret_cast<const uint8_t*>(name), nlen, buf);
    if (out_kind != nullptr) {
      int32_t kind = 0;
      if (ent->d_type == DT_DIR)
        kind = 1;
      else if (ent->d_type == DT_REG)
        kind = 2;
      else if (ent->d_type == DT_LNK)
        kind = 3;
      *out_kind = kind;
    }
    return static_cast<int64_t>(nlen);
  }
}

int32_t tulia_rt_os_closedir(void* handle) {
  if (handle == nullptr)
    return 0;
  return ret_errno(::closedir(static_cast<DIR*>(handle)));
}

int64_t tulia_rt_os_getenv_buf(const char* name, int64_t name_len, uint8_t* buf, int64_t cap) {
  const std::string key = to_cstr(name, name_len);
  if (has_nul(key))
    return -1; // no variable has such a name, and the part in front of the zero may be one
  const char* val = std::getenv(key.c_str());
  if (val == nullptr)
    return -1;
  const size_t vlen = std::strlen(val);
  if (buf != nullptr && cap > 0) {
    const size_t n = std::min(vlen, static_cast<size_t>(cap));
    std::memcpy(buf, val, n);
  }
  return static_cast<int64_t>(vlen);
}

int64_t tulia_rt_os_getcwd(uint8_t* buf, int64_t cap) {
  if (buf == nullptr || cap <= 0)
    return -EINVAL;
  if (::getcwd(reinterpret_cast<char*>(buf), static_cast<size_t>(cap)) == nullptr) {
    return -errno;
  }
  return static_cast<int64_t>(std::strlen(reinterpret_cast<const char*>(buf)));
}

int32_t tulia_rt_os_map(int32_t fd, int64_t len, void** out) {
  if (len <= 0)
    return -EINVAL;
  if (tulia::rt::fault::should_fail(tulia::rt::fault::Kind::Memory))
    return -ENOMEM;
  void* at = ::mmap(nullptr, static_cast<size_t>(len), PROT_READ, MAP_PRIVATE, fd, 0);
  if (at == MAP_FAILED)
    return -errno;
  *out = at;
  return 0;
}

int32_t tulia_rt_os_unmap(void* at, int64_t len) {
  return ::munmap(at, static_cast<size_t>(len)) == 0 ? 0 : -errno;
}

int64_t tulia_rt_os_getrandom(uint8_t* buf, int64_t len) {
  if (len <= 0)
    return 0;
  int64_t off = 0;
  while (off < len) {
    const ssize_t n = ::getrandom(buf + off, static_cast<size_t>(len - off), 0);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      return -errno;
    }
    off += n;
  }
  return off;
}

int64_t tulia_rt_os_clock_ns(void) {
  return tulia::rt::sync::now_ns();
}

int64_t tulia_rt_os_wall_ns(void) {
  struct timespec ts{};
  ::clock_gettime(CLOCK_REALTIME, &ts);
  return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + static_cast<int64_t>(ts.tv_nsec);
}

void tulia_rt_os_cpu_time(int64_t* out_user, int64_t* out_system) {
  struct rusage usage{};
  ::getrusage(RUSAGE_SELF, &usage);
  const auto ns = [](const struct timeval& tv) {
    return static_cast<int64_t>(tv.tv_sec) * 1000000000LL +
           static_cast<int64_t>(tv.tv_usec) * 1000LL;
  };
  *out_user = ns(usage.ru_utime);
  *out_system = ns(usage.ru_stime);
}

} // extern "C"
/// @endcond
