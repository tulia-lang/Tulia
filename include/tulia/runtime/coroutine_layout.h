/// @file
/// @brief Places and numbers that compiled coroutines and the runtime agree on.
///
/// Compiled code sets a few fields of frames and tasks itself, because a call into the runtime at
/// every call of a coroutine function would cost more than the call. Everything else goes through
/// the functions of `rt_coro.h`. The runtime checks each number here against its own structures
/// when it is compiled, so a change on one side only does not build.
#ifndef TULIA_RUNTIME_COROUTINE_LAYOUT_H
#define TULIA_RUNTIME_COROUTINE_LAYOUT_H

/// The places depend on the size of a pointer, `P`: the compiler puts in that of its target, and
/// the runtime its own.

/// @name Head of each frame, in bytes from its start
/// @{
#define TULIA_FRAME_HANDLE 0                   ///< What resumes and destroys the frame.
#define TULIA_FRAME_CALLER(P) (P)              ///< Frame of the calling function, or null.
#define TULIA_FRAME_TASK(P) (2 * (P))          ///< The task that it runs in.
#define TULIA_FRAME_FUNCTION_NAME(P) (3 * (P)) ///< Name of the function, for reports.
#define TULIA_FRAME_CALLEE_WAS_CANCELLED(P)                                                        \
  (4 * (P))                                       ///< Whether the function it called was cancelled.
#define TULIA_FRAME_CALL_LINE(P) (4 * (P) + 4)    ///< Line of the call that is running.
#define TULIA_FRAME_HEADER_BYTES(P) (4 * (P) + 8) ///< Size of all of these.
#define TULIA_FRAME_HEADER_ALIGN 8                ///< Alignment of all of these.
/// @}

/// @name Start of a task
/// @{
#define TULIA_TASK_FRAME 0            ///< The frame to run next.
#define TULIA_TASK_STOP_REASON(P) (P) ///< Why the last one gave control back.
/// @}

/// @name Why a function gives control back, for TULIA_TASK_STOP_REASON
/// @{
#define TULIA_STOP_SWITCH_FRAME 1 ///< To call a function, or to return to its caller.
#define TULIA_STOP_YIELDS 2       ///< To let others run.
#define TULIA_STOP_ENDS 3         ///< The task has ended.
/// @}

/// Room that a function keeps in its frame for one operation that may wait.
#define TULIA_WAIT_OPERATION_BYTES 128
/// Alignment of that room.
#define TULIA_WAIT_OPERATION_ALIGN 16

/// @name One arm of a `select`, in bytes from its start
/// @{
#define TULIA_SELECT_ARM_VALUE(P) (2 * (P) + 8)      ///< Where the value is, or goes.
#define TULIA_SELECT_ARM_SUCCEEDED(P) (2 * (P) + 21) ///< Whether a value was sent or received.
#define TULIA_SELECT_ARM_CHANNEL(P) (2 * (P) + 24)   ///< The channel.
#define TULIA_SELECT_ARM_IS_SEND(P) (3 * (P) + 24)   ///< 1 to send, 0 to receive.
/// Size of an arm: what is in it, rounded up to its alignment.
#define TULIA_SELECT_ARM_BYTES(P) ((3 * (P) + 32 + 7) / 8 * 8)
#define TULIA_SELECT_ARM_ALIGN 8 ///< Alignment of an arm.
/// @}

#endif // TULIA_RUNTIME_COROUTINE_LAYOUT_H
