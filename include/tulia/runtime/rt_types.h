/// @file
/// @brief Types shared by the headers of the runtime.

#ifndef TULIA_RUNTIME_RT_TYPES_H
#define TULIA_RUNTIME_RT_TYPES_H

#include "tulia/support/compiler.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// @brief UTF-8 string slice representation (`str` of a program). Functions write one to an address
/// and never return it:
///        how a struct is returned differs between systems.
typedef struct TuliaStr {
  const char* ptr; ///< Pointer to UTF-8 byte buffer (may be non-NUL-terminated).
  size_t len;      ///< Byte length of the slice.
} TuliaStr;

/// @brief Opaque runtime handle to an arbitrary-precision `bigint`.
typedef struct TuliaBigInt TuliaBigInt;

/// @brief Opaque runtime handle to an exact arbitrary-precision `bigrat`.
typedef struct TuliaBigRat TuliaBigRat;

/// @brief Opaque runtime handle to a configurable-precision `bigfloat`.
typedef struct TuliaBigFloat TuliaBigFloat;

/// @brief Number of free lists in a region: blocks of 16, 32, ..., 2048 bytes.
#define TULIA_REGION_FREE_LISTS 8

/// @brief Type-stable generational descriptor header of a `Region`.
typedef struct TuliaRegionHeader {
  uint64_t gen_flags; ///< Packed `[gen:56 | flags:8]` generation and status word.
  void* slab_head;    ///< Intrusive linked list of backing slabs in use.
  void* spare_slabs;  ///< Slabs kept by tulia_rt_region_reset() for reuse.
  void* active_slab;  ///< Current bump-allocation slab.
  size_t bump_used;   ///< Bytes consumed in `active_slab`.
  size_t bump_cap;    ///< Total capacity of `active_slab`.
  void* free_lists[TULIA_REGION_FREE_LISTS]; ///< Freed blocks by size class.
  void* dtors; ///< Destructors of values given to tulia_rt_region_defer_drop(), newest first.
} TuliaRegionHeader;

/// @brief Opaque runtime handle to a `Region` arena.
typedef TuliaRegionHeader TuliaRegion;

/// @brief Memory of the struct `std/core.String`.
typedef struct TuliaString {
  char* data;          ///< UTF-8 bytes; may be null when there are none.
  size_t length;       ///< Number of bytes.
  size_t cap;          ///< Number of bytes that fit.
  TuliaRegion* region; ///< Region the bytes come from, or null for the heap.
  uint64_t gen;        ///< Generation of @ref region when it was made.
} TuliaString;

/// @brief How a value is shown: the part of `f"{value:...}"` after the colon.
typedef struct TuliaFmtSpec {
  uint32_t fill;     ///< Character that fills the width.
  uint32_t width;    ///< Characters to take at least.
  int32_t precision; ///< Digits after the point, or -1 when it has none.
  char align;        ///< `<`, `>`, or `^`; 0 for the default of the type.
  char sign;         ///< `+` or a space goes before numbers from zero up.
  char kind;         ///< Letter at the end, or 0.
  uint8_t alternate; ///< Not 0 for a prefix such as `0x`.
  uint8_t zero_pad;  ///< Not 0 to fill with zeros after the sign.
} TuliaFmtSpec;

/// @brief Opaque runtime handle to a concurrent coroutine `Task![T]`.
typedef struct TuliaTask TuliaTask;

/// @brief Opaque runtime handle to a typed MPMC channel `Chan![T]`.
typedef struct TuliaChan TuliaChan;

/// @brief Runtime type descriptor emitted for boxed `Any` values.
typedef struct TuliaTypeDesc {
  uint64_t type_id;  ///< FNV-1a 64-bit hash of the canonical type name.
  const char* name;  ///< NUL-terminated canonical type name.
  uint64_t size;     ///< Size in bytes of the concrete type.
  uint64_t align;    ///< Alignment in bytes of the concrete type.
  uint64_t is_boxed; ///< `1` when values live in a tulia_rt_shared_new() box.
  /// Appends the value at `value` to `buf`, as written in a program when `repr` is not 0.
  void (*format)(const void* value, TuliaString* buf, int32_t repr);
} TuliaTypeDesc;

/// @brief Dynamically typed `Any` value (`{ *TuliaTypeDesc, *void }` in LLVM IR).
typedef struct TuliaAny {
  const TuliaTypeDesc* desc; ///< Runtime type descriptor.
  void* data; ///< Plain data up to the size of a pointer inline, anything else in a shared box.
} TuliaAny;

/// @brief Function pointer signature for test-interceptable runtime trap callbacks.
typedef void (*TuliaTrapCallback)(const char* code, const char* message);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // TULIA_RUNTIME_RT_TYPES_H
