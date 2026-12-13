/*
 * action.c
 *
 * Executes the actions of a matched rule.
 *
 * This file is responsible for:
 *   - Emitting tokens (merge, regions, a table entry)
 *   - Recording diagnostics, and holding them for a frame while a `hold diagnostics` mode is
 *     above it
 *   - Managing the mode stack (parameters, marks)
 *
 * A rule's own diagnostics are reported when all its actions are done, then those the frames
 * it popped had held.
 *
 * It does NOT decide which rule should run. That responsibility belongs to select.c.
 */

#include "internal.h"


/* ============================================================
 * DIAGNOSTICS
 * ============================================================ */

static void report_diagnostic(Run *run, MsfLexerDiag diagnostic) {
    /* The frame below the topmost holding frame keeps it. */
    for (size_t index = run->depth; index > 1; index--) {
        const Frame *frame = &run->stack[index - 1];

        bool holds_diagnostics = run->tables->modes[frame->mode].holds;

        if (holds_diagnostics) {
            Frame *keeper = &run->stack[index - 2];

            PUSH(run, keeper->held, keeper->held_count, keeper->held_cap, diagnostic);
            return;
        }
    }

    MsfLexerResult *result = run->result;

    PUSH(run, result->diags, result->ndiags, result->diags_cap, diagnostic);
}

void release_file_diagnostics(Run *run) {
    Frame *file_frame = top_frame(run);

    for (size_t index = 0; index < file_frame->held_count && !run->out_of_memory; index++) {
        report_diagnostic(run, file_frame->held[index]);
    }

    file_frame->held_count = 0;
}


void add_pending_diagnostic(Run *run, MsfLexerDiag diagnostic) {
    PUSH(run, run->pending, run->pending_count, run->pending_cap, diagnostic);
}


static void flush_pending_trivia(Run *run) {
    if (!run->has_pending_trivia) {
        return;
    }
    if (!run->newline_before &&
        lexer_trivia_breaks_line(run->tables, run->source, &run->pending_trivia)) {
        run->newline_before = true;
    }
    run->has_pending_trivia = false;
}


void report_unmatched_byte(Run *run) {
    MsfLexerDiag diagnostic = {
        .pos = run->cursor.pos,
        .diag = ENGINE_DIAGNOSTIC,
        .arg = 0,
        .arg_kind = ARG_NONE
    };

    report_diagnostic(run, diagnostic);

    /* The skipped byte separates the tokens around it: no merge across it. */
    flush_pending_trivia(run);
    run->last_token = -1;
}


/* `drop held`: drops the diagnostics the top frame holds, but the engine's own (a spec gap). */
static void drop_held_diagnostics(Run *run) {
    Frame *frame = top_frame(run);
    size_t kept = 0;

    for (size_t index = 0; index < frame->held_count; index++) {
        bool engine_diagnostic = frame->held[index].diag < 0;

        if (engine_diagnostic) {
            frame->held[kept] = frame->held[index];
            kept++;
        }
    }

    frame->held_count = kept;
}


/* `diag D at P`: a diagnostic of the running rule, with its argument when it has one. */
static void add_rule_diagnostic(Run *run, const MsfLexerAct *action, uint32_t start, uint32_t end) {
    MsfLexerDiag diagnostic = {
        .pos = resolve_position(run, &action->at, start, end),
        .diag = action->diag,
        .arg = 0,
        .arg_kind = action->arg_kind
    };

    if (matcher_gave_up(run)) {
        return;
    }

    if (action->arg_kind == ARG_SCALAR) {
        uint32_t argument_position = resolve_position(run, &action->arg_pos, start, end);

        if (matcher_gave_up(run)) {
            return;
        }
        diagnostic.arg = scalar_at(run, argument_position);
    }

    add_pending_diagnostic(run, diagnostic);
}


/* ============================================================
 * TOKENS
 * ============================================================ */

/* A token that is not trivia becomes the last significant token, the one `prev is` tests. */
static void remember_previous_token(Run *run, const MsfLexerToken *token) {
    bool is_trivia = run->tables->trivia[token->kind];

    if (!is_trivia) {
        run->previous_token = *token;
        run->has_previous_token = true;
    }
}


/* The index of the table's entry spelled as `text`; -1 when there is none. */
static int32_t entry_spelled(
    const MsfLexerTables *tables,
    int16_t table_index,
    const uint8_t *text,
    uint32_t length
) {
    const MsfLexerTable *table = &tables->tables[table_index];

    for (uint32_t index = 0; index < table->n; index++) {
        const MsfLexerEntry *entry = &tables->entries[table->entries + index];

        if (same_bytes(entry->spelling, entry->len, text, length)) {
            return (int32_t)index;
        }
    }

    return -1;
}


/*
 * Tries to merge a new token into the token emitted last.
 *
 * Two tokens can be merged only if:
 *
 *   1. They have the same kind, form, flags, table entry (resolved), and value.
 *   2. The previous token ends exactly where the new one begins.
 *
 * Returns true if the previous token was extended.
 */
static bool try_merge_into(
    MsfLexerToken *previous,
    const TokenSpec *spec,
    int16_t aux_table,
    int32_t aux,
    uint32_t value,
    uint32_t position,
    uint32_t length
) {
    bool same_kind = previous->kind == spec->kind;
    bool same_form = previous->form == spec->form;
    bool same_flags = previous->flags == spec->flags;
    bool same_table = previous->aux_table == aux_table;
    bool same_entry = previous->aux == aux;
    bool same_value = previous->value == value;
    bool adjacent = previous->pos + previous->len == position;

    if (!same_kind || !same_form || !same_flags || !same_table || !same_entry || !same_value ||
        !adjacent) {
        return false;
    }

    previous->len += length;

    return true;
}


static bool try_merge_with_previous_token(
    Run *run,
    const TokenSpec *spec,
    int16_t aux_table,
    int32_t aux,
    uint32_t value,
    uint32_t position,
    uint32_t length
) {
    if (run->last_token < 0) {
        return false;
    }

    return try_merge_into(
        &run->result->toks[run->last_token], spec, aux_table, aux, value, position, length
    );
}


/*
 * Emits a token: [position, position + length), beginning at line and column.
 *
 * With `merge`, the token is merged into the previous one whenever their specifications and
 * positions allow it.
 */
static void emit_token(
    Run *run,
    const TokenSpec *spec,
    uint32_t position,
    uint32_t length,
    uint32_t line,
    uint32_t column,
    bool merge,
    uint32_t value
) {
    int16_t aux_table = -1;
    int32_t aux = -1;

    if (spec->aux_kind == AUX_FIXED) {
        aux = spec->aux;
        aux_table = spec->aux_table;
    } else if (spec->aux_kind == AUX_LOOKUP) {
        /* The entry spelled as the token. */
        aux_table = spec->aux_table;
        aux = entry_spelled(run->tables, spec->aux_table, run->source + position, length);
    }

    if (run->drop_trivia && run->tables->trivia[spec->kind]) {
        run->last_token = -1;
        if (merge && run->has_pending_trivia &&
            try_merge_into(&run->pending_trivia, spec, aux_table, aux, value, position, length)) {
            return;
        }
        flush_pending_trivia(run);
        run->pending_trivia = (MsfLexerToken) {
            .pos = position,
            .len = length,
            .line = line,
            .col = column,
            .kind = (uint16_t)spec->kind,
            .form = (uint16_t)spec->form,
            .flags = spec->flags,
            .aux = aux,
            .aux_table = aux_table,
            .value = value
        };
        run->has_pending_trivia = true;
        return;
    }

    if (run->drop_trivia) {
        flush_pending_trivia(run);
    }

    if (merge && try_merge_with_previous_token(run, spec, aux_table, aux, value, position, length)) {
        return;
    }

    MsfLexerToken token = {
        .pos = position,
        .len = length,
        .line = line,
        .col = column,
        .kind = (uint16_t)spec->kind,
        .form = (uint16_t)spec->form,
        .flags = spec->flags,
        .nl = run->drop_trivia && run->newline_before,
        .aux = aux,
        .aux_table = aux_table,
        .value = value
    };
    if (run->drop_trivia) {
        run->newline_before = false;
    }

    MsfLexerResult *result = run->result;

    PUSH(run, result->toks, result->ntoks, result->toks_cap, token);

    if (run->out_of_memory) {
        return;
    }

    run->last_token = (long)result->ntoks - 1;
    remember_previous_token(run, &token);
}


static TokenSpec token_spec_of(const MsfLexerAct *action) {
    return (TokenSpec) {
        .kind = action->tok_kind,
        .form = action->tok_form,
        .flags = action->tok_flags,
        .aux_kind = action->aux_kind,
        .aux_table = action->aux_table,
        .aux = action->aux
    };
}


/*
 * `form=TABLE`: sets `form` to the form of the first row that holds, or to the action's own form
 * when none does.
 *
 * A row can ask the matcher (an `after is` that captures or counts). Returns false when the
 * matcher could not decide a row (matcher_gave_up: its steps or memory ran out): then no form
 * is known, and `form` is left as it was.
 */
static bool form_from_table(
    Run *run,
    const MsfLexerAct *action,
    uint32_t start,
    uint32_t end,
    int16_t *form
) {
    const MsfLexerTables *tables = run->tables;
    const MsfLexerDecision *table = &tables->decisions[action->form_table];

    for (uint32_t row = 0; row < table->nrows; row++) {
        int32_t condition = tables->ints[table->rows + row];

        bool unconditional = condition < 0;
        bool holds = unconditional || guard_holds(run, condition, start, end);

        /* A row the matcher could not decide neither holds nor fails. */
        if (matcher_gave_up(run)) {
            return false;
        }

        if (holds) {
            *form = (int16_t)tables->ints[action->row_forms + row];
            return true;
        }
    }

    *form = action->tok_form;
    return true;
}


/*
 * `emit`: a token for the match. An empty one has no length.
 *
 * No token is emitted while a region is open: the region itself becomes one token when it
 * closes. None either when the matcher could not decide its form: the run stops (lexer.c).
 */
static void emit_for_action(Run *run, const MsfLexerAct *action, uint32_t start, uint32_t end) {
    if (run->open_regions > 0) {
        return;
    }

    TokenSpec spec = token_spec_of(action);

    if (action->form_table >= 0 && !form_from_table(run, action, start, end, &spec.form)) {
        return;
    }

    uint32_t value = 0;

    if (action->value >= 0) {
        int64_t number = evaluate_number(run, action->value);
        if (matcher_gave_up(run)) {
            return;
        }
        if (number < 0 || number > UINT32_MAX) {
            run->result->internal_error = MSF_LEXER_STOPPED_INVALID_VALUE;
            return;
        }
        value = (uint32_t)number;
    }

    uint32_t length = action->empty ? 0 : end - start;

    emit_token(
        run,
        &spec,
        start,
        length,
        run->cursor.line,
        cursor_column(run),
        action->merge,
        value
    );
}


/* ============================================================
 * MODE STACK
 * ============================================================ */

/*
 * `push M(…)`: a new frame on the mode stack.
 *
 * The frame is built in the slot above the top and counted once it is whole: its arguments
 * read the top frame, the rule's own. (A local Frame would cost run_actions a stack guard.)
 */
static void push_mode_frame(Run *run, const MsfLexerAct *action, uint32_t start, uint32_t end) {
    const MsfLexerTables *tables = run->tables;

    MAKE_ROOM(run, run->stack, run->depth, run->stack_cap);

    /* Memory ran out. */
    if (run->depth == run->stack_cap) {
        return;
    }

    Frame *frame = &run->stack[run->depth];

    uint32_t open_position =
        action->has_open
            ? resolve_position(run, &action->open, start, end)
            : start;
    if (matcher_gave_up(run)) {
        return;
    }

    *frame = (Frame) {
        .mode = action->mode,
        .open = open_position,
        .pushed_from = start,
        .text_start = end
    };

    for (uint32_t index = 0; index < action->nargs && index < MSF_LEXER_MAX_PARAMS; index++) {
        int32_t argument = tables->ints[action->args + index];

        int64_t value = evaluate_number(run, argument);
        if (matcher_gave_up(run)) {
            return;
        }
        if (value < INT32_MIN || value > INT32_MAX) {
            run->result->internal_error = MSF_LEXER_STOPPED_INVALID_VALUE;
            return;
        }
        frame->params[index] = (int32_t)value;
    }

    if (action->region) {
        frame->region_action = action;
        frame->region_line = run->cursor.line;
        frame->region_column = cursor_column(run);
        run->open_regions++;
    }

    run->depth++;
}


/*
 * Removes the top frame from the mode stack.
 *
 * If it is a region, one token is emitted for the whole region, ending at `region_end`. Its
 * specification can be overridden (`as`), and marked unterminated (the flag bit is resolved by
 * lxc: on `as` it is already in token_override->flags, otherwise in the opening action).
 * The diagnostics the frame held are released.
 *
 * Returns true if the removed frame was a region.
 */
static bool pop_mode_frame(
    Run *run,
    const TokenSpec *token_override,
    bool unterminated,
    uint32_t region_end
) {
    run->depth--;

    Frame *removed = &run->stack[run->depth];

    const MsfLexerAct *opening = removed->region_action;
    if (opening != NULL) {
        TokenSpec spec = token_override != NULL ? *token_override : token_spec_of(opening);

        if (unterminated && token_override == NULL) {
            spec.flags |= opening->unterminated_flag;
        }

        run->open_regions--;

        if (run->open_regions == 0) {
            emit_token(
                run,
                &spec,
                removed->pushed_from,
                region_end - removed->pushed_from,
                removed->region_line,
                removed->region_column,
                false,
                0
            );
        }
    }

    if (!run->out_of_memory && removed->held_count != 0) {
        MAKE_ROOM_FOR(run, run->released, run->released_count, run->released_cap, removed->held_count);
        if (!run->out_of_memory) {
            memcpy(run->released + run->released_count, removed->held,
                   removed->held_count * sizeof *removed->held);
            run->released_count += removed->held_count;
        }
    }

    free(removed->held);

    return opening != NULL;
}


/* `end region`: pops frames up to and including the nearest region. */
static void close_region(Run *run, const MsfLexerAct *action, uint32_t region_end) {
    if (run->open_regions == 0) {
        run->result->internal_error = MSF_LEXER_STOPPED_NO_REGION;
        return;
    }

    TokenSpec as = token_spec_of(action);

    const TokenSpec *token_override = action->has_as ? &as : NULL;

    while (run->depth > 1) {
        bool removed_region = pop_mode_frame(run, token_override, action->unterminated, region_end);

        if (removed_region || matcher_gave_up(run)) {
            break;
        }
    }
}


/* ============================================================
 * ACTION EXECUTION
 * ============================================================ */

/*
 * Executes the rule's actions in the order they are written. An action with a condition runs
 * only when it holds.
 *
 * The actions stop when memory runs out, or when the matcher could not decide something an
 * action asked: its condition, or a row of the table its form comes from (the run then stops:
 * lexer.c). Nothing is done with the undecided answer, and no action after it runs.
 *
 * Then the rule's diagnostics are reported, and the cursor is advanced: to the match's end, or
 * back to its start with `rescan`, so that the same input is read again.
 */
void run_actions(Run *run, const MsfLexerRule *rule, uint32_t start, uint32_t end) {
    const MsfLexerTables *tables = run->tables;

    uint32_t resume_position = rule->rescan ? start : end;

    run->pending_count = 0;
    run->released_count = 0;

    for (uint32_t index = 0; index < rule->nacts && !matcher_gave_up(run); index++) {
        const MsfLexerAct *action = &tables->acts[rule->acts + index];

        bool has_condition = action->cond >= 0;

        if (has_condition) {
            bool holds = guard_holds(run, action->cond, start, end);

            /* A condition the matcher could not decide neither holds nor fails. */
            if (matcher_gave_up(run)) {
                break;
            }

            if (!holds) {
                continue;
            }
        }

        switch ((AKind)action->kind) {

            case A_EMIT:
                emit_for_action(run, action, start, end);
                break;

            case A_PUSH:
                push_mode_frame(run, action, start, end);
                break;

            /* The file's own frame is never popped. */
            case A_POP:
                if (run->depth > 1) {
                    pop_mode_frame(run, NULL, false, resume_position);
                }
                break;

            case A_END_REGION:
                close_region(run, action, resume_position);
                break;

            case A_DIAG:
                add_rule_diagnostic(run, action, start, end);
                break;

            /* A mark is kept as its position + 1: 0 is unset. */
            case A_MARK:
                top_frame(run)->marks[action->mark] = start + 1;
                break;

            case A_DROP_HELD:
                drop_held_diagnostics(run);
                break;

            case A_CHECK:
                check_margin(run, &tables->margins[action->margin], start);
                break;

            /* The cursor's move is resume_position's; nothing else to do. */
            case A_RESCAN:
            case A_CONTINUE:
                break;
        }
    }

    if (matcher_gave_up(run)) {
        return;
    }

    /* The rule's own diagnostics, then what the frames it closed held. */
    for (size_t index = 0; index < run->pending_count && !run->out_of_memory; index++) {
        report_diagnostic(run, run->pending[index]);
    }

    for (size_t index = 0; index < run->released_count && !run->out_of_memory; index++) {
        report_diagnostic(run, run->released[index]);
    }

    if (!matcher_gave_up(run)) {
        advance_cursor(run, resume_position);
    }
}
