/// @file
/// @brief Names for Clang's thread safety annotations, empty for other compilers.
///
/// They make "this member is only touched under that lock" a compile error instead of a comment.
/// `-Wthread-safety` checks them; it sees one function at a time and knows nothing about the order
/// of locks, so the simulator still has to.
#ifndef TULIA_RUNTIME_CORO_THREAD_SAFETY_HPP
#define TULIA_RUNTIME_CORO_THREAD_SAFETY_HPP

// Used only by the macros below.
/// @cond
#if defined(__clang__)
#define TULIA_THREAD_ATTRIBUTE(x) __attribute__((x))
#else
#define TULIA_THREAD_ATTRIBUTE(x)
#endif
/// @endcond

/// A type that can be held, such as a lock.
#define TULIA_CAPABILITY(name) TULIA_THREAD_ATTRIBUTE(capability(name))
/// A type that holds a capability from its construction to its destruction.
#define TULIA_SCOPED_CAPABILITY TULIA_THREAD_ATTRIBUTE(scoped_lockable)
/// A member that is only touched while the lock is held.
#define TULIA_GUARDED_BY(lock) TULIA_THREAD_ATTRIBUTE(guarded_by(lock))
/// A function that its caller must enter with the lock held.
#define TULIA_REQUIRES(...) TULIA_THREAD_ATTRIBUTE(requires_capability(__VA_ARGS__))
/// A function that its caller must enter without the lock, because it takes it.
#define TULIA_EXCLUDES(...) TULIA_THREAD_ATTRIBUTE(locks_excluded(__VA_ARGS__))
/// A function that takes the lock and returns with it held.
#define TULIA_ACQUIRE(...) TULIA_THREAD_ATTRIBUTE(acquire_capability(__VA_ARGS__))
/// A function that takes the lock when it returns the given value.
#define TULIA_TRY_ACQUIRE(...) TULIA_THREAD_ATTRIBUTE(try_acquire_capability(__VA_ARGS__))
/// A function that gives the lock back.
#define TULIA_RELEASE(...) TULIA_THREAD_ATTRIBUTE(release_capability(__VA_ARGS__))
/// A function that returns the lock itself, under another name.
#define TULIA_RETURNS(...) TULIA_THREAD_ATTRIBUTE(lock_returned(__VA_ARGS__))
/// Turns the check off for a function that it cannot follow. Say why beside it.
#define TULIA_UNCHECKED_LOCKING TULIA_THREAD_ATTRIBUTE(no_thread_safety_analysis)

#endif // TULIA_RUNTIME_CORO_THREAD_SAFETY_HPP
