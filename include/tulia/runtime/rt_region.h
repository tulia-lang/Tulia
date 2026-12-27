/// @file
/// @brief Regions and their generations.

#ifndef TULIA_RUNTIME_RT_REGION_H
#define TULIA_RUNTIME_RT_REGION_H

#include "tulia/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Creates a new exclusive Region arena with default initial slab capacity.
/// @return Pointer to type-stable TuliaRegion descriptor.
TuliaRegion* tulia_rt_region_new(void);

/// @brief Creates a new exclusive Region arena pre-sized to at least @p cap bytes.
/// @param cap Requested initial byte capacity.
/// @return Pointer to type-stable TuliaRegion descriptor.
TuliaRegion* tulia_rt_region_with_cap(uint64_t cap);

/// @brief Bump-allocates @p size bytes aligned to @p align inside @p region.
/// @param region Active arena handle.
/// @param size Byte count.
/// @param align Power-of-two alignment.
/// @return Zeroed payload pointer inside @p region's slabs.
void* tulia_rt_region_alloc(TuliaRegion* region, uint64_t size, uint64_t align) TULIA_ALLOC_SIZE(2);

/// @brief Tells whether this program has made a region yet, in any thread.
///
/// Values that go to another task are searched for memory of a region. A program without regions
/// saves that.
/// @return 1 when it has, otherwise 0.
int32_t tulia_rt_region_was_used(void);

/// @brief Extracts the current 56-bit generation tag from @p region.
/// @param region Active arena handle.
/// @return Packed generation word matching `TuliaRegionHeader::gen_flags >> 8`.
uint64_t tulia_rt_region_gen(const TuliaRegion* region);

/// @brief Verifies that @p region's current generation matches @p expected_gen; traps on mismatch.
/// @param region Type-stable descriptor pointer.
/// @param expected_gen Expected 56-bit generation stored in a fat pointer.
void tulia_rt_check_gen(const TuliaRegion* region, uint64_t expected_gen);

/// @brief Drops an exclusive Region: bumps generation (invalidating stale fat pointers) and returns
/// slabs to thread-local LIFO pool.
/// @param region Arena handle to drop (`NULL`-safe).
void tulia_rt_region_drop(TuliaRegion* region);

/// @brief Returns a block to @p region for reuse by the next allocation of its size class. Blocks
///        over 2048 bytes are kept until the region ends.
/// @param region Region the block came from.
/// @param ptr Block from tulia_rt_region_alloc(), or null.
/// @param size Size it was allocated with.
void tulia_rt_region_free(TuliaRegion* region, void* ptr, uint64_t size);

/// @brief Gives a block of @p region a new size, keeping its first bytes. The newest large block
///        grows in place while its slab has room; any other is copied to a new block and the old
///        one given back.
/// @param region Region the block came from.
/// @param ptr Block from tulia_rt_region_alloc(), or null.
/// @param old_size Size it was allocated with.
/// @param new_size Size wanted.
/// @param align The alignment it was allocated with.
/// @return The block; bytes after @p old_size are zero.
void* tulia_rt_region_realloc(TuliaRegion* region, void* ptr, uint64_t old_size, uint64_t new_size,
                              uint64_t align);

/// @brief Empties @p region for reuse: its memory stays with it, and the generation changes so that
///        anything left from before traps.
/// @param region Region to empty.
void tulia_rt_region_reset(TuliaRegion* region);

/// @brief Destructor of one value kept in a region.
typedef void (*TuliaRegionDtor)(void* value);

/// @brief Has @p dtor destroy @p value when @p region is reset or dropped.
///
/// Destructors run newest first, before the region's memory is reused.
/// @param region Region holding the value.
/// @param value Value in that region.
/// @param dtor Its destructor.
void tulia_rt_region_defer_drop(TuliaRegion* region, void* value, TuliaRegionDtor dtor);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // TULIA_RUNTIME_RT_REGION_H
