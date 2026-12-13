/*
 * conditions.c
 *
 * Conditional compilation (the rules' `conditional`, msf_sema_conditions): which branch of each
 * conditional node (`#if`) is compiled.
 *
 * A condition is evaluated over what the caller gives (MsfSemaConditions) in three values: true,
 * false, or not known. `&&` and `||` are Kleene's: `false && x` is false and `true || x` true
 * whatever x is, so a known part can decide a condition with an unknown one.
 *
 * The branches are tried in order. The first whose condition is true is compiled; one whose
 * condition is false is not. When a condition is not known, that branch and every one after it
 * are compiled, as if nothing were said (MSF_SEMA_BRANCH_UNKNOWN).
 *
 * What a branch not compiled holds is marked in out->dropped; the caller removes it from the
 * tree (msf_parser_prune) before anything else reads it.
 *
 * The words (`&&`, `os`, `canImport`) are the rules'. Nothing here knows a language.
 */

#include "msf/sema.h"

#include <stdlib.h>
#include <string.h>

#include "common.h" /* PUSH, new_zeroed_array, same_bytes */


/* A condition's value. */
typedef enum {
    NOT_KNOWN = -1,
    IS_FALSE = 0,
    IS_TRUE = 1
} Truth;


typedef struct {
    const MsfSemaTables *rules;
    const MsfSemaConditional *conditional;
    const uint8_t *source;
    const MsfLexerToken *tokens;
    const MsfParserResult *tree;
    const MsfSemaConditions *given;
    MsfSemaCompiled *out;
} Evaluation;


/* The most components a version has (`5.9.1`); more are not compared. */
enum { VERSION_PARTS = 5 };


/* ============================================================
 * THE TREE
 * ============================================================ */

static const MsfParserNode *node_at(const Evaluation *evaluation, uint32_t node) {
    return &evaluation->tree->nodes[node];
}

static uint32_t kid_at(const Evaluation *evaluation, uint32_t node, uint32_t index) {
    return evaluation->tree->kids[node_at(evaluation, node)->kids + index];
}

static bool is_leaf(const Evaluation *evaluation, uint32_t node) {
    return node_at(evaluation, node)->kind == MSF_PARSER_LEAF;
}

static const MsfLexerToken *leaf_token(const Evaluation *evaluation, uint32_t leaf) {
    return &evaluation->tokens[node_at(evaluation, leaf)->first];
}

static bool kind_in(const Evaluation *evaluation, int32_t kind, MsfSemaList kinds) {
    if (kinds.n == 0 || kind < 0) {
        return false;
    }
    const MsfSemaTables *rules = evaluation->rules;
    if (kinds.at < rules->nselector_bit_row) {
        uint16_t row = rules->selector_bit_row[kinds.at];
        if (row != UINT16_MAX) {
            size_t base = (size_t)MSF_SEMA_SEL_WORDS * row;
            if (base + MSF_SEMA_SEL_WORDS <= rules->nselector_bits) {
                uint32_t bit = (uint32_t)kind;
                return bit < MSF_SEMA_SEL_WORDS * 64 &&
                       ((rules->selector_bits[base + bit / 64] >> (bit % 64)) & 1) != 0;
            }
        }
    }
    for (uint32_t index = 0; index < kinds.n; index++) {
        if (rules->selectors[kinds.at + index].id == kind) {
            return true;
        }
    }

    return false;
}


/* Whether the leaf is spelled as one of the list's spellings. */
static bool spelled_as(const Evaluation *evaluation, uint32_t leaf, MsfSemaList spellings) {
    const MsfSemaTables *rules = evaluation->rules;
    const MsfLexerToken *token = leaf_token(evaluation, leaf);

    for (uint32_t index = 0; index < spellings.n; index++) {
        uint32_t at = rules->spellings[2 * (spellings.at + index)];
        uint32_t length = rules->spellings[2 * (spellings.at + index) + 1];

        if (same_bytes(evaluation->source + token->pos, token->len, rules->text + at, length)) {
            return true;
        }
    }

    return false;
}


static bool leaf_spelled(const Evaluation *evaluation, uint32_t leaf, const char *text) {
    const MsfLexerToken *token = leaf_token(evaluation, leaf);

    return same_bytes(evaluation->source + token->pos, token->len, text, strlen(text));
}


/* ============================================================
 * VERSIONS
 * ============================================================ */

/* `5.9.1` as its numbers; what is not written is 0. */
static void read_version(const char *text, size_t length, uint32_t parts[VERSION_PARTS]) {
    memset(parts, 0, VERSION_PARTS * sizeof *parts);

    int part = 0;

    for (size_t at = 0; at < length && part < VERSION_PARTS; at++) {
        char character = text[at];

        if (character == '.') {
            part++;
        } else if (character >= '0' && character <= '9') {
            uint32_t digit = (uint32_t)(character - '0');
            if (parts[part] > (UINT32_MAX - digit) / 10) {
                parts[part] = UINT32_MAX;
            } else {
                parts[part] = parts[part] * 10 + digit;
            }
        }
    }
}


/*
 * The text of a version as written (`5.9`, `6.4.2`: a number, or one with members after it), its
 * tokens one after another with nothing between them; false when it is not one.
 */
static bool version_text(const Evaluation *evaluation, uint32_t number, const char **text, size_t *length) {
    const MsfParserNode *written = node_at(evaluation, number);

    if (written->end <= written->first) {
        return false;
    }

    for (uint32_t at = written->first; at < written->end; at++) {
        const MsfLexerToken *token = &evaluation->tokens[at];
        bool digits_or_dot = token->len > 0;

        for (uint32_t i = 0; i < token->len && digits_or_dot; i++) {
            char character = (char)evaluation->source[token->pos + i];
            digits_or_dot = (character >= '0' && character <= '9') || character == '.';
        }

        bool follows = at == written->first ||
            token->pos == evaluation->tokens[at - 1].pos + evaluation->tokens[at - 1].len;

        if (!digits_or_dot || !follows) {
            return false;
        }
    }

    const MsfLexerToken *first = &evaluation->tokens[written->first];
    const MsfLexerToken *last = &evaluation->tokens[written->end - 1];
    *text = (const char *)evaluation->source + first->pos;
    *length = last->pos + last->len - first->pos;
    return true;
}


/* Below 0, 0 or above 0, as `left` is below, the same as or above `right`. */
static int compare_versions(const uint32_t left[VERSION_PARTS], const uint32_t right[VERSION_PARTS]) {
    for (int part = 0; part < VERSION_PARTS; part++) {
        if (left[part] != right[part]) {
            return left[part] < right[part] ? -1 : 1;
        }
    }

    return 0;
}


/* ============================================================
 * WHAT IS GIVEN
 * ============================================================ */

/* The call's name (its leaf) is the given value's name. */
static bool names_the_call(const Evaluation *evaluation, uint32_t name_leaf, const MsfSemaConfigValue *value) {
    return value->name != NULL && leaf_spelled(evaluation, name_leaf, value->name);
}


/* `os(macOS)`: whether the argument is one of the values given for the call's name. */
static Truth value_call(const Evaluation *evaluation, uint32_t name_leaf, uint32_t argument) {
    const MsfSemaConditions *given = evaluation->given;
    bool any_given = false;

    for (size_t index = 0; index < given->nvalues; index++) {
        const MsfSemaConfigValue *value = &given->values[index];

        if (!names_the_call(evaluation, name_leaf, value)) {
            continue;
        }

        any_given = true;

        if (value->value != NULL && leaf_spelled(evaluation, argument, value->value)) {
            return IS_TRUE;
        }
    }

    if (any_given) {
        return IS_FALSE;
    }

    bool platform_call = spelled_as(evaluation, name_leaf, evaluation->conditional->platform);

    if (platform_call && given->target != NULL && given->target->platform != NULL) {
        return leaf_spelled(evaluation, argument, given->target->platform) ? IS_TRUE : IS_FALSE;
    }

    return given->complete ? IS_FALSE : NOT_KNOWN;
}


/* `swift(>=5.9)`: the version given for the call's name, compared. */
static Truth version_call(const Evaluation *evaluation, uint32_t name_leaf, uint32_t argument) {
    const MsfSemaConditional *conditional = evaluation->conditional;

    bool is_comparison = !is_leaf(evaluation, argument)
        && node_at(evaluation, argument)->kind == conditional->prefix
        && node_at(evaluation, argument)->nkids == 2;

    if (!is_comparison) {
        return NOT_KNOWN;
    }

    uint32_t operator = kid_at(evaluation, argument, 0);
    uint32_t number = kid_at(evaluation, argument, 1);

    bool at_least = spelled_as(evaluation, operator, conditional->at_least);
    bool below = spelled_as(evaluation, operator, conditional->below);
    const char *written;
    size_t written_length;

    if ((!at_least && !below) || !version_text(evaluation, number, &written, &written_length)) {
        return NOT_KNOWN;
    }

    const MsfSemaConditions *given = evaluation->given;

    for (size_t index = 0; index < given->nvalues; index++) {
        const MsfSemaConfigValue *value = &given->values[index];

        if (!names_the_call(evaluation, name_leaf, value) || value->value == NULL) {
            continue;
        }

        uint32_t asked[VERSION_PARTS];
        uint32_t have[VERSION_PARTS];

        read_version(written, written_length, asked);
        read_version(value->value, strlen(value->value), have);

        int order = compare_versions(have, asked);

        return (at_least ? order >= 0 : order < 0) ? IS_TRUE : IS_FALSE;
    }

    return given->complete ? IS_FALSE : NOT_KNOWN;
}


/*
 * `canImport(Darwin)`: one of the values given for the call's name, or what the caller says. A
 * module's name with more than one part is not known.
 */
static Truth module_call(const Evaluation *evaluation, uint32_t name_leaf, uint32_t argument) {
    if (!is_leaf(evaluation, argument)) {
        return NOT_KNOWN;
    }

    const MsfSemaConditions *given = evaluation->given;
    bool any_given = false;

    for (size_t index = 0; index < given->nvalues; index++) {
        const MsfSemaConfigValue *value = &given->values[index];

        if (!names_the_call(evaluation, name_leaf, value)) {
            continue;
        }

        any_given = true;

        if (value->value != NULL && leaf_spelled(evaluation, argument, value->value)) {
            return IS_TRUE;
        }
    }

    int answer = -1;

    if (given->can_import != NULL) {
        const MsfLexerToken *token = leaf_token(evaluation, argument);

        answer = given->can_import(given->context, evaluation->source + token->pos, token->len);
    }

    if (answer >= 0) {
        return answer ? IS_TRUE : IS_FALSE;
    }

    /* The caller named what can be imported, and this is not among them (or named all there is). */
    return any_given || given->complete ? IS_FALSE : NOT_KNOWN;
}


/* A name alone: a flag, true when given. */
static Truth flag(const Evaluation *evaluation, uint32_t leaf) {
    const MsfSemaConditions *given = evaluation->given;

    for (size_t index = 0; index < given->nflags; index++) {
        if (leaf_spelled(evaluation, leaf, given->flags[index])) {
            return IS_TRUE;
        }
    }

    return IS_FALSE;
}


/* ============================================================
 * CONDITIONS
 * ============================================================ */

enum { MAX_CONDITION_DEPTH = 256 };

static Truth evaluate(const Evaluation *evaluation, uint32_t condition, int depth);


static Truth leaf_value(const Evaluation *evaluation, uint32_t leaf) {
    const MsfSemaConditional *conditional = evaluation->conditional;

    if (spelled_as(evaluation, leaf, conditional->true_words)) {
        return IS_TRUE;
    }

    if (spelled_as(evaluation, leaf, conditional->false_words)) {
        return IS_FALSE;
    }

    return flag(evaluation, leaf);
}


/* `!a` */
static Truth prefix_value(const Evaluation *evaluation, uint32_t node, int depth) {
    if (node_at(evaluation, node)->nkids != 2) {
        return NOT_KNOWN;
    }

    uint32_t operator = kid_at(evaluation, node, 0);

    if (!is_leaf(evaluation, operator) || !spelled_as(evaluation, operator, evaluation->conditional->not_words)) {
        return NOT_KNOWN;
    }

    Truth operand = evaluate(evaluation, kid_at(evaluation, node, 1), depth + 1);

    return operand == NOT_KNOWN ? NOT_KNOWN : operand == IS_TRUE ? IS_FALSE : IS_TRUE;
}


/* `a && b`, `a || b`: Kleene's. */
static Truth infix_value(const Evaluation *evaluation, uint32_t node, int depth) {
    if (node_at(evaluation, node)->nkids != 3) {
        return NOT_KNOWN;
    }

    uint32_t operator = kid_at(evaluation, node, 1);

    bool is_and = is_leaf(evaluation, operator) && spelled_as(evaluation, operator, evaluation->conditional->and_words);
    bool is_or = is_leaf(evaluation, operator) && spelled_as(evaluation, operator, evaluation->conditional->or_words);

    if (!is_and && !is_or) {
        return NOT_KNOWN;
    }

    Truth left = evaluate(evaluation, kid_at(evaluation, node, 0), depth + 1);
    Truth right = evaluate(evaluation, kid_at(evaluation, node, 2), depth + 1);

    /* The value that decides alone: false for `&&`, true for `||`. */
    Truth deciding = is_and ? IS_FALSE : IS_TRUE;

    if (left == deciding || right == deciding) {
        return deciding;
    }

    if (left == NOT_KNOWN || right == NOT_KNOWN) {
        return NOT_KNOWN;
    }

    return is_and ? IS_TRUE : IS_FALSE;
}


/* `os(macOS)`: a name leaf, then the arguments' node with one argument. */
static Truth call_value(const Evaluation *evaluation, uint32_t node) {
    const MsfSemaConditional *conditional = evaluation->conditional;

    if (node_at(evaluation, node)->nkids != 2) {
        return NOT_KNOWN;
    }

    uint32_t name = kid_at(evaluation, node, 0);
    uint32_t arguments = kid_at(evaluation, node, 1);

    bool well_formed = is_leaf(evaluation, name)
        && !is_leaf(evaluation, arguments)
        && node_at(evaluation, arguments)->kind == conditional->arguments
        && node_at(evaluation, arguments)->nkids == 1;

    if (!well_formed) {
        return NOT_KNOWN;
    }

    uint32_t argument = kid_at(evaluation, arguments, 0);

    if (spelled_as(evaluation, name, conditional->values)) {
        return is_leaf(evaluation, argument) ? value_call(evaluation, name, argument) : NOT_KNOWN;
    }

    if (spelled_as(evaluation, name, conditional->versions)) {
        return version_call(evaluation, name, argument);
    }

    if (spelled_as(evaluation, name, conditional->modules)) {
        return module_call(evaluation, name, argument);
    }

    return NOT_KNOWN;
}


static Truth evaluate(const Evaluation *evaluation, uint32_t condition, int depth) {
    if (depth >= MAX_CONDITION_DEPTH) {
        return NOT_KNOWN;
    }

    const MsfSemaConditional *conditional = evaluation->conditional;

    if (is_leaf(evaluation, condition)) {
        return leaf_value(evaluation, condition);
    }

    const MsfParserNode *node = node_at(evaluation, condition);

    if (node->kind == conditional->group) {
        return node->nkids == 1
            ? evaluate(evaluation, kid_at(evaluation, condition, 0), depth + 1)
            : NOT_KNOWN;
    }

    if (node->kind == conditional->prefix) {
        return prefix_value(evaluation, condition, depth);
    }

    if (node->kind == conditional->infix) {
        return infix_value(evaluation, condition, depth);
    }

    if (node->kind == conditional->call) {
        return call_value(evaluation, condition);
    }

    return NOT_KNOWN;
}


/* A condition can protect syntax only when each route to a true disjunction is version gated. */
static bool version_guard(const Evaluation *evaluation, uint32_t condition, int depth) {
    if (depth >= MAX_CONDITION_DEPTH) {
        return false;
    }

    const MsfSemaConditional *conditional = evaluation->conditional;
    const MsfParserNode *node = node_at(evaluation, condition);

    if (node->kind == conditional->group && node->nkids == 1) {
        return version_guard(evaluation, kid_at(evaluation, condition, 0), depth + 1);
    }
    if (node->kind == conditional->call && node->nkids == 2) {
        uint32_t name = kid_at(evaluation, condition, 0);

        return is_leaf(evaluation, name) && spelled_as(evaluation, name, conditional->versions);
    }
    if (node->kind == conditional->prefix && node->nkids == 2) {
        uint32_t operator = kid_at(evaluation, condition, 0);

        return is_leaf(evaluation, operator) && spelled_as(evaluation, operator, conditional->not_words) &&
               version_guard(evaluation, kid_at(evaluation, condition, 1), depth + 1);
    }
    if (node->kind == conditional->infix && node->nkids == 3) {
        uint32_t operator = kid_at(evaluation, condition, 1);
        bool left = version_guard(evaluation, kid_at(evaluation, condition, 0), depth + 1);
        bool right = version_guard(evaluation, kid_at(evaluation, condition, 2), depth + 1);

        if (is_leaf(evaluation, operator) && spelled_as(evaluation, operator, conditional->and_words)) {
            return left || right;
        }
        if (is_leaf(evaluation, operator) && spelled_as(evaluation, operator, conditional->or_words)) {
            return left && right;
        }
    }

    return false;
}


/* A branch's condition: its kid of the test's kind, holding the expression. */
static Truth branch_condition(const Evaluation *evaluation, uint32_t branch, bool *versioned,
                              bool check_truth) {
    const MsfParserNode *node = node_at(evaluation, branch);

    for (uint32_t index = 0; index < node->nkids; index++) {
        uint32_t kid = kid_at(evaluation, branch, index);

        bool is_test = !is_leaf(evaluation, kid) && node_at(evaluation, kid)->kind == evaluation->conditional->test;

        if (!is_test) {
            continue;
        }

        if (node_at(evaluation, kid)->nkids != 1) {
            return NOT_KNOWN; /* its tokens only: no expression */
        }

        uint32_t condition = kid_at(evaluation, kid, 0);
        *versioned = evaluation->conditional->versions.n != 0 &&
            version_guard(evaluation, condition, 0);
        return check_truth ? evaluate(evaluation, condition, 0) : NOT_KNOWN;
    }

    return IS_TRUE; /* no condition: the last branch (`#else`) */
}


/* ============================================================
 * BRANCHES
 * ============================================================ */

/* Whether a kid of a branch is part of what it holds: not a leaf, not its condition, not another branch. */
static bool holds(const Evaluation *evaluation, uint32_t kid) {
    if (is_leaf(evaluation, kid)) {
        return false;
    }

    int32_t kind = node_at(evaluation, kid)->kind;

    return kind != evaluation->conditional->test && !kind_in(evaluation, kind, evaluation->conditional->branches);
}


/* Marks what the branch holds as dropped. */
static void drop_branch(const Evaluation *evaluation, uint32_t branch, bool mark_dropped, bool quiet) {
    const MsfParserNode *node = node_at(evaluation, branch);
    uint32_t first = UINT32_MAX;
    uint32_t end = 0;

    for (uint32_t index = 0; index < node->nkids; index++) {
        uint32_t kid = kid_at(evaluation, branch, index);

        if (holds(evaluation, kid)) {
            if (mark_dropped) {
                evaluation->out->dropped[kid] = true;
            }
            if (!quiet) {
                continue;
            }
            const MsfParserNode *body = node_at(evaluation, kid);
            if (body->first < first) {
                first = body->first;
            }
            if (body->end > end) {
                end = body->end;
            }
        }
    }

    if (quiet && first < end) {
        const MsfLexerToken *last = &evaluation->tokens[end - 1];
        MsfSemaCompiled *out = evaluation->out;
        MsfSemaSourceRange range = { evaluation->tokens[first].pos, last->pos + last->len };

        PUSH(out, out->quiet_syntax, out->nquiet_syntax, out->quiet_syntax_cap, range);
    }
}


/* Fast-path inline storage for conditional branches; spills dynamically on larger chains. */
enum { INLINE_BRANCHES = 64 };


static uint32_t count_branches(const Evaluation *evaluation, uint32_t conditional) {
    uint32_t count = 1;
    const MsfParserNode *node = node_at(evaluation, conditional);

    for (uint32_t index = 0; index < node->nkids; index++) {
        uint32_t kid = kid_at(evaluation, conditional, index);

        if (!is_leaf(evaluation, kid) &&
            kind_in(evaluation, node_at(evaluation, kid)->kind, evaluation->conditional->branches)) {
            count++;
        }
    }

    return count;
}


static void fill_branches(const Evaluation *evaluation, uint32_t conditional, uint32_t *branches) {
    uint32_t count = 0;
    branches[count++] = conditional;

    const MsfParserNode *node = node_at(evaluation, conditional);

    for (uint32_t index = 0; index < node->nkids; index++) {
        uint32_t kid = kid_at(evaluation, conditional, index);

        if (!is_leaf(evaluation, kid) &&
            kind_in(evaluation, node_at(evaluation, kid)->kind, evaluation->conditional->branches)) {
            branches[count++] = kid;
        }
    }
}


static void decide(Evaluation *evaluation, uint32_t conditional, bool inactive) {
    uint32_t inline_branches[INLINE_BRANCHES];
    uint32_t *heap_branches = NULL;
    uint32_t count = count_branches(evaluation, conditional);
    uint32_t *branches = inline_branches;

    if (count > INLINE_BRANCHES) {
        heap_branches = malloc((size_t)count * sizeof *heap_branches);
        if (heap_branches == NULL) {
            evaluation->out->out_of_memory = true;
            return;
        }
        branches = heap_branches;
    }

    fill_branches(evaluation, conditional, branches);

    if (inactive) {
        bool earlier_versioned = false;

        for (uint32_t index = 0; index < count; index++) {
            bool versioned = false;

            branch_condition(evaluation, branches[index], &versioned, false);
            earlier_versioned |= versioned;
            if (earlier_versioned) {
                drop_branch(evaluation, branches[index], false, true);
            }
        }
        free(heap_branches);
        return;
    }

    MsfSemaBranch decided = {
        .node = conditional,
        .taken = MSF_SEMA_BRANCH_NONE,
        .unknown_from = -1
    };

    uint32_t index = 0;
    bool taken_versioned = false;

    for (; index < count; index++) {
        bool versioned = false;
        Truth truth = branch_condition(evaluation, branches[index], &versioned, true);

        if (truth == NOT_KNOWN) {
            decided.taken = MSF_SEMA_BRANCH_UNKNOWN;
            decided.unknown_from = (int32_t)index;
            break;
        }

        if (truth == IS_TRUE) {
            decided.taken = (int32_t)index;
            taken_versioned = versioned;
            break;
        }

        drop_branch(evaluation, branches[index], true, versioned);
    }

    /* A branch taken: the ones after it are not compiled. */
    if (decided.taken >= 0) {
        for (uint32_t after = index + 1; after < count; after++) {
            bool versioned = false;
            branch_condition(evaluation, branches[after], &versioned, false);
            drop_branch(evaluation, branches[after], true, taken_versioned || versioned);
        }
    }

    free(heap_branches);

    MsfSemaCompiled *out = evaluation->out;

    PUSH(out, out->branches, out->nbranches, out->branches_cap, decided);
}


typedef struct {
    uint32_t node;
    uint32_t next_child;
    bool inactive;
} CondWalkFrame;

/* A conditional is decided before its contents. Dropped subtrees are only walked for syntax
   guards and leave no semantic branch decisions. */
static void walk(Evaluation *evaluation, uint32_t root) {
    if (evaluation->out->dropped[root] || is_leaf(evaluation, root)) {
        return;
    }

    CondWalkFrame inline_stack[272];
    CondWalkFrame *stack = inline_stack;
    size_t depth = 0;
    size_t cap = sizeof(inline_stack) / sizeof(inline_stack[0]);

    if (node_at(evaluation, root)->kind == evaluation->conditional->node) {
        decide(evaluation, root, false);
    }
    stack[depth++] = (CondWalkFrame){ .node = root, .next_child = 0 };

    while (depth > 0 && !evaluation->out->out_of_memory) {
        CondWalkFrame *frame = &stack[depth - 1];
        const MsfParserNode *walked = node_at(evaluation, frame->node);
        if (frame->next_child >= walked->nkids) {
            depth--;
            continue;
        }
        uint32_t child = kid_at(evaluation, frame->node, frame->next_child++);
        if (is_leaf(evaluation, child)) {
            continue;
        }
        bool inactive = frame->inactive || evaluation->out->dropped[child];
        if (inactive && evaluation->conditional->versions.n == 0) {
            continue;
        }
        if (node_at(evaluation, child)->kind == evaluation->conditional->node) {
            decide(evaluation, child, inactive);
            if (evaluation->out->out_of_memory) {
                break;
            }
        }
        if (node_at(evaluation, child)->nkids > 0) {
            if (depth == cap) {
                size_t new_cap = cap * 2;
                CondWalkFrame *grown =
                    (stack == inline_stack) ? malloc(new_cap * sizeof *grown)
                                            : realloc(stack, new_cap * sizeof *grown);
                if (!grown) {
                    evaluation->out->out_of_memory = true;
                    break;
                }
                if (stack == inline_stack) {
                    memcpy(grown, inline_stack, depth * sizeof *grown);
                }
                stack = grown;
                cap = new_cap;
            }
            stack[depth++] = (CondWalkFrame){ .node = child, .next_child = 0, .inactive = inactive };
        }
    }

    if (stack != inline_stack) {
        free(stack);
    }
}


bool msf_sema_conditions(
    const MsfSemaTables *rules,
    const uint8_t *source,
    const MsfLexerToken *tokens,
    const MsfParserResult *tree,
    const MsfSemaConditions *given,
    MsfSemaCompiled *out
) {
    memset(out, 0, sizeof *out);

    out->dropped = new_zeroed_array(tree->nnodes, sizeof *out->dropped);

    if (out->dropped == NULL) {
        out->out_of_memory = true;
        return false;
    }

    if (rules->conditional.node < 0 || tree->root < 0) {
        return true;
    }

    Evaluation evaluation = {
        .rules = rules,
        .conditional = &rules->conditional,
        .source = source,
        .tokens = tokens,
        .tree = tree,
        .given = given,
        .out = out
    };

    walk(&evaluation, (uint32_t)tree->root);

    return !out->out_of_memory;
}


void msf_sema_compiled_free(MsfSemaCompiled *compiled) {
    free(compiled->dropped);
    free(compiled->branches);
    free(compiled->quiet_syntax);
    memset(compiled, 0, sizeof *compiled);
}
