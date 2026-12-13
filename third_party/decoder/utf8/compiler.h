/**
 * Compiler hints shared by every layer: branch prediction and inlining.
 *
 * The one definition of LIKELY / UNLIKELY, ALWAYS_INLINE and NOINLINE. It depends on nothing, so the
 * standalone modules (utf8, grapheme) carry it in their file lists. SIMD
 * dispatch is simd.h's business; include this header, not simd.h, when only
 * the hints are needed.
 */

#ifndef DECODER_COMPILER_H
#define DECODER_COMPILER_H

#if defined(__GNUC__) || defined(__clang__)
#define LIKELY(x) __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define ALWAYS_INLINE inline __attribute__((always_inline))
#define NOINLINE __attribute__((noinline))
#else
#define LIKELY(x) (x)
#define UNLIKELY(x) (x)
#define ALWAYS_INLINE inline
#define NOINLINE
#endif

#endif /* DECODER_COMPILER_H */
