/// @file
/// @brief The functions of `rt_coro.h` and `rt_sync.h` that compiled code calls.
///
/// Only translation: from the names and plain pointers of compiled code to the classes of the
/// runtime. What a function does is documented in those headers.

#include "channel.hpp"
#include "coroutine_abi.hpp"
#include "coroutine_memory.hpp"
#include "mutex.hpp"
#include "program.hpp"
#include "rw_lock.hpp"
#include "select.hpp"
#include "semaphore.hpp"
#include "sleep.hpp"
#include "sync_layer.hpp"
#include "task.hpp"
#include "task_join.hpp"
#include "turn_hooks.hpp"
#include "wait_group.hpp"
#include "worker.hpp"

#include "tulia/runtime/rt_coro.h"
#include "tulia/runtime/rt_panic.h"
#include "tulia/runtime/rt_sync.h"

#include <cstdint>

namespace {

using namespace tulia::rt;

/// @brief The runtime's class behind an opaque pointer of compiled code.
template <class Pointer> struct ClassOf;

// Rows of a table that the template above describes.
/// @cond
template <> struct ClassOf<TuliaTask*> {
  using Type = Task*;
};

template <> struct ClassOf<const TuliaTask*> {
  using Type = const Task*;
};

template <> struct ClassOf<TuliaFrame*> {
  using Type = FrameHeader*;
};

template <> struct ClassOf<const TuliaFrame*> {
  using Type = const FrameHeader*;
};

template <> struct ClassOf<TuliaChan*> {
  using Type = Channel*;
};

template <> struct ClassOf<TuliaMutex*> {
  using Type = Mutex*;
};

template <> struct ClassOf<TuliaRwLock*> {
  using Type = RwLock*;
};

template <> struct ClassOf<TuliaSemaphore*> {
  using Type = Semaphore*;
};

template <> struct ClassOf<TuliaWaitGroup*> {
  using Type = WaitGroup*;
};

/// @endcond

template <class Pointer> auto unwrap(Pointer* pointer) {
  if constexpr (requires { typename ClassOf<Pointer*>::Type; })
    return reinterpret_cast<typename ClassOf<Pointer*>::Type>(pointer);
  else
    return pointer;
}

template <class Number>
  requires(!std::is_pointer_v<Number>)
Number unwrap(Number number) {
  return number;
}

} // namespace

// Documented in rt_coro.h and rt_sync.h.
/// @cond
extern "C" {

// ---- Frames ----

void* tulia_rt_coro_alloc(uint64_t size, uint64_t align) {
  return allocate_block(size, align);
}

void tulia_rt_coro_free(void* ptr, uint64_t size) {
  free_block(ptr, size);
}

int32_t tulia_rt_coro_is_cancelled(const TuliaFrame* frame) {
  const Task& task = *unwrap(frame)->task;
  return task.cancel_requested() && task.private_.cleanup_depth == 0 ? 1 : 0;
}

int32_t tulia_rt_coro_should_yield(const TuliaFrame* frame) {
  return Worker::current()->should_yield() || tulia_rt_coro_is_cancelled(frame) != 0 ? 1 : 0;
}

void tulia_rt_coro_yield(void) {
  on_task_yields();
  sync::give_way();
}

void tulia_rt_coro_cleanup_enter(TuliaFrame* frame) {
  ++unwrap(frame)->task->private_.cleanup_depth;
}

void tulia_rt_coro_cleanup_leave(TuliaFrame* frame) {
  --unwrap(frame)->task->private_.cleanup_depth;
}

void tulia_rt_coro_leave_cancelled(TuliaFrame* frame) {
  FrameHeader& header = *unwrap(frame);
  if (header.caller != nullptr)
    header.caller->callee_was_cancelled = 1;
  else
    header.task->private_.has_result = false;
}

int64_t tulia_rt_coro_run_main(TuliaFrame* frame, int64_t (*status_of)(void* result),
                               void* result) {
  return run_main_task(*unwrap(frame), status_of, result);
}

int32_t tulia_rt_tasks_finish(void) {
  return end_program() ? 1 : 0;
}

void tulia_rt_exit_wait_set(int64_t longest_ns, int64_t report_after_ns, int32_t detail) {
  set_exit_wait(ExitWait{.longest_ns = longest_ns,
                         .report_after_ns = report_after_ns,
                         .detail = static_cast<ExitDetail>(detail)});
}

// ---- Tasks ----

TuliaTask* tulia_rt_task_new(uint64_t result_size, uint64_t result_align, TuliaValueDtor dtor) {
  Task& task = new_task(result_size, result_align, dtor);
  // One before the return address lies inside the call, so it has the line of `cor`.
  task.private_.started_at = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
  return reinterpret_cast<TuliaTask*>(&task);
}

void* tulia_rt_task_result(TuliaTask* task) {
  return unwrap(task)->result();
}

void tulia_rt_task_start(TuliaTask* task, TuliaFrame* frame) {
  on_task_started();
  Task& started = *unwrap(task);
  Scheduler& scheduler = program_scheduler();
  started.set_first_function(*unwrap(frame), scheduler.settings().limits.stack_bytes);
  scheduler.submit(started, Placement::Next);
}

int32_t tulia_rt_task_is_done(const TuliaTask* task) {
  return unwrap(task)->is_done() ? 1 : 0;
}

void tulia_rt_task_request_cancel(TuliaTask* task) {
  unwrap(task)->request_cancel();
}

void tulia_rt_task_detach(TuliaTask* task) {
  unwrap(task)->detach();
}

int32_t tulia_rt_task_wait(TuliaTask* target, void* result) {
  return run_in_thread<JoinOperation, int32_t>(unwrap(target), result);
}
TULIA_DEFINE_IN_COROUTINE(tulia_rt_task_wait, JoinOperation, int32_t,
                          (TuliaTask * target, void* result), unwrap(target), result)

int32_t tulia_rt_task_done_within(TuliaTask* target, int64_t duration_ns) {
  return done_within_in_thread(*unwrap(target), duration_ns) ? 1 : 0;
}
TULIA_DEFINE_IN_COROUTINE(tulia_rt_task_done_within, DoneWithinOperation, int32_t,
                          (TuliaTask * target, int64_t duration_ns), unwrap(target), duration_ns)

void tulia_rt_task_drop(TuliaTask* target) {
  run_in_thread<DropOperation, Nothing>(unwrap(target));
}
TULIA_DEFINE_IN_COROUTINE(tulia_rt_task_drop, DropOperation, Nothing, (TuliaTask * target),
                          unwrap(target))

// ---- Channels ----

TuliaChan* tulia_rt_chan_new(int64_t capacity, uint64_t value_size, uint64_t value_align,
                             TuliaValueDtor dtor) {
  if (capacity < 0)
    tulia_rt_panic("RT0025", "the capacity of a channel is below 0");
  return reinterpret_cast<TuliaChan*>(
      &Channel::make(static_cast<std::size_t>(capacity), value_size, value_align, dtor));
}

void tulia_rt_chan_retain(TuliaChan* ch) {
  unwrap(ch)->add_reference();
}

void tulia_rt_chan_drop(TuliaChan* ch) {
  if (ch != nullptr)
    unwrap(ch)->drop_reference();
}

void tulia_rt_chan_close(TuliaChan* ch) {
  unwrap(ch)->close();
}

int32_t tulia_rt_chan_is_closed(TuliaChan* ch) {
  return unwrap(ch)->is_closed() ? 1 : 0;
}

int32_t tulia_rt_chan_try_recv(TuliaChan* ch, void* value) {
  return unwrap(ch)->receive_now(value) ? 1 : 0;
}

void tulia_rt_chan_send(TuliaChan* ch, void* value) {
  run_in_thread<SendOperation, Nothing>(unwrap(ch), value);
}
TULIA_DEFINE_IN_COROUTINE(tulia_rt_chan_send, SendOperation, Nothing, (TuliaChan * ch, void* value),
                          unwrap(ch), value)

int32_t tulia_rt_chan_recv(TuliaChan* ch, void* value) {
  return run_in_thread<ReceiveOperation, int32_t>(unwrap(ch), value);
}
TULIA_DEFINE_IN_COROUTINE(tulia_rt_chan_recv, ReceiveOperation, int32_t,
                          (TuliaChan * ch, void* value), unwrap(ch), value)

int32_t tulia_rt_select(void* arms, uint32_t count, int32_t mode, int64_t timeout_ns) {
  return select_in_thread(static_cast<SelectArm*>(arms), count, mode, timeout_ns);
}
TULIA_DEFINE_IN_COROUTINE(tulia_rt_select, SelectOperation, int32_t,
                          (void* arms, uint32_t count, int32_t mode, int64_t timeout_ns),
                          static_cast<SelectArm*>(arms), count, mode, timeout_ns)

// ---- Time ----

void tulia_rt_time_sleep(int64_t duration_ns) {
  sleep_in_thread(duration_ns);
}
TULIA_DEFINE_IN_COROUTINE(tulia_rt_time_sleep, SleepOperation, Nothing, (int64_t duration_ns),
                          duration_ns)

// ---- Locks ----

TuliaMutex* tulia_rt_mutex_new(void) {
  return reinterpret_cast<TuliaMutex*>(new Mutex);
}

int64_t tulia_rt_mutex_lock(TuliaMutex* m, int64_t waits_since) {
  return run_in_thread<LockOperation, int64_t>(unwrap(m), waits_since);
}
TULIA_DEFINE_IN_COROUTINE(tulia_rt_mutex_lock, LockOperation, int64_t,
                          (TuliaMutex * m, int64_t waits_since), unwrap(m), waits_since)

int32_t tulia_rt_mutex_try_lock(TuliaMutex* m) {
  return unwrap(m)->try_acquire() ? 1 : 0;
}

int32_t tulia_rt_mutex_try_lock_fast(TuliaMutex* m) {
  return unwrap(m)->try_acquire_fast() ? 1 : 0;
}

void tulia_rt_mutex_unlock(TuliaMutex* m) {
  unwrap(m)->release();
}

void tulia_rt_mutex_drop(TuliaMutex* m) {
  if constexpr (kChecksLockOrder)
    program_lock_order().forget(unwrap(m));
  delete unwrap(m);
}

TuliaRwLock* tulia_rt_rwlock_new(void) {
  return reinterpret_cast<TuliaRwLock*>(new RwLock);
}

void tulia_rt_rwlock_read(TuliaRwLock* l) {
  run_in_thread<RwLockOperation<Access::Read>, Nothing>(unwrap(l));
}
TULIA_DEFINE_IN_COROUTINE(tulia_rt_rwlock_read, RwLockOperation<Access::Read>, Nothing,
                          (TuliaRwLock * l), unwrap(l))

int32_t tulia_rt_rwlock_try_read_fast(TuliaRwLock* l) {
  return unwrap(l)->try_acquire_fast(Access::Read) ? 1 : 0;
}

int64_t tulia_rt_rwlock_write(TuliaRwLock* l, int64_t waits_since) {
  return run_in_thread<RwLockOperation<Access::Write>, int64_t>(unwrap(l), waits_since);
}
TULIA_DEFINE_IN_COROUTINE(tulia_rt_rwlock_write, RwLockOperation<Access::Write>, int64_t,
                          (TuliaRwLock * l, int64_t waits_since), unwrap(l), waits_since)

int32_t tulia_rt_rwlock_try_write_fast(TuliaRwLock* l) {
  return unwrap(l)->try_acquire_fast(Access::Write) ? 1 : 0;
}

void tulia_rt_rwlock_end_read(TuliaRwLock* l) {
  unwrap(l)->release(Access::Read);
}

void tulia_rt_rwlock_end_write(TuliaRwLock* l) {
  unwrap(l)->release(Access::Write);
}

void tulia_rt_rwlock_drop(TuliaRwLock* l) {
  if constexpr (kChecksLockOrder)
    program_lock_order().forget(unwrap(l));
  delete unwrap(l);
}

TuliaSemaphore* tulia_rt_sem_new(int64_t permits) {
  return reinterpret_cast<TuliaSemaphore*>(new Semaphore(permits));
}

int64_t tulia_rt_sem_acquire(TuliaSemaphore* s, int64_t waits_since) {
  return run_in_thread<AcquireOperation, int64_t>(unwrap(s), waits_since);
}
TULIA_DEFINE_IN_COROUTINE(tulia_rt_sem_acquire, AcquireOperation, int64_t,
                          (TuliaSemaphore * s, int64_t waits_since), unwrap(s), waits_since)

int32_t tulia_rt_sem_try_acquire(TuliaSemaphore* s) {
  return unwrap(s)->try_acquire() ? 1 : 0;
}

void tulia_rt_sem_release(TuliaSemaphore* s) {
  unwrap(s)->release();
}

void tulia_rt_sem_drop(TuliaSemaphore* s) {
  delete unwrap(s);
}

TuliaWaitGroup* tulia_rt_wg_new(void) {
  return reinterpret_cast<TuliaWaitGroup*>(new WaitGroup);
}

void tulia_rt_wg_add(TuliaWaitGroup* wg, int64_t delta) {
  unwrap(wg)->add(delta);
}

void tulia_rt_wg_done(TuliaWaitGroup* wg) {
  unwrap(wg)->add(-1);
}

void tulia_rt_wg_wait(TuliaWaitGroup* wg) {
  run_in_thread<WaitGroupOperation, Nothing>(unwrap(wg));
}
TULIA_DEFINE_IN_COROUTINE(tulia_rt_wg_wait, WaitGroupOperation, Nothing, (TuliaWaitGroup * wg),
                          unwrap(wg))

void tulia_rt_wg_drop(TuliaWaitGroup* wg) {
  delete unwrap(wg);
}

} // extern "C"
/// @endcond
