/*
 * significant.c
 *
 * msf_lexer_significant: a finished result as the parser reads it.
 *
 * The trivia (the kinds the spec marks so: spaces, comments, line breaks) is dropped. A token
 * after trivia that `leading_newline` names is marked as starting a line (MsfLexerToken.nl):
 * the parser's rules ask for it.
 *
 * This file also frees a result (msf_lexer_free).
 */

#include "internal.h"


/*
 * Whether the trivia token is one `leading_newline` names, so that the token after it starts
 * a line. A name with a pattern counts only when the pattern matches inside the trivia.
 */
bool lexer_trivia_breaks_line(const MsfLexerTables *tables, const uint8_t *source, const MsfLexerToken *trivia) {
    uint32_t end = trivia->pos + trivia->len;

    int32_t index = tables->leading_dfas != NULL ? tables->leading_dfas[trivia->kind] : -2;
    return index == -1 ||
           (index >= 0 && dfa_matches_at(&tables->dfas[index], source, trivia->pos, end));
}


void lexer_shrink_tokens(MsfLexerResult *result) {
    if (result->toks != NULL && result->ntoks < result->toks_cap) {
        size_t shrunk_cap = result->ntoks > 0 ? result->ntoks : 1;
        MsfLexerToken *shrunk = realloc(result->toks, shrunk_cap * sizeof *shrunk);
        if (shrunk != NULL) {
            result->toks = shrunk;
            result->toks_cap = shrunk_cap;
        }
    }
}


void msf_lexer_significant(const MsfLexerTables *tables, const uint8_t *source, MsfLexerResult *result) {
    if (result->significant) {
        return;
    }

    size_t kept = 0;
    bool newline_before = false;

    for (size_t index = 0; index < result->ntoks; index++) {
        MsfLexerToken token = result->toks[index];

        bool is_trivia = tables->trivia[token.kind];

        if (is_trivia) {
            if (!newline_before && lexer_trivia_breaks_line(tables, source, &token)) {
                newline_before = true;
            }
            continue;
        }

        token.nl = newline_before;
        newline_before = false;

        result->toks[kept] = token;
        kept++;
    }

    result->ntoks = kept;
    lexer_shrink_tokens(result);
    result->significant = true;
}


void msf_lexer_free(MsfLexerResult *result) {
    free_large(result->toks, result->toks_cap * sizeof *result->toks);
    free(result->diags);
    free_large(result->line_starts, result->line_starts_cap * sizeof *result->line_starts);
    memset(result, 0, sizeof *result);
}
