/*
 * guard.c
 *
 * The values and guards a rule asks, and whether a rule applies.
 *
 * A guard is an expression over a candidate match [start, end). It is made of truths
 * (`before is`, `after is`, `prev is`, `hinted`, `is scalar`, a capture's text) and of the
 * numbers they compare (a capture's length or hex value, a mode parameter, a literal).
 *
 * The compiler has already checked the types. Here, an expression is simply read as the type
 * its place wants.
 *
 * This file reads the run's state. It changes nothing but the captures, through the matcher.
 * It does NOT decide which of the applying rules wins: that belongs to select.c.
 */

#include "internal.h"


/* ============================================================
 * LIMITS
 * ============================================================ */

/* The scalar read where the source is ill-formed or ends. */
enum { REPLACEMENT_CHARACTER = 0xFFFD };

/* A hex capture's value when it is larger than this: saturated, not wrapped. */
#define HEX_SATURATED UINT32_MAX


/* ============================================================
 * VALUES
 * ============================================================ */

int32_t mode_parameter(const Run *run, int32_t parameter) {
    const MsfLexerMode *mode = top_mode(run);

    for (uint32_t index = 0; index < mode->nparams; index++) {
        if (run->tables->ints[mode->params + index] == parameter) {
            return top_frame(run)->params[index];
        }
    }

    /* The compiler checked that every mode using the parameter has it. */
    return 0;
}


uint32_t scalar_at(const Run *run, uint32_t position) {
    decoder_utf8_unit_t unit = decoder_utf8_read(run->source, run->source_length, position);

    bool well_formed = unit.status == DECODER_UTF8_OK;

    return well_formed ? unit.scalar : REPLACEMENT_CHARACTER;
}


uint32_t resolve_position(Run *run, const MsfLexerPos *where, uint32_t start, uint32_t end) {
    int64_t base = start;

    switch ((PosBase)where->base) {

        case POS_START:
            base = start;
            break;

        case POS_END:
            base = end;
            break;

        case POS_OPEN:
            base = top_frame(run)->open;
            break;

        case POS_CAP:
            base = run->captures.start[where->ref];
            break;

        /* A mark is kept as its position + 1. */
        case POS_MARK: {
            uint32_t mark = top_frame(run)->marks[where->ref];
            if (mark == 0) {
                run->result->internal_error = MSF_LEXER_STOPPED_INVALID_VALUE;
                return start;
            }
            base = mark - 1;
            break;
        }

        /* Where the pattern first matches inside the match. */
        case POS_FIRST:
            base = dfa_first_match_start(
                &run->tables->dfas[where->dfa],
                run->source,
                start,
                end,
                end
            );
            break;
    }

    int64_t position = base + where->off;

    if (position < 0) {
        return 0;
    }

    if (position > run->source_length) {
        return run->source_length;
    }

    return (uint32_t)position;
}


/* A capture's hexadecimal value, saturating at UINT32_MAX after validating its digits. */
static int64_t hex_value(Run *run, uint32_t from, uint32_t to) {
    uint32_t value = 0;

    for (uint32_t position = from; position < to; position++) {
        uint8_t byte = run->source[position];
        uint8_t lower = byte | 0x20;
        unsigned digit;

        if ('0' <= byte && byte <= '9') {
            digit = byte - '0';
        } else if ('a' <= lower && lower <= 'f') {
            digit = lower - 'a' + 10;
        } else {
            run->result->internal_error = MSF_LEXER_STOPPED_INVALID_VALUE;
            return 0;
        }

        if (value <= (HEX_SATURATED - digit) / 16u) {
            value = value * 16u + digit;
        } else {
            value = HEX_SATURATED;
        }
    }

    return value;
}

int64_t evaluate_number(Run *run, int32_t expression_index) {
    const MsfLexerExpr *expression = &run->tables->exprs[expression_index];

    switch ((GKind)expression->kind) {

        case G_INT:
            return expression->val;

        case G_LEN:
            return capture_length(run, expression->ref);

        case G_HEX:
            return hex_value(
                run,
                run->captures.start[expression->ref],
                run->captures.end[expression->ref]
            );

        case G_PARAM:
            return mode_parameter(run, expression->ref);

        default:
            return 0;
    }
}


/* ============================================================
 * CONTEXT AROUND THE MATCH
 * ============================================================ */

/*
 * `before is D`: the source before `start` ends with a match of D.
 *
 * The compiler has split D into three parts:
 *
 *   1. bof alone: the match begins at the start of the source (at_edge).
 *   2. bof followed by a pattern: anchored at the start of the source.
 *   3. A pattern that may begin anywhere before the match.
 */
static bool context_before_matches(const Run *run, const MsfLexerExpr *expression, uint32_t start) {
    const MsfLexerTables *tables = run->tables;

    bool at_source_start = expression->at_edge && start == 0;

    if (at_source_start) {
        return true;
    }

    if (expression->has_anchored &&
        dfa_matches_before(&tables->dfas[expression->anchored_dfa], run->source, start, true)) {
        return true;
    }

    if (expression->has_free &&
        dfa_matches_before(&tables->dfas[expression->free_dfa], run->source, start, false)) {
        return true;
    }

    return false;
}


/*
 * `after is D`: the source after `end` begins with a match of D.
 *
 * `eof` alone means the match ends at the end of the source (at_edge). A D that counts with a
 * capture or a parameter needs the matcher.
 */
static bool context_after_matches(Run *run, const MsfLexerExpr *expression, uint32_t end) {
    if (expression->dynamic) {
        return match_prefix(run, expression->pat, end);
    }

    bool at_source_end = expression->at_edge && end >= run->source_length;

    if (at_source_end) {
        return true;
    }

    if (!expression->has_free) {
        return false;
    }

    return dfa_matches_at(
        &run->tables->dfas[expression->free_dfa],
        run->source,
        end,
        run->source_length
    );
}


/*
 * `prev is T, …`: the last significant token is one of the listed kinds. `nothing` in the list
 * also accepts the start of the file, where there is no previous token.
 */
static bool previous_token_matches(const Run *run, const MsfLexerExpr *expression) {
    const MsfLexerTables *tables = run->tables;

    for (uint32_t index = 0; index < expression->nprev; index++) {
        const MsfLexerTokMatch *wanted = &tables->tokmatches[expression->prev + index];

        if (wanted->nothing) {
            if (!run->has_previous_token) {
                return true;
            }
            continue;
        }

        if (run->has_previous_token &&
            msf_lexer_token_is(
                &run->previous_token,
                wanted->kind,
                wanted->form,
                wanted->flags,
                wanted->aux_table,
                wanted->aux
            )) {
            return true;
        }
    }

    return false;
}


/* ============================================================
 * TRUTHS
 * ============================================================ */

/* `a == b`, `a != b`: two numbers, or two truths. */
static bool operands_equal(Run *run, const MsfLexerExpr *expression, uint32_t start, uint32_t end) {
    bool a = guard_holds(run, expression->a, start, end);
    return !matcher_gave_up(run) && a == guard_holds(run, expression->b, start, end);
}


/* `is scalar N`: the number is a Unicode scalar value. */
static bool is_scalar_value(Run *run, const MsfLexerExpr *expression) {
    int64_t value = evaluate_number(run, expression->a);

    /* The bounds only make the cast exact; the decoder owns the scalar rule. */
    bool fits = value >= 0 && value <= UINT32_MAX;

    return fits && decoder_is_scalar_value((uint32_t)value);
}


static bool evaluate_guard(Run *run, int32_t expression_index, uint32_t start, uint32_t end) {
    const MsfLexerTables *tables = run->tables;
    const MsfLexerExpr *expression = &tables->exprs[expression_index];

    switch ((GKind)expression->kind) {

        case G_BEFORE:
            return context_before_matches(run, expression, start);

        case G_AFTER:
            return context_after_matches(run, expression, end);

        case G_PREV:
            return previous_token_matches(run, expression);

        case G_NOT:
            return !guard_holds(run, expression->a, start, end);

        case G_AND:
            return guard_holds(run, expression->a, start, end) &&
                   guard_holds(run, expression->b, start, end);

        case G_OR:
            return guard_holds(run, expression->a, start, end) ||
                   guard_holds(run, expression->b, start, end);

        case G_EQ:
            return operands_equal(run, expression, start, end);

        case G_NE:
            return !operands_equal(run, expression, start, end);

        case G_EQ_NUMBER:
        case G_NE_NUMBER: {
            int64_t left = evaluate_number(run, expression->a);
            int64_t right = evaluate_number(run, expression->b);
            return (left == right) == (expression->kind == G_EQ_NUMBER);
        }

        case G_LT:
            return evaluate_number(run, expression->a) < evaluate_number(run, expression->b);

        case G_LE:
            return evaluate_number(run, expression->a) <= evaluate_number(run, expression->b);

        case G_GT:
            return evaluate_number(run, expression->a) > evaluate_number(run, expression->b);

        case G_GE:
            return evaluate_number(run, expression->a) >= evaluate_number(run, expression->b);

        case G_PRED:
            return guard_holds(run, expression->ref, start, end);

        case G_MARK:
            return top_frame(run)->marks[expression->ref] != 0;

        case G_NAME: /* resolved before lowering */
            return false;

        case G_IS_SCALAR:
            return is_scalar_value(run, expression);

        /* The caller marked the match's start (msf_lexer_run_hinted). */
        case G_HINTED:
            return positions_have(run->hints, run->hint_count, start);

        /* A capture's text is exactly one match of a pattern. */
        case G_CAP_IS:
            return dfa_matches_whole(
                &tables->dfas[expression->free_dfa],
                run->source,
                run->captures.start[expression->ref],
                run->captures.end[expression->ref]
            );

        /* A number as a truth: not zero. */
        case G_INT:
        case G_LEN:
        case G_HEX:
        case G_PARAM:
            return evaluate_number(run, expression_index) != 0;
    }

    return false;
}


bool guard_holds(Run *run, int32_t expression_index, uint32_t start, uint32_t end) {
    if (matcher_gave_up(run)) {
        return false;
    }
    bool holds = evaluate_guard(run, expression_index, start, end);
    return !matcher_gave_up(run) && holds;
}

/* ============================================================
 * WHETHER A RULE APPLIES
 * ============================================================ */

bool rule_applies(Run *run, const MsfLexerRule *rule, uint32_t start, uint32_t end) {
    const MsfLexerTables *tables = run->tables;

    if (matcher_gave_up(run)) {
        return false;
    }

    /* The exact pattern, when the DFA only approximates it. */
    if (rule->needs_match && !match_exactly(run, rule->pat, start, end)) {
        return false;
    }
    if (!rule->needs_match && rule->ncaps == 1) {
        bool from_end = rule->capture_base == MSF_LEXER_CAPTURE_FROM_END;
        bool from_start = rule->capture_base == MSF_LEXER_CAPTURE_FROM_START;
        run->captures.start[0] = from_end ? end - rule->capture_begin : start + rule->capture_begin;
        run->captures.end[0] = from_start ? start + rule->capture_end : end - rule->capture_end;
    }

    /* Every guard: `when G` must hold, `unless G` must not. */
    for (uint32_t index = 0; index < rule->nguards; index++) {
        const MsfLexerGuardRef *guard = &tables->guards[rule->guards + index];

        bool holds = guard_holds(run, guard->expr, start, end);

        if (matcher_gave_up(run) || holds == (bool)guard->negate) {
            return false;
        }
    }

    /* `cut at D`: no match of D may start inside the match, after its first byte. */
    if (rule->cut_dfa >= 0) {
        uint32_t first_cut = dfa_first_match_start_cached(
            run,
            rule->cut_dfa,
            start + 1,
            end
        );

        if (first_cut < end) {
            return false;
        }
    }

    return true;
}
