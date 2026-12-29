/// @file
/// @brief Reference-counted heap boxes behind closure environments and `Any`.

#include "tulia/runtime/rt_shared.h"

#include "aligned_memory.hpp"

#include "tulia/runtime/rt_panic.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdlib>
#include <new>

namespace {

/// @brief Bookkeeping stored right before the payload of a box.
///
/// A payload with a large alignment starts further behind the start of the block than the header is
/// long. Who drops the box may not know its type, so the header tells how far.
struct alignas(tulia::rt::kMallocAlign) SharedHeader {
  /// `[log2 of the payload's offset:8 | owners:56]`. A new owner needs no order, since there is one
  /// already. Giving up releases, and the last one acquires: all others are done with the payload
  /// before it is destroyed.
  std::atomic<std::uint64_t> state;
  const TuliaDropDescriptor* destroy; ///< Dual destructor descriptor of the payload, or null.
};

/// How far the offset is shifted in SharedHeader::state.
constexpr unsigned kOwnerBits = 56;
/// The owners in SharedHeader::state.
constexpr std::uint64_t kOwners = (std::uint64_t{1} << kOwnerBits) - 1;

/// @brief Returns the header of a box.
SharedHeader* header_of(void* payload) {
  return static_cast<SharedHeader*>(payload) - 1;
}

/// @brief Frees the allocation backing @p payload using the offset stored in @p state_bits.
void free_shared_block(void* payload, std::uint64_t state_bits) {
  SharedHeader* header = header_of(payload);
  header->~SharedHeader();
  std::free(static_cast<std::byte*>(payload) - (std::size_t{1} << (state_bits >> kOwnerBits)));
}

} // namespace

// Documented in rt_shared.h.
/// @cond
extern "C" {

void* tulia_rt_shared_new(int64_t size, uint64_t align, const TuliaDropDescriptor* destroy) {
  const auto value_align = static_cast<std::size_t>(align);
  const std::size_t offset = std::max(std::bit_ceil(sizeof(SharedHeader)), value_align);
  void* const block = tulia::rt::allocate_aligned(offset + static_cast<std::size_t>(size),
                                                  std::max(value_align, alignof(SharedHeader)));
  if (block == nullptr) {
    tulia_rt_panic("RT0003", "out of memory allocating a shared value");
    std::abort();
  }
  void* const payload = static_cast<std::byte*>(block) + offset;
  const auto log2_offset = static_cast<std::uint64_t>(std::countr_zero(offset));
  new (header_of(payload))
      SharedHeader{.state = (log2_offset << kOwnerBits) | 1, .destroy = destroy};
  return payload;
}

void tulia_rt_shared_retain(void* payload) {
  if (payload != nullptr)
    header_of(payload)->state.fetch_add(1, std::memory_order_relaxed);
}

void tulia_rt_shared_drop(void* payload) {
  if (payload == nullptr)
    return;
  SharedHeader* header = header_of(payload);
  const std::uint64_t before = header->state.fetch_sub(1, std::memory_order_acq_rel);
  if ((before & kOwners) != 1)
    return;
  if (header->destroy != nullptr && header->destroy->plain != nullptr)
    header->destroy->plain(payload);
  free_shared_block(payload, before);
}

void* tulia_rt_shared_release_coro(void* payload) {
  if (payload == nullptr)
    return nullptr;
  SharedHeader* header = header_of(payload);
  const std::uint64_t before = header->state.fetch_sub(1, std::memory_order_acq_rel);
  if ((before & kOwners) != 1)
    return nullptr;
  if (header->destroy != nullptr && header->destroy->coro != nullptr)
    return reinterpret_cast<void*>(header->destroy->coro);
  if (header->destroy != nullptr && header->destroy->plain != nullptr)
    header->destroy->plain(payload);
  free_shared_block(payload, before);
  return nullptr;
}

void tulia_rt_shared_free(void* payload) {
  if (payload == nullptr)
    return;
  const std::uint64_t state_bits = header_of(payload)->state.load(std::memory_order_relaxed);
  free_shared_block(payload, state_bits);
}

void tulia_rt_any_retain(const TuliaTypeDesc* desc, void* data) {
  if (desc != nullptr && desc->is_boxed != 0)
    tulia_rt_shared_retain(data);
}

void tulia_rt_any_drop(const TuliaTypeDesc* desc, void* data) {
  if (desc != nullptr && desc->is_boxed != 0)
    tulia_rt_shared_drop(data);
}

void* tulia_rt_any_release_coro(const TuliaTypeDesc* desc, void* data) {
  if (desc != nullptr && desc->is_boxed != 0)
    return tulia_rt_shared_release_coro(data);
  return nullptr;
}

uint64_t tulia_rt_object_size(const TuliaObjectTable* table) {
  return static_cast<uint64_t>(table->size);
}

uint64_t tulia_rt_object_align(const TuliaObjectTable* table) {
  return static_cast<uint64_t>(table->align);
}

void tulia_rt_object_drop(const TuliaObjectTable* table, void* value) {
  if (table->drop != nullptr && table->drop->plain != nullptr)
    table->drop->plain(value);
}

void* tulia_rt_object_coro_drop(const TuliaObjectTable* table) {
  if (table == nullptr || table->drop == nullptr || table->drop->coro == nullptr)
    return nullptr;
  return reinterpret_cast<void*>(table->drop->coro);
}

void tulia_rt_object_relocate(const TuliaObjectTable* table, void* value, void* from, void* to) {
  if (table->relocate != nullptr)
    table->relocate(value, from, to);
}

} // extern "C"
/// @endcond
