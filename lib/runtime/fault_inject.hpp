/// @file
/// @brief Deterministic fault-injection hooks for runtime resource-exhaustion testing.
///
/// Compiled into `slang_rt_fault` / `slang_rt_fault_asan` only (`SLANG_RT_FAULT_INJECT=1`).
/// In normal and sanitized production runtimes every helper is `constexpr` and folds away with
/// zero instructions and zero runtime overhead.
#ifndef SLANG_RUNTIME_FAULT_INJECT_HPP
#define SLANG_RUNTIME_FAULT_INJECT_HPP

#include <cstddef>
#include <cstdint>

namespace slang::rt::fault {

/// @brief Resource category whose underlying system or allocator call may be failed.
enum class Kind : std::uint8_t {
  Memory, ///< Heap allocation (`malloc`/`calloc`/`realloc`/`aligned_alloc`/`mmap`/`operator new`).
  Thread, ///< OS thread creation (`pthread_create`).
  Fd, ///< File descriptor creation (`open`, `pipe`/`pipe2`, `fcntl`, `epoll`, `eventfd`, socket).
  Process, ///< Child process creation (`pidfd_spawnp`/`posix_spawnp`).
  Write,   ///< Byte output (`write`, `pwrite`, `ftruncate`, `sendto`).
};

/// @brief Action chosen for an intercepted `Kind::Write` call.
enum class WriteAction : std::uint8_t {
  Allow,   ///< Let the write proceed normally.
  Fail,    ///< Fail immediately with `ENOSPC`.
  Partial, ///< Write only half of the bytes (`len > 1`), then fail the next write with `ENOSPC`.
};

#if defined(SLANG_RT_FAULT_INJECT)

/// @brief Advances the counter for @p kind and reports whether this call should fail.
/// @param kind Resource category being requested.
/// @return True when the caller must simulate failure (e.g. `ENOMEM`, `EMFILE`, `EAGAIN`,
/// `ENOSPC`).
[[nodiscard]] bool should_fail(Kind kind) noexcept;

/// @brief Advances the `Kind::Write` counter and chooses normal, full failure, or partial write.
/// @param bytes Number of bytes the caller intends to write.
/// @return Action to perform for this write call.
[[nodiscard]] WriteAction check_write(std::size_t bytes) noexcept;

/// @brief RAII guard suppressing fault injection on the current thread while in scope.
///
/// Used around fatal trap reporting (`slang_rt_panic`) and count flushing so printing diagnostics
/// does not recursively trigger injected failures.
class ScopedSuppress {
public:
  ScopedSuppress() noexcept;
  ~ScopedSuppress() noexcept;
  ScopedSuppress(const ScopedSuppress&) = delete;
  ScopedSuppress& operator=(const ScopedSuppress&) = delete;
};

#else

/// @brief Always returns false when `SLANG_RT_FAULT_INJECT` is not enabled.
/// @return Always `false`.
[[nodiscard]] constexpr bool should_fail(Kind /*kind*/) noexcept {
  return false;
}

/// @brief Always allows writes when `SLANG_RT_FAULT_INJECT` is not enabled.
/// @return Always `WriteAction::Allow`.
[[nodiscard]] constexpr WriteAction check_write(std::size_t /*bytes*/) noexcept {
  return WriteAction::Allow;
}

/// @brief Zero-overhead no-op suppression guard when `SLANG_RT_FAULT_INJECT` is not enabled.
class ScopedSuppress {
public:
  constexpr ScopedSuppress() noexcept = default;
  constexpr ~ScopedSuppress() noexcept = default;
  ScopedSuppress(const ScopedSuppress&) = delete;
  ScopedSuppress& operator=(const ScopedSuppress&) = delete;
};

#endif

} // namespace slang::rt::fault

#endif // SLANG_RUNTIME_FAULT_INJECT_HPP
