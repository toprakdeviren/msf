/*
 * locate.c
 *
 * msf_lexer_locate with the Swift tables: a position's line and column come from the line
 * starts the run kept (MsfLexerResult.line_starts), counted by the cursor that gives the tokens
 * theirs. So every token is where msf_lexer_locate says its position is, before and after
 * msf_lexer_significant; a position between the CR and the LF of a CRLF is on the line before
 * it; the end of the source is located too. Once a second count from byte 0 for each call
 *.
 *
 * Prints `ok   locate (CASE)` or `FAIL locate (CASE): …` for each case.
 */

#include <stdio.h>
#include <string.h>

#include "msf/lexer.h"
#include "msf/swift.gen.h"

/* Line breaks of every kind, a multi-line string and a block comment across lines, ill-formed
   UTF-8 (a lexer diagnostic) and a token that ends the source without a line break. */
static const char mixed_source[] =
    "let a = 1\r\n"
    "let b = \"\"\"\r\n"
    "  x\ry\n"
    "  \"\"\"\n"
    "/* one\r\n two */ let c = caf\xE9\r"
    "\r\n"
    "let d = 2";

/* A place a position must have. */
typedef struct {
    uint32_t position;
    uint32_t line;
    uint32_t column;
} Place;

/* "a\r\nb\rc\nd": each kind of line break, and every position up to the end. */
static const char breaks_source[] = "a\r\nb\rc\nd";

static const Place breaks_places[] = {
    { 0, 1, 1 }, { 1, 1, 2 }, { 2, 1, 3 }, { 3, 2, 1 }, { 4, 2, 2 },
    { 5, 3, 1 }, { 6, 3, 2 }, { 7, 4, 1 }, { 8, 4, 2 },
};

/* A source that ends with a line break: its end is the first column of the line after it. */
static const char trailing_source[] = "x\r\n";

static const Place trailing_places[] = {
    { 0, 1, 1 }, { 1, 1, 2 }, { 2, 1, 3 }, { 3, 2, 1 },
};


static void lex(const char *source, MsfLexerResult *result) {
    msf_lexer_run(&msf_lexer_tables_swift, (const uint8_t *)source, (uint32_t)strlen(source),
                  result);
}


/* Whether every token of the result is where msf_lexer_locate puts its position; says the
   first that is not. */
static bool tokens_are_located(const char *name, const MsfLexerResult *result) {
    for (size_t index = 0; index < result->ntoks; index++) {
        const MsfLexerToken *token = &result->toks[index];
        uint32_t line = 0;
        uint32_t column = 0;

        msf_lexer_locate(result, token->pos, &line, &column);

        if (line != token->line || column != token->col) {
            printf("FAIL locate (%s): token %zu at pos=%u is %u:%u, located %u:%u\n", name, index,
                   token->pos, token->line, token->col, line, column);
            return false;
        }
    }

    printf("ok   locate (%s)\n", name);
    return true;
}


/* Whether each position is at its place; says the first that is not. */
static bool places_are_located(const char *name, const char *source, const Place *places,
                               size_t count) {
    MsfLexerResult result;
    bool ok = true;

    lex(source, &result);

    for (size_t index = 0; index < count && ok; index++) {
        const Place *place = &places[index];
        uint32_t line = 0;
        uint32_t column = 0;

        msf_lexer_locate(&result, place->position, &line, &column);

        if (line != place->line || column != place->column) {
            printf("FAIL locate (%s): pos=%u located %u:%u, not %u:%u\n", name, place->position,
                   line, column, place->line, place->column);
            ok = false;
        }
    }

    if (ok) {
        printf("ok   locate (%s)\n", name);
    }

    msf_lexer_free(&result);
    return ok;
}


int main(void) {
    MsfLexerResult result;
    bool ok = true;

    lex(mixed_source, &result);

    if (result.ndiags == 0 || result.internal_error != MSF_LEXER_NOT_STOPPED ||
        result.out_of_memory) {
        printf("FAIL locate (mixed source): expected a diagnostic and a whole run\n");
        ok = false;
    }

    ok &= tokens_are_located("every token, trivia too", &result);

    msf_lexer_significant(&msf_lexer_tables_swift, (const uint8_t *)mixed_source, &result);
    ok &= tokens_are_located("after msf_lexer_significant", &result);

    msf_lexer_free(&result);

    ok &= places_are_located("LF, CR, CRLF", breaks_source, breaks_places,
                             sizeof breaks_places / sizeof breaks_places[0]);
    ok &= places_are_located("the end after a CRLF", trailing_source, trailing_places,
                             sizeof trailing_places / sizeof trailing_places[0]);

    /* Calling msf_lexer_significant a second time is a no-op and preserves `nl` flags. */
    static const char nl_source[] = "a\nb\n// c\nd";
    MsfLexerResult sig_result;

    lex(nl_source, &sig_result);
    msf_lexer_significant(&msf_lexer_tables_swift, (const uint8_t *)nl_source, &sig_result);

    size_t ntoks_first = sig_result.ntoks;
    uint8_t first_nls[16] = { 0 };

    for (size_t index = 0; index < ntoks_first && index < 16; index++) {
        first_nls[index] = sig_result.toks[index].nl;
    }

    msf_lexer_significant(&msf_lexer_tables_swift, (const uint8_t *)nl_source, &sig_result);

    bool sig_same = sig_result.ntoks == ntoks_first && ntoks_first >= 4 && first_nls[1] == 1 &&
                    first_nls[2] == 1;

    for (size_t index = 0; index < ntoks_first && index < 16 && sig_same; index++) {
        if (sig_result.toks[index].nl != first_nls[index]) {
            sig_same = false;
        }
    }

    if (sig_same) {
        printf("ok   significant (idempotent)\n");
    } else {
        printf("FAIL significant (idempotent): second call altered tokens or nl flags\n");
        ok = false;
    }

    msf_lexer_free(&sig_result);

    /* A source length past MSF_LEXER_MAX_SOURCE stops immediately without reading source. */
    MsfLexerResult too_large;

    msf_lexer_run(&msf_lexer_tables_swift, NULL, UINT32_MAX, &too_large);

    if (too_large.internal_error == MSF_LEXER_STOPPED_TOO_LARGE && too_large.ntoks == 0) {
        printf("ok   source length limit (MSF_LEXER_STOPPED_TOO_LARGE)\n");
    } else {
        printf("FAIL source length limit: internal_error=%u ntoks=%zu\n",
               too_large.internal_error, too_large.ntoks);
        ok = false;
    }

    msf_lexer_free(&too_large);

    return ok ? 0 : 1;
}
