/*
 * messages.c
 *
 * What a parse says to a person (msf/parser.h):
 *
 *   msf_parser_diag_place      where a diagnostic of the parse (`report`) is written
 *   msf_parser_diag_message    its message, {token} and {next} filled in
 *   msf_parser_failure_message why a parse failed: `cannot parse at 'x'; expected y, z`
 *   msf_parser_failure_place   where it stopped
 *
 * Messages are written as snprintf writes: into out[0 .. room), cut when they do not fit, and
 * the whole message's length is returned.
 *
 * The words are the tables'. Nothing here knows a language.
 */

#include <stdio.h>
#include <encoding.h>

#include "internal.h"


/* A failure message shows at most this many bytes of the token it stopped at. */
enum { FAILURE_TOKEN_SHOWN = 40 };


/* ============================================================
 * WRITING
 * ============================================================ */

/* A message being written into out[0 .. room). `length` counts every byte, written or cut. */
typedef struct {
    char *out;
    size_t room;
    size_t length;
} Message;


/* Appends `count` bytes, as far as the room goes. */
static void put(Message *message, const void *bytes, size_t count) {
    append_fixed_text(message->out, message->room, &message->length, bytes, count);
}


static void put_text(Message *message, const char *text) {
    put(message, text, strlen(text));
}


/* Ends the message (cut at room - 1 when it is longer). Returns its whole length. */
static size_t finish(Message *message) {
    return finish_fixed_text(message->out, message->room, message->length);
}


/* Render source text without embedded NUL or malformed UTF-8. Excerpts fit on one line. */
static void put_source(Message *message, const uint8_t *bytes, uint32_t length, bool excerpt) {
    uint32_t limit = excerpt && length > FAILURE_TOKEN_SHOWN ? FAILURE_TOKEN_SHOWN : length;
    uint32_t index = 0;

    while (index < limit) {
        uint8_t byte = bytes[index];
        uint32_t width = 1;
        bool escape = byte < 0x20u || byte == 0x7fu;
        bool whitespace = byte == '\n' || byte == '\r' || byte == '\t';

        if (byte >= 0x80u) {
            decoder_utf8_unit_t unit = decoder_utf8_read(bytes, length, index);

            escape = unit.status != DECODER_UTF8_OK;
            if (!escape) {
                width = unit.length;
            }
        }
        if (width > limit - index) {
            break;
        }

        if (whitespace && excerpt) {
            put(message, " ", 1);
        } else if (escape && !whitespace) {
            static const char hex[] = "0123456789abcdef";
            char escaped[] = { '\\', 'x', hex[byte >> 4], hex[byte & 0x0fu] };
            put(message, escaped, sizeof escaped);
        } else {
            put(message, bytes + index, width);
        }
        index += width;
    }

    if (index < length) {
        put_text(message, "...");
    }
}


/* ============================================================
 * DIAGNOSTICS
 * ============================================================ */

/* The last token represents EOF for source text at the position past the stream. */
static const MsfLexerToken *token_at(const MsfLexerResult *lexed, uint32_t token) {
    if (lexed->ntoks == 0 || token > lexed->ntoks) {
        return NULL;
    }

    size_t index = token == lexed->ntoks ? lexed->ntoks - 1 : token;
    return &lexed->toks[index];
}


static MsfParserLocation token_location(const MsfLexerResult *lexed, const MsfLexerToken *token,
                                        uint32_t offset) {
    MsfParserLocation location = {
        .pos = token->pos + offset,
        .length = token->len - offset,
        .line = token->line,
        .column = token->col + offset
    };

    if (offset != 0 && lexed->line_starts != NULL) {
        msf_lexer_locate(lexed, location.pos, &location.line, &location.column);
    }
    return location;
}


MsfParserLocation msf_parser_diag_location(
    const MsfParserTables *syntax,
    const MsfLexerResult *lexed,
    const MsfParserDiag *diag
) {
    const MsfLexerToken *at = token_at(lexed, diag->token);

    if (at == NULL) {
        return (MsfParserLocation) { .line = 1, .column = 1 };
    }
    if (diag->token == lexed->ntoks) {
        return token_location(lexed, at, at->len);
    }

    uint8_t place = syntax->diags[diag->diag].place;
    bool after_previous =
        place == MSF_PARSER_AT_AFTER || (place == MSF_PARSER_AT_EXPECTED && at->nl);

    if (diag->token != 0 && after_previous) {
        const MsfLexerToken *before = at - 1;

        return token_location(lexed, before, before->len);
    }

    return token_location(lexed, at, 0);
}


void msf_parser_diag_place(
    const MsfParserTables *syntax,
    const MsfLexerResult *lexed,
    const MsfParserDiag *diag,
    uint32_t *line,
    uint32_t *column
) {
    MsfParserLocation location = msf_parser_diag_location(syntax, lexed, diag);

    *line = location.line;
    *column = location.column;
}


size_t msf_parser_diag_message(
    const MsfParserTables *syntax,
    const uint8_t *source,
    const MsfLexerResult *lexed,
    const MsfParserDiag *diag,
    char *out,
    size_t room
) {
    const MsfLexerToken *at = token_at(lexed, diag->token);
    size_t next_index = (size_t)diag->token;
    bool has_next = next_index < lexed->ntoks && lexed->ntoks - next_index > 1;

    Message message = {
        .out = out,
        .room = room
    };

    const MsfParserDiagDef *definition = &syntax->diags[diag->diag];
    const MsfLexerToken *next = has_next ? &lexed->toks[next_index + 1] : NULL;

    if (definition->nparts != 0) {
        for (uint32_t index = 0; index < definition->nparts; index++) {
            const MsfParserMessagePart *part = &syntax->message_parts[definition->parts + index];

            if (part->kind == MSF_PARSER_MESSAGE_LITERAL) {
                put(&message, definition->message + part->offset, part->length);
            } else {
                const MsfLexerToken *token = part->kind == MSF_PARSER_MESSAGE_TOKEN ? at : next;

                if (token != NULL) {
                    put_source(&message, source + token->pos, token->len, false);
                }
            }
        }
        return finish(&message);
    }

    for (const char *text = definition->message; *text; text++) {
        if (strncmp(text, "{token}", 7) == 0) {
            if (at != NULL) {
                put_source(&message, source + at->pos, at->len, false);
            }
            text += 6;
        } else if (strncmp(text, "{next}", 6) == 0) {
            if (next != NULL) {
                put_source(&message, source + next->pos, next->len, false);
            }
            text += 5;
        } else {
            put(&message, text, 1);
        }
    }

    return finish(&message);
}


/* ============================================================
 * FAILURES
 * ============================================================ */

/* What a test asks for, written directly into `message` (no fixed buffer truncation). */
static void describe_test(
    const MsfParserTables *syntax,
    const MsfLexerTables *lexer,
    int32_t index,
    Message *message
) {
    if (syntax->test_descriptions != NULL) {
        put_text(message, syntax->text + syntax->test_descriptions[index]);
        return;
    }

    const MsfParserTest *test = &syntax->tests[index];

    if (test->ntext != 0) {
        put_text(message, "'");
        put(message, syntax->text + test->text, test->ntext);
        put_text(message, "'");
    } else if (test->aux_table == MSF_LEXER_TABLE_KEYWORDS && test->aux >= 0) {
        put_text(message, "'");
        put_text(message, lexer->keywords[test->aux]);
        put_text(message, "'");
    } else if (test->aux_table >= 0 && test->aux >= 0) {
        uint32_t entry = lexer->tables[test->aux_table].entries + (uint32_t)test->aux;
        put_text(message, "'");
        put_text(message, lexer->entries[entry].spelling);
        put_text(message, "'");
    } else if (test->kind >= 0) {
        const MsfLexerKind *kind = &lexer->kinds[test->kind];
        put_text(message, kind->name);

        if (test->form >= 0) {
            put_text(message, ".");
            put_text(message, kind->forms[test->form]);
        }

        if (test->flags != 0) {
            for (uint32_t bit = 0; bit < kind->nflags; bit++) {
                if ((test->flags & (1u << bit)) != 0) {
                    put_text(message, ".");
                    put_text(message, kind->flags[bit]);
                }
            }
        }
    } else {
        put_text(message, "any token");
    }
}


size_t msf_parser_failure_message(
    const MsfParserTables *syntax,
    const MsfLexerTables *lexer,
    const uint8_t *source,
    const MsfLexerResult *lexed,
    const MsfParserResult *parsed,
    int max_depth,
    char *out,
    size_t room
) {
    if (parsed->out_of_memory) {
        return snprintf_length(snprintf(out, room, "cannot parse: out of memory"));
    }

    if (parsed->relex_limit) {
        return snprintf_length(snprintf(out, room, "cannot parse: relex limit exhausted with hints pending"));
    }

    if (parsed->diagnostic_incomplete) {
        return snprintf_length(snprintf(out, room, "cannot parse: diagnostic pass stopped at a parser limit"));
    }

    if (parsed->lexer_error) {
        return snprintf_length(snprintf(out, room, "cannot parse: lexer stopped with an internal error"));
    }

    if (parsed->expression_too_deep) {
        return snprintf_length(snprintf(out, room, "cannot parse: expression nesting limit exceeded"));
    }

    if (parsed->too_deep) {
        int limit = max_depth > 0 ? max_depth : MSF_PARSER_DEFAULT_DEPTH;

        return snprintf_length(snprintf(out, room, "cannot parse: nested more than %d levels deep", limit));
    }

    if (parsed->too_large) {
        return snprintf_length(snprintf(out, room, "cannot parse: token or tree size limit exceeded"));
    }

    if (parsed->invalid_grammar) {
        return snprintf_length(snprintf(out, room, "cannot parse: invalid grammar result"));
    }

    if (parsed->out_of_steps) {
        return snprintf_length(snprintf(out, room, "cannot parse: step budget exhausted"));
    }

    const MsfLexerToken *at = token_at(lexed, parsed->error_token);

    Message message = {
        .out = out,
        .room = room
    };

    put_text(&message, "cannot parse at '");

    if (at != NULL) {
        put_source(&message, source + at->pos, at->len, true);
    }

    put_text(&message, "'");

    if (parsed->expected[0] >= 0) {
        put_text(&message, "; expected");

        for (int index = 0; index < MSF_PARSER_MAX_EXPECTED && parsed->expected[index] >= 0; index++) {
            put_text(&message, index == 0 ? " " : ", ");
            describe_test(syntax, lexer, parsed->expected[index], &message);
        }
    }

    return finish(&message);
}


MsfParserLocation msf_parser_failure_location(
    const MsfLexerResult *lexed,
    const MsfParserResult *parsed
) {
    const MsfLexerToken *at = token_at(lexed, parsed->error_token);

    if (at == NULL || parsed->ntokens == 0) {
        return (MsfParserLocation) { .line = 1, .column = 1 };
    }

    uint32_t offset = parsed->error_token == lexed->ntoks ? at->len : parsed->error_offset;

    return token_location(lexed, at, offset <= at->len ? offset : at->len);
}


void msf_parser_failure_place(
    const MsfLexerResult *lexed,
    const MsfParserResult *parsed,
    uint32_t *line,
    uint32_t *column
) {
    MsfParserLocation location = msf_parser_failure_location(lexed, parsed);

    *line = location.line;
    *column = location.column;
}
