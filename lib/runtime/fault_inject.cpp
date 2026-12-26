/// @file
/// @brief Deterministic fault-injection state and global `operator new` overrides for test
/// runtimes.

#include "fault_inject.hpp"

#if defined(SLANG_RT_FAULT_INJECT)

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <new>
#include <unistd.h>

namespace slang::rt::fault {

namespace {

/// Number of fault categories in Kind.
constexpr std::size_t kKindCount = 5;

/// @brief Converts a Kind enum to its dense array index.
/// @param kind Fault category.
/// @return Index in `[0, kKindCount)`.
constexpr std::size_t kind_index(Kind kind) noexcept {
  return static_cast<std::size_t>(kind);
}

/// @brief Parses an environment variable name into its Kind value.
/// @param name Value of `SLANG_FAULT_KIND`, or null.
/// @return Index in `[0, kKindCount)`, or `kKindCount` when unset/unrecognized.
std::size_t parse_kind(const char* name) noexcept {
  if (name == nullptr)
    return kKindCount;
  if (std::strcmp(name, "memory") == 0)
    return kind_index(Kind::Memory);
  if (std::strcmp(name, "thread") == 0)
    return kind_index(Kind::Thread);
  if (std::strcmp(name, "fd") == 0)
    return kind_index(Kind::Fd);
  if (std::strcmp(name, "process") == 0)
    return kind_index(Kind::Process);
  if (std::strcmp(name, "write") == 0)
    return kind_index(Kind::Write);
  return kKindCount;
}

/// @brief Parses an unsigned 64-bit decimal string without locale or heap allocation.
/// @param text Decimal string, or null.
/// @return Parsed value, or `0` when null or invalid.
std::uint64_t parse_u64(const char* text) noexcept {
  if (text == nullptr || *text == '\0')
    return 0;
  std::uint64_t out = 0;
  for (const char* p = text; *p != '\0'; ++p) {
    if (*p < '0' || *p > '9')
      return 0;
    out = out * 10U + static_cast<std::uint64_t>(*p - '0');
  }
  return out;
}

/// @brief Process-wide fault-injection configuration read once from the environment.
struct Config {
  std::size_t target_kind = kKindCount; ///< Active kind index, or `kKindCount` if none.
  std::uint64_t fail_at = 0;            ///< 1-based request index to fail (`0` = count only).
  bool persist = false;                 ///< True to keep failing from `fail_at` onward.
  bool partial_write = false;           ///< True to turn `fail_at` write into a short write + fail.
  const char* count_file = nullptr;     ///< Optional file path to write total count at exit.
};

/// Initialization state: 0 = uninitialized, 1 = initializing, 2 = ready.
std::atomic<int> g_init_state{0};
Config g_config{};
std::atomic<std::uint64_t> g_counts[kKindCount]{};
/// Set after a partial write so the immediately following write fails with `ENOSPC`.
std::atomic<bool> g_fail_next_write{false};
/// Per-thread suppression depth to prevent recursive injection during bookkeeping or panic output.
thread_local int t_suppress_depth = 0;

/// @brief Writes the total observed request count for `target_kind` to `SLANG_FAULT_COUNT_FILE`.
void write_count_on_exit() noexcept {
  if (g_config.count_file == nullptr || g_config.target_kind >= kKindCount)
    return;
  const ScopedSuppress guard;
  const int fd = ::open(g_config.count_file, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0)
    return;
  char buf[32];
  const std::uint64_t total = g_counts[g_config.target_kind].load(std::memory_order_relaxed);
  const int len = std::snprintf(buf, sizeof buf, "%llu\n", static_cast<unsigned long long>(total));
  if (len > 0)
    (void)!::write(fd, buf, static_cast<std::size_t>(len));
  (void)::close(fd);
}

/// @brief Lazily reads `SLANG_FAULT_*` environment variables once using lock-free spin init.
/// @return Reference to the initialized process-wide Config.
const Config& config() noexcept {
  int state = g_init_state.load(std::memory_order_acquire);
  if (state == 2)
    return g_config;
  int expected = 0;
  if (g_init_state.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
    ++t_suppress_depth;
    g_config.target_kind = parse_kind(std::getenv("SLANG_FAULT_KIND"));
    g_config.fail_at = parse_u64(std::getenv("SLANG_FAULT_AT"));
    const char* const mode = std::getenv("SLANG_FAULT_MODE");
    g_config.persist = mode != nullptr && std::strcmp(mode, "persist") == 0;
    const char* const partial = std::getenv("SLANG_FAULT_PARTIAL");
    g_config.partial_write = partial != nullptr && std::strcmp(partial, "1") == 0;
    g_config.count_file = std::getenv("SLANG_FAULT_COUNT_FILE");
    if (g_config.count_file != nullptr && g_config.count_file[0] != '\0')
      (void)std::atexit(write_count_on_exit);
    --t_suppress_depth;
    g_init_state.store(2, std::memory_order_release);
    return g_config;
  }
  while (g_init_state.load(std::memory_order_acquire) != 2) {}
  return g_config;
}

/// @brief Invokes the C++ new-handler loop when an allocation fails under `-fno-exceptions`.
/// @param alloc Allocation callback returning a non-null pointer or null on failure.
/// @return Non-null pointer; terminates via `new_handler` or `std::abort()` on exhaustion.
template <typename Alloc> void* alloc_or_handle(Alloc alloc) noexcept {
  for (;;) {
    if (void* const p = alloc(); p != nullptr)
      return p;
    const std::new_handler handler = std::get_new_handler();
    if (handler == nullptr)
      std::abort();
    handler();
  }
}

/// @brief Allocates @p size bytes with optional fault injection, returning null on failure.
/// @param size Requested byte count.
/// @return Allocated block, or null.
void* raw_new_nothrow(std::size_t size) noexcept {
  if (should_fail(Kind::Memory))
    return nullptr;
  return std::malloc(size == 0 ? 1U : size);
}

/// @brief Allocates over-aligned @p size bytes with optional fault injection.
/// @param size Requested byte count.
/// @param align Required power-of-two alignment.
/// @return Allocated block, or null.
void* raw_new_aligned_nothrow(std::size_t size, std::size_t align) noexcept {
  if (should_fail(Kind::Memory))
    return nullptr;
  const std::size_t step = align < alignof(void*) ? alignof(void*) : align;
  const std::size_t rounded = ((size == 0 ? 1U : size) + step - 1U) & ~(step - 1U);
  return std::aligned_alloc(step, rounded);
}

} // namespace

ScopedSuppress::ScopedSuppress() noexcept {
  ++t_suppress_depth;
}

ScopedSuppress::~ScopedSuppress() noexcept {
  --t_suppress_depth;
}

bool should_fail(Kind kind) noexcept {
  if (t_suppress_depth > 0)
    return false;
  // During initialization of `config()`, `t_suppress_depth` is > 0 on the initializing thread;
  // skip calls from other threads before `g_init_state == 2` only if initializing would recurse.
  const Config& cfg = config();
  const std::size_t idx = kind_index(kind);
  if (cfg.target_kind != idx)
    return false;
  const std::uint64_t seq = g_counts[idx].fetch_add(1, std::memory_order_relaxed) + 1U;
  if (cfg.fail_at == 0)
    return false;
  return cfg.persist ? (seq >= cfg.fail_at) : (seq == cfg.fail_at);
}

WriteAction check_write(std::size_t bytes) noexcept {
  if (t_suppress_depth > 0)
    return WriteAction::Allow;
  const Config& cfg = config();
  const std::size_t idx = kind_index(Kind::Write);
  if (cfg.target_kind != idx)
    return WriteAction::Allow;
  if (g_fail_next_write.exchange(false, std::memory_order_acq_rel))
    return WriteAction::Fail;
  const std::uint64_t seq = g_counts[idx].fetch_add(1, std::memory_order_relaxed) + 1U;
  if (cfg.fail_at == 0)
    return WriteAction::Allow;
  const bool hit = cfg.persist ? (seq >= cfg.fail_at) : (seq == cfg.fail_at);
  if (!hit)
    return WriteAction::Allow;
  if (cfg.partial_write && bytes > 1 && seq == cfg.fail_at) {
    g_fail_next_write.store(true, std::memory_order_release);
    return WriteAction::Partial;
  }
  return WriteAction::Fail;
}

} // namespace slang::rt::fault

// Global C++ allocation overrides so STL containers and `new` expressions inside `lib/runtime/`
// and `lib/bigint/` participate in deterministic `Kind::Memory` fault injection without any
// alloc-dealloc-mismatch under ASan.
void* operator new(std::size_t size) {
  return slang::rt::fault::alloc_or_handle(
      [size] { return slang::rt::fault::raw_new_nothrow(size); });
}

void* operator new[](std::size_t size) {
  return slang::rt::fault::alloc_or_handle(
      [size] { return slang::rt::fault::raw_new_nothrow(size); });
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
  return slang::rt::fault::raw_new_nothrow(size);
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
  return slang::rt::fault::raw_new_nothrow(size);
}

void* operator new(std::size_t size, std::align_val_t align) {
  return slang::rt::fault::alloc_or_handle([size, align] {
    return slang::rt::fault::raw_new_aligned_nothrow(size, static_cast<std::size_t>(align));
  });
}

void* operator new[](std::size_t size, std::align_val_t align) {
  return slang::rt::fault::alloc_or_handle([size, align] {
    return slang::rt::fault::raw_new_aligned_nothrow(size, static_cast<std::size_t>(align));
  });
}

void* operator new(std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
  return slang::rt::fault::raw_new_aligned_nothrow(size, static_cast<std::size_t>(align));
}

void* operator new[](std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
  return slang::rt::fault::raw_new_aligned_nothrow(size, static_cast<std::size_t>(align));
}

void operator delete(void* ptr) noexcept {
  std::free(ptr);
}

void operator delete[](void* ptr) noexcept {
  std::free(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept {
  std::free(ptr);
}

void operator delete[](void* ptr, std::size_t) noexcept {
  std::free(ptr);
}

void operator delete(void* ptr, const std::nothrow_t&) noexcept {
  std::free(ptr);
}

void operator delete[](void* ptr, const std::nothrow_t&) noexcept {
  std::free(ptr);
}

void operator delete(void* ptr, std::align_val_t) noexcept {
  std::free(ptr);
}

void operator delete[](void* ptr, std::align_val_t) noexcept {
  std::free(ptr);
}

void operator delete(void* ptr, std::size_t, std::align_val_t) noexcept {
  std::free(ptr);
}

void operator delete[](void* ptr, std::size_t, std::align_val_t) noexcept {
  std::free(ptr);
}

void operator delete(void* ptr, std::align_val_t, const std::nothrow_t&) noexcept {
  std::free(ptr);
}

void operator delete[](void* ptr, std::align_val_t, const std::nothrow_t&) noexcept {
  std::free(ptr);
}

#endif // SLANG_RT_FAULT_INJECT
