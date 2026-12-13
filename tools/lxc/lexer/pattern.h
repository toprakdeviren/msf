/*
 * pattern.h
 *
 * Class expressions and pattern trees, as a .lx file writes them.
 *
 *   ClassExpr  a class written as steps: `letter, digit except '_'`
 *   Pattern    a pattern tree: literals, classes, byte ranges, sequences, alternatives,
 *              repeats, references to named patterns, captures, counted repeats, `without`
 *
 * parse.c builds them, compile.c resolves their names and classes, automaton.c turns them
 * into automata, lower.c writes the ones the matcher needs into the tables (MsfLexerPat).
 *
 * A field that the tables also have keeps the tables' name (kids, nkids, blo, bhi, min, max,
 * slot, count_kind: src/internal/msf/lexer_tables.h), so the two read side by side in lower.c.
 */

#ifndef LX_PATTERN_H
#define LX_PATTERN_H

#include "cpset.h"
#include "msf/lexer_tables.h"
#include "common/util.h"


/* ============================================================
 * CLASS EXPRESSIONS
 * ============================================================ */

/* One item of a class step: a class's name, the word `scalar`, or a range lo..hi. */
typedef struct {
    bool is_name;
    bool is_scalar; /* every scalar value */
    uint32_t lo, hi;
    char *name;
} ClassItem;


/* A step of a class expression: its items added, or removed with `except`. */
typedef struct {
    bool remove;
    VEC(ClassItem) items;
} ClassStep;


/* A class expression: its steps, applied in the order written. */
typedef struct {
    VEC(ClassStep) steps;
    int line;
} ClassExpr;


/* ============================================================
 * PATTERNS
 * ============================================================ */

/* The parser adds two unresolved forms to the runtime's PKind. */
enum { P_REF = 9, P_ANY = 12 };

typedef struct Pattern Pattern;

struct Pattern {
    int kind; /* PKind, P_REF or P_ANY */
    int line;

    /* P_LIT: the bytes, exactly. */
    uint8_t *bytes;
    uint32_t nbytes;

    /* P_CLASS: a class written inline (resolved into own_set), and the set the class is. */
    ClassExpr *class_expr;
    CpSet own_set;
    const CpSet *set;

    /* P_BYTES: one byte between blo and bhi. */
    uint8_t blo, bhi;

    /* P_SEQ, P_ALT: the kids; P_STAR, P_PLUS, P_OPT, P_REP: the one repeated. */
    Pattern **kids;
    uint32_t nkids;

    /* P_REP: between min and max repeats, min <= max; max -1: `n..`, no bound. A written
       count is at most INT32_MAX (reader.c), never -1. */
    int min, max;

    /* P_REF: the named pattern; P_CAPTURE: the capture; P_PARAMREP: the parameter, or #capture. */
    char *name;

    /* P_REF, once resolved: the pattern it names. */
    Pattern *target;

    /* P_CAPTURE: its slot in the rule. P_PARAMREP: a mode parameter's index (count_kind 0)
       or a capture's slot (count_kind 1: the repeat counts the capture's length). */
    int slot;
    int count_kind;
};

#endif
