/// @file
/// @brief Implementation of heap-free out-of-memory handling for `slangc`.

#include "slang/support/oom.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <new>
#include <unistd.h>

namespace slang::support {

namespace {

constexpr std::size_t kPhaseCap = 64;
constexpr std::size_t kFileCap = 512;
constexpr std::size_t kCleanupSlots = 16;

thread_local char t_phase[kPhaseCap]{};
thread_local char t_file[kFileCap]{};

/// Fixed slot holding one partial output file path to unlink on OOM.
struct CleanupSlot {
  std::atomic<bool> in_use{false};
  char path[kFileCap]{};
};

CleanupSlot g_cleanup_slots[kCleanupSlots]{};

/// @brief Copies up to `cap - 1` bytes from @p src into NUL-terminated @p dst.
/// @param dst Destination fixed buffer.
/// @param cap Capacity of @p dst in bytes.
/// @param src Source string view.
void copy_cstr(char* dst, std::size_t cap, std::string_view src) noexcept {
  const std::size_t n = std::min(src.size(), cap - 1U);
  if (n > 0)
    std::memcpy(dst, src.data(), n);
  dst[n] = '\0';
}

/// @brief Writes a NUL-terminated C string directly to `STDERR_FILENO`.
/// @param text Message text.
void write_stderr(const char* text) noexcept {
  const std::size_t len = std::strlen(text);
  if (len > 0)
    (void)!::write(STDERR_FILENO, text, len);
}

/// @brief `std::new_handler` installed for `slangc`: cleans up partial files and exits with `1`.
[[noreturn]] void compiler_oom_handler() noexcept {
  std::set_new_handler(nullptr);
  for (CleanupSlot& slot : g_cleanup_slots) {
    if (slot.in_use.exchange(false, std::memory_order_acq_rel) && slot.path[0] != '\0')
      (void)::unlink(slot.path);
  }
  char msg[kPhaseCap + kFileCap + 96];
  if (t_phase[0] != '\0' && t_file[0] != '\0') {
    std::snprintf(msg, sizeof msg, "error[oom]: out of memory while %s '%s'\n", t_phase, t_file);
  } else if (t_phase[0] != '\0') {
    std::snprintf(msg, sizeof msg, "error[oom]: out of memory while %s\n", t_phase);
  } else {
    std::snprintf(msg, sizeof msg, "error[oom]: out of memory\n");
  }
  write_stderr(msg);
  ::_exit(1);
}

} // namespace

void install_compiler_oom_handler() noexcept {
  std::set_new_handler(compiler_oom_handler);
}

ScopedOomContext::ScopedOomContext(std::string_view phase, std::string_view file) noexcept {
  std::memcpy(prev_phase_, t_phase, sizeof prev_phase_);
  std::memcpy(prev_file_, t_file, sizeof prev_file_);
  copy_cstr(t_phase, sizeof t_phase, phase);
  copy_cstr(t_file, sizeof t_file, file);
}

ScopedOomContext::~ScopedOomContext() noexcept {
  std::memcpy(t_phase, prev_phase_, sizeof t_phase);
  std::memcpy(t_file, prev_file_, sizeof t_file);
}

ScopedOomCleanupPath::ScopedOomCleanupPath(std::string_view path) noexcept : slot_(kCleanupSlots) {
  if (path.empty())
    return;
  for (std::size_t i = 0; i < kCleanupSlots; ++i) {
    bool expected = false;
    if (g_cleanup_slots[i].in_use.compare_exchange_strong(expected, true,
                                                          std::memory_order_acq_rel)) {
      copy_cstr(g_cleanup_slots[i].path, sizeof g_cleanup_slots[i].path, path);
      slot_ = i;
      return;
    }
  }
}

ScopedOomCleanupPath::~ScopedOomCleanupPath() noexcept {
  disarm();
}

void ScopedOomCleanupPath::disarm() noexcept {
  if (slot_ < kCleanupSlots) {
    g_cleanup_slots[slot_].path[0] = '\0';
    g_cleanup_slots[slot_].in_use.store(false, std::memory_order_release);
    slot_ = kCleanupSlots;
  }
}

} // namespace slang::support
