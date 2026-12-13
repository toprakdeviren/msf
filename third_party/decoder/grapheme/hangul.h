/**
 * @file hangul.h
 * @brief Hangul syllable arithmetic (Unicode §3.12), one owner.
 *
 * The 11 172 precomposed syllables U+AC00..U+D7A3 are computed, not listed:
 * S = SBase + (L index * VCount + V index) * TCount + T index. Header-only and
 * dependency-free so the standalone grapheme module can carry it;
 * normalization (hangul.c: decompose / compose), character names and the
 * grapheme property accessor all use these.
 */
#ifndef DECODER_HANGUL_H
#define DECODER_HANGUL_H

#include <stdbool.h>
#include <stdint.h>

#define HANGUL_S_BASE 0xAC00
#define HANGUL_L_BASE 0x1100
#define HANGUL_V_BASE 0x1161
#define HANGUL_T_BASE 0x11A7
#define HANGUL_L_COUNT 19
#define HANGUL_V_COUNT 21
#define HANGUL_T_COUNT 28
#define HANGUL_N_COUNT (HANGUL_V_COUNT * HANGUL_T_COUNT)
#define HANGUL_S_COUNT (HANGUL_L_COUNT * HANGUL_N_COUNT)

/** cp is a precomposed syllable. */
static inline bool hangul_is_syllable(uint32_t cp) {
    return cp >= HANGUL_S_BASE && cp < HANGUL_S_BASE + HANGUL_S_COUNT;
}

/** A precomposed syllable without a trailing consonant (LV; else LVT). cp
 *  must satisfy hangul_is_syllable(): the arithmetic does not check it. */
static inline bool hangul_syllable_is_lv(uint32_t cp) {
    return (cp - HANGUL_S_BASE) % HANGUL_T_COUNT == 0;
}

#endif /* DECODER_HANGUL_H */
