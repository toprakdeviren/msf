/*
 * sema/types.c
 *
 * The rules of types: the type a node has or names (typed, type, optional), the types of
 * expressions (step, tuple, expects), the type rules (chain, through, pairs, bounds), what a place
 * expects.
 *
 *   TYPES: typed, type, optional    typed, type, optional
 *   TYPES OF EXPRESSIONS: step, tuple, expects
 *                                   step, tuple, expects, succeeds
 *   TYPE RULES: chain, through, pairs, bounds
 *                                   chain, through, circular, opaque, arguments, top, bottom,
 *                                   covariant, erases, bridges, closures, bounds, equates,
 *                                   interpolation, metatyped, typevalue
 *   WHAT A PLACE EXPECTS            contextual, spelled, none
 */

#include "internal.h"


/* ============================================================
 * TYPES: typed, type, optional
 * ============================================================ */

/* The word of a `typed` line at kid `index` (and the kid after it, for a word that takes one),
   into `typed`; the index of the last kid it read. */
static uint32_t read_typed_word(Reader *reader, uint32_t id, uint32_t index, MsfSemaTyped *typed) {
    uint32_t part = kid_of(reader, id, index);

    if (leaf_is(reader, part, "itself")) {
        typed->how = MSF_SEMA_TYPED_ITSELF;
    } else if (leaf_is(reader, part, "enclosing")) {
        typed->how = MSF_SEMA_TYPED_ENCLOSING;
    } else if (leaf_is(reader, part, "self")) {
        typed->how = MSF_SEMA_TYPED_SELF;
    } else if (leaf_is(reader, part, "optional")) {
        index++;
        typed->optional = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, index), false);
    } else if (leaf_is(reader, part, "matched")) {
        typed->how = MSF_SEMA_TYPED_MATCHED;
    } else if (leaf_is(reader, part, "declared")) {
        typed->how = MSF_SEMA_TYPED_DECLARED;
    } else if (leaf_is(reader, part, "referred")) { /* the name itself as an expression */
        typed->how = MSF_SEMA_TYPED_EXPR;
        typed->referred = true;
    } else if (leaf_is(reader, part, "expr")) {
        typed->how = MSF_SEMA_TYPED_EXPR;
    } else if (leaf_is(reader, part, "calls")) {
        typed->calls = true;
    } else if (leaf_is(reader, part, "unwraps")) {
        typed->unwraps = true;
    } else if (leaf_is(reader, part, "parameter")) {
        typed->parameter = true;
    } else if (leaf_is(reader, part, "bound")) {
        index++;
        typed->bound = field(reader, kid_of(reader, id, index));
    } else if (leaf_is(reader, part, "default")) {
        index++;
        typed->default_field = field(reader, kid_of(reader, id, index));
    } else if (leaf_is(reader, part, "share")) {
        typed->share = true;
    } else if (leaf_is(reader, part, "without")) {
        index++;
        typed->share_without = field(reader, kid_of(reader, id, index));
    } else if (is_string(reader, part)) { /* `typed Func "()" calls`: of the type named */
        typed->how = MSF_SEMA_TYPED_NAMED;
        typed->element = add_text_of(reader, part, &typed->nelement);
    } else if (leaf_is(reader, part, "element")) {
        index++;
        typed->element = add_text_of(reader, kid_of(reader, id, index), &typed->nelement);
    } else {
        typed->field = field(reader, part);
    }

    return index;
}


/* `typed KINDS (itself | enclosing [calls F] | self [calls F] | matched | referred | "Name"
   [calls] | FIELD [expr] [calls] [unwraps] [element "E"]) [parameter] [bound F] [optional FACT]
   [default F]`: the type of a declaration of the kinds. */
void read_typed(Reader *reader, uint32_t id) {
    size_t count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &count);

    MsfSemaTyped typed = { .how = MSF_SEMA_TYPED_TYPE, .optional = -1 };

    for (uint32_t index = 1; index < nkids(reader, id); index++) {
        index = read_typed_word(reader, id, index, &typed);
    }

    for (size_t index = 0; index < count; index++) {
        typed.node = (int16_t)kinds[index];
        VPUSH(reader->typeds, typed);
    }

    free(kinds);
}


/* The clauses a `type` line may have after its first word, in the order sema.syntax writes
   them (`inert` is a part of `each`). A clause's words run from its word to the next clause
   written. */
enum {
    TYPE_CLAUSE_INERT,
    TYPE_CLAUSE_MARKS,
    TYPE_CLAUSE_WORDS,
    TYPE_CLAUSE_OPTIONAL,
    TYPE_CLAUSE_COERCES,
    TYPE_CLAUSE_PACK,
    TYPE_CLAUSE_OPAQUE,
    TYPE_CLAUSE_TEST,
    TYPE_CLAUSE_CONCURRENT,
    TYPE_CLAUSES
};

static const char *const type_clause_words[TYPE_CLAUSES] = {
    "inert", "marks", "words", "optional", "coerces", "pack", "opaque", "test", "concurrent",
};


/* Where each clause's word is among the kids of a `type` line, into `clause_at`; nkids: not
   written. */
static void find_type_clauses(const Reader *reader, uint32_t id, uint32_t *clause_at) {
    for (int clause = 0; clause < TYPE_CLAUSES; clause++) {
        clause_at[clause] = nkids(reader, id);
    }

    for (uint32_t index = 2; index < nkids(reader, id); index++) {
        uint32_t kid = kid_of(reader, id, index);

        if (is_string(reader, kid)) {
            continue;
        }

        for (int clause = 0; clause < TYPE_CLAUSES; clause++) {
            if (leaf_is(reader, kid, type_clause_words[clause])) {
                clause_at[clause] = index;
            }
        }
    }
}


/* Where the first clause written of `from` and those after it is: where the words before it
   end. nkids when none is written. */
static uint32_t first_clause_from(const Reader *reader, uint32_t id, const uint32_t *clause_at,
                                  int from) {
    uint32_t first = nkids(reader, id);

    for (int clause = from; clause < TYPE_CLAUSES; clause++) {
        if (clause_at[clause] < first) {
            first = clause_at[clause];
        }
    }

    return first;
}


/* The word after a `type` line's kinds: first, function, each, none; another, last. */
static uint8_t type_how(const Reader *reader, uint32_t how) {
    if (leaf_is(reader, how, "first")) {
        return MSF_SEMA_TYPE_FIRST;
    }

    if (leaf_is(reader, how, "function")) {
        return MSF_SEMA_TYPE_FUNCTION;
    }

    if (leaf_is(reader, how, "each")) {
        return MSF_SEMA_TYPE_EACH;
    }

    if (leaf_is(reader, how, "none")) {
        return MSF_SEMA_TYPE_NONE;
    }

    return MSF_SEMA_TYPE_LAST;
}


/* The words of the clauses `inert` to `opaque`, each into its list of spellings. */
static void read_type_word_lists(Reader *reader, uint32_t id, const uint32_t *clause_at,
                                 MsfSemaTypeOf *type) {
    MsfSemaList *lists[] = { &type->inert, &type->marks, &type->words, &type->optional,
                             &type->coerces, &type->pack, &type->opaque };

    for (int clause = TYPE_CLAUSE_INERT; clause <= TYPE_CLAUSE_OPAQUE; clause++) {
        uint32_t end = first_clause_from(reader, id, clause_at, clause + 1);

        *lists[clause] = spellings_start(reader);

        for (uint32_t index = clause_at[clause] + 1; index < end; index++) {
            spelling_add(reader, lists[clause], kid_of(reader, id, index));
        }
    }
}


/* `concurrent KIND 's'… [isolated FACT]`, its word at kid `at` (nkids: none): with a kid of
   that kind spelled so, a function type whose value may run concurrently. */
static void read_type_concurrent(Reader *reader, uint32_t id, uint32_t at, MsfSemaTypeOf *type) {
    type->concurrent = -1;
    type->isolated_fact = -1;
    type->concurrent_words = spellings_start(reader);
    type->convention_words = spellings_start(reader);

    if (at + 1 >= nkids(reader, id)) {
        return;
    }

    type->concurrent = (int16_t)node_kind(reader, kid_of(reader, id, at + 1));

    bool in_convention = false;
    for (uint32_t index = at + 2; index < nkids(reader, id); index++) {
        uint32_t kid = kid_of(reader, id, index);

        if (is_string(reader, kid)) {
            spelling_add(reader, in_convention ? &type->convention_words : &type->concurrent_words,
                         kid);
        } else if (leaf_is(reader, kid, "isolated") && index + 1 < nkids(reader, id)) {
            in_convention = false;
            type->isolated_fact = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, ++index),
                                                         false);
        } else if (leaf_is(reader, kid, "convention")) {
            in_convention = true;
            type->convention_words = spellings_start(reader);
        }
    }
}


/* `test 's' "Type"`, its word at kid `at`, before `concurrent` at `concurrent_at`: with that
   word, a value of the named type. */
static void read_type_test(Reader *reader, uint32_t id, uint32_t at, uint32_t concurrent_at,
                           MsfSemaTypeOf *type) {
    type->test = spellings_start(reader);

    if (at + 2 < concurrent_at) { /* `test 'is' "Bool"` */
        spelling_add(reader, &type->test, kid_of(reader, id, at + 1));
        type->test_type = add_text_of(reader, kid_of(reader, id, at + 2), &type->ntest_type);
    }
}


/* `type KINDS (first | last | function [KIND "->" "()"] | each [inert "w"…] | none | "Name"…)
   [marks 's'…] [optional 's'…] [coerces 's'…] [pack 's'…] [opaque 's'…] [test 's' "Type"]
   [concurrent KIND 's'… [isolated FACT]]`: the type a type node of the kinds names. */
void read_type_of(Reader *reader, uint32_t id) {
    size_t count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &count);

    MsfSemaTypeOf type = { .params = -1, .isolated_fact = -1 };
    uint32_t how = kid_of(reader, id, 1);
    uint32_t clause_at[TYPE_CLAUSES];

    find_type_clauses(reader, id, clause_at);

    if (starts_with_string(reader, how)) {
        /* `type K "Array" "Dictionary"`: its strings, not the clauses' after them */
        type = (MsfSemaTypeOf){ .how = MSF_SEMA_TYPE_NAMED, .params = -1, .isolated_fact = -1,
                                .names = spellings_start(reader) };
        spelling_add(reader, &type.names, how);
        add_strings_after(reader, id, 1, nkids(reader, id), &type.names);
    } else {
        type.how = type_how(reader, how);
    }

    /* `function ClosureParam "->" "()"`: a kind and two strings before the first clause */
    if (type.how == MSF_SEMA_TYPE_FUNCTION &&
        first_clause_from(reader, id, clause_at, TYPE_CLAUSE_MARKS) > 3) {
        type.params = (int16_t)node_kind(reader, kid_of(reader, id, 2));
        type.unwritten_arrow = add_text_of(reader, kid_of(reader, id, 3), &type.nunwritten_arrow);
        type.unwritten_result = add_text_of(reader, kid_of(reader, id, 4),
                                            &type.nunwritten_result);
    }

    read_type_word_lists(reader, id, clause_at, &type);
    read_type_concurrent(reader, id, clause_at[TYPE_CLAUSE_CONCURRENT], &type);
    read_type_test(reader, id, clause_at[TYPE_CLAUSE_TEST], clause_at[TYPE_CLAUSE_CONCURRENT],
                   &type);

    for (size_t index = 0; index < count; index++) {
        type.node = (int16_t)kinds[index];
        VPUSH(reader->type_ofs, type);
    }

    free(kinds);
}


/* `implicit KINDS` of an `optional` line: a kid of these kinds makes the type implicitly
   unwrapped, and optional too: the optional kinds are listed again, these after them. */
static void read_optional_implicit(Reader *reader, uint32_t kinds) {
    reader->implicit_kinds = new_kinds_list(reader, kinds);

    MsfSemaList all = list_start(reader);

    for (uint32_t index = 0; index < reader->optional_kinds.n; index++) {
        list_add(reader, &all, MSF_SEMA_KIND,
                 reader->selectors.v[reader->optional_kinds.at + index].id);
    }

    for (uint32_t index = 0; index < nkids(reader, kinds); index++) {
        list_add(reader, &all, MSF_SEMA_KIND,
                 (uint16_t)node_kind(reader, kid_of(reader, kinds, index)));
    }

    reader->optional_kinds = all;
}


/* `optional KINDS "Name" [implicit KINDS] [metatype KINDS 's'…]`: a kid of the kinds makes a
   type node's type optional; the type an optional's members are of; `metatype`: a kid that
   makes it the type itself (`T.Type`), and the members that do so where an expression is. */
void read_optional(Reader *reader, uint32_t id) {
    reader->optional_kinds = new_kinds_list(reader, kid_of(reader, id, 0));
    reader->optional_text = add_text_of(reader, kid_of(reader, id, 1), &reader->optional_ntext);

    for (uint32_t index = 2; index + 1 < nkids(reader, id); index++) {
        /* `metatype Metatype`: `T.Type` */
        if (leaf_is(reader, kid_of(reader, id, index), "metatype")) {
            reader->metatype_kinds = new_kinds_list(reader, kid_of(reader, id, index + 1));
            reader->metatype_words = spelling_list(reader, id, index + 2);
            break;
        }
    }

    /* `implicit K…`: optional too */
    if (nkids(reader, id) > 3 && leaf_is(reader, kid_of(reader, id, 2), "implicit")) {
        read_optional_implicit(reader, kid_of(reader, id, 3));
    }
}


/* ============================================================
 * TYPES OF EXPRESSIONS: step, tuple, expects
 * ============================================================ */

/* … reports D E [unwrap D] [unless F] [dynamic KIND "label" D [paths]] [except "s"…] of a
   member step, from kid `at` (`reports`) on: the diags of a member no type has, on a value (D)
   and on a type (E), and the names that are not reported. */
static void read_step_member_reports(Reader *reader, uint32_t id, uint32_t at, MsfSemaStep *step) {
    step->no_member = (int16_t)diag_named(reader, kid_of(reader, id, at + 1));
    step->type_no_member = (int16_t)diag_named(reader, kid_of(reader, id, at + 2));
    step->except = spellings_start(reader);
    at += 3;

    if (at + 1 < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, at), "unwrap")) {
        step->unwrap = (int16_t)diag_named(reader, kid_of(reader, id, at + 1));
        at += 2;
    }

    if (at + 1 < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, at), "unless")) {
        step->unless = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, at + 1), false);
        at += 2;
    }

    if (at + 3 < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, at), "dynamic")) {
        step->dynamic_literal = (int16_t)node_kind(reader, kid_of(reader, id, at + 1));
        step->dynamic_label = add_text_of(reader, kid_of(reader, id, at + 2),
                                               &step->ndynamic_label);
        step->dynamic_diag = (int16_t)diag_named(reader, kid_of(reader, id, at + 3));
        at += 4;

        if (at < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, at), "paths")) {
            step->dynamic_paths = true;
            at++;
        }
    }

    for (at++; at < nkids(reader, id); at++) { /* at - 1: except */
        spelling_add(reader, &step->except, kid_of(reader, id, at));
    }
}


/* step KINDS member FIELD [itself "s"…] [curried F [unfit D]] [onvalue G D] [reports …]: a
   member, the name in the field looked up in the members of the type before it. */
static void read_step_member(Reader *reader, uint32_t id, MsfSemaStep *step) {
    step->how = MSF_SEMA_STEP_MEMBER;
    step->field = field(reader, kid_of(reader, id, 2));

    uint32_t at = 3; /* `itself "self"`: the names that are what is before */

    step->itself = spellings_start(reader);

    if (at < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, at), "itself")) {
        for (at++; at < nkids(reader, id) && is_string(reader, kid_of(reader, id, at)); at++) {
            spelling_add(reader, &step->itself, kid_of(reader, id, at));
        }
    }

    if (at + 1 < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, at), "curried")) {
        step->curried = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, at + 1), false);
        at += 2;

        if (at + 1 < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, at), "unfit")) {
            step->curried_unfit = (int16_t)diag_named(reader, kid_of(reader, id, at + 1));
            at += 2;
        }
    }

    if (at + 2 < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, at), "onvalue")) {
        /* `onvalue g d` */
        step->onvalue = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, at + 1), false);
        step->onvalue_diag = (int16_t)diag_named(reader, kid_of(reader, id, at + 2));
        at += 3;
    }

    if (nkids(reader, id) > at + 2 && leaf_is(reader, kid_of(reader, id, at), "reports")) {
        read_step_member_reports(reader, id, at, step);
    }
}


/* step KINDS subscript "name" [reports D [except "label"…]]: a subscript, the members of that
   name; D when the type has none (on a value only), but for the labels any type takes. */
static void read_step_subscript(Reader *reader, uint32_t id, MsfSemaStep *step) {
    step->how = MSF_SEMA_STEP_SUBSCRIPT;
    step->name = add_text_of(reader, kid_of(reader, id, 2), &step->nname);

    if (nkids(reader, id) > 4 && leaf_is(reader, kid_of(reader, id, 3), "reports")) {
        step->no_member = (int16_t)diag_named(reader, kid_of(reader, id, 4));
    }

    if (nkids(reader, id) > 6 && leaf_is(reader, kid_of(reader, id, 5), "except")) {
        step->except = spellings_start(reader);

        for (uint32_t at = 6; at < nkids(reader, id); at++) {
            spelling_add(reader, &step->except, kid_of(reader, id, at));
        }
    }
}


/* The MSF_SEMA_STEP_* of a step's word other than `member` and `subscript`: `call`,
   `operator`, `trailing`, `chain`, else `unwrap`. */
static uint8_t step_how(const Reader *reader, uint32_t word) {
    if (leaf_is(reader, word, "call")) {
        return MSF_SEMA_STEP_CALL;
    }

    if (leaf_is(reader, word, "operator")) {
        return MSF_SEMA_STEP_OPERATOR;
    }

    if (leaf_is(reader, word, "trailing")) {
        return MSF_SEMA_STEP_TRAILING;
    }

    if (leaf_is(reader, word, "chain")) {
        return MSF_SEMA_STEP_CHAIN;
    }

    return MSF_SEMA_STEP_UNWRAP;
}


/* step KINDS (member … | subscript … | call ["name"] | operator | trailing | chain | unwrap):
   what a node of those kinds, a step of a chain (`a.b`, `a()`, `a[i]`, `a!`), makes of the
   type before it */
void read_step(Reader *reader, uint32_t id) {
    size_t kind_count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &kind_count);

    MsfSemaStep step = { .no_member = -1, .type_no_member = -1, .unless = -1, .unwrap = -1,
                         .curried = -1, .curried_unfit = -1, .dynamic_literal = -1,
                         .dynamic_diag = -1, .onvalue = -1, .onvalue_diag = -1 };
    uint32_t how = kid_of(reader, id, 1);

    if (leaf_is(reader, how, "member")) {
        read_step_member(reader, id, &step);
    } else if (leaf_is(reader, how, "subscript")) {
        read_step_subscript(reader, id, &step);
    } else {
        step.how = step_how(reader, how);

        if (step.how == MSF_SEMA_STEP_CALL && nkids(reader, id) > 2 &&
            is_string(reader, kid_of(reader, id, 2))) {
            /* `call "callAsFunction"` */
            step.name = add_text_of(reader, kid_of(reader, id, 2), &step.nname);
        }
    }

    for (size_t index = 0; index < kind_count; index++) {
        step.node = (int16_t)kinds[index];
        VPUSH(reader->steps, step);
    }

    free(kinds);
}


/* tuple KINDS [element KIND] [label FIELD] [value FIELD]: a node of those kinds is a tuple, its
   kids its elements; a kid of the `element` kind one with its label and its value in those
   fields */
void read_tuple(Reader *reader, uint32_t id) {
    size_t kind_count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &kind_count);

    MsfSemaTupleOf tuple = { .element = -1 };

    for (uint32_t at = 1; at + 1 < nkids(reader, id); at += 2) {
        uint32_t word = kid_of(reader, id, at);
        uint32_t name = kid_of(reader, id, at + 1);

        if (leaf_is(reader, word, "element")) {
            tuple.element = (int16_t)node_kind(reader, name);
        } else if (leaf_is(reader, word, "label")) {
            tuple.label = field(reader, name);
        } else {
            tuple.value = field(reader, name);
        }
    }

    for (size_t index = 0; index < kind_count; index++) {
        tuple.node = (int16_t)kinds[index];
        VPUSH(reader->tuples, tuple);
    }

    free(kinds);
}


/* The words an expects line may end with, read from its end: [alone] [in KINDS]
   [match 'op' [casts KIND KIND]] [differs D]. The number of kids before them. */
static uint32_t read_expects_ending(Reader *reader, uint32_t id, MsfSemaExpects *expects) {
    uint32_t end = nkids(reader, id); /* `… alone in K`: the rule's own words, at its end */

    if (end > 3 && leaf_is(reader, kid_of(reader, id, end - 2), "differs")) {
        /* `differs d` */
        expects->differs = (int16_t)diag_named(reader, kid_of(reader, id, end - 1));
        end -= 2;
    }

    if (end > 5 && leaf_is(reader, kid_of(reader, id, end - 3), "casts") &&
        !is_string(reader, kid_of(reader, id, end - 3))) {
        /* `casts Cast IsPattern` */
        expects->cast = (int16_t)node_kind(reader, kid_of(reader, id, end - 2));
        expects->test = (int16_t)node_kind(reader, kid_of(reader, id, end - 1));
        end -= 3;
    }

    if (end > 2 && is_string(reader, kid_of(reader, id, end - 1)) &&
        leaf_is(reader, kid_of(reader, id, end - 2), "match")) {
        /* `match '~='` */
        expects->match = add_text_of(reader, kid_of(reader, id, end - 1), &expects->nmatch);
        end -= 2;
    }

    uint32_t when_at = end;
    while (when_at > 1 && is_string(reader, kid_of(reader, id, when_at - 1))) {
        when_at--;
    }
    if (when_at < end && when_at > 1 && leaf_is(reader, kid_of(reader, id, when_at - 1), "when")) {
        expects->in_words = spellings_start(reader);
        for (uint32_t k = when_at; k < end; k++) {
            spelling_add(reader, &expects->in_words, kid_of(reader, id, k));
        }
        end = when_at - 1;
    }

    if (end > 1 && node_of(reader, kid_of(reader, id, end - 1))->kind == SCPN_Kinds &&
        leaf_is(reader, kid_of(reader, id, end - 2), "in")) {
        kinds_list(reader, kid_of(reader, id, end - 1), &expects->in);
        end -= 2;
    }

    if (end > 1 && leaf_is(reader, kid_of(reader, id, end - 1), "alone")) {
        expects->alone = true;
        end--;
    }

    return end;
}


/* The place an expects line names: `kids` (any kid) or a field. */
static void read_expects_where(const Reader *reader, uint32_t where, MsfSemaExpects *expects) {
    if (leaf_is(reader, where, "kids")) {
        expects->kids = true;
    } else {
        expects->where = field(reader, where);
    }
}


/* expects KINDS (operands [without KIND] | PLACE outer [with KIND] | PLACE elementwise |
   PLACE from [KINDS] FIELD [expr]) [alone] [in KINDS] [match 'op' [casts KIND KIND]]
   [differs D]: the type an expression of a node of those kinds expects */
void read_expects(Reader *reader, uint32_t id) {
    size_t kind_count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &kind_count);

    MsfSemaExpects expects = { .with = -1, .without = -1, .cast = -1, .test = -1, .differs = -1 };
    uint32_t end = read_expects_ending(reader, id, &expects);

    if (leaf_is(reader, kid_of(reader, id, 1), "operands")) {
        expects.operands = true;

        if (end > 3 && leaf_is(reader, kid_of(reader, id, 2), "without")) {
            expects.without = (int16_t)node_kind(reader, kid_of(reader, id, 3));
        }
    } else if (end > 2 && leaf_is(reader, kid_of(reader, id, 2), "elementwise")) {
        expects.elementwise = true;
        read_expects_where(reader, kid_of(reader, id, 1), &expects);
    } else if (end > 2 && leaf_is(reader, kid_of(reader, id, 2), "outer")) {
        expects.outer = true;
        read_expects_where(reader, kid_of(reader, id, 1), &expects);

        if (end > 4 && leaf_is(reader, kid_of(reader, id, 3), "with")) {
            expects.with = (int16_t)node_kind(reader, kid_of(reader, id, 4));
        }
    } else {
        uint32_t at = 3;

        read_expects_where(reader, kid_of(reader, id, 1), &expects);

        if (node_of(reader, kid_of(reader, id, at))->kind == SCPN_Kinds) {
            kinds_list(reader, kid_of(reader, id, at++), &expects.around);
        }

        expects.from = field(reader, kid_of(reader, id, at++));
        if (at < end && leaf_is(reader, kid_of(reader, id, at), "expr")) {
            expects.expr = true;
            at++;
        }
        if (at + 1 < end && leaf_is(reader, kid_of(reader, id, at), "else")) {
            expects.fallback = add_text_of(reader, kid_of(reader, id, at + 1), &expects.nfallback);
        }
    }

    for (size_t index = 0; index < kind_count; index++) {
        expects.node = (int16_t)kinds[index];
        VPUSH(reader->expects, expects);
    }

    free(kinds);
}


/* succeeds KIND 'w'… reports D: a node of the kind whose words are these (`x as? T`) that
   surely succeeds is D */
void read_succeeds(Reader *reader, uint32_t id) {
    size_t kind_count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &kind_count);

    if (kind_count != 1 || reader->nsucceeds == MSF_SEMA_MAX_SUCCEEDS) {
        fail(reader, id, "one kind a line, at most %d lines", MSF_SEMA_MAX_SUCCEEDS);
    }

    MsfSemaSucceeds succeeds = { .node = (int16_t)kinds[0], .words = spellings_start(reader) };
    uint32_t at = 1;

    for (; at < nkids(reader, id) && is_string(reader, kid_of(reader, id, at)); at++) {
        spelling_add(reader, &succeeds.words, kid_of(reader, id, at));
    }

    if (at < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, at), "unwrap")) {
        succeeds.unwrap = true;
        at++;
    }

    succeeds.diag = (int16_t)diag_named(reader, kid_of(reader, id, at + 1)); /* at: reports */
    reader->succeeds[reader->nsucceeds++] = succeeds;

    free(kinds);
}


/* ============================================================
 * TYPE RULES: chain, through, pairs, bounds
 * ============================================================ */

/* chain KINDS: an expression of a base, then steps on its type, kid by kid. */
void read_chain(Reader *reader, uint32_t id) {
    kinds_list(reader, kid_of(reader, id, 0), &reader->chains);
}


/* Append the kinds in `kinds` to `list`, relocating `list` to the end of `selectors` if other
   lists were appended in between. */
static void append_kinds(Reader *reader, uint32_t kinds, MsfSemaList *list) {
    if (list->n == 0 || list->at + list->n == reader->selectors.n) {
        kinds_list(reader, kinds, list);
        return;
    }

    MsfSemaList merged = list_start(reader);

    for (uint32_t index = 0; index < list->n; index++) {
        list_add(reader, &merged, MSF_SEMA_KIND, reader->selectors.v[list->at + index].id);
    }

    for (uint32_t index = 0; index < nkids(reader, kinds); index++) {
        list_add(reader, &merged, MSF_SEMA_KIND,
                 (uint16_t)node_kind(reader, kid_of(reader, kinds, index)));
    }

    *list = merged;
}


/* through KINDS [optional 'w'… [flat]] [expr]: a node of one kid has its kid's type; with a word
   kid spelled as one of the words, an optional of it (`try? x`); `flat`: an optional's the same,
   not one deeper; `expr`: the node is an expression on its own. One `optional` line in all. */
void read_through(Reader *reader, uint32_t id) {
    uint32_t end = nkids(reader, id);
    bool is_expr = end > 1 && leaf_is(reader, kid_of(reader, id, end - 1), "expr") &&
                   !is_string(reader, kid_of(reader, id, end - 1));
    if (is_expr) {
        end--;
    }

    append_kinds(reader, kid_of(reader, id, 0), &reader->throughs);
    if (is_expr) {
        append_kinds(reader, kid_of(reader, id, 0), &reader->through_exprs);
    }

    if (end >= 3 && leaf_is(reader, kid_of(reader, id, 1), "pack")) {
        uint32_t mode = kid_of(reader, id, 2);
        if (leaf_is(reader, mode, "element")) {
            append_kinds(reader, kid_of(reader, id, 0), &reader->through_pack_elements);
        } else if (leaf_is(reader, mode, "expansion")) {
            append_kinds(reader, kid_of(reader, id, 0), &reader->through_pack_expansions);
            if (end == 5 && leaf_is(reader, kid_of(reader, id, 3), "reports")) {
                reader->pack_shape_diag = diag_named(reader, kid_of(reader, id, 4));
            }
        }
        return;
    }

    if (end <= 1 || !leaf_is(reader, kid_of(reader, id, 1), "optional")) {
        return;
    }

    if (reader->through_optional.n) {
        fail(reader, kid_of(reader, id, 1), "one `through … optional` line");
    }

    reader->through_optional_kinds = new_kinds_list(reader, kid_of(reader, id, 0));
    reader->through_optional = spellings_start(reader);

    for (uint32_t index = 2; index < end; index++) {
        uint32_t kid = kid_of(reader, id, index);

        if (leaf_is(reader, kid, "flat") && !is_string(reader, kid)) {
            reader->through_flat = true;
        } else {
            spelling_add(reader, &reader->through_optional, kid);
        }
    }
}


/* circular diag D: declarations typed by their values whose values come back to them: D. */
void read_circular(Reader *reader, uint32_t id) {
    reader->circular = diag_named(reader, kid_of(reader, id, 1));
}


/* force PHASE…: solver forcing phases in order (`ripen` sets force_ripen_before). */
void read_force(Reader *reader, uint32_t id) {
    static const char *const phase_words[MSF_SEMA_NFORCE] = {
        [MSF_SEMA_FORCE_KNOWN_ELEMENT] = "known_element",
        [MSF_SEMA_FORCE_DECLARATION_LITERAL] = "declaration_literal",
        [MSF_SEMA_FORCE_INNERMOST_CHOICE] = "innermost_choice",
        [MSF_SEMA_FORCE_LITERAL_DEFAULT] = "literal_default",
        [MSF_SEMA_FORCE_ANY_CHOICE] = "any_choice",
        [MSF_SEMA_FORCE_NON_WAITING_LITERALS] = "non_waiting_literals",
        [MSF_SEMA_FORCE_WAITING_LITERALS] = "waiting_literals",
    };
    bool seen[MSF_SEMA_NFORCE] = { false };

    for (uint32_t at = 0; at < nkids(reader, id); at++) {
        uint32_t word = kid_of(reader, id, at);

        if (leaf_is(reader, word, "ripen")) {
            if (reader->force_ripen_before != UINT8_MAX) {
                fail(reader, word, "force: `ripen` is written once");
            }
            reader->force_ripen_before = reader->nforce_phases;
            continue;
        }

        int which = word_index(reader, word, phase_words, MSF_SEMA_NFORCE);

        if (which < 0) {
            char *name = text_of(reader, word);
            fail(reader, word, "force: unknown phase `%s`", name);
        }
        if (seen[which]) {
            char *name = text_of(reader, word);
            fail(reader, word, "force: phase `%s` written twice", name);
        }
        seen[which] = true;
        reader->force_phases[reader->nforce_phases++] = (uint8_t)which;
    }
}


/* opaque KIND unless KIND "w": a value of a type parameter of the file converts to no plain
   value type, unless a node of the second kind in the file has the word (`where T == Int`). */
void read_opaque(Reader *reader, uint32_t id) {
    reader->opaque = node_kind(reader, kid_of(reader, id, 0));
    reader->opaque_unless = node_kind(reader, kid_of(reader, id, 2));
    reader->opaque_word = add_text_of(reader, kid_of(reader, id, 3), &reader->nopaque_word);
}


/* arguments KINDS [reports D]: a node whose kids are the arguments of the type it is in; D: an
   argument that does not conform to what its parameter is constrained to. */
void read_arguments(Reader *reader, uint32_t id) {
    kinds_list(reader, kid_of(reader, id, 0), &reader->arguments);

    if (nkids(reader, id) > 2) {
        reader->arguments_reports = diag_named(reader, kid_of(reader, id, 2));
    }
}


/* top "T"…: the types every value converts to. */
void read_top(Reader *reader, uint32_t id) {
    reader->tops = spelling_list(reader, id, 0);
}


/* bottom "T"…: the types whose values convert to every type. */
void read_bottom(Reader *reader, uint32_t id) {
    reader->bottoms = spelling_list(reader, id, 0);
}


/* covariant "T"…: the generic types whose values convert where their arguments do. */
void read_covariant(Reader *reader, uint32_t id) {
    reader->covariants = spelling_list(reader, id, 0);
}


/* A line of pairs of types into `pairs`: one such line, and whole pairs. */
static void read_type_pairs(Reader *reader, uint32_t id, MsfSemaList *pairs) {
    if (pairs->n || nkids(reader, id) % 2) {
        fail(reader, id, "one line of pairs of types");
    }

    *pairs = spelling_list(reader, id, 0);
}


/* erases "T" "P"…: pairs, a type a value converts to when its type conforms to the protocol. */
void read_erases(Reader *reader, uint32_t id) {
    read_type_pairs(reader, id, &reader->erases);
}


/* bridges [implicit] "T" "U"…: pairs, where a value is cast (or implicitly with `implicit`),
   one of a type reaching the first is the second. */
void read_bridges(Reader *reader, uint32_t id) {
    uint32_t from = 0;
    MsfSemaList *target = &reader->bridges;
    if (nkids(reader, id) > 0 && leaf_is(reader, kid_of(reader, id, 0), "implicit")) {
        from = 1;
        target = &reader->implicit_bridges;
    }
    if (target->n || (nkids(reader, id) - from) % 2) {
        fail(reader, id, "one line of pairs of types");
    }
    *target = spelling_list(reader, id, from);
}

void read_interconverts(Reader *reader, uint32_t id) {
    read_type_pairs(reader, id, &reader->interconverts);
}


/* closures [KINDS] [captures FACT… [but FACT…]]: a node of these kinds is a function's value,
   and a reference inside one captures declarations with `captures` facts (none of `but`). */
void read_closures(Reader *reader, uint32_t id) {
    uint32_t at = 0;

    if (at < nkids(reader, id) && node_of(reader, kid_of(reader, id, at))->kind == SCPN_Kinds) {
        if (reader->closures.n) {
            fail(reader, id, "closures: node kinds are written once");
        }
        append_kinds(reader, kid_of(reader, id, at), &reader->closures);
        at++;
    }

    if (at < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, at), "captures")) {
        if (reader->closures_captures_said) {
            fail(reader, kid_of(reader, id, at), "closures: `captures` is written once");
        }
        reader->closures_captures_said = true;
        at++;
        reader->capture_facts = facts_until(reader, id, &at, "but", NULL);
        if (at < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, at), "but")) {
            for (at++; at < nkids(reader, id); at++) {
                add_fact_named(reader, &reader->capture_but, kid_of(reader, id, at));
            }
        }
    }
}


/* bounds KINDS [unless 'w'…]: a requirement that gives a type parameter a constraint; not one
   with a token spelled as one of the words. */
void read_bounds(Reader *reader, uint32_t id) {
    kinds_list(reader, kid_of(reader, id, 0), &reader->bounds);
    reader->bounds_unless = spelling_list(reader, id, 2);
}


/* equates KINDS 'w'…: a requirement with a token spelled as one of the words says its two
   types are one. */
void read_equates(Reader *reader, uint32_t id) {
    kinds_list(reader, kid_of(reader, id, 0), &reader->equates);
    reader->equates_by = spelling_list(reader, id, 1);
}


/* interpolation LITERAL PART via "s" append "s" literal "s" init "s": a literal of the first
   kind with kids of the second is made through the members of those names (the strings after
   the words: kids 3, 5, 7, 9). */
void read_interpolation(Reader *reader, uint32_t id) {
    reader->interpolation.literal = (int16_t)node_kind(reader, kid_of(reader, id, 0));
    reader->interpolation.part = (int16_t)node_kind(reader, kid_of(reader, id, 1));

    reader->interpolation.via = add_text_of(reader, kid_of(reader, id, 3),
                                            &reader->interpolation.nvia);
    reader->interpolation.append = add_text_of(reader, kid_of(reader, id, 5),
                                               &reader->interpolation.nappend);
    reader->interpolation.append_literal = add_text_of(reader, kid_of(reader, id, 7),
                                                       &reader->interpolation.nappend_literal);
    reader->interpolation.init = add_text_of(reader, kid_of(reader, id, 9),
                                             &reader->interpolation.ninit);
}


/* metatyped "name": a call of a function of the name is of the metatype of its argument's
   type. */
void read_metatyped(Reader *reader, uint32_t id) {
    reader->metatyped = add_text_of(reader, kid_of(reader, id, 0), &reader->nmetatyped);
}


/* typevalue FACT within KINDS in KINDS diag D: a name every target of which has the fact (a
   type) used as a value, where a value goes: D. */
void read_typevalue(Reader *reader, uint32_t id) {
    MsfSemaTypeValue *typevalue = &reader->typevalue;

    typevalue->fact = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, 0), false);
    kinds_list(reader, kid_of(reader, id, 2), &typevalue->within);
    kinds_list(reader, kid_of(reader, id, 4), &typevalue->unless);
    typevalue->diag = (int16_t)diag_named(reader, kid_of(reader, id, 6));
}


/* ============================================================
 * WHAT A PLACE EXPECTS
 * ============================================================ */

/* contextual KINDS [reports D]: a node whose name is a member of the type its place expects;
   D: a name the type has not. */
void read_contextual(Reader *reader, uint32_t id) {
    kinds_list(reader, kid_of(reader, id, 0), &reader->contextuals);

    if (nkids(reader, id) > 2) {
        reader->contextual_reports = diag_named(reader, kid_of(reader, id, 2));
    }
}


/* spelled 'w'… as "T": literals by their spelling, of the type (the last kid). */
void read_spelled(Reader *reader, uint32_t id) {
    uint32_t count = nkids(reader, id);

    reader->spelled_text = add_text_of(reader, kid_of(reader, id, count - 1),
                                       &reader->spelled_ntext);
    reader->spelled = spellings_start(reader);

    for (uint32_t index = 0; index + 1 < count; index++) {
        spelling_add(reader, &reader->spelled, kid_of(reader, id, index));
    }
}


/* none 'w'… [as "P"] [discard 'w'…]: a leaf spelled so is no value (of the optional type its
   place expects); `as`: the protocol a type adopts to take it; `discard`: a leaf spelled so,
   an operand, is of the type of the other one. */
void read_none(Reader *reader, uint32_t id) {
    MsfSemaList *list = &reader->nones;

    reader->nones = spellings_start(reader);

    for (uint32_t index = 0; index < nkids(reader, id); index++) {
        uint32_t kid = kid_of(reader, id, index);
        bool word = !is_string(reader, kid);

        if (word && leaf_is(reader, kid, "as") && index + 1 < nkids(reader, id)) {
            index++;
            reader->none_text = add_text_of(reader, kid_of(reader, id, index), &reader->none_ntext);
            continue;
        }

        if (word && leaf_is(reader, kid, "discard")) {
            reader->discards = spellings_start(reader);
            list = &reader->discards;
            continue;
        }

        spelling_add(reader, list, kid);
    }
}
