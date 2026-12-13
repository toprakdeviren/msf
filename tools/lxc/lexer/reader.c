/*
 * reader.c
 *
 * The tokens of a .lx text (tokenize), and the cursor over them (reader.h).
 *
 * The text is cut by the engine with lx.lx's tables; each engine token becomes a SpecToken:
 * its kind, its text, and the number a code point, a byte or a number spells.
 */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "msf/lexer.h"
#include "reader.h"


/* ============================================================
 * TOKENS
 * ============================================================ */

/*
 * The largest number a decimal may spell. Every decimal of a .lx is a count, an offset, a guard's
 * number, a mode's argument or an emitted value, and the tables keep the strictest of them as
 * int32_t (MsfLexerPat.min and max, MsfLexerPos.off, a frame's parameters): one limit for all,
 * so no number narrows on its way there.
 */
#define LARGEST_NUMBER INT32_MAX

/* The largest code point: a U+XXXX is a Unicode scalar (and not a surrogate). */
#define LARGEST_CODE_POINT 0x10FFFFu


/*
 * The number the digits spell in `base` (lx.lx: one digit or more, each of that base), into
 * *value; false when it is over `limit`. The limit is checked digit by digit, so no length of
 * digits wraps.
 */
static bool digits_value(const char *digits, uint32_t length, unsigned base, uint32_t limit,
                         uint32_t *value) {
    uint64_t total = 0;

    for (uint32_t index = 0; index < length; index++) {
        char digit = digits[index];
        unsigned digit_value = digit <= '9' ? (unsigned)(digit - '0')
                                            : (unsigned)((digit | 0x20) - 'a' + 10);

        total = total * base + digit_value;

        if (total > limit) {
            return false;
        }
    }

    *value = (uint32_t)total;
    return true;
}


/* Whether the code point is a surrogate, U+D800..U+DFFF: no scalar. */
static bool is_surrogate(uint32_t code_point) {
    return code_point >= 0xD800 && code_point <= 0xDFFF;
}


/*
 * The SpecToken an engine token is: its kind, and the value its text spells. Exits on what lx.lx
 * marks as bad (an unterminated quote, ill-formed UTF-8), and on a value out of its domain: a
 * code point that is no scalar, a byte over 0xFF, a number over LARGEST_NUMBER.
 */
static SpecToken spec_token_of(const Reader *reader, const char *text, const MsfLexerToken *lexed,
                               bool first) {
    SpecToken token = {
        .text = text + lexed->pos,
        .length = lexed->len,
        .keyword = -1,
        .line = (int)lexed->line,
        .column = (int)lexed->col - 1,
        .starts_line = lexed->nl || first,
    };

    switch (lexed->kind) {

        case LXK_name:
            token.kind = TOKEN_NAME;

            if (lexed->aux_table == MSF_LEXER_TABLE_KEYWORDS) {
                token.keyword = lexed->aux;
            }
            break;

        /* Without its quotes. */
        case LXK_string:
            token.kind = TOKEN_STRING;
            token.text++;
            token.length -= 2;
            break;

        /* U+XXXX */
        case LXK_ucp:
            token.kind = TOKEN_CODE_POINT;

            if (!digits_value(token.text + 2, token.length - 2, 16, LARGEST_CODE_POINT,
                              &token.value) || is_surrogate(token.value)) {
                fail_at(reader, &token, "a code point is a Unicode scalar: at most U+%X, not "
                        "U+D800..U+DFFF", LARGEST_CODE_POINT);
            }
            break;

        /* 0xNN */
        case LXK_byte:
            token.kind = TOKEN_BYTE;

            if (!digits_value(token.text + 2, token.length - 2, 16, 0xFF, &token.value)) {
                fail_at(reader, &token, "a byte is at most 0xFF");
            }
            break;

        case LXK_number:
            token.kind = TOKEN_NUMBER;

            if (!digits_value(token.text, token.length, 10, LARGEST_NUMBER, &token.value)) {
                fail_at(reader, &token, "a number is at most %d", LARGEST_NUMBER);
            }
            break;

        case LXK_punct:
            token.kind = TOKEN_PUNCT;
            break;

        case LXK_eof:
            token.kind = TOKEN_END;
            token.starts_line = true;
            break;

        /* lx.lx's `bad`: an unterminated quote, ill-formed UTF-8. */
        default:
            die("%s:%d:%d: an unterminated quote or ill-formed UTF-8", reader->file, token.line,
                token.column + 1);
    }

    return token;
}


void tokenize(Reader *reader, const char *text) {
    const MsfLexerTables *tables = &msf_lexer_tables_lx;
    const uint8_t *bytes = (const uint8_t *)text;
    MsfLexerResult lexed;

    msf_lexer_run(tables, bytes, (uint32_t)strlen(text), &lexed);

    if (lexed.internal_error || lexed.out_of_memory) {
        die("%s: the engine stopped while lexing it (lx.lx)", reader->file);
    }

    msf_lexer_significant(tables, bytes, &lexed);

    for (size_t index = 0; index < lexed.ntoks; index++) {
        SpecToken token = spec_token_of(reader, text, &lexed.toks[index], index == 0);
        VPUSH(reader->tokens, token);
    }

    msf_lexer_free(&lexed);
}


/* ============================================================
 * ERRORS
 * ============================================================ */

void fail_at(const Reader *reader, const SpecToken *token, const char *format, ...) {
    char message[512];
    va_list arguments;

    va_start(arguments, format);
    vsnprintf(message, sizeof message, format, arguments);
    va_end(arguments);

    if (token->kind == TOKEN_END) {
        die("%s:%d: %s (at the end)", reader->file, token->line, message);
    }

    die("%s:%d:%d: %s (at '%.*s')", reader->file, token->line, token->column + 1, message,
        (int)token->length, token->text);
}


/* ============================================================
 * THE CURSOR
 * ============================================================ */

SpecToken *peek(Reader *reader) {
    return &reader->tokens.v[reader->position];
}


SpecToken *peek_second(Reader *reader) {
    bool has_second = reader->position + 1 < reader->tokens.n;

    return &reader->tokens.v[has_second ? reader->position + 1 : reader->position];
}


SpecToken *next(Reader *reader) {
    SpecToken *token = &reader->tokens.v[reader->position];

    if (token->kind != TOKEN_END) {
        reader->position++;
    }

    return token;
}


bool at_top(Reader *reader) {
    const SpecToken *token = peek(reader);

    return token->kind == TOKEN_END || (token->starts_line && token->column == 0);
}


/* ============================================================
 * WHAT A TOKEN IS
 * ============================================================ */

bool is_keyword(const SpecToken *token, int keyword) {
    return token->kind == TOKEN_NAME && token->keyword == keyword;
}


bool is_punct(const SpecToken *token, const char *punct) {
    return token->kind == TOKEN_PUNCT && token->length == strlen(punct) &&
           memcmp(token->text, punct, token->length) == 0;
}


const char *keyword_name(int keyword) {
    return msf_lexer_tables_lx.keywords[keyword];
}


/* ============================================================
 * TOKENS THAT MUST BE THERE
 * ============================================================ */

/* A name, word or not: the words are contextual (`class`, `punct` … are names where a name
   is expected). */
char *read_name(Reader *reader) {
    SpecToken *token = next(reader);

    if (token->kind != TOKEN_NAME) {
        fail_at(reader, token, "expected a name");
    }

    return xstrndup(token->text, token->length);
}


void check_declared_name(const Reader *reader, const SpecToken *token, const char *what,
                         const char *name) {
    if (strchr(name, '.') != NULL) {
        fail_at(reader, token,
                "%s '%s' has a '.': dots separate `kind.form.flag` in references",
                what, name);
    }
}


char *read_declared_name(Reader *reader, const char *what) {
    const SpecToken *token = peek(reader);
    char *name = read_name(reader);

    check_declared_name(reader, token, what, name);
    return name;
}


void check_generated_name(const Reader *reader, const SpecToken *token, const char *what,
                          const char *name) {
    const char *problem = generated_name_problem(name);

    if (problem != NULL) {
        fail_at(reader, token, "%s '%s' %s", what, name, problem);
    }
}


char *read_generated_name(Reader *reader, const char *what) {
    const SpecToken *token = peek(reader);
    char *name = read_name(reader);

    check_generated_name(reader, token, what, name);
    return name;
}


void expect_punct(Reader *reader, const char *punct) {
    SpecToken *token = next(reader);

    if (!is_punct(token, punct)) {
        fail_at(reader, token, "expected '%s'", punct);
    }
}


void expect_keyword(Reader *reader, int keyword) {
    SpecToken *token = next(reader);

    if (!is_keyword(token, keyword)) {
        fail_at(reader, token, "expected '%s'", keyword_name(keyword));
    }
}
