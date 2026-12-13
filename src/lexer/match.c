/*
 * match.c
 *
 * The backtracking matcher.
 *
 * A mode's DFA decides at which lengths a rule may match, but a DFA cannot count or capture.
 * These are only approximated in it:
 *
 *   - a capture:                     name:x
 *   - a repeat counted by a number:  x{h}, x{#n}
 *   - a pattern with exceptions:     A without B
 *
 * For a rule that has any of these, this file decides whether the rule's pattern matches
 * exactly the span the DFA gave, and where its captures are (match_exactly). It also answers a
 * lookahead that counts the same way (match_prefix).
 *
 * The matcher is a loop, not a recursion: how long a token is never reaches the C stack. Its
 * state lives on the heap, in run->matcher:
 *
 *   continuations  what comes after a pattern, a chain of links
 *   choices        each place where the match could go another way
 *   undo log       each capture written, with the value it wrote over
 *   widths         the width of each unit a repeat of one unit may give back
 *
 * When the rest of a match fails, the matcher goes back to the last choice: what was made
 * after it is dropped, the captures written since are put back, and the choice's next way is
 * taken. The ways are tried in the order a recursive backtracker tries them: alternatives as
 * written, repeats greedily and then fewer. So the first match found, and its captures, are
 * the same.
 *
 * A repeat of one unit (a literal, a class, a byte range) takes all its units at once and
 * gives them back one by one: one choice for the whole repeat, and one byte for each unit.
 *
 * A `without` check uses a generated exclusion automaton over the span its left operand matched.
 *
 * A match may take MATCHER_MIN_STEPS steps, and MATCHER_STEPS_PER_BYTE more for each byte it
 * may read. When they run out, the matcher has not decided: run->matcher_out_of_steps is set,
 * and the run stops (lexer.c, MSF_LEXER_STOPPED_UNDECIDED). Running out is never taken for
 * "does not match". When memory runs out, run->out_of_memory is set, and the run stops too.
 *
 * This file owns run->captures, run->matcher, run->matcher_steps_left and
 * run->matcher_out_of_steps. It does NOT decide which rule wins: it only says whether one
 * pattern matches.
 */

#include "internal.h"


/* ============================================================
 * LIMITS
 * ============================================================ */

/*
 * The steps one match may take: a guard against patterns whose backtracking is exponential.
 * Each pattern the matcher enters is a step, and so is each unit a repeat of one unit tries.
 *
 * The least is the fixed budget every match had before the budget grew with the bytes: a match
 * that finished within it then finishes the same way now. Per byte, 16 is four times the most
 * the Swift corpora took (2026-12: 4 steps a byte, 48 steps a match).
 *
 * A lookahead (match_prefix) may read up to the end of the source, so its steps grow with what
 * is left of the source, not with what its pattern reads. A lookahead that truly takes many
 * steps, asked at many positions, may then cost more in all than the fixed budget allowed.
 */
enum {
    MATCHER_MIN_STEPS = 1000000,
    MATCHER_STEPS_PER_BYTE = 16
};


/* ============================================================
 * CONTINUATIONS, CHOICES, AND THE UNDO LOG
 * ============================================================ */

/* A chain of continuations ends in one of these instead of a link's index. */
static const uint32_t ENDS_EXACTLY = UINT32_MAX;       /* at the search's end */
static const uint32_t ENDS_ANYWHERE = UINT32_MAX - 1;  /* anywhere: a lookahead, or B inside A */

/*
 * The stacks are indexed with uint32_t, below the chain's two ends. One that would grow past
 * this is treated as memory running out.
 */
static const size_t MOST_ON_A_STACK = UINT32_MAX - 2;

/* No pattern: the goal is only to go on (also the tables' none, any negative index). */
enum { NO_PATTERN = -1 };


typedef enum {
    NEXT_PATTERN,   /* match this pattern next */
    NEXT_REPEAT,    /* one more of a repeat, or what comes after it */
    CAPTURE_END,    /* a capture ends here */
    WITHOUT_CHECK,  /* A without B: B must not match inside what A matched */
} ContinuationKind;

/* One link of a chain: something to do next, then the link `next`. */
struct MatcherContinuation {
    uint8_t kind; /* ContinuationKind */

    union {
        /* NEXT_PATTERN: the pattern to match. NEXT_REPEAT: the repeated one. WITHOUT_CHECK: the exclusion DFA. */
        int32_t pattern;

        /* CAPTURE_END: the capture's slot. */
        int32_t slot;
    };

    /* The link after this one: an index, ENDS_EXACTLY or ENDS_ANYWHERE. */
    uint32_t next;

    /* NEXT_REPEAT, WITHOUT_CHECK: where the repeated pattern, or A, began. */
    uint32_t started_at;

    /* NEXT_REPEAT: repeats matched so far, and the bounds (max < 0: none). */
    uint32_t count;
    int32_t min;
    int32_t max;
};

typedef struct MatcherContinuation MatcherContinuation;


typedef enum {
    NEXT_ALTERNATIVE,  /* the alternatives' next kid */
    STOP_REPEATING,    /* a repeat ends here: what comes after it */
    FEWER_UNITS,       /* a repeat of one unit gives one back */
} ChoiceKind;

/* A place where the match can go another way when the way it took fails. */
struct MatcherChoice {
    uint8_t kind; /* ChoiceKind */

    /* Where the match goes on, and with what, when it comes back here. */
    uint32_t position;
    uint32_t next;

    /*
     * The stacks' heights when the choice was made: what is above them is dropped when the
     * match comes back. The widths of a FEWER_UNITS choice's own units are below `widths`.
     */
    uint32_t continuations;
    uint32_t undo;
    uint32_t widths;

    union {
        /* NEXT_ALTERNATIVE: the alternatives, and their kid to try next. */
        struct {
            int32_t pattern;
            uint32_t kid;
        } alternatives;

        /* FEWER_UNITS: the units still taken, and the fewest the repeat allows. */
        struct {
            uint32_t taken;
            uint32_t fewest;
            uint8_t fixed_width;
        } units;
    };
};

typedef struct MatcherChoice MatcherChoice;


/* A capture's start or end, as it was before the match wrote over it. */
struct MatcherUndo {
    int32_t slot;
    bool is_end;
    uint32_t old_value;
};

typedef struct MatcherUndo MatcherUndo;


/* The heights of the matcher's stacks. */
typedef struct {
    size_t continuations;
    size_t choices;
    size_t undo;
    size_t widths;
} Heights;


/* ============================================================
 * A SEARCH AND ITS STEPS
 * ============================================================ */

/* What one step of a search did. */
typedef enum {
    STEP_GO_ON,    /* the goal changed: go on with it */
    STEP_FAILED,   /* this way does not match: go back to the last choice */
    STEP_MATCHED,  /* the whole pattern matched */
    STEP_GAVE_UP,  /* out of steps, or of memory: nothing is decided */
} Step;


/* Where a search is: match `pattern` at `position` (NO_PATTERN: nothing), then `next`. */
typedef struct {
    int32_t pattern;
    uint32_t position;
    uint32_t next;
} Goal;


typedef struct {
    Run *run;

    /*
     * No byte at or past `end` is read. A match must end exactly here, unless its chain ends in
     * ENDS_ANYWHERE.
     */
    uint32_t end;

    /* The stacks when the search began: its own choices are above. */
    Heights base;
} Search;


typedef enum {
    SEARCH_NO_MATCH,
    SEARCH_MATCHED,
    SEARCH_GAVE_UP,
} SearchResult;


static SearchResult run_search(
    Run *run,
    int32_t pattern,
    uint32_t position,
    uint32_t end,
    uint32_t next
);


/* ============================================================
 * THE STACKS
 * ============================================================ */

static Heights heights_now(const Run *run) {
    return (Heights) {
        .continuations = run->matcher.continuation_count,
        .choices = run->matcher.choice_count,
        .undo = run->matcher.undo_count,
        .widths = run->matcher.width_count
    };
}


/*
 * Whether the stacks are still small enough to be indexed with uint32_t. When they are not,
 * out_of_memory is set.
 */
static bool stacks_have_room(Run *run) {
    const MatcherStacks *stacks = &run->matcher;

    bool have_room =
        stacks->continuation_count < MOST_ON_A_STACK &&
        stacks->undo_count < MOST_ON_A_STACK &&
        stacks->width_count < MOST_ON_A_STACK;

    if (!have_room) {
        run->out_of_memory = true;
    }

    return have_room;
}


/* Adds a link; its index goes to *index. False when memory ran out. */
static bool add_continuation(Run *run, MatcherContinuation continuation, uint32_t *index) {
    MatcherStacks *stacks = &run->matcher;

    if (!stacks_have_room(run)) {
        return false;
    }

    size_t before = stacks->continuation_count;

    PUSH(run, stacks->continuations, stacks->continuation_count, stacks->continuation_cap,
         continuation);

    *index = (uint32_t)before;
    return stacks->continuation_count > before;
}


/* Adds a choice, with the stacks' heights now. False when memory ran out. */
static bool add_choice(Run *run, MatcherChoice choice) {
    MatcherStacks *stacks = &run->matcher;

    if (!stacks_have_room(run)) {
        return false;
    }

    choice.continuations = (uint32_t)stacks->continuation_count;
    choice.undo = (uint32_t)stacks->undo_count;
    choice.widths = (uint32_t)stacks->width_count;

    size_t before = stacks->choice_count;

    PUSH(run, stacks->choices, stacks->choice_count, stacks->choice_cap, choice);

    return stacks->choice_count > before;
}


/* Writes a capture's start or end, logging what it was. False when memory ran out. */
static bool write_capture(Run *run, int32_t slot, bool is_end, uint32_t value) {
    MatcherStacks *stacks = &run->matcher;
    if (!stacks_have_room(run)) {
        return false;
    }
    uint32_t *place = is_end ? &run->captures.end[slot] : &run->captures.start[slot];

    MatcherUndo undo = {
        .slot = slot,
        .is_end = is_end,
        .old_value = *place
    };

    size_t before = stacks->undo_count;

    PUSH(run, stacks->undo, stacks->undo_count, stacks->undo_cap, undo);

    if (stacks->undo_count == before) {
        return false;
    }

    *place = value;
    return true;
}


/* Puts back the captures written since the undo log was `height` long. */
static void undo_captures(Run *run, size_t height) {
    MatcherStacks *stacks = &run->matcher;

    while (stacks->undo_count > height) {
        const MatcherUndo *undo = &stacks->undo[--stacks->undo_count];

        uint32_t *place =
            undo->is_end ? &run->captures.end[undo->slot] : &run->captures.start[undo->slot];

        *place = undo->old_value;
    }
}


/* Drops what was made above the heights. The captures stay as they are. */
static void drop_above(Run *run, Heights heights) {
    run->matcher.continuation_count = heights.continuations;
    run->matcher.choice_count = heights.choices;
    run->matcher.undo_count = heights.undo;
    run->matcher.width_count = heights.widths;
}


/* Takes one step. False, with run->matcher_out_of_steps set, when none are left. */
static bool take_step(Run *run) {
    if (run->matcher_steps_left <= 0) {
        run->matcher_out_of_steps = true;
        return false;
    }

    run->matcher_steps_left--;
    return true;
}


/* ============================================================
 * ONE UNIT: A LITERAL, A CLASS, A BYTE RANGE
 * ============================================================ */

/* The pattern's i-th kid. */
static int32_t kid_of(const MsfLexerTables *tables, const MsfLexerPat *pattern, uint32_t index) {
    return (int32_t)tables->pat_kids[pattern->kids + index];
}


/* Whether `scalar` is in one of `count` sorted (lo, hi) pairs. */
static bool ranges_contain(const uint32_t *ranges, uint32_t count, uint32_t scalar) {
    uint32_t low = 0;
    uint32_t high = count;

    while (low < high) {
        uint32_t middle = low + (high - low) / 2;

        uint32_t range_low = ranges[2 * middle];
        uint32_t range_high = ranges[2 * middle + 1];

        if (scalar < range_low) {
            high = middle;
        } else if (scalar > range_high) {
            low = middle + 1;
        } else {
            return true;
        }
    }

    return false;
}


/*
 * Whether a literal, a class or a byte range matches at `position`. When it does, *width is how
 * many bytes it took: a literal its bytes, a class one well-formed scalar in its ranges, a byte
 * range one byte between blo and bhi.
 */
static bool match_unit(
    const Search *search,
    const MsfLexerPat *pattern,
    uint32_t position,
    uint32_t *width
) {
    const Run *run = search->run;
    uint32_t room = search->end - position;

    switch ((PKind)pattern->kind) {

        case P_LIT: {
            bool fits = pattern->nbytes <= room;

            if (!fits ||
                memcmp(run->source + position, run->tables->pat_bytes + pattern->bytes,
                       pattern->nbytes) != 0) {
                return false;
            }

            *width = pattern->nbytes;
            return true;
        }

        case P_CLASS: {
            if (room == 0) {
                return false;
            }

            if (pattern->unit_width == 1) {
                uint8_t byte = run->source[position];
                *width = 1;
                return byte < 0x80 &&
                       ranges_contain(run->tables->pat_ranges + 2 * pattern->ranges,
                                      pattern->nranges, byte);
            }

            decoder_utf8_unit_t unit = decoder_utf8_read(run->source, search->end, position);

            bool well_formed = unit.status == DECODER_UTF8_OK;

            if (!well_formed ||
                !ranges_contain(run->tables->pat_ranges + 2 * pattern->ranges, pattern->nranges,
                                unit.scalar)) {
                return false;
            }

            *width = unit.length;
            return true;
        }

        case P_BYTES: {
            if (room == 0) {
                return false;
            }

            uint8_t byte = run->source[position];

            if (byte < pattern->blo || byte > pattern->bhi) {
                return false;
            }

            *width = 1;
            return true;
        }

        default:
            return false;
    }
}


/* ============================================================
 * REPEATS
 * ============================================================ */

/* Whether `count` repeats may be followed by one more (max < 0: no upper bound). */
static bool may_repeat_again(uint32_t count, int32_t max) {
    return max < 0 || count < (uint32_t)max;
}


/* Whether `count` repeats are enough (a negative min, a count not known yet: none are needed). */
static bool enough_repeats(uint32_t count, int32_t min) {
    return min <= 0 || count >= (uint32_t)min;
}


/*
 * A repeat of one unit: as many units as there are, then what comes next. When the rest fails,
 * the units are given back one by one, down to the fewest the repeat allows (a FEWER_UNITS
 * choice): the order in which a repeat taken one unit at a time tries them.
 *
 * Only the units that may be given back keep their widths.
 */
static Step repeat_units(
    Search *search,
    Goal *goal,
    const MsfLexerPat *unit,
    int32_t min,
    int32_t max
) {
    Run *run = search->run;
    MatcherStacks *stacks = &run->matcher;

    uint32_t fewest = min > 0 ? (uint32_t)min : 0;
    uint32_t position = goal->position;
    uint32_t taken = 0;
    uint8_t fixed_width = unit->unit_width > 0 ? (uint8_t)unit->unit_width : 0;

    while (may_repeat_again(taken, max)) {
        if (!take_step(run)) {
            return STEP_GAVE_UP;
        }

        uint32_t width;

        if (!match_unit(search, unit, position, &width)) {
            break;
        }

        bool may_give_back = taken >= fewest;

        if (may_give_back && fixed_width == 0) {
            if (!stacks_have_room(run)) {
                return STEP_GAVE_UP;
            }
            PUSH(run, stacks->widths, stacks->width_count, stacks->width_cap, (uint8_t)width);

            if (run->out_of_memory) {
                return STEP_GAVE_UP;
            }
        }

        position += width;
        taken++;
    }

    if (!enough_repeats(taken, min)) {
        return STEP_FAILED;
    }

    if (taken > fewest) {
        MatcherChoice fewer = {
            .kind = FEWER_UNITS,
            .position = position,
            .next = goal->next,
            .units = {
                .taken = taken,
                .fewest = fewest,
                .fixed_width = fixed_width
            }
        };

        if (!add_choice(run, fewer)) {
            return STEP_GAVE_UP;
        }
    }

    goal->pattern = NO_PATTERN;
    goal->position = position;
    return STEP_GO_ON;
}


/*
 * Matches the repeated pattern once more, greedily; when the rest fails, the repeat stops here
 * instead (a STOP_REPEATING choice).
 *
 * `count` repeats are already matched; between `min` and `max` are wanted (max < 0: no upper
 * bound).
 */
static Step repeat(
    Search *search,
    Goal *goal,
    int32_t repeated,
    uint32_t count,
    int32_t min,
    int32_t max
) {
    Run *run = search->run;

    bool enough = enough_repeats(count, min);

    if (!may_repeat_again(count, max)) {
        if (!enough) {
            return STEP_FAILED;
        }

        goal->pattern = NO_PATTERN;
        return STEP_GO_ON;
    }

    if (enough) {
        MatcherChoice stop = {
            .kind = STOP_REPEATING,
            .position = goal->position,
            .next = goal->next
        };

        if (!add_choice(run, stop)) {
            return STEP_GAVE_UP;
        }
    }

    MatcherContinuation again = {
        .kind = NEXT_REPEAT,
        .pattern = repeated,
        .next = goal->next,
        .started_at = goal->position,
        .count = count + 1,
        .min = min,
        .max = max
    };

    if (!add_continuation(run, again, &goal->next)) {
        return STEP_GAVE_UP;
    }

    goal->pattern = repeated;
    return STEP_GO_ON;
}


/* A repeat entered: a repeat of one unit all at once, any other one repeat at a time. */
static Step enter_repeat(Search *search, Goal *goal, int32_t repeated, int32_t min, int32_t max) {
    const MsfLexerTables *tables = search->run->tables;

    bool repeats_one_unit = repeated >= 0 && tables->pats[repeated].unit_width != 0;

    if (repeats_one_unit) {
        return repeat_units(search, goal, &tables->pats[repeated], min, max);
    }

    return repeat(search, goal, repeated, 0, min, max);
}


/* ============================================================
 * PATTERNS
 * ============================================================ */

/*
 * A sequence: its first kid, then a link for each other kid; the last one's is what comes
 * after the sequence.
 */
static Step enter_sequence(Search *search, Goal *goal, const MsfLexerPat *pattern) {
    Run *run = search->run;

    if (pattern->nkids == 0) {
        goal->pattern = NO_PATTERN;
        return STEP_GO_ON;
    }

    for (uint32_t index = pattern->nkids; index-- > 1;) {
        MatcherContinuation kid = {
            .kind = NEXT_PATTERN,
            .pattern = kid_of(run->tables, pattern, index),
            .next = goal->next
        };

        if (!add_continuation(run, kid, &goal->next)) {
            return STEP_GAVE_UP;
        }
    }

    goal->pattern = kid_of(run->tables, pattern, 0);
    return STEP_GO_ON;
}


/* Alternatives: the first kid; the others are a choice, tried in the order written. */
static Step enter_alternatives(
    Search *search,
    Goal *goal,
    int32_t pattern_index,
    const MsfLexerPat *pattern
) {
    Run *run = search->run;

    if (pattern->nkids == 0) {
        return STEP_FAILED;
    }

    if (pattern->nkids > 1) {
        MatcherChoice others = {
            .kind = NEXT_ALTERNATIVE,
            .position = goal->position,
            .next = goal->next,
            .alternatives = {
                .pattern = pattern_index,
                .kid = 1
            }
        };

        if (!add_choice(run, others)) {
            return STEP_GAVE_UP;
        }
    }

    goal->pattern = kid_of(run->tables, pattern, 0);
    return STEP_GO_ON;
}


/* A repeat counted by a mode parameter, or by a capture's length: exactly that many. */
static Step enter_counted(Search *search, Goal *goal, const MsfLexerPat *pattern) {
    Run *run = search->run;

    bool counts_a_capture = pattern->count_kind != 0;

    int64_t times = counts_a_capture ? (int64_t)capture_length(run, pattern->slot)
                                     : mode_parameter(run, pattern->slot);
    if (times < 0 || times > INT32_MAX) {
        return STEP_FAILED;
    }

    int32_t count = (int32_t)times;
    return enter_repeat(search, goal, kid_of(run->tables, pattern, 0), count, count);
}


/*
 * A capture: its kid, with the capture's start set here and its end where the kid ends. Both
 * are put back when the match comes back past here.
 */
static Step enter_capture(Search *search, Goal *goal, const MsfLexerPat *pattern) {
    Run *run = search->run;
    int32_t slot = pattern->slot;

    if (!write_capture(run, slot, false, goal->position)) {
        return STEP_GAVE_UP;
    }

    MatcherContinuation capture_end = {
        .kind = CAPTURE_END,
        .slot = slot,
        .next = goal->next
    };

    if (!add_continuation(run, capture_end, &goal->next)) {
        return STEP_GAVE_UP;
    }

    goal->pattern = kid_of(run->tables, pattern, 0);
    return STEP_GO_ON;
}


/* A without B: A, then a check that B matches nowhere inside it. */
static Step enter_without(Search *search, Goal *goal, const MsfLexerPat *pattern) {
    Run *run = search->run;

    MatcherContinuation check = {
        .kind = WITHOUT_CHECK,
        .pattern = pattern->slot,
        .next = goal->next,
        .started_at = goal->position
    };

    if (!add_continuation(run, check, &goal->next)) {
        return STEP_GAVE_UP;
    }

    goal->pattern = kid_of(run->tables, pattern, 0);
    return STEP_GO_ON;
}


/* The goal's pattern entered at its position. Each pattern entered takes one step. */
static Step enter_pattern(Search *search, Goal *goal) {
    Run *run = search->run;

    if (!take_step(run)) {
        return STEP_GAVE_UP;
    }

    const MsfLexerTables *tables = run->tables;
    int32_t pattern_index = goal->pattern;
    const MsfLexerPat *pattern = &tables->pats[pattern_index];

    switch ((PKind)pattern->kind) {

        case P_LIT:
        case P_CLASS:
        case P_BYTES: {
            uint32_t width;

            if (!match_unit(search, pattern, goal->position, &width)) {
                return STEP_FAILED;
            }

            goal->pattern = NO_PATTERN;
            goal->position += width;
            return STEP_GO_ON;
        }

        case P_SEQ:
            return enter_sequence(search, goal, pattern);

        case P_ALT:
            return enter_alternatives(search, goal, pattern_index, pattern);

        case P_REP:
            return enter_repeat(
                search,
                goal,
                kid_of(tables, pattern, 0),
                pattern->min,
                pattern->max
            );

        case P_PARAMREP:
            return enter_counted(search, goal, pattern);

        case P_CAPTURE:
            return enter_capture(search, goal, pattern);

        case P_WITHOUT:
            return enter_without(search, goal, pattern);

        case P_EOF:
            if (goal->position < run->source_length) {
                return STEP_FAILED;
            }

            goal->pattern = NO_PATTERN;
            return STEP_GO_ON;

        /* The compiler leaves none of these to the matcher. */
        case P_BOF:
        case P_STAR:
        case P_PLUS:
        case P_OPT:
            return STEP_FAILED;
    }

    return STEP_FAILED;
}


/* ============================================================
 * WHAT COMES NEXT
 * ============================================================ */

/*
 * Goes on at the goal's position with the link it names.
 *
 * At the end of the chain, the match ends: exactly at the search's end, or anywhere.
 */
static Step go_on(Search *search, Goal *goal) {
    Run *run = search->run;

    if (goal->next == ENDS_EXACTLY) {
        return goal->position == search->end ? STEP_MATCHED : STEP_FAILED;
    }

    if (goal->next == ENDS_ANYWHERE) {
        return STEP_MATCHED;
    }

    /* A copy: the stack may move while another link is added. */
    MatcherContinuation next = run->matcher.continuations[goal->next];

    goal->next = next.next;

    switch ((ContinuationKind)next.kind) {

        case NEXT_PATTERN:
            goal->pattern = next.pattern;
            return STEP_GO_ON;

        case NEXT_REPEAT: {
            /* The repeated pattern matched nothing: more of it changes nothing. */
            bool matched_nothing = goal->position == next.started_at;

            if (matched_nothing) {
                return STEP_GO_ON;
            }

            return repeat(search, goal, next.pattern, next.count, next.min, next.max);
        }

        case CAPTURE_END:
            if (!write_capture(run, next.slot, true, goal->position)) {
                return STEP_GAVE_UP;
            }

            return STEP_GO_ON;

        case WITHOUT_CHECK: {
            const MsfLexerDfa *dfa = &run->tables->dfas[next.pattern];
            uint32_t state = dfa->start;

            for (uint32_t at = next.started_at; at < goal->position; at++) {
                if (!take_step(run)) {
                    return STEP_GAVE_UP;
                }
                state = msf_lexer_dfa_step(dfa, state, run->source[at]);
                if (dfa_accepts(dfa, state)) {
                    return STEP_FAILED;
                }
            }
            return STEP_GO_ON;
        }
    }

    return STEP_FAILED;
}


/* ============================================================
 * GOING BACK
 * ============================================================ */

/*
 * Goes back to the search's last choice and sets the goal to its next way. What was made after
 * the choice is dropped, and the captures written since are put back. A choice with no way
 * left after this one is dropped too.
 *
 * Returns STEP_FAILED when the search has no choice left.
 */
static Step go_back(Search *search, Goal *goal) {
    Run *run = search->run;
    MatcherStacks *stacks = &run->matcher;

    if (stacks->choice_count == search->base.choices) {
        return STEP_FAILED;
    }

    MatcherChoice *choice = &stacks->choices[stacks->choice_count - 1];

    undo_captures(run, choice->undo);
    stacks->continuation_count = choice->continuations;
    stacks->width_count = choice->widths;

    goal->next = choice->next;

    switch ((ChoiceKind)choice->kind) {

        case NEXT_ALTERNATIVE: {
            const MsfLexerPat *alternatives = &run->tables->pats[choice->alternatives.pattern];

            goal->pattern = kid_of(run->tables, alternatives, choice->alternatives.kid);
            goal->position = choice->position;

            choice->alternatives.kid++;

            bool no_kid_left = choice->alternatives.kid == alternatives->nkids;

            if (no_kid_left) {
                stacks->choice_count--;
            }

            return STEP_GO_ON;
        }

        case STOP_REPEATING:
            goal->pattern = NO_PATTERN;
            goal->position = choice->position;

            stacks->choice_count--;
            return STEP_GO_ON;

        /* Give back one fixed-width unit or read its width from the stack. */
        case FEWER_UNITS: {
            uint32_t width = choice->units.fixed_width;
            if (width == 0) {
                stacks->width_count--;
                choice->widths--;
                width = stacks->widths[stacks->width_count];
            }
            choice->units.taken--;
            choice->position -= width;

            goal->pattern = NO_PATTERN;
            goal->position = choice->position;

            bool at_fewest = choice->units.taken == choice->units.fewest;

            if (at_fewest) {
                stacks->choice_count--;
            }

            return STEP_GO_ON;
        }
    }

    return STEP_FAILED;
}


/* ============================================================
 * A SEARCH
 * ============================================================ */

/*
 * Whether the pattern at `position`, then the chain `next`, matches, reading no byte at or past
 * `end`.
 *
 * When it matches, the captures stay as the match set them; otherwise they are put back.
 * Either way, the stacks are left as they were.
 */
static SearchResult run_search(
    Run *run,
    int32_t pattern,
    uint32_t position,
    uint32_t end,
    uint32_t next
) {
    Search this_search = {
        .run = run,
        .end = end,
        .base = heights_now(run)
    };

    Goal goal = {
        .pattern = pattern,
        .position = position,
        .next = next
    };

    for (;;) {
        bool has_pattern = goal.pattern >= 0;

        Step step = has_pattern ? enter_pattern(&this_search, &goal) : go_on(&this_search, &goal);

        if (step == STEP_FAILED) {
            step = go_back(&this_search, &goal);
        }

        switch (step) {

            case STEP_GO_ON:
                continue;

            case STEP_MATCHED:
                drop_above(run, this_search.base);
                return SEARCH_MATCHED;

            case STEP_FAILED:
                undo_captures(run, this_search.base.undo);
                drop_above(run, this_search.base);
                return SEARCH_NO_MATCH;

            case STEP_GAVE_UP:
                undo_captures(run, this_search.base.undo);
                drop_above(run, this_search.base);
                return SEARCH_GAVE_UP;
        }
    }
}


/* ============================================================
 * ENTRY POINTS
 * ============================================================ */

/*
 * A match started from outside the matcher: the pattern at `position`, reading no byte at or
 * past `end`, with the steps for that many bytes. With ENDS_EXACTLY, it must end at `end`.
 *
 * Once the matcher has given up, it answers nothing more: the run is stopping.
 */
static bool match_from(Run *run, int32_t pattern, uint32_t position, uint32_t end, uint32_t ends) {
    if (matcher_gave_up(run)) {
        return false;
    }

    run->matcher_steps_left =
        MATCHER_MIN_STEPS + (int64_t)MATCHER_STEPS_PER_BYTE * (end - position);

    return run_search(run, pattern, position, end, ends) == SEARCH_MATCHED;
}


bool match_exactly(Run *run, int32_t pattern, uint32_t start, uint32_t end) {
    /* Every capture starts empty, at the match's start. */
    for (int slot = 0; slot < MSF_LEXER_MAX_CAPS; slot++) {
        run->captures.start[slot] = start;
        run->captures.end[slot] = start;
    }

    return match_from(run, pattern, start, end, ENDS_EXACTLY);
}


bool match_prefix(Run *run, int32_t pattern, uint32_t position) {
    return match_from(run, pattern, position, run->source_length, ENDS_ANYWHERE);
}


void matcher_end(Run *run) {
    free(run->matcher.continuations);
    free(run->matcher.choices);
    free(run->matcher.undo);
    free(run->matcher.widths);
}
