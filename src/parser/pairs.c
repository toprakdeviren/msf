/*
 * pairs.c
 *
 * `matched`: each opener's partner, the closer that closes it (the spec's `pairs`).
 *
 * The partners are found in one pass over the tokens with a stack of the openers not closed
 * yet, the way swiftc skips a group (skipSingle):
 *
 *   - The pair written last in `pairs` is the outermost ('{' '}'). Its closer closes its
 *     innermost opener across the others'; an opener left open inside it is a plain token,
 *     with no partner.
 *   - Any other closer closes the innermost opener only when that opener is its own. Otherwise
 *     it is a plain token: in `{ f(1) ) }` the ')' is passed over, and the braces are partners.
 *
 * The pass runs only when `matched` is first asked. This file owns parse->partners.
 */

#include "internal.h"


/* An opener not closed yet: its token, which pair it opens, and (for the outermost pair)
   the stack index of the previous outermost opener (UINT32_MAX: none). */
typedef struct {
    uint32_t token;
    uint32_t pair;
    uint32_t prev_outermost;
} Opener;


static const MsfParserTest *opener_test(const MsfParserTables *syntax, uint32_t pair) {
    return &syntax->tests[syntax->pairs[2 * pair]];
}

static const MsfParserTest *closer_test(const MsfParserTables *syntax, uint32_t pair) {
    return &syntax->tests[syntax->pairs[2 * pair + 1]];
}


/* Positive for an opener, negative for a closer, zero for an ordinary token. */
static int32_t pair_code(const Parse *parse, const MsfLexerToken *token) {
    const MsfParserTables *syntax = parse->syntax;

    if (syntax->pair_table_key != 0 && token->aux_table != (int)syntax->pair_table_key - 1) {
        return 0;
    }
    if (syntax->npair_codes != 0) {
        return token->aux >= 0 && (uint32_t)token->aux < syntax->npair_codes
               ? syntax->pair_codes[token->aux] : 0;
    }

    for (uint32_t pair = 0; pair < syntax->npairs; pair++) {
        if (passes(parse, token, opener_test(syntax, pair))) {
            return (int32_t)pair + 1;
        }
        if (passes(parse, token, closer_test(syntax, pair))) {
            return -((int32_t)pair + 1);
        }
    }
    return 0;
}


/*
 * A closer of `pair` at `token`: closes an opener on the stack, if one is its to close.
 * Returns the new depth of the stack in O(1) time (outermost closers jump straight to
 * *last_outermost instead of scanning unmatched inner openers).
 */
static size_t close_pair(int32_t *partners, const Opener *open, size_t depth,
                         uint32_t *last_outermost, uint32_t pair, uint32_t token, bool outermost) {

    if (outermost) {
        if (*last_outermost == UINT32_MAX) {
            return depth;
        }

        size_t at = *last_outermost;
        partners[open[at].token] = (int32_t)token;
        *last_outermost = open[at].prev_outermost;
        return at;
    }

    if (depth == 0 || open[depth - 1].pair != pair) {
        /* Not the innermost opener's closer: a plain token. */
        return depth;
    }

    partners[open[depth - 1].token] = (int32_t)token;
    return depth - 1;
}


bool find_partners(Parse *parse) {
    const MsfParserTables *syntax = parse->syntax;
    size_t count = parse->token_count;

    int32_t *partners = new_array(count, sizeof *partners);

    /* The openers not closed yet. */
    Opener *open = NULL;
    size_t open_cap = 0;

    if (partners == NULL) {
        parse->out_of_memory = true;
        return false;
    }

    size_t depth = 0;
    uint32_t last_outermost = UINT32_MAX;

    for (size_t index = 0; index < count; index++) {
        partners[index] = -1;

        int32_t code = pair_code(parse, &parse->tokens[index]);

        if (code == 0) {
            continue;
        }

        uint32_t pair = (uint32_t)(code > 0 ? code - 1 : -(code + 1));
        bool outermost = pair == syntax->npairs - 1;

        if (code > 0) {
            MAKE_ROOM(parse, open, depth, open_cap);
            if (parse->out_of_memory) {
                free(open);
                free(partners);
                return false;
            }
            open[depth] = (Opener) {
                .token = (uint32_t)index,
                .pair = pair,
                .prev_outermost = outermost ? last_outermost : UINT32_MAX,
            };
            if (outermost) {
                last_outermost = (uint32_t)depth;
            }
            depth++;
        } else {
            depth = close_pair(partners, open, depth, &last_outermost, pair, (uint32_t)index, outermost);
        }
    }

    free(open);
    parse->partners = partners;
    return true;
}
