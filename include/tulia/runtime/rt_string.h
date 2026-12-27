/// @file
/// @brief Growth of `String`, text of values, and output.
///
/// The functions that append take the `String` behind a format buffer: the struct `std.core.FmtBuf`
/// has no other field.

#ifndef TULIA_RUNTIME_RT_STRING_H
#define TULIA_RUNTIME_RT_STRING_H

#include "tulia/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Moves the text of a String to a larger block.
/// @param out String to grow.
/// @param min_cap Bytes that must fit; more memory than that is taken, so that appending little by
///   little copies each byte only a few times.
void tulia_rt_string_grow(TuliaString* out, uint64_t min_cap);

/// @brief Fills up what was written last to the width of @p spec.
/// @param out Text.
/// @param start Length of the text before the value was written.
/// @param spec Width, alignment, and fill character.
void tulia_rt_fmt_pad(TuliaString* out, uint64_t start, const TuliaFmtSpec* spec);

/// @brief Appends a signed integer.
/// @param out Receives the text.
/// @param value Number.
/// @param spec How to show it.
void tulia_rt_fmt_i64(TuliaString* out, int64_t value, const TuliaFmtSpec* spec);

/// @brief Appends an unsigned integer.
/// @param out Receives the text.
/// @param value Number.
/// @param spec How to show it.
void tulia_rt_fmt_u64(TuliaString* out, uint64_t value, const TuliaFmtSpec* spec);

/// @brief Appends a floating-point number.
/// @param out Receives the text.
/// @param value Number.
/// @param spec How to show it, or null for the fewest digits that read back as the same number.
void tulia_rt_fmt_f64(TuliaString* out, double value, const TuliaFmtSpec* spec);

/// @brief The same for an `f32`, which needs fewer digits.
/// @param out Receives the text.
/// @param value Number.
/// @param spec How to show it, or null for the fewest digits that read back as the same number.
void tulia_rt_fmt_f32(TuliaString* out, float value, const TuliaFmtSpec* spec);

/// @brief Appends a `bigint`.
/// @param out Receives the text.
/// @param value Number.
/// @param spec How to show it, or null.
void tulia_rt_fmt_bigint(TuliaString* out, const TuliaBigInt* value, const TuliaFmtSpec* spec);

/// @brief Appends a `bigrat` as `p` or `p/q`.
/// @param out Receives the text.
/// @param value Number.
/// @param spec How to show it, or null.
void tulia_rt_fmt_bigrat(TuliaString* out, const TuliaBigRat* value, const TuliaFmtSpec* spec);

/// @brief Appends a `bigfloat` as a decimal number.
/// @param out Receives the text.
/// @param value Number.
/// @param spec How to show it, or null.
void tulia_rt_fmt_bigfloat(TuliaString* out, const TuliaBigFloat* value, const TuliaFmtSpec* spec);

/// @brief Appends a text as a string literal.
/// @param out Receives the text.
/// @param ptr UTF-8 bytes.
/// @param len Number of bytes.
void tulia_rt_fmt_str_repr(TuliaString* out, const char* ptr, int64_t len)
    TULIA_ACCESS(read_only, 2, 3);

/// @brief Appends a character as a character literal.
/// @param out Receives the text.
/// @param codepoint Unicode scalar value.
void tulia_rt_fmt_char_repr(TuliaString* out, uint32_t codepoint);

/// @brief Appends an address, such as `0x7f00`.
/// @param out Receives the text.
/// @param ptr Address; may be null.
void tulia_rt_fmt_ptr(TuliaString* out, const void* ptr);

/// @brief Appends what an `Any` holds.
/// @param out Receives the text.
/// @param desc Type of the content; null for an empty `Any`.
/// @param data Content or its box, as in TuliaAny.
/// @param repr Non-zero to write it as in a program.
void tulia_rt_fmt_any(TuliaString* out, const TuliaTypeDesc* desc, void* data, int32_t repr);

/// @brief Stops the program.
/// @param text Message; its memory is released.
/// @param code Run-time error code, such as `"RT0014"`.
void tulia_rt_fmt_panic(TuliaString* text, const char* code);

/// @brief Makes an empty text for tulia_rt_print_end(), with the memory that the last one left.
/// @param out Receives the text.
void tulia_rt_print_begin(TuliaString* out);

/// @brief Writes a text to stdout or stderr in one piece.
///
/// Stdout has a buffer, which is written when it is full, when the program ends or stops, and
/// before it reads stdin. On a terminal it is written at once.
/// @param text Text; left empty and without memory.
/// @param newline Non-zero to add a line break.
/// @param to_stderr Non-zero for stderr, which is never buffered.
void tulia_rt_print_end(TuliaString* text, int32_t newline, int32_t to_stderr);

/// @brief Writes what is in the buffer of stdout.
/// @return 0, or the negated `errno` of the failure.
int32_t tulia_rt_stdout_flush(void);

/// @brief Writes what is in the buffer of stdout when `main` has ended but coroutines still run: a
///        signal may end the program before its last flush.
///
/// Does nothing while another thread prints. That one may be stuck, and must not keep the program
/// from ending. Stops with RT0018 when writing fails.
void tulia_rt_stdout_flush_if_free(void);

/// @brief Writes what is in the buffer of stdout at the end of a program, which stops with RT0018
///        when that fails.
void tulia_rt_stdout_finish(void);

/// @brief Writes the buffer of stdout in a signal handler that stops the program. Takes no lock,
///        since the program may have it.
void tulia_rt_stdout_rescue(void);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // TULIA_RUNTIME_RT_STRING_H
