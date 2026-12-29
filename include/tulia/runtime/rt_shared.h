/// @file
/// @brief Values whose type is only known by a table: closure environments, `Any` payloads, and
///        what an `Owned` of an interface holds.

#ifndef TULIA_RUNTIME_RT_SHARED_H
#define TULIA_RUNTIME_RT_SHARED_H

#include "tulia/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Dual synchronous/coroutine destructor entry points for erased values (`Any`, closures,
///        and `Owned![I]`).
///
/// Plain functions call `plain(value)`. Coroutines call `coro(NULL, value)` (which returns a
/// started coroutine frame to drive via `emit_run_child` with `Cancel::Impossible`) when
/// `coro != NULL`, falling back to `plain(value)` when `coro == NULL`.
typedef struct TuliaDropDescriptor {
  void (*plain)(void* value);               ///< Synchronous destructor.
  void* (*coro)(void* result, void* value); ///< Coroutine destructor, or `NULL` if non-waiting.
} TuliaDropDescriptor;

/// @brief Allocates a reference-counted box with one owner.
/// @param size Payload size in bytes.
/// @param align Alignment that the payload needs, a power of two.
/// @param destroy Dual destructor descriptor of the payload, or `NULL`.
/// @return Payload address.
void* tulia_rt_shared_new(int64_t size, uint64_t align, const TuliaDropDescriptor* destroy)
    TULIA_ALLOC_SIZE(1);

/// @brief Adds an owner to a box.
/// @param payload Address from tulia_rt_shared_new() (`NULL`-safe).
void tulia_rt_shared_retain(void* payload);

/// @brief Removes an owner, destroying the box synchronously with its last one.
/// @param payload Address from tulia_rt_shared_new() (`NULL`-safe).
void tulia_rt_shared_drop(void* payload);

/// @brief Coroutine-safe release of a shared box (`Any` or closure environment).
///
/// Decrements the reference count. If not the last owner, returns `NULL`. If the last owner and
/// the destructor has no coroutine entry point, runs `plain` (if non-null), frees the box, and
/// returns `NULL`. If the last owner and `destroy->coro != NULL`, returns `destroy->coro` without
/// freeing the box so the coroutine caller can drive `coro(NULL, payload)` and then call
/// `tulia_rt_shared_free(payload)`.
/// @param payload Address from tulia_rt_shared_new() (`NULL`-safe).
/// @return Coroutine destructor function pointer (`void* (*)(void*, void*)`), or `NULL`.
void* tulia_rt_shared_release_coro(void* payload);

/// @brief Frees a shared box after its coroutine destructor has finished.
/// @param payload Address from tulia_rt_shared_new() (`NULL`-safe).
void tulia_rt_shared_free(void* payload);

/// @brief Adds an owner to the payload of an `Any`.
/// @param desc Type descriptor (`NULL`-safe).
/// @param data Payload word.
void tulia_rt_any_retain(const TuliaTypeDesc* desc, void* data);

/// @brief Removes an owner from the payload of an `Any` synchronously.
/// @param desc Type descriptor (`NULL`-safe).
/// @param data Payload word.
void tulia_rt_any_drop(const TuliaTypeDesc* desc, void* data);

/// @brief Coroutine-safe release of an `Any` value (no-op returning `NULL` if inline).
/// @param desc Type descriptor (`NULL`-safe).
/// @param data Payload word.
/// @return Coroutine destructor function pointer, or `NULL`.
void* tulia_rt_any_release_coro(const TuliaTypeDesc* desc, void* data);

/// @brief Start of the table behind a pointer to an interface. The methods follow.
typedef struct TuliaObjectTable {
  const TuliaDropDescriptor* drop; ///< Dual destructor descriptor, or `NULL`.
  int64_t size;                    ///< Size of a value in bytes.
  int64_t align;                   ///< Alignment of a value in bytes.
  /// Moves what a value owns from one region into another, or `NULL`.
  void (*relocate)(void* value, void* from, void* to);
} TuliaObjectTable;

/// @brief Returns the size of a value.
/// @param table Table of its type.
/// @return Bytes.
uint64_t tulia_rt_object_size(const TuliaObjectTable* table);

/// @brief Returns the alignment that a value needs.
/// @param table Table of its type.
/// @return Bytes, a power of two.
uint64_t tulia_rt_object_align(const TuliaObjectTable* table);

/// @brief Destroys a value synchronously; its memory stays.
/// @param table Table of its type.
/// @param value The value.
void tulia_rt_object_drop(const TuliaObjectTable* table, void* value);

/// @brief Returns the coroutine destructor function pointer for an interface object, or `NULL`
///        when its destructor never waits.
/// @param table Table of its type (`NULL`-safe).
/// @return Coroutine destructor function pointer (`void* (*)(void*, void*)`), or `NULL`.
void* tulia_rt_object_coro_drop(const TuliaObjectTable* table);

/// @brief Moves what a value owns from one region into another.
/// @param table Table of its type.
/// @param value The value.
/// @param from Region that is about to end.
/// @param to Region to move to, or `NULL` for the heap.
void tulia_rt_object_relocate(const TuliaObjectTable* table, void* value, void* from, void* to);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // TULIA_RUNTIME_RT_SHARED_H
