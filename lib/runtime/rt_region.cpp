/// @file
/// @brief `Region` arenas: geometrically scaled slabs from thread-local pools, free lists by size
///        class, reset for reuse, and type-stable 56-bit generational descriptors.

#include "tulia/runtime/rt_region.h"

#include "coro/race_view.hpp"
#include "region_descriptors.hpp"
#include "region_slabs.hpp"

#include "tulia/runtime/rt_panic.h"
#include "tulia/runtime/rt_profile.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

using namespace tulia::rt;

namespace {

/// Whether every block comes from `malloc`, so that a sanitizer can watch each of them. The build
/// sets it for the runtimes of `tulia build --asan` and `--race`. ThreadSanitizer would also take
/// tasks that get each other's freed slabs for racing.
#if defined(TULIA_REGION_BLOCKS_ON_HEAP)
constexpr bool kBlocksOnHeap = true;
#else
constexpr bool kBlocksOnHeap = false;
#endif

/// Blocks of up to this many bytes are recycled through a free list.
constexpr size_t kMaxListedBlock = size_t{16} << (TULIA_REGION_FREE_LISTS - 1U);
static_assert(kMaxListedBlock == 2048);

/// Every block has room and alignment for a FreeBlock and for a word of any system.
constexpr size_t kLeastAlign = 8;

/// @brief A freed block, linked into its region's free list.
struct FreeBlock {
  FreeBlock* next;
};

/// @brief Returns the free list for blocks of @p size bytes.
/// @param size Block size, at most kMaxListedBlock.
/// @return Index `i`; the list holds blocks of `16 << i` bytes.
size_t block_class(size_t size) noexcept {
  size_t cls = 0;
  while ((size_t{16} << cls) < size)
    ++cls;
  return cls;
}

thread_local ThreadSlabPool tl_slab_pool;

thread_local ThreadDescriptors tl_descriptors;

/// Whether tulia_rt_region_with_cap() was ever called.
std::atomic<bool> region_was_used{false};

/// @brief Returns every slab in the list starting at @p head to the thread-local pool.
/// @param head First slab, or null.
void release_slabs(void* head) noexcept {
  const Hidden from_race_detector;
  auto* cur = static_cast<Slab*>(head);
  while (cur != nullptr) {
    Slab* nxt = cur->next;
    tl_slab_pool.release(cur);
    cur = nxt;
  }
}

/// @brief Returns all slabs owned by @p region to the thread-local LIFO pool in O(k_slabs).
/// @param region Region whose slabs are being reclaimed.
void reclaim_region_slabs(TuliaRegion* region) noexcept {
  release_slabs(region->slab_head);
  release_slabs(region->spare_slabs);
  region->slab_head = nullptr;
  region->spare_slabs = nullptr;
  region->active_slab = nullptr;
  region->bump_used = 0;
  region->bump_cap = 0;
  std::ranges::fill(region->free_lists, nullptr);
}

/// @brief Takes a slab with at least @p min_bytes of payload, preferring the region's own spare
///        slabs over the thread pool.
/// @param region Region that will use the slab.
/// @param min_bytes Payload bytes needed.
/// @return Slab, or null when out of memory.
Slab* take_slab(TuliaRegion* region, size_t min_bytes) {
  auto** link = reinterpret_cast<Slab**>(&region->spare_slabs);
  while (*link != nullptr) {
    Slab* s = *link;
    if (s->cap >= min_bytes) {
      *link = s->next;
      s->next = nullptr;
      return s;
    }
    link = &s->next;
  }
  tulia_rt_profile_record_region_slab();
  const Hidden from_race_detector;
  return tl_slab_pool.acquire(min_bytes);
}

/// @brief Takes a freed block of a size class, if the first one happens to be aligned well enough.
///
/// Where a program needs a larger alignment, it usually frees blocks with the same one.
/// @param region Region.
/// @param cls Index of block_class().
/// @param align Power of two.
/// @return Block that holds anything, or null.
void* take_freed_block(TuliaRegion* region, size_t cls, size_t align) noexcept {
  auto* const block = static_cast<FreeBlock*>(region->free_lists[cls]);
  if (block == nullptr || !is_aligned(block, align))
    return nullptr;
  region->free_lists[cls] = block->next;
  return block;
}

/// @brief Cuts a block from what is left of the active slab.
/// @param region Region.
/// @param size Byte count, at most kMaxBytes.
/// @param align Power of two.
/// @return Zeroed memory, or null when there is no room for it.
void* cut_from_slab(TuliaRegion* region, size_t size, size_t align) noexcept {
  auto* const slab = static_cast<Slab*>(region->active_slab);
  if (slab == nullptr)
    return nullptr;
  // The payload is only aligned to kMallocAlign, so the address counts and not the offset in it.
  const auto payload = reinterpret_cast<uintptr_t>(slab->payload);
  const size_t offset = align_up(payload + region->bump_used, align) - payload;
  if (offset + size > region->bump_cap)
    return nullptr;
  region->bump_used = offset + size;
  return std::memset(slab->payload + offset, 0, size);
}

/// @brief Makes a new slab the active one. Slabs grow geometrically up to kMaxPooledSlabBytes.
/// @param region Region.
/// @param least_bytes Payload that it needs at least.
/// @return False when there is no memory.
[[nodiscard]] bool add_slab(TuliaRegion* region, size_t least_bytes) {
  const size_t grown =
      std::min(kMaxPooledSlabBytes, std::max(region->bump_cap * 2U, kMinSlabBytes));
  Slab* const fresh = take_slab(region, std::max(grown, least_bytes));
  if (fresh == nullptr)
    return false;
  fresh->next = static_cast<Slab*>(region->slab_head);
  region->slab_head = fresh;
  region->active_slab = fresh;
  region->bump_used = 0;
  region->bump_cap = fresh->cap;
  return true;
}

/// @brief Precedes every block where each comes from `malloc` (kBlocksOnHeap).
///
/// For AddressSanitizer, which then knows where each block ends, reports where it was allocated and
/// freed, and keeps freed memory from being reused soon.
struct alignas(tulia::rt::kMallocAlign) HeapBlock {
  HeapBlock* next; ///< Block allocated before this one.
  HeapBlock* prev; ///< Block allocated after this one, or null.
  void* base;      ///< What `malloc` returned.
};

/// @brief Allocates a block that belongs to @p region.
/// @param region Region; `slab_head` is the newest block.
/// @param size Byte count.
/// @param align Power of two, at least 8.
/// @return Zeroed memory, or null when there is none.
void* heap_block_alloc(TuliaRegion* region, size_t size, size_t align) noexcept {
  const size_t before = std::max(align, alignof(HeapBlock)) + sizeof(HeapBlock);
  if (size > SIZE_MAX - before || fault::should_fail(fault::Kind::Memory))
    return nullptr;
  auto* base = static_cast<unsigned char*>(std::calloc(1, before + size));
  if (base == nullptr)
    return nullptr;

  const uintptr_t at = align_up(reinterpret_cast<uintptr_t>(base) + sizeof(HeapBlock), align);
  auto* payload = base + (at - reinterpret_cast<uintptr_t>(base));
  auto* block = reinterpret_cast<HeapBlock*>(payload - sizeof(HeapBlock));

  auto* newest = static_cast<HeapBlock*>(region->slab_head);
  *block = HeapBlock{.next = newest, .prev = nullptr, .base = base};
  if (newest != nullptr)
    newest->prev = block;
  region->slab_head = block;
  return payload;
}

/// @brief Frees one block before its region ends.
/// @param region Region it belongs to.
/// @param ptr Memory from heap_block_alloc().
void heap_block_free(TuliaRegion* region, void* ptr) noexcept {
  auto* block = reinterpret_cast<HeapBlock*>(static_cast<unsigned char*>(ptr) - sizeof(HeapBlock));
  if (block->prev != nullptr)
    block->prev->next = block->next;
  else
    region->slab_head = block->next;
  if (block->next != nullptr)
    block->next->prev = block->prev;
  std::free(block->base);
}

/// @brief Frees all blocks of a region.
/// @param region Region that is reset or dropped.
void heap_blocks_free(TuliaRegion* region) noexcept {
  auto* block = static_cast<HeapBlock*>(region->slab_head);
  region->slab_head = nullptr;
  while (block != nullptr) {
    HeapBlock* const next = block->next;
    std::free(block->base);
    block = next;
  }
}

/// @brief One entry of a region's destructor list, kept in the region.
struct DeferredDrop {
  DeferredDrop* next;   ///< Older entry.
  void* value;          ///< Value to destroy.
  TuliaRegionDtor dtor; ///< Its destructor.
};

/// @brief Destroys the values registered in @p region, newest first.
///
/// A destructor may register more values; they are destroyed as well.
void run_deferred_drops(TuliaRegion* region) {
  while (region->dtors != nullptr) {
    auto* d = static_cast<DeferredDrop*>(region->dtors);
    region->dtors = d->next;
    d->dtor(d->value);
  }
}

} // namespace

// Documented in rt_region.h.
/// @cond
extern "C" {

TuliaRegion* tulia_rt_region_new(void) {
  return tulia_rt_region_with_cap(kMinSlabBytes);
}

int32_t tulia_rt_region_was_used(void) {
  // Who gets a value from another thread synchronized with it, and so sees that thread's store.
  return region_was_used.load(std::memory_order_relaxed) ? 1 : 0;
}

TuliaRegion* tulia_rt_region_with_cap(uint64_t cap) {
  // Only the first one writes, so that threads do not fight for the cache line.
  if (!region_was_used.load(std::memory_order_relaxed))
    region_was_used.store(true, std::memory_order_relaxed);
  TuliaRegionHeader* hdr = nullptr;
  {
    // Thread-local pools belong to the OS worker thread, not the TSan task fiber.
    const Hidden from_race_detector;
    hdr = tl_descriptors.acquire();
  }
  if (hdr == nullptr) {
    tulia_rt_panic("RT0003", "out of memory allocating Region descriptor");
    return nullptr;
  }
  if (!kBlocksOnHeap && cap > 0) {
    Slab* slab = nullptr;
    {
      const Hidden from_race_detector;
      slab = tl_slab_pool.acquire(cap);
    }
    tulia_rt_profile_record_region_slab();
    if (slab != nullptr) {
      hdr->slab_head = slab;
      hdr->active_slab = slab;
      hdr->bump_used = 0;
      hdr->bump_cap = slab->cap;
    }
  }
  tulia_rt_profile_record_region_create();
  return hdr;
}

void* tulia_rt_region_alloc(TuliaRegion* region, uint64_t size, uint64_t align) {
  if (region == nullptr)
    return nullptr;
  size = std::max(size, uint64_t{1});
  align = std::max(align, uint64_t{kLeastAlign});
  if (size > kMaxBytes) {
    tulia_rt_panic("RT0003", "out of memory: the size is too large");
    return nullptr;
  }

  tulia_rt_profile_record_alloc(size);
  if (kBlocksOnHeap) {
    void* const memory = heap_block_alloc(region, size, align);
    if (memory == nullptr)
      tulia_rt_panic("RT0003", "out of memory growing Region slab");
    return memory;
  }

  if (size <= kMaxListedBlock) {
    const size_t cls = block_class(size);
    // Every block of a class has room for its largest size, whatever it was allocated for.
    size = size_t{16} << cls;
    if (void* const freed = take_freed_block(region, cls, align))
      return std::memset(freed, 0, size);
  }
  if (void* const memory = cut_from_slab(region, size, align))
    return memory;
  if (!add_slab(region, size + align)) {
    tulia_rt_panic("RT0003", "out of memory growing Region slab");
    return nullptr;
  }
  return cut_from_slab(region, size, align);
}

void* tulia_rt_region_realloc(TuliaRegion* region, void* ptr, uint64_t old_size, uint64_t new_size,
                              uint64_t align) {
  if (region == nullptr)
    return nullptr;
  // The newest bump allocation grows where it is, while its slab has room:
  // a list that grows in a region then copies nothing. Smaller blocks are rounded to their class
  // and may come from a free list.
  if (!kBlocksOnHeap && ptr != nullptr && old_size > kMaxListedBlock && new_size > old_size &&
      new_size <= kMaxBytes && region->active_slab != nullptr) {
    auto* slab = static_cast<Slab*>(region->active_slab);
    auto* const bytes = static_cast<unsigned char*>(ptr);
    const auto offset = static_cast<size_t>(bytes - slab->payload);
    if (bytes >= slab->payload && offset + old_size == region->bump_used &&
        offset + new_size <= region->bump_cap) {
      std::memset(bytes + old_size, 0, new_size - old_size);
      region->bump_used = offset + new_size;
      tulia_rt_profile_record_alloc(new_size - old_size);
      return ptr;
    }
  }
  void* const fresh = tulia_rt_region_alloc(region, new_size, align);
  if (ptr != nullptr && fresh != nullptr)
    std::memcpy(fresh, ptr, std::min(old_size, new_size));
  tulia_rt_region_free(region, ptr, old_size);
  return fresh;
}

void tulia_rt_region_free(TuliaRegion* region, void* ptr, uint64_t size) {
  if (region == nullptr || ptr == nullptr || size == 0)
    return;
  if (kBlocksOnHeap) {
    heap_block_free(region, ptr);
    return;
  }
  if (size > kMaxListedBlock)
    return;
  const size_t cls = block_class(size);
  auto* block = static_cast<FreeBlock*>(ptr);
  block->next = static_cast<FreeBlock*>(region->free_lists[cls]);
  region->free_lists[cls] = block;
}

void tulia_rt_region_reset(TuliaRegion* region) {
  if (region == nullptr)
    return;
  run_deferred_drops(region);
  tulia_rt_profile_record_region_drop(region->bump_used);
  if (kBlocksOnHeap)
    heap_blocks_free(region);

  // Keep the newest slab, which is the largest, as the active one and the others as spares, so the
  // next use allocates nothing from the system.
  auto* head = static_cast<Slab*>(region->slab_head);
  if (head != nullptr) {
    Slab* rest = head->next;
    while (rest != nullptr) {
      Slab* nxt = rest->next;
      rest->next = static_cast<Slab*>(region->spare_slabs);
      region->spare_slabs = rest;
      rest = nxt;
    }
    head->next = nullptr;
    region->bump_cap = head->cap;
  }
  region->active_slab = head;
  region->bump_used = 0;
  std::ranges::fill(region->free_lists, nullptr);

  // Containers made in the last use now trap instead of reading reused memory.
  const uint64_t gen = (region->gen_flags >> kGenShift) + 1ULL;
  std::atomic_ref<uint64_t>(region->gen_flags)
      .store((gen == 0 ? 1ULL : gen) << kGenShift, std::memory_order_release);
}

uint64_t tulia_rt_region_gen(const TuliaRegion* region) {
  if (region == nullptr)
    return 0;
  return std::atomic_ref<const uint64_t>(region->gen_flags).load(std::memory_order_acquire) >>
         kGenShift;
}

void tulia_rt_check_gen(const TuliaRegion* region, uint64_t expected_gen) {
  const uint64_t actual = tulia_rt_region_gen(region);
  if (actual != expected_gen || expected_gen == 0)
    tulia_rt_trap_stale_ref(expected_gen, actual);
}

void tulia_rt_region_defer_drop(TuliaRegion* region, void* value, TuliaRegionDtor dtor) {
  if (region == nullptr || dtor == nullptr)
    return;
  auto* d = static_cast<DeferredDrop*>(
      tulia_rt_region_alloc(region, sizeof(DeferredDrop), alignof(DeferredDrop)));
  if (d == nullptr) {
    tulia_rt_panic("RT0003", "out of memory registering a destructor");
    return;
  }
  *d =
      DeferredDrop{.next = static_cast<DeferredDrop*>(region->dtors), .value = value, .dtor = dtor};
  region->dtors = d;
}

void tulia_rt_region_drop(TuliaRegion* region) {
  if (region == nullptr)
    return;
  run_deferred_drops(region);
  tulia_rt_profile_record_region_drop(region->bump_used);
  if (kBlocksOnHeap)
    heap_blocks_free(region);
  reclaim_region_slabs(region);
  const Hidden from_race_detector;
  tl_descriptors.retire(region);
}

} // extern "C"
/// @endcond
