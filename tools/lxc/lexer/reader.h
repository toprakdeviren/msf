/*
 * reader.h
 *
 * The tokens of a .lx text, and the cursor parse.c reads them with.
 *
 * There is no hand-written lexer: tokenize cuts the text with the engine (src/lexer/) running
 * lx.lx's tables (tools/lxc/boot/lx.gen.c, which lxc made from spec/formats/lx.lx). The
 * format's words (`mode`, `push`, `when` …) are names that carry their id (LXKW_*): a reader
 * compares the id, never the spelling. Every word is contextual: where a name is expected, a
 * word is a name (`class` declares a class at a line's start, and is a plain name elsewhere).
 *
 *   tokenize                    the text into tokens
 *   peek, peek_second, next     the cursor
 *   at_top                      whether the next token starts a declaration (column 0)
 *   is_keyword, is_punct        what a token is
 *   read_name, expect_punct,
 *   expect_keyword              a token that must be there, or the spec's error
 *   read_declared_name,
 *   check_declared_name         a declared name (no '.', which separates kind.form.flag)
 *   read_generated_name,
 *   check_generated_name        a declared name that becomes part of a C name
 *   fail_at                     the spec's error at a token: `file:line:column: message`
 *
 * An error in the spec ends the program (die, common/util.h): lxc is a host program.
 */

#ifndef LX_READER_H
#define LX_READER_H

#include <stdbool.h>
#include <stdint.h>

#include "lx.gen.h"
#include "common/util.h"

struct Spec;


/* What a token of a .lx text is (lx.lx's token kinds). */
typedef enum {
    TOKEN_END,          /* the end of the text */
    TOKEN_NAME,         /* a name, or one of the format's words (SpecToken.keyword) */
    TOKEN_STRING,       /* a quoted string, '…' or "…" */
    TOKEN_CODE_POINT,   /* U+XXXX */
    TOKEN_BYTE,         /* 0xNN */
    TOKEN_NUMBER,       /* a decimal number */
    TOKEN_PUNCT,        /* everything else: `->`, `..`, `=`, `,`, `(` … */
} SpecTokenKind;


typedef struct {
    SpecTokenKind kind;

    /* The text, in the source (a string's without its quotes; the end's is empty). */
    const char *text;
    uint32_t length;

    /* TOKEN_CODE_POINT, TOKEN_BYTE, TOKEN_NUMBER: the number, in its domain (tokenize): a
       Unicode scalar, at most 0xFF, at most INT32_MAX. */
    uint32_t value;

    /* TOKEN_NAME: the word's id (LXKW_*), or -1 for a plain name. */
    int keyword;

    int line;
    int column;         /* from 0 */
    bool starts_line;   /* the first token on its line */
} SpecToken;


/*
 * A text being read: its tokens and the cursor. `spec` is the spec the text fills (parse.c).
 * The last token is always TOKEN_END, and the cursor never moves past it.
 */
typedef struct {
    struct Spec *spec;
    const char *file;
    VEC(SpecToken) tokens;
    size_t position;
} Reader;


/* The text cut into tokens, appended to reader->tokens; exits when the engine cannot lex it,
   on an unterminated quote or ill-formed UTF-8, and on a value out of its domain: a code point
   that is no Unicode scalar (over U+10FFFF, or U+D800..U+DFFF), a byte over 0xFF, a number
   over 2147483647 (INT32_MAX). */
void tokenize(Reader *reader, const char *text);

/* The spec's error at a token (`file:line:column: message (at 'text')`); does not return. */
__attribute__((noreturn, format(printf, 3, 4))) void fail_at(const Reader *reader,
                                                             const SpecToken *token,
                                                             const char *format, ...);

/* The next token, not taken. */
SpecToken *peek(Reader *reader);

/* The token after the next one, not taken (the next one at the end). */
SpecToken *peek_second(Reader *reader);

/* The next token, taken (the end stays the next token). */
SpecToken *next(Reader *reader);

/* Whether the next token starts a declaration: the first on its line, at column 0; or the
   end. */
bool at_top(Reader *reader);

bool is_keyword(const SpecToken *token, int keyword);
bool is_punct(const SpecToken *token, const char *punct);

/* A word's spelling (LXKW_*), for messages. */
const char *keyword_name(int keyword);

/* The next token, a name (a word too): its text, copied. Fails if it is not a name. */
char *read_name(Reader *reader);

/* A declared name (a class, pattern, form, flag, mode, capture, …; WHAT says which), read at
   TOKEN: fails when it contains '.', which separates `kind.form.flag` in references. */
void check_declared_name(const Reader *reader, const SpecToken *token, const char *what,
                         const char *name);

/* The next token, a declared name (check_declared_name): its text, copied. */
char *read_declared_name(Reader *reader, const char *what);

/* A declared name that becomes part of a C name (a token kind's PREFIXK_NAME, a keyword's,
   a diagnostic's; WHAT says which), read at TOKEN: fails unless it can be
   (generated_name_problem: letters, digits and '_', not _COUNT or _NONE). */
void check_generated_name(const Reader *reader, const SpecToken *token, const char *what,
                          const char *name);

/* The next token, a name that becomes part of a C name (check_generated_name): its text,
   copied. */
char *read_generated_name(Reader *reader, const char *what);

/* The next token, which must be the punctuation, or the word. */
void expect_punct(Reader *reader, const char *punct);
void expect_keyword(Reader *reader, int keyword);

#endif
