/*
 * texts.c
 *
 * What a text literal's characters say about the types it may be. A literal rule's `as` lists the
 * protocols a type it may be of conforms to, the loosest first (a string's, a character's, a
 * scalar's); its `single` words say which of the later ones take only a text of one grapheme or
 * of one scalar. literal_as cuts the list before the first such protocol the text surely is not:
 * `"ab"` is no Character.
 *
 *   literal_as     the literal's protocols less those its text rules out (choose.c, step.c)
 *   literal_plain  whether the literal is text alone, no interpolation in it (step.c)
 *
 * Both read the tokens between the literal's first and last token (its quotes) as written: an
 * escape is a token of its own whose value is its scalar (the lexer's), and a multiline text's
 * margin is not taken out (literals.c does that for the value). Where graphemes break is the
 * decoder's (UAX #29); this file only counts. It keeps no state.
 */

#include "internal.h"

#include <encoding.h>
#include <grapheme.h>


static bool measure_text(
    Bind *bind, const MsfSemaLiteral *rule, const MsfParserNode *literal, int *scalars, bool *graphemes
) {
    if (rule->text_kind < 0 || literal->end < literal->first + 2) {
        return false;
    }

    U32Buf kept = { 0 };
    bool ok = true;

    for (uint32_t t = literal->first + 1; ok && t + 1 < literal->end; t++) {
        const MsfLexerToken *token = &bind->tokens[t];
        if (token->kind != (uint16_t)rule->text_kind) {
            ok = false;
            break;
        }

        if (token->form == (uint16_t)rule->text_escape) {
            ok = u32_buf_push(&kept, token->value, &bind->out->out_of_memory);
            continue;
        }

        for (size_t at = 0; ok && at < token->len;) {
            decoder_utf8_unit_t unit = decoder_utf8_read(bind->src + token->pos, token->len, at);
            if (unit.status != DECODER_UTF8_OK) {
                ok = false;
                break;
            }
            ok = u32_buf_push(&kept, unit.scalar, &bind->out->out_of_memory);
            at += unit.length;
        }
    }

    if (ok) {
        uint32_t count = kept.count;
        *scalars = count > (uint32_t)INT32_MAX ? INT32_MAX : (int)count;
        *graphemes = count != 0 && decoder_next_grapheme(u32_buf_cdata(&kept), count, 0) < count;
    }
    u32_buf_free(&kept);
    return ok;
}


/*
 * Is the literal `literal_id` text alone: every token between its quotes of the rule's text kind
 * (`literal … text K F`), no interpolation? A rule that reads no text: yes.
 */
bool literal_plain(const Bind *bind, const MsfSemaLiteral *rule, uint32_t literal_id) {
    const MsfParserNode *literal = node(bind, literal_id);

    if (rule->text_kind < 0) {
        return true;
    }

    for (uint32_t t = literal->first + 1; t + 1 < literal->end; t++) {
        if (bind->tokens[t].kind != (uint16_t)rule->text_kind) {
            return false;
        }
    }
    return true;
}


/*
 * The protocols of the rule's `as` the literal `literal_id` may be of: the list cut before the
 * first protocol whose `single` word its text surely fails. single[i - 1] belongs to as[i] (the
 * first protocol takes any text), and the list runs from the loosest to the strictest, so the
 * ones after it go too. A single-grapheme protocol requires nonempty text with no grapheme break,
 * and a single-scalar protocol requires exactly one scalar. The whole list when the rule's first `single` is
 * none (MSF_SEMA_SINGLE_ANY) or the text is not known (measure_text).
 */
MsfSemaList literal_as(Bind *bind, const MsfSemaLiteral *rule, uint32_t literal_id) {
    MsfSemaList as = rule->as;
    int scalars;
    bool graphemes;

    if (!rule->single[0] || !measure_text(bind, rule, node(bind, literal_id), &scalars, &graphemes)) {
        return as;
    }

    uint32_t nsingle = sizeof rule->single / sizeof rule->single[0];
    for (uint32_t i = 1; i < as.n && i <= nsingle; i++) {
        uint8_t single = rule->single[i - 1];
        if ((single == MSF_SEMA_SINGLE_GRAPHEME && (graphemes || scalars == 0)) ||
            (single == MSF_SEMA_SINGLE_SCALAR && scalars != 1)) {
            as.n = i;
            break;
        }
    }
    return as;
}


/*
 * The source node can be absent on a conversion whose diagnostic belongs to the enclosing
 * expression. The literal variable retains its node independently of that diagnostic.
 */
MsfSemaList literal_protocols(Solver *solver, uint32_t type, uint32_t literal, uint32_t at) {
    Bind *bind = solver->bind;
    const MsfSemaLiteral *rule = &bind->rules->literals[literal];
    if (!rule->single[0]) {
        return rule->as;
    }
    if ((at == NONE || literal_of(bind, at) != (int32_t)literal) &&
        solver->types[type].kind == TYPE_VARIABLE) {
        OptIndex origin = solver->vars[solver->types[type].as.var.info].literal_node;
        at = opt_has(origin) ? opt_get(origin) : NONE;
    }
    return at != NONE && literal_of(bind, at) == (int32_t)literal
               ? literal_as(bind, rule, at)
               : rule->as;
}
