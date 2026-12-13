/*
 * sema/declarations.c
 *
 * The rules of declarations: redeclarations, the unused, kinds of types and what they inherit;
 * requirements and synthesized members; changes (writes, key paths); throws and effects; classes,
 * conformances, initializers.
 *
 *   DECLARATIONS                    redeclare, unused, kind, inherits, twins, conforms, stored
 *   REQUIREMENTS AND SYNTHESIZED MEMBERS
 *                                   requirements, synthesizes, suppression, rawtype, membertypes
 *   CHANGES                         writes, keypath
 *   THROWS AND EFFECTS              typedthrow, holds, effect
 *   CLASSES, CONFORMANCES, INITIALIZERS
 *                                   explicit, again, memberwise, initializers, init_calls,
 *                                   restates, overrides
 */

#include "internal.h"


/* ============================================================
 * DECLARATIONS
 * ============================================================ */

/* redeclare KINDS diag D [apart KIND branches KINDS] [words 's'…] [key F, …] [labels]: a
   second declaration of a name by a node of those kinds is D */
void read_redeclare(Reader *reader, uint32_t id) {
    size_t kind_count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &kind_count);

    MsfSemaRedeclare redeclare = { .apart = -1 };

    redeclare.diag = (uint16_t)diag_named(reader, kid_of(reader, id, 2));
    redeclare.words = spellings_start(reader);
    redeclare.fields = list_start(reader);

    for (uint32_t at = 3; at < nkids(reader, id); at++) {
        uint32_t part = kid_of(reader, id, at);

        if (leaf_is(reader, part, "apart")) {
            redeclare.apart = (int16_t)node_kind(reader, kid_of(reader, id, at + 1));
            /* at + 2: branches */
            kinds_list(reader, kid_of(reader, id, at + 3), &redeclare.branches);
            at += 3;
        } else if (leaf_is(reader, part, "words")) {
            while (at + 1 < nkids(reader, id) &&
                   !leaf_is(reader, kid_of(reader, id, at + 1), "key") &&
                   !leaf_is(reader, kid_of(reader, id, at + 1), "labels")) {
                spelling_add(reader, &redeclare.words, kid_of(reader, id, ++at));
            }
            if (redeclare.words.n > 32) {
                fail(reader, part, "more than 32 redeclare words");
            }
        } else if (leaf_is(reader, part, "key")) {
            /* the first: a parameter's field */
            redeclare.param_type = field(reader, kid_of(reader, id, ++at));
            redeclare.fields = list_start(reader);

            while (at + 1 < nkids(reader, id) &&
                   !leaf_is(reader, kid_of(reader, id, at + 1), "labels")) {
                list_add(reader, &redeclare.fields, MSF_SEMA_FIELD,
                         field(reader, kid_of(reader, id, ++at)));
            }
        } else if (leaf_is(reader, part, "labels")) {
            redeclare.labels = true;
        }
    }

    for (size_t index = 0; index < kind_count; index++) {
        redeclare.node = (int16_t)kinds[index];
        VPUSH(reader->redeclares, redeclare);
    }

    free(kinds);
}


/* unused KINDS in KINDS except F, … [determined F] diag D: a name a node of those kinds
   declares in a node of the `in` kinds that no reference there finds (but in the `except`
   fields) is D */
void read_unused(Reader *reader, uint32_t id) {
    size_t kind_count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &kind_count);

    MsfSemaUnused unused = { 0 };

    kinds_list(reader, kid_of(reader, id, 2), &unused.in); /* 1: in */
    unused.except = list_start(reader);

    uint32_t at = 4; /* 3: except */

    for (; at < nkids(reader, id) && !leaf_is(reader, kid_of(reader, id, at), "diag"); at++) {
        if (leaf_is(reader, kid_of(reader, id, at), "determined")) {
            unused.determined = field(reader, kid_of(reader, id, ++at));
            continue;
        }

        list_add(reader, &unused.except, MSF_SEMA_FIELD, field(reader, kid_of(reader, id, at)));
    }

    unused.diag = (uint16_t)diag_named(reader, kid_of(reader, id, at + 1));

    for (size_t index = 0; index < kind_count; index++) {
        unused.node = (int16_t)kinds[index];
        VPUSH(reader->unuseds, unused);
    }

    free(kinds);
}


/* kind KINDS 'w'… [final 'f'…] [sealed 's'…]: a type's kind is the word of those it is
   declared with; final with a `final` word; a type of a `sealed` kind is inherited by none */
void read_kind(Reader *reader, uint32_t id) {
    size_t kind_count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &kind_count);

    uint32_t kid_count = nkids(reader, id);
    uint32_t final_at = 1;

    while (final_at < kid_count && !leaf_is(reader, kid_of(reader, id, final_at), "final") &&
           !leaf_is(reader, kid_of(reader, id, final_at), "sealed")) {
        final_at++;
    }

    uint32_t sealed_at = final_at;

    while (sealed_at < kid_count && !leaf_is(reader, kid_of(reader, id, sealed_at), "sealed")) {
        sealed_at++;
    }

    MsfSemaKind kind = { 0 };

    kind.words = spellings_start(reader);

    for (uint32_t at = 1; at < final_at; at++) {
        spelling_add(reader, &kind.words, kid_of(reader, id, at));
    }

    kind.final = spellings_start(reader);

    for (uint32_t at = final_at + 1; at < sealed_at; at++) {
        spelling_add(reader, &kind.final, kid_of(reader, id, at));
    }

    kind.sealed = spellings_start(reader);

    for (uint32_t at = sealed_at + 1; at < kid_count; at++) {
        spelling_add(reader, &kind.sealed, kid_of(reader, id, at));
    }

    for (size_t index = 0; index < kind_count; index++) {
        kind.node = (int16_t)kinds[index];
        VPUSH(reader->kinds, kind);
    }

    free(kinds);
}


/* inherits [extension] 'w'… from (final | named "N" | 'w'…) diag D [past KINDS]: a type of
   those kinds (an extension of one) that inherits a type of those kinds (a final one; the
   name N) is D */
void read_inherits(Reader *reader, uint32_t id) {
    MsfSemaInherits inherits = { 0 };
    uint32_t at = 0;

    if (leaf_is(reader, kid_of(reader, id, at), "extension")) {
        inherits.extension = true;
        at++;
    }

    inherits.who = spellings_start(reader);

    for (; !leaf_is(reader, kid_of(reader, id, at), "from"); at++) {
        spelling_add(reader, &inherits.who, kid_of(reader, id, at));
    }

    at++;
    inherits.what = spellings_start(reader);

    if (leaf_is(reader, kid_of(reader, id, at), "final")) {
        inherits.final = true;
        at++;
    } else if (leaf_is(reader, kid_of(reader, id, at), "named")) {
        inherits.name = add_text_of(reader, kid_of(reader, id, at + 1), &inherits.nname);
        at += 2;
    } else {
        for (; !leaf_is(reader, kid_of(reader, id, at), "diag"); at++) {
            spelling_add(reader, &inherits.what, kid_of(reader, id, at));
        }
    }

    at++; /* diag */
    inherits.diag = (uint16_t)diag_named(reader, kid_of(reader, id, at++));
    inherits.past = list_start(reader);

    if (at < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, at), "past")) {
        kinds_list(reader, kid_of(reader, id, at + 1), &inherits.past);
    }

    VPUSH(reader->inherit_rules, inherits);
}


/* twins KINDS "p"… [when KIND [value "m"] [member "m"]]: each name a node of those kinds
   declares (with a kid of kind KIND) has twins, the name with each prefix */
void read_twins(Reader *reader, uint32_t id) {
    size_t kind_count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &kind_count);

    MsfSemaTwins twins = { .when = -1 };
    uint32_t at = 1;

    twins.prefixes = spellings_start(reader);

    for (; at < nkids(reader, id) && !leaf_is(reader, kid_of(reader, id, at), "when"); at++) {
        spelling_add(reader, &twins.prefixes, kid_of(reader, id, at));
    }

    if (at + 1 < nkids(reader, id)) {
        twins.when = (int16_t)node_kind(reader, kid_of(reader, id, at + 1));
    }

    for (at += 2; at + 1 < nkids(reader, id); at += 2) { /* each clause one spelling: its own run */
        MsfSemaList *clause = leaf_is(reader, kid_of(reader, id, at), "value") ? &twins.value
                                                                               : &twins.member;

        *clause = spellings_start(reader);
        spelling_add(reader, clause, kid_of(reader, id, at + 1));
    }

    for (size_t index = 0; index < kind_count; index++) {
        twins.node = (int16_t)kinds[index];
        VPUSH(reader->twins, twins);
    }

    free(kinds);
}


/* conforms KINDS 'word' when inherits "Name": a type declared with the word that inherits
   anything inherits the type of the name too */
void read_conforms(Reader *reader, uint32_t id) {
    size_t kind_count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &kind_count);

    MsfSemaConforms conforms = { 0 };

    conforms.word = add_text_of(reader, kid_of(reader, id, 1), &conforms.nword);
    conforms.name = add_text_of(reader, kid_of(reader, id, 4), &conforms.nname);

    for (size_t index = 0; index < kind_count; index++) {
        conforms.node = (int16_t)kinds[index];
        VPUSH(reader->conforms, conforms);
    }

    free(kinds);
}


/* stored KIND type F value F unless F: a stored property, its type and its value in those
   fields; not one with a kid in the `unless` field */
void read_stored(Reader *reader, uint32_t id) {
    reader->stored = (MsfSemaStored){ (int16_t)node_kind(reader, kid_of(reader, id, 0)),
                                      field(reader, kid_of(reader, id, 2)),
                                      field(reader, kid_of(reader, id, 4)),
                                      field(reader, kid_of(reader, id, 6)) };
}


/* ============================================================
 * REQUIREMENTS AND SYNTHESIZED MEMBERS
 * ============================================================ */

/* requirements 'kind' in "M"… raw 'k'… optional FACT… [operator FACT] diag D E: a type that
   inherits a type of the kind must have what it requires; not met: D, labels that differ: E */
void read_requirements(Reader *reader, uint32_t id) {
    MsfSemaRequirements requirements = { .not_met = -1, .labels_differ = -1, .operator_name = -1,
                                         .primary = -1, .refine = -1, .near_miss = -1,
                                         .near_miss_but = -1 };

    requirements.kind = add_text_of(reader, kid_of(reader, id, 0), &requirements.nkind);

    uint32_t at = 2; /* 1: in */

    requirements.modules = spellings_start(reader);

    for (; !leaf_is(reader, kid_of(reader, id, at), "raw"); at++) {
        spelling_add(reader, &requirements.modules, kid_of(reader, id, at));
    }

    requirements.raw = spellings_start(reader);

    for (at++; !leaf_is(reader, kid_of(reader, id, at), "optional"); at++) {
        spelling_add(reader, &requirements.raw, kid_of(reader, id, at));
    }

    requirements.optional = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, at + 1), false);

    for (at += 2; at < nkids(reader, id); at++) { /* more: not checked either */
        uint32_t word = kid_of(reader, id, at);

        if (leaf_is(reader, word, "operator") || leaf_is(reader, word, "diag")) {
            break;
        }

        add_fact_named(reader, &requirements.unchecked, word);
    }

    if (leaf_is(reader, kid_of(reader, id, at), "operator")) { /* its parameters have no labels */
        requirements.operator_name = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, at + 1),
                                                            false);
        at += 2;
    }

    requirements.not_met = (int16_t)diag_named(reader, kid_of(reader, id, at + 1));
    requirements.labels_differ = (int16_t)diag_named(reader, kid_of(reader, id, at + 2));
    at += 3;
    if (at + 1 < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, at), "primary")) {
        requirements.primary = (int16_t)node_kind(reader, kid_of(reader, id, at + 1));
        at += 2;
    }
    if (at + 1 < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, at), "refine")) {
        requirements.refine = (int16_t)diag_named(reader, kid_of(reader, id, at + 1));
        at += 2;
    }
    if (at + 1 < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, at), "nearmiss")) {
        requirements.near_miss = (int16_t)diag_named(reader, kid_of(reader, id, at + 1));
        at += 2;
        if (at + 1 < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, at), "but")) {
            requirements.near_miss_but = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, at + 1),
                                                                false);
            at += 2;
        }
    }
    reader->requirements = requirements;
}


/* synthesizes "P"… in 'kind'… [when raw | unless raw | unless has KIND KIND] [only "r"…]
   [with FACT] [members] [implied]: what the protocols require is made by the compiler for a
   type of those kinds */
void read_synthesizes(Reader *reader, uint32_t id) {
    MsfSemaSynthesizes synthesizes = { .when = MSF_SEMA_SYNTH_ALWAYS, .has = -1, .has_kid = -1,
                                       .with = -1 };
    uint32_t at = 0;
    uint32_t kid_count = nkids(reader, id);

    synthesizes.protocols = spellings_start(reader);

    for (; !leaf_is(reader, kid_of(reader, id, at), "in"); at++) {
        spelling_add(reader, &synthesizes.protocols, kid_of(reader, id, at));
    }

    synthesizes.kinds = spellings_start(reader);

    for (at++; at < kid_count && is_string(reader, kid_of(reader, id, at)); at++) {
        spelling_add(reader, &synthesizes.kinds, kid_of(reader, id, at));
    }

    synthesizes.only = spellings_start(reader);

    if (at < kid_count && (leaf_is(reader, kid_of(reader, id, at), "when") ||
                           leaf_is(reader, kid_of(reader, id, at), "unless"))) {
        bool is_when = leaf_is(reader, kid_of(reader, id, at), "when");

        if (leaf_is(reader, kid_of(reader, id, at + 1), "raw")) {
            synthesizes.when = is_when ? MSF_SEMA_SYNTH_RAW : MSF_SEMA_SYNTH_NOT_RAW;
            at += 2;
        } else {
            synthesizes.when = MSF_SEMA_SYNTH_NOT_HAS;
            synthesizes.has = (int16_t)node_kind(reader, kid_of(reader, id, at + 2));
            synthesizes.has_kid = (int16_t)node_kind(reader, kid_of(reader, id, at + 3));
            at += 4;
        }
    }

    if (at < kid_count && leaf_is(reader, kid_of(reader, id, at), "only")) {
        for (at++; at < kid_count && is_string(reader, kid_of(reader, id, at)); at++) {
            spelling_add(reader, &synthesizes.only, kid_of(reader, id, at));
        }
    }

    for (; at < kid_count; at++) {
        if (leaf_is(reader, kid_of(reader, id, at), "with") && at + 1 < kid_count) {
            synthesizes.with = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, ++at), false);
        } else if (leaf_is(reader, kid_of(reader, id, at), "members")) {
            synthesizes.members = true;
        } else if (leaf_is(reader, kid_of(reader, id, at), "implied")) {
            synthesizes.implied = true;
        }
    }

    VPUSH(reader->synthesizes, synthesizes);
}


/* suppression NODE "word" in FIELD 'kind'… diag D: a type of those kinds has the capability
   unless a node of the kind in the field suppresses it (`~Copyable`) */
void read_suppression(Reader *reader, uint32_t id) {
    MsfSemaSuppression suppression = { .node = (int16_t)node_kind(reader, kid_of(reader, id, 0)),
                                       .holder_field = field(reader, kid_of(reader, id, 3)) };
    uint32_t at = 4;
    uint32_t kid_count = nkids(reader, id);

    suppression.word = spellings_start(reader);
    spelling_add(reader, &suppression.word, kid_of(reader, id, 1));
    suppression.kinds = spellings_start(reader);

    for (; at < kid_count && is_string(reader, kid_of(reader, id, at)); at++) {
        spelling_add(reader, &suppression.kinds, kid_of(reader, id, at));
    }

    suppression.diag = (int16_t)diag_named(reader, kid_of(reader, id, at + 1));
    VPUSH(reader->suppressions, suppression);
}


/* rawtype ELEMENT PARAMS literal "P"… equatable "P" diag A B C D: the raw type of an enum must
   conform to one of the `literal` protocols and to the `equatable` one */
void read_rawtype(Reader *reader, uint32_t id) {
    MsfSemaRawType rawtype = { .element = (int16_t)node_kind(reader, kid_of(reader, id, 0)),
                               .params_field = field(reader, kid_of(reader, id, 1)),
                               .value_field = UINT16_MAX };
    uint32_t at = 2;

    if (leaf_is(reader, kid_of(reader, id, at), "value")) {
        rawtype.value_field = field(reader, kid_of(reader, id, at + 1));
        at += 2;
    }
    at++; /* literal */

    rawtype.literal = spellings_start(reader);

    for (; !leaf_is(reader, kid_of(reader, id, at), "equatable"); at++) {
        spelling_add(reader, &rawtype.literal, kid_of(reader, id, at));
    }

    rawtype.equatable = add_text_of(reader, kid_of(reader, id, at + 1), &rawtype.nequatable);
    at += 3; /* at + 2: diag */
    rawtype.not_literal = (int16_t)diag_named(reader, kid_of(reader, id, at));
    rawtype.not_raw = (int16_t)diag_named(reader, kid_of(reader, id, at + 1));
    rawtype.not_equatable = (int16_t)diag_named(reader, kid_of(reader, id, at + 2));
    rawtype.arguments = (int16_t)diag_named(reader, kid_of(reader, id, at + 3));
    reader->rawtype = rawtype;
}


/* membertypes FACT… [but FACT…] in FIELD by FIELD cases KIND FIELD [never function [tuple]]
   [structural "P"…]: the types a type's members have, for a `members` synthesis */
void read_membertypes(Reader *reader, uint32_t id) {
    MsfSemaMemberTypes membertypes = { .element = -1 };
    uint32_t at = 0;

    membertypes.facts = facts_until(reader, id, &at, "but", "in");

    if (leaf_is(reader, kid_of(reader, id, at), "but")) {
        at++;
        membertypes.but = facts_until(reader, id, &at, "in", NULL);
    }

    membertypes.in = field(reader, kid_of(reader, id, at + 1));
    membertypes.by = field(reader, kid_of(reader, id, at + 3));
    membertypes.element = (int16_t)node_kind(reader, kid_of(reader, id, at + 5));
    membertypes.params_field = field(reader, kid_of(reader, id, at + 6));
    enum { CLAUSE_NONE, CLAUSE_STRUCTURAL, CLAUSE_SELF_CONFORMS } clause = CLAUSE_NONE;
    uint32_t word_at = at + 7;

    for (uint32_t w = word_at; w < nkids(reader, id); w++) {
        uint32_t word = kid_of(reader, id, w);
        if (leaf_is(reader, word, "function")) {
            membertypes.functions_conform_to_none = true;
        } else if (leaf_is(reader, word, "tuple")) {
            membertypes.tuples_conform_to_none = true;
        }
    }

    membertypes.structural = spellings_start(reader);
    for (uint32_t w = word_at; w < nkids(reader, id); w++) {
        uint32_t word = kid_of(reader, id, w);
        if (leaf_is(reader, word, "structural")) {
            clause = CLAUSE_STRUCTURAL;
        } else if (leaf_is(reader, word, "self_conforms")) {
            clause = CLAUSE_SELF_CONFORMS;
        } else if (is_string(reader, word) && clause == CLAUSE_STRUCTURAL) {
            spelling_add(reader, &membertypes.structural, word);
        }
    }

    clause = CLAUSE_NONE;
    membertypes.self_conforming = spellings_start(reader);
    for (uint32_t w = word_at; w < nkids(reader, id); w++) {
        uint32_t word = kid_of(reader, id, w);
        if (leaf_is(reader, word, "structural")) {
            clause = CLAUSE_STRUCTURAL;
        } else if (leaf_is(reader, word, "self_conforms")) {
            clause = CLAUSE_SELF_CONFORMS;
        } else if (is_string(reader, word) && clause == CLAUSE_SELF_CONFORMS) {
            spelling_add(reader, &membertypes.self_conforming, word);
        }
    }

    reader->membertypes = membertypes;
}


/* ============================================================
 * CHANGES
 * ============================================================ */

/* writes through 'k'… [but FACT…]: a written member of a type declared with one of the words
   (and none of the facts) writes what it is a member of too. */
static void read_writes_through(Reader *reader, uint32_t id, MsfSemaWrites *writes) {
    uint32_t at = 1;

    writes->how = MSF_SEMA_WRITES_THROUGH;
    writes->kinds = spellings_start(reader);

    for (; at < nkids(reader, id) && is_string(reader, kid_of(reader, id, at)); at++) {
        spelling_add(reader, &writes->kinds, kid_of(reader, id, at));
    }

    for (at++; at < nkids(reader, id); at++) { /* past `but` */
        add_fact_named(reader, &writes->but, kid_of(reader, id, at));
    }
}


/* writes FLAG (first KINDS with KIND | inout | argument KIND | base FACT | operand KINDS): what
   a write reaches, which gets the flag. */
static void read_writes_flagged(Reader *reader, uint32_t id, MsfSemaWrites *writes) {
    uint32_t how = kid_of(reader, id, 1);

    writes->flag = (uint8_t)flag_of(reader, kid_of(reader, id, 0), true);

    if (leaf_is(reader, how, "first")) {
        writes->how = MSF_SEMA_WRITES_FIRST; /* its kinds: read_writes, one line each */
        writes->with = (int16_t)node_kind(reader, kid_of(reader, id, 4));
    } else if (leaf_is(reader, how, "inout")) {
        writes->how = MSF_SEMA_WRITES_INOUT;
    } else if (leaf_is(reader, how, "argument") || leaf_is(reader, how, "operand")) {
        writes->how = leaf_is(reader, how, "argument") ? MSF_SEMA_WRITES_ARGUMENT
                                                       : MSF_SEMA_WRITES_OPERAND;

        if (writes->how == MSF_SEMA_WRITES_ARGUMENT) { /* `argument KIND`; `operand KINDS`: read_writes */
            writes->node = (int16_t)node_kind(reader, kid_of(reader, id, 2));
        }
    } else {
        writes->how = MSF_SEMA_WRITES_BASE;
        writes->fact = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, 2), false);
    }
}


/* writes FLAG … | writes through 'k'… [but FACT…] | writes expected FACT | writes enclosing:
   what a write changes */
void read_writes(Reader *reader, uint32_t id) {
    MsfSemaWrites writes = { .node = -1, .with = -1, .fact = -1 };
    uint32_t head = kid_of(reader, id, 0);

    if (leaf_is(reader, head, "through")) {
        read_writes_through(reader, id, &writes);
    } else if (leaf_is(reader, head, "enclosing")) {
        writes.how = MSF_SEMA_WRITES_ENCLOSING;
    } else if (leaf_is(reader, head, "expected")) {
        writes.how = MSF_SEMA_WRITES_EXPECTED;
        writes.fact = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, 1), false);
    } else {
        read_writes_flagged(reader, id, &writes);
    }

    /* `first KINDS with K`, `operand KINDS`: a line for each kind */
    if (writes.how == MSF_SEMA_WRITES_FIRST || writes.how == MSF_SEMA_WRITES_OPERAND) {
        size_t kind_count;
        int *kinds = each_kind(reader, kid_of(reader, id, 2), &kind_count);

        for (size_t index = 0; index < kind_count; index++) {
            writes.node = (int16_t)kinds[index];
            VPUSH(reader->writes, writes);
        }

        free(kinds);
        return;
    }

    VPUSH(reader->writes, writes);
}


/* … members FACT… [indexed FACT…] writable FACT… [but FACT…] [or FACT…] of a keypath
   line, from kid 6 on: the facts of a path's members and of the writable ones. The position
   of `reference` after them. */
static uint32_t read_keypath_members(Reader *reader, uint32_t id, MsfSemaKeyPath *keypath) {
    uint32_t at = 6; /* 5: members */

    keypath->members = facts_until(reader, id, &at, "indexed", "writable");

    if (leaf_is(reader, kid_of(reader, id, at), "indexed")) {
        at++;
        keypath->indexed = facts_until(reader, id, &at, "writable", NULL);
        keypath->members = msf_sema_facts_or(keypath->members, keypath->indexed);
    }

    /* `writable FACT…` up to `but`, `or` or, with neither, `reference` */
    for (at++; at < nkids(reader, id); at++) {
        uint32_t kid = kid_of(reader, id, at);

        if (leaf_is(reader, kid, "but") || leaf_is(reader, kid, "or") ||
            leaf_is(reader, kid, "reference")) {
            break;
        }

        add_fact_named(reader, &keypath->writable, kid);
    }

    if (leaf_is(reader, kid_of(reader, id, at), "but")) {
        at++;
        keypath->but = facts_until(reader, id, &at, "or", "reference");
    }

    if (leaf_is(reader, kid_of(reader, id, at), "or")) {
        at++;
        keypath->also = facts_until(reader, id, &at, "reference", NULL);
    }

    return at;
}


/* Whether the kid after a keypath line's `function` is its diag: no string and none of the
   words that may follow. */
static bool keypath_function_diag_follows(const Reader *reader, uint32_t kid) {
    return !is_string(reader, kid) && !leaf_is(reader, kid, "applied") &&
           !leaf_is(reader, kid, "plain") && !leaf_is(reader, kid, "rootless") &&
           !leaf_is(reader, kid, "method") && !leaf_is(reader, kid, "unsettable");
}


/* … reference 'k'… erased "T"… [function [D]] [applied "label"…] of a keypath line, from
   `reference` (kid `at`) on: the kind words of a reference, the types a path is erased to, the
   labels of an applied subscript. The position after them. */
static uint32_t read_keypath_spellings(Reader *reader, uint32_t id, uint32_t at,
                                       MsfSemaKeyPath *keypath) {
    uint32_t kid_count = nkids(reader, id);

    keypath->reference = spellings_start(reader);

    for (at++; at < kid_count && !leaf_is(reader, kid_of(reader, id, at), "erased"); at++) {
        spelling_add(reader, &keypath->reference, kid_of(reader, id, at));
    }

    keypath->erased = spellings_start(reader);

    for (at++; at < kid_count && is_string(reader, kid_of(reader, id, at)); at++) { /* string+ */
        spelling_add(reader, &keypath->erased, kid_of(reader, id, at));
    }

    keypath->function = at < kid_count && leaf_is(reader, kid_of(reader, id, at), "function");

    if (keypath->function) {
        at++;
    }

    if (keypath->function && at < kid_count &&
        keypath_function_diag_follows(reader, kid_of(reader, id, at))) {
        /* `function d` */
        keypath->function_arity = (int16_t)diag_named(reader, kid_of(reader, id, at));
        at++;
    }

    keypath->applied = spellings_start(reader);

    if (at < kid_count && leaf_is(reader, kid_of(reader, id, at), "applied")) {
        at++;
    }

    for (; at < kid_count && is_string(reader, kid_of(reader, id, at)); at++) {
        spelling_add(reader, &keypath->applied, kid_of(reader, id, at));
    }

    return at;
}


/* … [plain D] [rootless D [erased D in KINDS]] [method FACT… diag D E] [unsettable L G [R]] of
   a keypath line, from kid `at` on: the diags of paths. */
static void read_keypath_diags(Reader *reader, uint32_t id, uint32_t at, MsfSemaKeyPath *keypath) {
    uint32_t kid_count = nkids(reader, id);

    if (at < kid_count && leaf_is(reader, kid_of(reader, id, at), "plain")) {
        keypath->plain = (int16_t)diag_named(reader, kid_of(reader, id, at + 1));
        at += 2;
    }

    if (at < kid_count && leaf_is(reader, kid_of(reader, id, at), "rootless")) {
        keypath->rootless = (int16_t)diag_named(reader, kid_of(reader, id, at + 1));
        at += 2;

        if (at < kid_count && leaf_is(reader, kid_of(reader, id, at), "erased")) {
            keypath->rootless_erased = (int16_t)diag_named(reader, kid_of(reader, id, at + 1));
            kinds_list(reader, kid_of(reader, id, at + 3), &keypath->rootless_in); /* at + 2: in */
            at += 4;
        }
    }

    if (at < kid_count && leaf_is(reader, kid_of(reader, id, at), "method")) {
        at++;
        keypath->methods = facts_until(reader, id, &at, "diag", NULL);
        keypath->method = (int16_t)diag_named(reader, kid_of(reader, id, at + 1));
        keypath->method_dynamic = (int16_t)diag_named(reader, kid_of(reader, id, at + 2));
        at += 3;
    }

    if (at < kid_count && leaf_is(reader, kid_of(reader, id, at), "unsettable")) {
        keypath->unsettable_constant = (int16_t)diag_named(reader, kid_of(reader, id, at + 1));
        keypath->unsettable_getonly = (int16_t)diag_named(reader, kid_of(reader, id, at + 2));

        if (at + 3 < kid_count) {
            keypath->unsettable_reference = (int16_t)diag_named(reader, kid_of(reader, id, at + 3));
        }
    }
}


/* keypath KIND types "R" "W" "RW" members FACT… [indexed FACT…] writable FACT… [but FACT…]
   [or FACT…] reference 'k'… erased "T"… [function [D]] [applied "label"…] [plain D]
   [rootless D [erased D in KINDS]] [method FACT… diag D E] [unsettable L G [R]]: key paths
   (`\S.x`), a node of the kind; one line */
void read_keypath(Reader *reader, uint32_t id) {
    size_t kind_count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &kind_count);

    if (kind_count != 1 || reader->keypath.node >= 0) {
        fail(reader, id, "one `keypath` line of one kind");
    }

    MsfSemaKeyPath keypath = { .node = (int16_t)kinds[0], .plain = -1, .rootless = -1,
                               .rootless_erased = -1, .function_arity = -1, .method = -1,
                               .method_dynamic = -1, .unsettable_constant = -1,
                               .unsettable_getonly = -1, .unsettable_reference = -1 };

    keypath.read_only_type = add_text_of(reader, kid_of(reader, id, 2),
                                         &keypath.nread_only_type);
    keypath.writable_type = add_text_of(reader, kid_of(reader, id, 3),
                                        &keypath.nwritable_type);
    keypath.reference_writable_type = add_text_of(reader, kid_of(reader, id, 4),
                                                  &keypath.nreference_writable_type);

    uint32_t at = read_keypath_members(reader, id, &keypath);

    at = read_keypath_spellings(reader, id, at, &keypath);
    read_keypath_diags(reader, id, at, &keypath);
    reader->keypath = keypath;

    free(kinds);
}


/* ============================================================
 * THROWS AND EFFECTS
 * ============================================================ */

/* The clauses of a `typedthrow` line's tail, by the word that opens each. */
typedef enum {
    TYPEDTHROW_NO_CLAUSE,
    TYPEDTHROW_INFERS,
    TYPEDTHROW_UNDER,
    TYPEDTHROW_WRITTEN,
    TYPEDTHROW_BUT,
} TypedThrowClause;


/* The clause a kid of a `typedthrow` tail opens; TYPEDTHROW_NO_CLAUSE: it opens none. */
static TypedThrowClause typed_throw_clause(const Reader *reader, uint32_t kid) {
    if (leaf_is(reader, kid, "infers")) {
        return TYPEDTHROW_INFERS;
    }

    if (leaf_is(reader, kid, "under")) {
        return TYPEDTHROW_UNDER;
    }

    if (leaf_is(reader, kid, "but")) {
        return TYPEDTHROW_BUT;
    }

    if (leaf_is(reader, kid, "written")) {
        return TYPEDTHROW_WRITTEN;
    }

    return TYPEDTHROW_NO_CLAUSE;
}


/* The tail of a `typedthrow` line from kid 8 on: `infers 'w'`, `written FACT`, `under FLAG…`,
   `but "T"…`, each kid read by the clause it is in (one before any clause: a `but` spelling).
   A list's spellings are together: it starts at its word. */
static void read_typed_throw_clauses(Reader *reader, uint32_t id) {
    TypedThrowClause clause = TYPEDTHROW_NO_CLAUSE;
    reader->typedthrow.but = spellings_start(reader);

    for (uint32_t index = 8; index < nkids(reader, id); index++) {
        uint32_t kid = kid_of(reader, id, index);
        TypedThrowClause opened = typed_throw_clause(reader, kid);

        if (opened != TYPEDTHROW_NO_CLAUSE) {
            clause = opened;

            if (clause == TYPEDTHROW_INFERS) {
                reader->typedthrow.infers = spellings_start(reader);
            } else if (clause == TYPEDTHROW_BUT) {
                reader->typedthrow.but = spellings_start(reader);
            }
            continue;
        }

        switch (clause) {

            case TYPEDTHROW_WRITTEN:
                reader->typedthrow.typed = (MsfSemaFactId)fact_of(reader, kid, false);
                break;

            case TYPEDTHROW_INFERS:
                spelling_add(reader, &reader->typedthrow.infers, kid);
                break;

            case TYPEDTHROW_UNDER:
                reader->typedthrow.under = msf_sema_flags_or(
                    reader->typedthrow.under, msf_sema_flag((unsigned)flag_of(reader, kid, false)));
                break;

            default:
                spelling_add(reader, &reader->typedthrow.but, kid);
                break;
        }
    }
}


/* typedthrow KINDS FIELD THROWS except KINDS reports D "any" …: a call (not under a node of
   the `except` kinds) of a declaration that throws another type than the one the node's field
   names: D. "any": what one throws with no type written. */
void read_typed_throw(Reader *reader, uint32_t id) {
    kinds_list(reader, kid_of(reader, id, 0), &reader->typedthrow.kinds);
    reader->typedthrow.field = field(reader, kid_of(reader, id, 1));
    reader->typedthrow.throws = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, 2), false);
    kinds_list(reader, kid_of(reader, id, 4), &reader->typedthrow.except);
    reader->typedthrow.diag = (int16_t)diag_named(reader, kid_of(reader, id, 6));
    reader->typedthrow.any = add_text_of(reader, kid_of(reader, id, 7), &reader->typedthrow.nany);

    read_typed_throw_clauses(reader, id);
}


/* holds FLAG HAS but FLAG… [direct]: a call's flag, set when a node under its arguments has
   flag HAS and none of the others. MSF_SEMA_MAX_HOLDS lines at most. */
void read_holds(Reader *reader, uint32_t id) {
    if (reader->nholds == MSF_SEMA_MAX_HOLDS) {
        fail(reader, id, "more than %d holds", MSF_SEMA_MAX_HOLDS);
    }

    uint8_t flag = (uint8_t)flag_of(reader, kid_of(reader, id, 0), true);
    uint8_t has = (uint8_t)flag_of(reader, kid_of(reader, id, 1), false);
    MsfSemaHolds holds = { .flag = flag, .has = has };

    for (uint32_t index = 3; index < nkids(reader, id); index++) {
        uint32_t kid = kid_of(reader, id, index);

        if (leaf_is(reader, kid, "direct")) {
            holds.direct = true;
            continue;
        }

        holds.but = msf_sema_flags_or(holds.but,
                                      msf_sema_flag((unsigned)flag_of(reader, kid, false)));
    }

    reader->holds[reader->nholds++] = holds;
}


/* The flags of an `effect` line from kid 1 up to `words`: the `has` ones, then after `but` the
   others. The index of `words` (past the end: none). */
static uint32_t read_effect_flags(Reader *reader, uint32_t id, MsfSemaEffect *effect) {
    uint32_t count = nkids(reader, id);
    uint32_t index = 1;
    bool but = false;

    for (; index < count && !leaf_is(reader, kid_of(reader, id, index), "words"); index++) {
        if (leaf_is(reader, kid_of(reader, id, index), "but")) {
            but = true;
            continue;
        }

        MsfSemaFlags flag = msf_sema_flag((unsigned)flag_of(reader, kid_of(reader, id, index), false));

        if (but) {
            effect->but = msf_sema_flags_or(effect->but, flag);
        } else {
            effect->has = msf_sema_flags_or(effect->has, flag);
        }
    }

    return index;
}


/* effect KINDS FLAG… [but FLAG…] words 'w'… [declared FACT…] reports D "word" [where D
   otherwise D]: a node of the kinds with a node of a `has` flag under it (none of `but`), where
   a function type written without the words is expected: D. MSF_SEMA_MAX_EFFECTS lines at most
   (bit e of MsfSemaTy.effects: the e-th). */
void read_effect(Reader *reader, uint32_t id) {
    if (reader->neffects == MSF_SEMA_MAX_EFFECTS) {
        fail(reader, id, "more than %d effects", MSF_SEMA_MAX_EFFECTS);
    }

    MsfSemaEffect effect = { .diag = -1, .placed = -1, .otherwise = -1 };
    uint32_t count = nkids(reader, id);

    kinds_list(reader, kid_of(reader, id, 0), &effect.kinds);

    uint32_t index = read_effect_flags(reader, id, &effect);

    effect.words = spellings_start(reader);

    for (index++; index < count && !leaf_is(reader, kid_of(reader, id, index), "reports")
                  && !leaf_is(reader, kid_of(reader, id, index), "declared"); index++) {
        spelling_add(reader, &effect.words, kid_of(reader, id, index));
    }

    if (index < count && leaf_is(reader, kid_of(reader, id, index), "declared")) {
        index++;
        effect.declared = facts_until(reader, id, &index, "reports", NULL);
    }

    if (index + 2 >= count) {
        fail(reader, id, "effect: … reports DIAG \"word\"");
    }

    effect.diag = (int16_t)diag_named(reader, kid_of(reader, id, index + 1));
    effect.word = add_text_of(reader, kid_of(reader, id, index + 2), &effect.nword);

    if (index + 6 < count) { /* where D otherwise D2 */
        effect.placed = (int16_t)diag_named(reader, kid_of(reader, id, index + 4));
        effect.otherwise = (int16_t)diag_named(reader, kid_of(reader, id, index + 6));
    }

    reader->effects[reader->neffects++] = effect;
}


/* ============================================================
 * CLASSES, CONFORMANCES, INITIALIZERS
 * ============================================================ */

/* explicit "P"… in 'kind'…: a type of those kinds conforms to those protocols only as a
   declaration or an extension says. */
void read_explicit(Reader *reader, uint32_t id) {
    uint32_t index = 0;

    reader->explicit_protocols = spellings_start(reader);

    for (; !leaf_is(reader, kid_of(reader, id, index), "in"); index++) {
        spelling_add(reader, &reader->explicit_protocols, kid_of(reader, id, index));
    }

    reader->explicit_kinds = spelling_list(reader, id, index + 1);
}


/* again ["P"…] diag D: a type that inherits a name an earlier declaration of it inherits
   already: D, of the names given (again_named_diag), or of the others (again_diag). */
void read_again(Reader *reader, uint32_t id) {
    uint32_t index = 0;
    MsfSemaList names = spellings_start(reader);

    for (; !leaf_is(reader, kid_of(reader, id, index), "diag"); index++) {
        spelling_add(reader, &names, kid_of(reader, id, index));
    }

    int16_t diag = (int16_t)diag_named(reader, kid_of(reader, id, index + 1));

    if (names.n) {
        if (reader->again_named_diag >= 0) {
            fail(reader, id, "named `again` is written once");
        }
        reader->again_names = names;
        reader->again_named_diag = diag;
    } else {
        if (reader->again_diag >= 0) {
            fail(reader, id, "`again` is written once");
        }
        reader->again_diag = diag;
    }
}


/* The strings right after kid *index of a line (`empty 'struct'`), a list of spellings;
   *index moved to the last of them. */
static MsfSemaList strings_after(Reader *reader, uint32_t id, uint32_t *index) {
    MsfSemaList list = spellings_start(reader);

    *index = add_strings_after(reader, id, *index, nkids(reader, id), &list);
    return list;
}


/* memberwise 'k'… STORED but F… unless F… skip F… (default F…)+ [empty 'k'…]
   [alongside 'k'…] diag D [redeclared D [E]]: the initializers a type of the kind words with
   none of its own has. A word says what the names after it are; facts go to the last word's
   set. */
void read_memberwise(Reader *reader, uint32_t id) {
    MsfSemaMemberwise *memberwise = &reader->memberwise;
    uint32_t index = 0;

    memberwise->kinds = spellings_start(reader);

    for (; is_string(reader, kid_of(reader, id, index)); index++) {
        spelling_add(reader, &memberwise->kinds, kid_of(reader, id, index));
    }

    memberwise->stored = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, index++), false);

    MsfSemaFacts *into = NULL;

    for (; index < nkids(reader, id); index++) {
        uint32_t kid = kid_of(reader, id, index);

        if (leaf_is(reader, kid, "but")) {
            into = &memberwise->but;
        } else if (leaf_is(reader, kid, "unless")) {
            into = &memberwise->unless;
        } else if (leaf_is(reader, kid, "skip")) {
            into = &memberwise->skip;
        } else if (leaf_is(reader, kid, "default")) {
            if (memberwise->ndefaults == MSF_SEMA_MAX_DEFAULT_LINES) {
                fail(reader, kid, "memberwise: more than %d default lines",
                     MSF_SEMA_MAX_DEFAULT_LINES);
            }
            into = &memberwise->defaults[memberwise->ndefaults++];
        } else if (leaf_is(reader, kid, "empty")) {
            memberwise->empty = strings_after(reader, id, &index);
        } else if (leaf_is(reader, kid, "alongside")) {
            memberwise->alongside = strings_after(reader, id, &index);
        } else if (leaf_is(reader, kid, "diag")) {
            memberwise->diag = (int16_t)diag_named(reader, kid_of(reader, id, ++index));
        } else if (leaf_is(reader, kid, "redeclared")) {
            memberwise->redeclared = (int16_t)diag_named(reader, kid_of(reader, id, ++index));

            if (index + 1 < nkids(reader, id)) {
                memberwise->redeclared_empty =
                    (int16_t)diag_named(reader, kid_of(reader, id, ++index));
            }
        } else if (into) {
            *into = msf_sema_facts_or(*into, msf_sema_fact((unsigned)fact_of(reader, kid, false)));
        }
    }
}


/* initializers INIT 'k'… CONVENIENCE REQUIRED OVERRIDE "member" diag D E [required R]
   [at end|next_line]: the initializers of a class of the kind words and of its superclass;
   their facts, the word they are named by, the diags. */
void read_initializers(Reader *reader, uint32_t id) {
    MsfSemaInitializers initializers = {
        .init = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, 0), false),
    };
    uint32_t index = 1;

    initializers.kinds = spellings_start(reader);

    for (; is_string(reader, kid_of(reader, id, index)); index++) {
        spelling_add(reader, &initializers.kinds, kid_of(reader, id, index));
    }

    initializers.convenience = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, index), false);
    initializers.required = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, index + 1), false);
    initializers.override_ = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, index + 2), false);
    initializers.call_member = add_text_of(reader, kid_of(reader, id, index + 3),
                                           &initializers.ncall_member);
    initializers.override_needed = (int16_t)diag_named(reader, kid_of(reader, id, index + 5));
    initializers.required_missing = (int16_t)diag_named(reader, kid_of(reader, id, index + 6));
    initializers.required_override = -1;

    for (uint32_t option = index + 7; option + 1 < nkids(reader, id); option++) {
        if (leaf_is(reader, kid_of(reader, id, option), "required")) {
            initializers.required_override =
                (int16_t)diag_named(reader, kid_of(reader, id, ++option));
        } else if (leaf_is(reader, kid_of(reader, id, option), "at")) {
            /* where a required one missing is */
            option++;

            if (leaf_is(reader, kid_of(reader, id, option), "next_line")) {
                initializers.missing_at = MSF_SEMA_PLACE_NEXT_LINE;
            } else if (!leaf_is(reader, kid_of(reader, id, option), "end")) {
                fail(reader, kid_of(reader, id, option),
                     "initializers at: 'end' or 'next_line'");
            }
        }
    }

    reader->initializers = initializers;
}


/* init_calls THROWS super "b" delegate "d" diag F G: what a class's initializers call (the
   superclass's, `super.init`; another of its own, `self.init`) and the diags of that. */
void read_init_calls(Reader *reader, uint32_t id) {
    MsfSemaInitCalls init_calls = {
        .throws = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, 0), false),
    };

    init_calls.super_base = add_text_of(reader, kid_of(reader, id, 2), &init_calls.nsuper_base);
    init_calls.delegate_base = add_text_of(reader, kid_of(reader, id, 4),
                                           &init_calls.ndelegate_base);
    init_calls.super_throws = (int16_t)diag_named(reader, kid_of(reader, id, 6));
    init_calls.delegates = (int16_t)diag_named(reader, kid_of(reader, id, 7));

    reader->init_calls = init_calls;
}




/* overrides 'k'… OVERRIDE of OVERRIDABLE but F… agree F… diag D [records F…] [untyped F…]
   [covariant F…]: a member that overrides a superclass's without saying so: D. A word says
   which set the facts after it go to. */
void read_overrides(Reader *reader, uint32_t id) {
    MsfSemaOverrides overrides = { .diag = -1 };
    uint32_t index = 0;

    overrides.kinds = spellings_start(reader);

    for (; is_string(reader, kid_of(reader, id, index)); index++) {
        spelling_add(reader, &overrides.kinds, kid_of(reader, id, index));
    }

    overrides.override_ = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, index), false);
    overrides.overridable = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, index + 2), false);

    MsfSemaFacts *into = NULL;

    for (index += 3; index < nkids(reader, id); index++) {
        uint32_t kid = kid_of(reader, id, index);

        if (leaf_is(reader, kid, "but")) {
            into = &overrides.but;
        } else if (leaf_is(reader, kid, "agree")) {
            into = &overrides.agree;
        } else if (leaf_is(reader, kid, "only")) {
            into = &overrides.only;
        } else if (leaf_is(reader, kid, "records")) {
            into = &overrides.records;
        } else if (leaf_is(reader, kid, "untyped")) {
            into = &overrides.untyped;
        } else if (leaf_is(reader, kid, "covariant")) {
            into = &overrides.covariant;
        } else if (leaf_is(reader, kid, "diag")) {
            overrides.diag = (int16_t)diag_named(reader, kid_of(reader, id, ++index));
        } else if (into) {
            *into = msf_sema_facts_or(*into, msf_sema_fact((unsigned)fact_of(reader, kid, false)));
        }
    }

    reader->overrides = overrides;
}
