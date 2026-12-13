/*
 * relex.c
 *
 * msf_parser_run: a source lexed and parsed, and lexed again where the parse asks.
 *
 * A grammar may ask the lexer to read a token where only the parse can tell one may start
 * (`hint`: in Swift, a regex literal after an operator that begins or ends with '/'). The
 * parse hands those byte positions back. The source is lexed again with them marked
 * (msf_lexer_run_hinted, the lexer's `when hinted`) and parsed again, until no new hint comes,
 * at most MSF_PARSER_MAX_RELEXES times.
 *
 * A hint the lexer had but did not take stays a hint: it does not cause another round.
 */

#include "internal.h"


/* The source lexed with the marked positions (none: NULL, 0), its significant tokens kept. */
static void lex_for_parsing(
    const MsfLexerTables *lexer,
    const uint8_t *source,
    uint32_t length,
    const uint32_t *marked,
    size_t marked_count,
    MsfLexerResult *lexed
) {
    if (marked_count == 0) {
        msf_lexer_run_significant(lexer, source, length, lexed);
        return;
    }
    msf_lexer_run_hinted_significant(lexer, source, length, marked, marked_count, lexed);
}


/* Whether the parse hints at a position the lexer has not had marked yet. */
static bool has_new_hint(const MsfParserResult *parsed, const uint32_t *marked, size_t marked_count) {
    for (size_t index = 0; index < parsed->nhints; index++) {
        if (!positions_have(marked, marked_count, parsed->hints[index])) {
            return true;
        }
    }

    return false;
}


bool msf_parser_run(
    const MsfParserTables *syntax,
    const MsfLexerTables *lexer,
    const uint8_t *source,
    uint32_t length,
    const MsfParserOptions *options,
    MsfLexerResult *lexed,
    MsfParserResult *parsed
) {
    lex_for_parsing(lexer, source, length, NULL, 0, lexed);

    return msf_parser_run_lexed(syntax, lexer, source, length, options, lexed, parsed);
}


bool msf_parser_run_lexed(
    const MsfParserTables *syntax,
    const MsfLexerTables *lexer,
    const uint8_t *source,
    uint32_t length,
    const MsfParserOptions *options,
    MsfLexerResult *lexed,
    MsfParserResult *parsed
) {
    uint32_t *marked = NULL;
    size_t marked_count = 0;

    for (int round = 0;; round++) {
        if (lexed->internal_error != 0 || lexed->out_of_memory) {
            clear_parser_result(parsed);
            parsed->lexer_error = lexed->internal_error != 0;
            parsed->out_of_memory = lexed->out_of_memory;
            parsed->relexes = (uint8_t)round;
            break;
        }

        msf_parser_parse(syntax, lexer, source, lexed->toks, lexed->ntoks, options, parsed);
        parsed->relexes = (uint8_t)round;

        bool last_round = round == MSF_PARSER_MAX_RELEXES;
        bool limited = parsed->too_deep || parsed->out_of_steps || parsed->too_large;
        bool given_up = parsed->out_of_memory || parsed->invalid_grammar ||
                        (limited && !parsed->diagnostic_incomplete);
        bool more_hints = !given_up && has_new_hint(parsed, marked, marked_count);

        if (!more_hints) {
            break;
        }

        if (last_round) {
            parsed->relex_limit = true;
            break;
        }

        /* The marks so far and the new hints, ascending and unique. */
        uint32_t *merged = NULL;
        if (parsed->nhints <= SIZE_MAX - marked_count) {
            merged = new_array(marked_count + parsed->nhints, sizeof *merged);
        }

        if (merged == NULL) {
            /* The new hints are not lexed: the tree is the last lex's. */
            parsed->out_of_memory = true;
            break;
        }

        size_t merged_count = positions_merge(marked, marked_count, parsed->hints, parsed->nhints, merged);

        free(marked);
        marked = merged;
        marked_count = merged_count;

        msf_parser_free(parsed);
        msf_lexer_free(lexed);

        lex_for_parsing(lexer, source, length, marked, marked_count, lexed);
    }

    free(marked);
    return parsed->ok;
}
