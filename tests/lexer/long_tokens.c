/*
 * long_tokens.c
 *
 * Swift tokens a million bytes long, lexed on a small stack (256 KiB): each must lex as the
 * same token ten units long does (the same kinds, forms, flags and diagnostics), and the
 * engine must not stop. The rules these tokens reach go through the matcher (match.c), whose
 * depth once grew with the token, and whose
 * step limit once dropped a rule silently (the
 * operator with a comment's end in it).
 *
 * Prints `ok   long tokens (CASE)` or `FAIL long tokens (CASE)` for each case.
 */

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "msf/lexer.h"
#include "msf/swift.gen.h"

/* A source: before, `unit` repeated, middle, `unit` repeated again (when `twice`), after. */
typedef struct {
    const char *name;
    const char *before;
    const char *unit;
    const char *middle;
    bool twice;
    const char *after;
} LongToken;

static const LongToken cases[] = {
    { .name = "operator with */", .before = "let x = 1 ", .unit = "+", .middle = "",
      .after = "*/+ 2\n" },
    { .name = "operator", .before = "let x = 1 ", .unit = "+", .middle = "", .after = " 2\n" },
    { .name = "dot operator", .before = "let x = 1 ", .unit = ".+", .middle = "",
      .after = " 2\n" },
    { .name = "backtick name", .before = "let x = `", .unit = "a", .middle = "",
      .after = "`\n" },
    { .name = "hex digits, a bad one", .before = "let x = 0x", .unit = "1_", .middle = "",
      .after = "g\n" },
    { .name = "exponent", .before = "let x = 1", .unit = "_1", .middle = "", .after = "e_\n" },
    { .name = "curly quotes", .before = "let x = \xE2\x80\x9C", .unit = "a", .middle = "",
      .after = "\xE2\x80\x9D\n" },
    { .name = "raw string", .before = "let x = ", .unit = "#", .middle = "\"a\"", .twice = true,
      .after = "\n" },
    { .name = "multi-line raw opener, a long line", .before = "let x = #\"\"\"", .unit = "a",
      .middle = "", .after = "\n\"\"\"#\n" },
};

enum {
    SHORT_COUNT = 10,
    LONG_COUNT = 1000000,
    STACK_BYTES = 256 * 1024
};

/* A source to lex, and what lexing it gave. */
typedef struct {
    const uint8_t *text;
    uint32_t length;
    MsfLexerResult result;
} Lexing;

static void *lex(void *context) {
    Lexing *lexing = context;

    msf_lexer_run(&msf_lexer_tables_swift, lexing->text, lexing->length, &lexing->result);
    return NULL;
}

/* Copies `text` to `at`; returns the place after it. */
static char *append(char *at, const char *text) {
    size_t length = strlen(text);

    memcpy(at, text, length);
    return at + length;
}

/* The case's source with `count` units. NULL when memory runs out. */
static char *source_of(const LongToken *token, size_t count, uint32_t *length) {
    size_t unit_length = strlen(token->unit);
    size_t units = token->twice ? 2 * count : count;
    size_t total = strlen(token->before) + unit_length * units + strlen(token->middle) +
                   strlen(token->after);

    char *source = malloc(total + 1);

    if (source == NULL) {
        return NULL;
    }

    char *at = append(source, token->before);

    for (size_t index = 0; index < count; index++) {
        at = append(at, token->unit);
    }

    at = append(at, token->middle);

    for (size_t index = 0; token->twice && index < count; index++) {
        at = append(at, token->unit);
    }

    at = append(at, token->after);
    *at = '\0';

    *length = (uint32_t)total;
    return source;
}

/*
 * Lexes the case's source with `count` units on a thread whose stack is STACK_BYTES. False
 * when the source or the thread cannot be made; otherwise *text is the source, to free.
 */
static bool lex_case(const LongToken *token, size_t count, char **text, MsfLexerResult *result) {
    uint32_t length = 0;
    char *source = source_of(token, count, &length);

    if (source == NULL) {
        return false;
    }

    Lexing lexing = {
        .text = (const uint8_t *)source,
        .length = length
    };

    pthread_attr_t attributes;
    pthread_t thread;

    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, STACK_BYTES);

    bool started = pthread_create(&thread, &attributes, lex, &lexing) == 0;

    pthread_attr_destroy(&attributes);

    if (!started) {
        free(source);
        return false;
    }

    pthread_join(thread, NULL);

    *text = source;
    *result = lexing.result;
    return true;
}

/* Whether the long source lexed as the short one: the same tokens and diagnostics, longer. */
static bool same_shape(const MsfLexerResult *short_result, const MsfLexerResult *long_result) {
    bool whole = long_result->internal_error == MSF_LEXER_NOT_STOPPED &&
                 !long_result->out_of_memory;

    if (!whole || long_result->ntoks != short_result->ntoks ||
        long_result->ndiags != short_result->ndiags) {
        return false;
    }

    for (size_t index = 0; index < short_result->ntoks; index++) {
        const MsfLexerToken *short_token = &short_result->toks[index];
        const MsfLexerToken *long_token = &long_result->toks[index];

        if (short_token->kind != long_token->kind || short_token->form != long_token->form ||
            short_token->flags != long_token->flags) {
            return false;
        }
    }

    for (size_t index = 0; index < short_result->ndiags; index++) {
        if (short_result->diags[index].diag != long_result->diags[index].diag) {
            return false;
        }
    }

    return true;
}

int main(void) {
    int failed = 0;

    for (size_t index = 0; index < sizeof cases / sizeof cases[0]; index++) {
        const LongToken *token = &cases[index];
        char *short_text = NULL;
        char *long_text = NULL;
        MsfLexerResult short_result = {0};
        MsfLexerResult long_result = {0};

        bool lexed_short = lex_case(token, SHORT_COUNT, &short_text, &short_result);
        bool lexed_long = lexed_short && lex_case(token, LONG_COUNT, &long_text, &long_result);

        bool ok = lexed_long && short_result.internal_error == MSF_LEXER_NOT_STOPPED &&
                  same_shape(&short_result, &long_result);

        printf("%s long tokens (%s)\n", ok ? "ok  " : "FAIL", token->name);
        failed |= !ok;

        msf_lexer_free(&short_result);
        msf_lexer_free(&long_result);
        free(short_text);
        free(long_text);
    }

    return failed;
}
