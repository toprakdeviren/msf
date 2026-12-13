/*
 * failure.c
 *
 * What a parse tells its caller besides the tree:
 *
 *   - The farthest failure, for the error report: the farthest token a test failed at, and
 *     which tests failed there (MsfParserResult.expected). Kept only in a second run, after a
 *     failed one: it costs at every failed test.
 *   - The hints (`hint`): byte positions the caller should lex again. They outlive a match
 *     that is put back: no checkpoint holds them.
 *
 * This file owns parse->farthest, parse->expected_count, out->expected and out->hints.
 */

#include "internal.h"


void clear_expected(MsfParserResult *result) {
    for (int index = 0; index < MSF_PARSER_MAX_EXPECTED; index++) {
        result->expected[index] = -1;
    }
}


void forget_failures(Parse *parse) {
    parse->farthest = (Position) { 0 };
    parse->expected_count = 0;
    clear_expected(parse->out);
}


void remember_failure(Parse *parse, int32_t test) {
    Position at = parse->position;
    Position farthest = parse->farthest;

    if (at.token < farthest.token || (at.token == farthest.token && at.offset < farthest.offset)) {
        return;
    }

    if (at.token != farthest.token || at.offset != farthest.offset) {
        forget_failures(parse);
        parse->farthest = at;
    }

    if (test < 0) {
        return;
    }

    const uint32_t *descriptions = parse->syntax->test_descriptions;
    for (int index = 0; index < parse->expected_count; index++) {
        int32_t existing = parse->out->expected[index];

        if (existing == test || (descriptions != NULL && descriptions[existing] == descriptions[test])) {
            return;
        }
    }

    if (parse->expected_count < MSF_PARSER_MAX_EXPECTED) {
        parse->out->expected[parse->expected_count] = test;
        parse->expected_count++;
    }
}


void remember_stop(Parse *parse) {
    if (!parse->recorded_stop) {
        parse->recorded_stop = true;
        parse->out->error_token = parse->position.token;
        parse->out->error_offset = parse->position.offset;
        clear_expected(parse->out);
    }
}


void add_hint(Parse *parse, uint32_t position) {
    if (!parse->collect_hints || parse_stopped(parse)) {
        return;
    }

    MsfParserResult *out = parse->out;

    size_t at = positions_from(out->hints, out->nhints, position);
    if (at < out->nhints && out->hints[at] == position) {
        return;
    }

    MAKE_ROOM(parse, out->hints, out->nhints, out->hints_cap);

    bool memory_ran_out = out->nhints == out->hints_cap;

    if (memory_ran_out) {
        return;
    }

    positions_insert_at(out->hints, &out->nhints, at, position);
}
