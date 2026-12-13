/*
 * sema/checks.c
 *
 * The rules of facts and checks: fact, context, reset, relation, check; a switch's exhaustiveness.
 *
 *   FACTS                           fact
 *   CONTEXTS, RELATIONS AND CHECKS  context, reset, relation, check
 *   SWITCHES                        exhaustive
 */

#include "internal.h"


/* ============================================================
 * FACTS
 * ============================================================ */

/* The part of a fact line a string belongs to (the word before its run of strings): the list
   its spelling goes to (read_fact_spellings). */
enum {
    FACT_PART_OWN,      /* the fact's own words (`fact … 'w'`) */
    FACT_PART_BEFORE,   /* `before 'w'…` */
    FACT_PART_WORDS,    /* `words 'w'…` */
    FACT_PART_CONFORMS, /* `conforms "P"…` */
    FACT_PART_OF,       /* `of 'w'…` */
    FACT_PART_VERSION,  /* `newer "6"`, `reached "5.9"`: no list's */
    FACT_PART_LACKS,    /* `lacks "P"…` */
    FACT_PART_WITHOUT,  /* `without 'w'…` */
    FACT_PARTS
};


/* The `unless F` and `by F` of a fact line: after `concurrent` or `placed` (by: the fact
   given, unless: none given), after the strings of `lacks`, else of `conforms`; each one
   written. */
static void read_fact_unless(Reader *reader, uint32_t id, MsfSemaFact *fact) {

    for (uint32_t at = 1; at + 1 < nkids(reader, id); at++) {
        uint32_t kid = kid_of(reader, id, at);

        if (!is_unquoted_leaf(reader, kid) ||
            (!leaf_is(reader, kid, "unless") && !leaf_is(reader, kid, "by"))) {
            continue;
        }

        MsfSemaFactId named = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, at + 1), false);
        uint32_t word = at - 1; /* the word whose strings `unless` follows: `conforms`, `lacks` */

        while (word > 1 && is_string(reader, kid_of(reader, id, word))) {
            word--;
        }

        if (at > 1 && (leaf_is(reader, kid_of(reader, id, at - 1), "concurrent") ||
                       leaf_is(reader, kid_of(reader, id, at - 1), "placed"))) {
            fact->concurrent_given = named;
            fact->concurrent_unless = leaf_is(reader, kid, "unless");
        } else if (leaf_is(reader, kid_of(reader, id, word), "lacks")) {
            fact->lacks_unless = named;
        } else {
            fact->conforms_unless = named;
        }
    }
}


/* The decimal number at *at, one digit or more, into *number, and *at past it; false when there
   is no digit, or the number is over UINT32_MAX (a part of MsfSemaFact.against_version). */
static bool read_version_part(const char **at, uint32_t *number) {
    const char *start = *at;
    uint64_t value = 0;

    for (; **at >= '0' && **at <= '9'; (*at)++) {
        value = value * 10 + (uint64_t)(**at - '0');

        if (value > UINT32_MAX) {
            return false;
        }
    }

    *number = (uint32_t)value;
    return *at != start;
}


/* The version after `newer` or `reached` (`newer "6"`, "5.9"): the declaration's is compared
   against it. One to three decimal numbers joined by '.', each at most UINT32_MAX, and nothing
   else. */
static void read_fact_version(Reader *reader, uint32_t version, MsfSemaFact *fact) {
    char *text = text_of(reader, version);
    const char *at = text;
    size_t parts = 0;
    bool well_formed;

    fact->against = true;

    for (;;) {
        well_formed = read_version_part(&at, &fact->against_version[parts++]);

        if (!well_formed || *at != '.' || parts == 3) {
            break;
        }

        at++;
    }

    if (!well_formed || *at != '\0') {
        fail(reader, version, "newer, reached: a version (\"6\", \"5.9\"): one to three numbers "
             "joined by '.', each at most %u", UINT32_MAX);
    }

    free(text);
}


/* The part of a fact line a kid begins, `now` the one before it: `before`, `words`,
   `conforms`, `of`, `lacks` and `without` begin theirs; a string stays in the one before it;
   any other kid ends it (FACT_PART_OWN). */
static uint8_t fact_part_after(const Reader *reader, uint32_t kid, uint8_t now) {
    if (is_string(reader, kid)) {
        return now;
    }

    if (!is_leaf(reader, kid)) {
        return FACT_PART_OWN;
    }

    if (leaf_is(reader, kid, "before")) {
        return FACT_PART_BEFORE;
    }

    if (leaf_is(reader, kid, "words")) {
        return FACT_PART_WORDS;
    }

    if (leaf_is(reader, kid, "conforms")) {
        return FACT_PART_CONFORMS;
    }

    if (leaf_is(reader, kid, "of")) {
        return FACT_PART_OF;
    }

    if (leaf_is(reader, kid, "lacks")) {
        return FACT_PART_LACKS;
    }

    if (leaf_is(reader, kid, "without")) {
        return FACT_PART_WITHOUT;
    }

    return FACT_PART_OWN;
}


/* Each kid's part of a fact line into part[at] (FACT_PART_*; `part` holds one per kid).
   Reads the versions. */
static void read_fact_parts(Reader *reader, uint32_t id, MsfSemaFact *fact, uint8_t *part) {
    uint8_t now = FACT_PART_OWN;

    for (uint32_t at = 1; at < nkids(reader, id); at++) {
        uint32_t kid = kid_of(reader, id, at);

        if (at > 1 && is_string(reader, kid) &&
            is_unquoted_leaf(reader, kid_of(reader, id, at - 1)) &&
            (leaf_is(reader, kid_of(reader, id, at - 1), "newer") ||
             leaf_is(reader, kid_of(reader, id, at - 1), "reached"))) {
            /* `newer "6"`: against a version written here */
            read_fact_version(reader, kid, fact);
            part[at] = FACT_PART_VERSION;
            continue;
        }

        now = fact_part_after(reader, kid, now);
        part[at] = now;
    }
}


/* The strings of a fact line, each into the spellings of its part, one part after another. */
static void read_fact_spellings(Reader *reader, uint32_t id, MsfSemaFact *fact,
                                const uint8_t *part) {
    MsfSemaList *lists[FACT_PARTS] = {
        [FACT_PART_OWN] = &fact->spellings,
        [FACT_PART_BEFORE] = &fact->before,
        [FACT_PART_WORDS] = &fact->words,
        [FACT_PART_CONFORMS] = &fact->conforms,
        [FACT_PART_OF] = &fact->of,
        [FACT_PART_VERSION] = NULL,
        [FACT_PART_LACKS] = &fact->lacks,
        [FACT_PART_WITHOUT] = &fact->without,
    };

    for (uint8_t which = 0; which < FACT_PARTS; which++) {
        if (!lists[which]) {
            continue;
        }

        *lists[which] = spellings_start(reader);

        for (uint32_t at = 1; at < nkids(reader, id); at++) {
            if (part[at] == which && is_string(reader, kid_of(reader, id, at))) {
                spelling_add(reader, lists[which], kid_of(reader, id, at));
            }
        }
    }
}


/* Whether the word is one of a fact line's own that read_fact_fields leaves to the others. */
static bool is_fact_line_word(const Reader *reader, uint32_t word) {
    static const char *const words[] = { "is",       "before", "words", "conforms",
                                         "of",       "lacks",  "without", "alone",
                                         "but",      "first",  "structural" };

    for (size_t index = 0; index < sizeof words / sizeof *words; index++) {
        if (leaf_is(reader, word, words[index])) {
            return true;
        }
    }

    return false;
}


/* Whether the kid is the word `unless` or `by` of a fact line (read_fact_unless). */
static bool is_unless_word(const Reader *reader, uint32_t kid) {
    return is_unquoted_leaf(reader, kid) &&
           (leaf_is(reader, kid, "unless") || leaf_is(reader, kid, "by"));
}


/* The words of a fact line that mark it (`operator`, `concurrent`, `placed`, `target`,
   `newer`, `reached`); any other but the line's own is a field (fields). Each `unless F` and
   `by F` is passed over. */
static void read_fact_fields(Reader *reader, uint32_t id, MsfSemaFact *fact) {
    fact->fields = list_start(reader);

    for (uint32_t at = 1; at < nkids(reader, id); at++) {
        uint32_t kid = kid_of(reader, id, at);

        /* `unless F`, `by F` (each one read_fact_unless read): neither word nor its fact a field */
        if (!is_unquoted_leaf(reader, kid) || is_unless_word(reader, kid) ||
            is_unless_word(reader, kid_of(reader, id, at - 1))) {
            continue;
        }

        if (leaf_is(reader, kid, "operator")) {
            fact->operator_name = true;
        } else if (leaf_is(reader, kid, "concurrent")) {
            fact->concurrent = true;
        } else if (leaf_is(reader, kid, "placed")) {
            fact->placed = true;
        } else if (leaf_is(reader, kid, "target")) {
            fact->names_target = true;
        } else if (leaf_is(reader, kid, "newer")) {
            fact->newer = true;
        } else if (leaf_is(reader, kid, "reached")) {
            fact->reached = true;
        } else if (!is_fact_line_word(reader, kid)) {
            list_add(reader, &fact->fields, MSF_SEMA_FIELD, field(reader, kid));
        }
    }
}


/* The kinds of a fact line at kid `at`: `alone KINDS`, `but first KINDS` (after `alone`'s),
   else `is KINDS`. Their list. */
static MsfSemaList *fact_kinds_list(const Reader *reader, uint32_t id, uint32_t at,
                                    MsfSemaFact *fact) {
    if (leaf_is(reader, kid_of(reader, id, at - 1), "alone")) {
        return &fact->alone;
    }

    if (at > 1 && leaf_is(reader, kid_of(reader, id, at - 1), "first") &&
        leaf_is(reader, kid_of(reader, id, at - 2), "but")) {
        return &fact->alone_but;
    }

    return &fact->kinds;
}


/* in FIELD [ends | tail | own | typed [optional]] 's'…: the words (or type) of the kid in the
   field. */
static void read_fact_in(Reader *reader, uint32_t in, MsfSemaFact *fact) {
    uint32_t how = kid_of(reader, in, 1);
    uint32_t start = 1;

    fact->in = field(reader, kid_of(reader, in, 0));
    fact->in_ends = leaf_is(reader, how, "ends") && !is_string(reader, how);
    fact->in_tail = leaf_is(reader, how, "tail") && !is_string(reader, how);
    fact->in_own = leaf_is(reader, how, "own") && !is_string(reader, how);
    fact->in_typed = leaf_is(reader, how, "typed") && !is_string(reader, how);
    if (fact->in_ends || fact->in_tail || fact->in_own || fact->in_typed) {
        start = 2;
    }
    if (fact->in_typed && start < nkids(reader, in) &&
        leaf_is(reader, kid_of(reader, in, start), "optional") &&
        !is_string(reader, kid_of(reader, in, start))) {
        fact->in_optional = true;
        start++;
    }
    fact->ends = spelling_list(reader, in, start);
}


/* attributed KIND FACT…: a kid of the kind naming a declaration with one of the facts. */
static void read_fact_attributed(Reader *reader, uint32_t attributed, MsfSemaFact *fact) {
    fact->attributed_kind = (int16_t)node_kind(reader, kid_of(reader, attributed, 0));

    for (uint32_t at = 1; at < nkids(reader, attributed); at++) {
        add_fact_named(reader, &fact->attributed_facts, kid_of(reader, attributed, at));
    }
}


/* inherits FACT… [known] [own | super 'k'…] [native]: a type one of whose declarations has a
   fact, or inherits one that does. */
static void read_fact_inherits(Reader *reader, uint32_t inherits, MsfSemaFact *fact) {
    uint32_t count = nkids(reader, inherits);
    uint32_t at = 0;

    for (; at < count; at++) {
        uint32_t kid = kid_of(reader, inherits, at);

        if (is_string(reader, kid) || leaf_is(reader, kid, "known") ||
            leaf_is(reader, kid, "own") || leaf_is(reader, kid, "super") ||
            leaf_is(reader, kid, "native")) {
            break;
        }

        add_fact_named(reader, &fact->inherits, kid);
    }

    fact->inherits_kinds = spellings_start(reader);

    for (; at < count; at++) {
        uint32_t kid = kid_of(reader, inherits, at);

        if (is_string(reader, kid)) {
            spelling_add(reader, &fact->inherits_kinds, kid);
        } else if (leaf_is(reader, kid, "known")) {
            fact->inherits_known = true;
        } else if (leaf_is(reader, kid, "own")) {
            fact->inherits_own = true;
        } else if (leaf_is(reader, kid, "super")) {
            fact->inherits_super = true;
        } else if (leaf_is(reader, kid, "native")) {
            fact->inherits_native = true;
        }
    }
}


/* last FACT… [in FIELD]: the last kid (of the kid in the field) has the facts. */
static void read_fact_last(Reader *reader, uint32_t last, MsfSemaFact *fact) {
    uint32_t at = 0;

    fact->last = true;
    fact->last_all = facts_until(reader, last, &at, "in", NULL);

    if (at + 1 < nkids(reader, last)) {
        fact->last_in = field(reader, kid_of(reader, last, at + 1));
    }
}


/* has FACT… [but FACT…] [in FIELD]: a kid (or a kid's kid; of the kid in the field) has the
   facts, none of the `but` ones. */
static void read_fact_has(Reader *reader, uint32_t has, MsfSemaFact *fact) {
    uint32_t at = 0;

    fact->has = true;
    fact->has_all = facts_until(reader, has, &at, "but", "in");

    if (at < nkids(reader, has) && leaf_is(reader, kid_of(reader, has, at), "but")) {
        at++;
        fact->has_none = facts_until(reader, has, &at, "in", NULL);
    }

    if (at + 1 < nkids(reader, has)) {
        fact->has_in = field(reader, kid_of(reader, has, at + 1));
    }
}


/* The kids of a fact line that are nodes: kinds, `attributed …`, `in …`, `around …`,
   `inherits …`, `but …`, `last …`, `has …`. */
static void read_fact_nodes(Reader *reader, uint32_t id, MsfSemaFact *fact) {
    for (uint32_t at = 1; at < nkids(reader, id); at++) {
        uint32_t kid = kid_of(reader, id, at);
        uint32_t from = 0;

        if (is_leaf(reader, kid)) {
            continue;
        }

        switch (node_of(reader, kid)->kind) {

            case SCPN_Kinds:
                kinds_list(reader, kid, fact_kinds_list(reader, id, at, fact));
                break;

            case SCPN_FactAttributed:
                read_fact_attributed(reader, kid, fact);
                break;

            case SCPN_FactIn:
                read_fact_in(reader, kid, fact);
                break;

            case SCPN_FactAround:
                fact->around = facts_until(reader, kid, &from, "but", NULL);
                break;

            case SCPN_FactInherits:
                read_fact_inherits(reader, kid, fact);
                break;

            case SCPN_FactBut:
                fact->but = facts_until(reader, kid, &from, "but", NULL);
                break;

            case SCPN_FactLast:
                read_fact_last(reader, kid, fact);
                break;

            case SCPN_FactHas:
                read_fact_has(reader, kid, fact);
                break;

            default:
                fail(reader, kid, "internal: fact: node kind %d has no reader",
                     node_of(reader, kid)->kind);
        }
    }
}


/* fact NAME ('w' | FIELD | is KINDS | before 'w'… | words 'w'… | in FIELD 'w'… |
   has FACT… [but FACT…] [in FIELD] | conforms "P"… | lacks "P"… | of 'w'… | …)…: a fact a
   node has when it is so; a new fact, named once */
void read_fact(Reader *reader, uint32_t id) {
    MsfSemaFact fact = { 0 };

    fact.attributed_kind = -1;
    fact.conforms_unless = -1;
    fact.concurrent_given = -1;
    fact.lacks_unless = -1;

    for (uint32_t at = 1; at < nkids(reader, id); at++) { /* `conforms "P" structural` */
        uint32_t kid = kid_of(reader, id, at);

        fact.conforms_structural |= is_unquoted_leaf(reader, kid) &&
                                    leaf_is(reader, kid, "structural");
    }

    /* `conforms "P" unless F`; `concurrent by F`, `unless F` */
    read_fact_unless(reader, id, &fact);
    uint8_t *part = xcalloc(nkids(reader, id), sizeof *part); /* one per kid */

    read_fact_parts(reader, id, &fact, part);
    read_fact_spellings(reader, id, &fact, part);
    free(part);
    read_fact_fields(reader, id, &fact);
    read_fact_nodes(reader, id, &fact);

    if (fact_of(reader, kid_of(reader, id, 0), true) != (int)reader->facts.n) {
        fail(reader, id, "a fact twice");
    }

    const char *name = reader->fact_names.v[reader->facts.n];

    fact.name = add_text(reader, name);
    fact.nname = (uint32_t)strlen(name);
    VPUSH(reader->facts, fact);
}


/* ============================================================
 * CONTEXTS, RELATIONS AND CHECKS
 * ============================================================ */

/* A word of a context's `when` that is no string and not after `of`: `kept`, `kept_unknown`,
   a fact, else a node kind. */
static void read_context_when_word(Reader *reader, uint32_t word, MsfSemaContext *context) {
    if (leaf_is(reader, word, "kept")) {
        context->kept = true;
    } else if (leaf_is(reader, word, "kept_unknown")) {
        context->kept_unknown = true;
    } else if (is_fact(reader, word)) {
        add_fact_named(reader, &context->when_facts, word);
    } else {
        list_add(reader, &context->when_kinds, MSF_SEMA_KIND, (uint16_t)node_kind(reader, word));
    }
}


/* when ('w' | KIND | FACT | of ('w' | generic) | kept | kept_unknown)…: when a context's flag
   holds. The spellings, those after `of`, then the kinds and facts, each a run of its own. */
static void read_context_when(Reader *reader, uint32_t when, MsfSemaContext *context) {
    uint32_t kid_count = nkids(reader, when);

    context->when = true;
    context->spellings = spellings_start(reader);

    for (uint32_t at = 0; at < kid_count; at++) {
        uint32_t word = kid_of(reader, when, at);

        if (is_string(reader, word) &&
            !(at && leaf_is(reader, kid_of(reader, when, at - 1), "of"))) {
            spelling_add(reader, &context->spellings, word);
        }
    }

    context->of = spellings_start(reader);

    for (uint32_t at = 0; at + 1 < kid_count; at++) {
        if (leaf_is(reader, kid_of(reader, when, at), "of") &&
            is_string(reader, kid_of(reader, when, at + 1))) {
            spelling_add(reader, &context->of, kid_of(reader, when, at + 1));
        }
    }

    context->when_kinds = list_start(reader);

    for (uint32_t at = 0; at < kid_count; at++) {
        uint32_t word = kid_of(reader, when, at);

        if (is_string(reader, word) || leaf_is(reader, word, "of")) {
            continue;
        }

        if (at && leaf_is(reader, kid_of(reader, when, at - 1), "of")) {
            if (!leaf_is(reader, word, "generic")) {
                fail(reader, word, "of: a kind word ('class') or generic");
            }

            context->of_generic = true;
        } else {
            read_context_when_word(reader, word, context);
        }
    }
}


/* context FLAG [in KINDS] [FIELD|preceded] [after FLAG] [except KINDS]
   [version FACT [from FIELD] [via FACT]] [when …] */
void read_context(Reader *reader, uint32_t id) {
    MsfSemaContext context = { .flag = (uint8_t)flag_of(reader, kid_of(reader, id, 0), true),
                               .after = -1, .version_via = -1 };

    for (uint32_t at = 1; at < nkids(reader, id); at++) {
        uint32_t kid = kid_of(reader, id, at);

        if (!is_leaf(reader, kid)) {
            read_context_when(reader, kid, &context);
        } else if (leaf_is(reader, kid, "in")) {
            kinds_list(reader, kid_of(reader, id, ++at), &context.kinds);
        } else if (leaf_is(reader, kid, "after")) {
            context.after = (int8_t)flag_of(reader, kid_of(reader, id, ++at), false);
        } else if (leaf_is(reader, kid, "except")) {
            kinds_list(reader, kid_of(reader, id, ++at), &context.except);
        } else if (leaf_is(reader, kid, "preceded")) {
            context.preceded = true;
        } else if (leaf_is(reader, kid, "version")) {
            context.version_fact = (uint16_t)(fact_of(reader, kid_of(reader, id, ++at), false) + 1);
        } else if (leaf_is(reader, kid, "from")) {
            context.version_field = field(reader, kid_of(reader, id, ++at));
        } else if (leaf_is(reader, kid, "via")) {
            context.version_via = (int16_t)fact_of(reader, kid_of(reader, id, ++at), false);
        } else {
            context.field = field(reader, kid);
        }
    }

    VPUSH(reader->contexts, context);
}


/* reset (KINDS | once FLAG…) [for FLAG…]: the flags (all with no `for`) pass in from around
   no node of those kinds; `once`: once one of them is set, none of them is farther out */
void read_reset(Reader *reader, uint32_t id) {
    MsfSemaReset reset = { 0 };
    uint32_t at = 1;

    if (leaf_is(reader, kid_of(reader, id, 0), "once") && is_leaf(reader, kid_of(reader, id, 0))) {
        for (; at < nkids(reader, id) && !leaf_is(reader, kid_of(reader, id, at), "for"); at++) {
            reset.once = msf_sema_flags_or(reset.once, flag_bit_named(reader, kid_of(reader, id, at)));
        }
    } else {
        kinds_list(reader, kid_of(reader, id, 0), &reset.kinds);
    }

    for (at++; at < nkids(reader, id); at++) {
        reset.flags = msf_sema_flags_or(reset.flags, flag_bit_named(reader, kid_of(reader, id, at)));
    }

    if (!msf_sema_flags_any(reset.flags)) {
        reset.flags = msf_sema_flags_any(reset.once) ? reset.once : msf_sema_flags_all_bits();
    }

    VPUSH(reader->resets, reset);
}


/* relation NAME FACT… [but FACT…] through FACT… [but FACT…] in FIELD by FIELD: from a type
   declaration with the facts to the types its members with the `through` facts name (for
   `check cycles`) */
void read_relation(Reader *reader, uint32_t id) {
    MsfSemaRelation relation = { 0 };
    uint32_t name_id = kid_of(reader, id, 0);
    char *name = text_of(reader, name_id);
    uint32_t at = 1;

    for (uint32_t index = 0; index < reader->relation_names.n; index++) {
        if (strcmp(reader->relation_names.v[index], name) == 0) {
            fail(reader, name_id, "relation '%s' is written twice", name);
        }
    }

    if (reader->relations.n > UINT8_MAX) {
        fail(reader, name_id, "more than %u relations", (unsigned)UINT8_MAX + 1);
    }

    relation.facts = facts_until(reader, id, &at, "but", "through");

    if (leaf_is(reader, kid_of(reader, id, at), "but")) {
        at++;
        relation.but = facts_until(reader, id, &at, "through", NULL);
    }

    at++;
    relation.through = facts_until(reader, id, &at, "but", "in");

    if (leaf_is(reader, kid_of(reader, id, at), "but")) {
        at++;
        relation.through_but = facts_until(reader, id, &at, "in", NULL);
    }

    relation.in = field(reader, kid_of(reader, id, at + 1));
    relation.by = field(reader, kid_of(reader, id, at + 3));
    VPUSH(reader->relations, relation);
    VPUSH(reader->relation_names, name);
}


/* The MSF_SEMA_CHECK_* a check's first word names; 0 when none. */
static uint8_t check_subject(const Reader *reader, uint32_t word) {
    static const char *const subjects[] = { "calls", "refs",   "decls",  "uses",
                                            "nodes", "levels", "writes", "cycles" };
    uint8_t subject = 0;

    for (uint8_t index = 0; index < sizeof subjects / sizeof *subjects; index++) {
        if (leaf_is(reader, word, subjects[index])) {
            subject = index;
        }
    }

    return subject;
}


/* A word of a `check levels` head: the node kind first, then its fields; `each` after a
   field. */
static void read_check_level_word(Reader *reader, uint32_t word, MsfSemaCheck *check) {
    if (check->level_kind < 0) {
        check->level_kind = (int16_t)node_kind(reader, word);
    } else if (check->nlevel_fields && leaf_is(reader, word, "each")) {
        check->level_each |= (uint8_t)(1u << (check->nlevel_fields - 1)); /* `params each` */
    } else {
        if (check->nlevel_fields == MSF_SEMA_MAX_LEVEL_FIELDS) {
            fail(reader, word, "check levels: more than %d fields", MSF_SEMA_MAX_LEVEL_FIELDS);
        }

        check->level_fields[check->nlevel_fields++] = field(reader, word);
    }
}


/* The relation a `check cycles` head names (a `relation` line before it). */
static uint8_t check_relation(const Reader *reader, uint32_t word) {
    size_t index = 0;

    while (index < reader->relation_names.n &&
           !leaf_is(reader, word, reader->relation_names.v[index])) {
        index++;
    }

    if (index == reader->relation_names.n) {
        fail(reader, word, "no relation of the name");
    }

    return (uint8_t)index;
}


/* The words of a check's head after its subject: FACT… [but FACT…] [of "w"…] [named "s"…]
   [kinds "w"…]; a `levels` check's kind and fields, a `cycles` check's relation. The position
   of the first clause. */
static uint32_t read_check_head(Reader *reader, uint32_t id, MsfSemaCheck *check) {
    bool after_but = false;
    /* `of`'s, then `named`'s, then `kinds`': each a list of its own */
    MsfSemaList *words = &check->owner_of;
    uint32_t at;

    check->owner_of = spellings_start(reader);

    for (at = 1; at < nkids(reader, id) && is_leaf(reader, kid_of(reader, id, at)); at++) {
        uint32_t word = kid_of(reader, id, at);

        if (is_string(reader, word)) {
            spelling_add(reader, words, word);
        } else if (leaf_is(reader, word, "of")) {
            continue;
        } else if (leaf_is(reader, word, "named")) {
            words = &check->named;
            check->named = spellings_start(reader);
        } else if (leaf_is(reader, word, "kinds")) {
            words = &check->kinds;
            check->kinds = spellings_start(reader);
        } else if (check->subject == MSF_SEMA_CHECK_LEVELS) {
            read_check_level_word(reader, word, check);
        } else if (check->subject == MSF_SEMA_CHECK_CYCLES) {
            check->relation = check_relation(reader, word);
        } else if (leaf_is(reader, word, "but")) {
            after_but = true;
        } else if (after_but) {
            add_fact_named(reader, &check->but, word);
        } else {
            add_fact_named(reader, &check->facts, word);
        }
    }

    return at;
}


/* A word of a clause's condition with a name after it, at kid *at: `inside FLAG`,
   `outside FLAG`, `first FLAG` (refs), `field FIELD` (levels). Whether it was one; *at is
   left at its name. */
static bool read_clause_named_word(Reader *reader, uint32_t clause_node, uint32_t *at,
                                   uint8_t subject, MsfSemaClause *clause) {
    uint32_t word = kid_of(reader, clause_node, *at);

    if (leaf_is(reader, word, "inside")) {
        clause->inside = msf_sema_flags_or(clause->inside,
                                           flag_bit_named(reader, kid_of(reader, clause_node, ++*at)));
    } else if (leaf_is(reader, word, "outside")) {
        clause->outside = msf_sema_flags_or(clause->outside,
                                            flag_bit_named(reader, kid_of(reader, clause_node, ++*at)));
    } else if (subject == MSF_SEMA_CHECK_REFS && leaf_is(reader, word, "first")) {
        clause->first = msf_sema_flags_or(clause->first,
                                          flag_bit_named(reader, kid_of(reader, clause_node, ++*at)));
    } else if (subject == MSF_SEMA_CHECK_LEVELS && leaf_is(reader, word, "field")) {
        clause->field = field(reader, kid_of(reader, clause_node, ++*at));
    } else {
        return false;
    }

    return true;
}


/* A word of a clause's condition that only checks of one subject have: `changed`,
   `unchanged` (refs); `through`, `subscripted` (writes); `on`, `whole`, `reaching` (cycles);
   `alike`, `sub`, `super` (calls); `written`, `inferred` (levels). Whether it was one. */
static bool read_clause_subject_mark(const Reader *reader, uint32_t word, uint8_t subject,
                                     MsfSemaClause *clause) {
    switch (subject) {

        case MSF_SEMA_CHECK_REFS:
            if (leaf_is(reader, word, "changed")) {
                clause->changed = true;
            } else if (leaf_is(reader, word, "unchanged")) {
                clause->unchanged = true;
            } else {
                return false;
            }
            return true;

        case MSF_SEMA_CHECK_WRITES:
            if (leaf_is(reader, word, "through")) {
                clause->through = true;
            } else if (leaf_is(reader, word, "subscripted")) {
                clause->subscripted = true;
            } else {
                return false;
            }
            return true;

        case MSF_SEMA_CHECK_CYCLES:
            if (leaf_is(reader, word, "on")) {
                clause->on = true;
            } else if (leaf_is(reader, word, "whole")) {
                clause->whole = true;
            } else if (leaf_is(reader, word, "reaching")) {
                clause->reaching = true;
            } else {
                return false;
            }
            return true;

        case MSF_SEMA_CHECK_CALLS:
            if (leaf_is(reader, word, "alike")) {
                clause->relates |= MSF_SEMA_RELATES_ALIKE;
            } else if (leaf_is(reader, word, "sub")) {
                clause->relates |= MSF_SEMA_RELATES_SUB;
            } else if (leaf_is(reader, word, "super")) {
                clause->relates |= MSF_SEMA_RELATES_SUPER;
            } else if (leaf_is(reader, word, "unit")) {
                clause->unit = true;
            } else if (leaf_is(reader, word, "nonunit")) {
                clause->nonunit = true;
            } else if (leaf_is(reader, word, "unconsumed")) {
                clause->unconsumed = true;
            } else {
                return false;
            }
            return true;

        case MSF_SEMA_CHECK_LEVELS:
            if (leaf_is(reader, word, "written")) {
                clause->written = true;
            } else if (leaf_is(reader, word, "inferred")) {
                clause->inferred = true;
            } else {
                return false;
            }
            return true;

        default:
            return false;
    }
}


/* A word of a clause's condition that marks the clause: `final`, `unused`, `unread`,
   `unwritten`, `elsewhere`, `member`, `other` (but in levels), `together`, `script`, `strict`,
   `enclosing`, `implicit`, `alone`, and the words of its check's subject. Whether it was
   one. */
static bool read_clause_mark(const Reader *reader, uint32_t word, uint8_t subject,
                             MsfSemaClause *clause) {
    if (leaf_is(reader, word, "final")) {
        clause->final = true;
    } else if (leaf_is(reader, word, "unused")) {
        clause->use |= MSF_SEMA_USE_UNUSED;
    } else if (leaf_is(reader, word, "unread")) {
        clause->use |= MSF_SEMA_USE_UNREAD;
    } else if (leaf_is(reader, word, "unwritten")) {
        clause->use |= MSF_SEMA_USE_UNWRITTEN;
    } else if (leaf_is(reader, word, "elsewhere")) {
        clause->elsewhere = true;
    } else if (leaf_is(reader, word, "member")) {
        clause->member = true;
    } else if (leaf_is(reader, word, "top")) {
        clause->top = true;
    } else if (leaf_is(reader, word, "other") && subject != MSF_SEMA_CHECK_LEVELS) {
        clause->other_base = true;
    } else if (leaf_is(reader, word, "together")) {
        clause->together = true;
    } else if (leaf_is(reader, word, "script")) {
        clause->script = true;
    } else if (leaf_is(reader, word, "strict")) {
        clause->strict = true;
    } else if (leaf_is(reader, word, "enforced")) {
        clause->enforced = true;
    } else if (leaf_is(reader, word, "enclosing")) {
        clause->enclosing = true;
    } else if (leaf_is(reader, word, "implicit")) {
        clause->implicit = true;
    } else if (leaf_is(reader, word, "alone")) {
        clause->alone = true;
    } else if (leaf_is(reader, word, "closed")) {
        clause->closed = true;
    } else {
        return read_clause_subject_mark(reader, word, subject, clause);
    }

    return true;
}


/* The words of a clause before `->`: what marks it, flags the place has, facts the subject
   has; after `but`, facts it has not. The position of `->`. */
static uint32_t read_clause_condition(Reader *reader, uint32_t clause_node, uint8_t subject,
                                      MsfSemaClause *clause) {
    bool after_but = false;
    uint32_t at = 0;

    for (; !leaf_is(reader, kid_of(reader, clause_node, at), "->"); at++) {
        uint32_t word = kid_of(reader, clause_node, at);

        if (leaf_is(reader, word, "but")) {
            after_but = true;
            continue;
        }

        if (after_but) {
            add_fact_named(reader, &clause->but, word);
            continue;
        }

        if (read_clause_named_word(reader, clause_node, &at, subject, clause) ||
            read_clause_mark(reader, word, subject, clause)) {
            continue;
        }

        if (is_fact(reader, word)) {
            add_fact_named(reader, &clause->facts, word);
        } else {
            clause->flags = msf_sema_flags_or(clause->flags, flag_bit_named(reader, word));
        }
    }

    return at;
}


/* at (word 'w' | end FIELD | target | FLAG), from `at` (kid `at`) on: where a clause's diag
   is. The position of its last word. */
static uint32_t read_clause_at(Reader *reader, uint32_t clause_node, uint32_t at,
                               MsfSemaClause *clause) {
    uint32_t kid_count = nkids(reader, clause_node);

    if (at + 2 < kid_count && leaf_is(reader, kid_of(reader, clause_node, at + 1), "word")) {
        clause->at_word = spellings_start(reader);
        spelling_add(reader, &clause->at_word, kid_of(reader, clause_node, at + 2));
        return at + 2;
    }

    if (at + 2 < kid_count && leaf_is(reader, kid_of(reader, clause_node, at + 1), "end")) {
        clause->at_end = field(reader, kid_of(reader, clause_node, at + 2));
        return at + 2;
    }

    if (at + 1 < kid_count && leaf_is(reader, kid_of(reader, clause_node, at + 1), "target")) {
        clause->at_target = true;
        return at + 1;
    }

    clause->at = (int8_t)flag_of(reader, kid_of(reader, clause_node, at + 1), false);
    return at + 1;
}


/* other (owner | level | needed | uses | said | version | target | type | text FIELD | FLAG),
   or `other` alone (before `kind`), from `other` (kid `at`) on: what fills a clause's
   {other}. The position of its last word. */
static uint32_t read_clause_other(Reader *reader, uint32_t clause_node, uint32_t at,
                                  MsfSemaClause *clause) {
    static const struct {
        const char *word;
        int8_t other;
    } others[] = {
        { "owner", MSF_SEMA_OTHER_OWNER },
        { "level", MSF_SEMA_OTHER_LEVEL },
        { "needed", MSF_SEMA_OTHER_NEEDED },
        { "uses", MSF_SEMA_OTHER_USES },
        { "said", MSF_SEMA_OTHER_SAID },       /* what the target's declaration says (`said`) */
        { "version", MSF_SEMA_OTHER_VERSION }, /* the version gating the target's declaration */
        { "target", MSF_SEMA_OTHER_TARGET },   /* what the file is compiled for */
        { "type", MSF_SEMA_OTHER_TYPE },       /* the declaration's type (`conforms`) */
    };
    uint32_t kid_count = nkids(reader, clause_node);

    if (at + 1 < kid_count) {
        uint32_t next = kid_of(reader, clause_node, at + 1);

        for (size_t index = 0; index < sizeof others / sizeof *others; index++) {
            if (leaf_is(reader, next, others[index].word)) {
                clause->other = others[index].other;
                return at + 1;
            }
        }
    }

    if (at + 2 < kid_count && leaf_is(reader, kid_of(reader, clause_node, at + 1), "text")) {
        clause->other_text = field(reader, kid_of(reader, clause_node, at + 2));
        return at + 2;
    }

    if (at + 1 < kid_count && !leaf_is(reader, kid_of(reader, clause_node, at + 1), "kind")) {
        clause->other = (int8_t)flag_of(reader, kid_of(reader, clause_node, at + 1), false);
        return at + 1;
    }

    clause->other = MSF_SEMA_OTHER_KIND; /* the declaration's own (other_kind) */
    return at;
}


/* third (path FLAG | said | level), from `third` (kid `at`) on: what fills a clause's {third}.
   The position of its last word (`third` alone: nothing). */
static uint32_t read_clause_third(Reader *reader, uint32_t clause_node, uint32_t at,
                                  MsfSemaClause *clause) {
    uint32_t kid_count = nkids(reader, clause_node);

    if (at + 2 < kid_count && leaf_is(reader, kid_of(reader, clause_node, at + 1), "path")) {
        clause->third_path = (int8_t)flag_of(reader, kid_of(reader, clause_node, at + 2), false);
        return at + 2;
    }

    if (at + 1 < kid_count && leaf_is(reader, kid_of(reader, clause_node, at + 1), "said")) {
        clause->third_said = true;
        return at + 1;
    }

    if (at + 1 < kid_count && leaf_is(reader, kid_of(reader, clause_node, at + 1), "level")) {
        clause->third_level = true;
        return at + 1;
    }

    return at;
}


/* name (needed | used), from `name` (kid `at`) on: what fills a clause's {name} in a `levels`
   check. The position of its last word (`name` alone: nothing). */
static uint32_t read_clause_name(Reader *reader, uint32_t clause_node, uint32_t at,
                                 MsfSemaClause *clause) {
    uint32_t kid_count = nkids(reader, clause_node);

    if (at + 1 < kid_count && leaf_is(reader, kid_of(reader, clause_node, at + 1), "needed")) {
        clause->name_needed = true;
        return at + 1;
    }

    if (at + 1 < kid_count && leaf_is(reader, kid_of(reader, clause_node, at + 1), "used")) {
        clause->name_used = true;
        return at + 1;
    }

    return at;
}


/* The words of a clause after its diag, from kid `at` on: where the diag is (`at …`) and what
   fills its message (`other …`, `kind`, `third …`, `name …`, `labels`, `types`). */
static void read_clause_report(Reader *reader, uint32_t clause_node, uint32_t at,
                               MsfSemaClause *clause) {
    for (; at < nkids(reader, clause_node); at++) {
        uint32_t word = kid_of(reader, clause_node, at);

        if (leaf_is(reader, word, "at")) {
            at = read_clause_at(reader, clause_node, at, clause);
        } else if (leaf_is(reader, word, "other")) {
            at = read_clause_other(reader, clause_node, at, clause);
        } else if (leaf_is(reader, word, "third")) {
            at = read_clause_third(reader, clause_node, at, clause);
        } else if (leaf_is(reader, word, "kind")) {
            clause->other_kind = true;
        } else if (leaf_is(reader, word, "name")) {
            at = read_clause_name(reader, clause_node, at, clause);
        } else if (leaf_is(reader, word, "labels")) {
            clause->labels = true;
        } else if (leaf_is(reader, word, "types")) {
            clause->types = true;
        }
    }
}


/* One clause of a check: CONDITION… [but FACT…] -> (DIAG | none) REPORT…; `head` the check's
   line, for where the clause is (MSF_WHY). */
static void read_check_clause(Reader *reader, uint32_t clause_node, const MsfSemaCheck *check,
                              const char *head) {
    MsfSemaClause clause = { .diag = -1, .at = -1, .other = -1, .third_path = -1 };

    where_of(reader, clause_node, head, &clause.where, &clause.nwhere);

    uint32_t arrow = read_clause_condition(reader, clause_node, check->subject, &clause);

    if (!leaf_is(reader, kid_of(reader, clause_node, arrow + 1), "none")) {
        clause.diag = (int16_t)diag_named(reader, kid_of(reader, clause_node, arrow + 1));
    }

    read_clause_report(reader, clause_node, arrow + 2, &clause);

    if ((clause.relates || clause.types) && !check->kinds.n) {
        fail(reader, clause_node,
             "a type relation (`alike`, `sub`, `super`, `types`) needs the check's `kinds`");
    }

    VPUSH(reader->clauses, clause);
}


/* check (calls | refs | decls | uses | nodes | levels | writes | cycles) HEAD…, then clauses:
   CONDITION… -> (DIAG | none) REPORT…: at each subject the head names, the first clause whose
   condition holds says the diag */
void read_check(Reader *reader, uint32_t id) {
    if (reader->checks.n == MSF_SEMA_MAX_CHECKS) {
        fail(reader, id, "more than %d checks", MSF_SEMA_MAX_CHECKS);
    }

    MsfSemaCheck check = { .clauses = (uint32_t)reader->clauses.n };

    check.level_kind = -1;
    check.subject = check_subject(reader, kid_of(reader, id, 0));

    uint32_t at = read_check_head(reader, id, &check);
    char *head = line_of(reader, id);

    for (; at < nkids(reader, id); at++, check.nclauses++) {
        read_check_clause(reader, kid_of(reader, id, at), &check, head);
    }

    free(head);
    VPUSH(reader->checks, check);
}


/* ============================================================
 * SWITCHES
 * ============================================================ */

/* exhaustive NODE CASE LABEL 'default' ELEMENT_FACT diag D [unknown 'w' diag E] [values 's'…]
   [optional 'nil' "Type" 'none' 'some'] [tuple KIND] [guard KIND]: a switch with no `default`
   whose labels' patterns do not cover all values is D */
void read_exhaustive(Reader *reader, uint32_t id) {
    MsfSemaExhaustive exhaustive = { .node = (int16_t)node_kind(reader, kid_of(reader, id, 0)),
                                     .case_ = (int16_t)node_kind(reader, kid_of(reader, id, 1)),
                                     .label = (int16_t)node_kind(reader, kid_of(reader, id, 2)) };

    exhaustive.defaults = spellings_start(reader);
    spelling_add(reader, &exhaustive.defaults, kid_of(reader, id, 3));
    exhaustive.element = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, 4), false);
    exhaustive.diag = (int16_t)diag_named(reader, kid_of(reader, id, 6));
    exhaustive.unknown_diag = exhaustive.redundant_diag = exhaustive.tuple = exhaustive.guard = -1;

    for (uint32_t at = 7; at < nkids(reader, id); at++) {
        uint32_t word = kid_of(reader, id, at);

        if (leaf_is(reader, word, "unknown")) { /* unknown 'w' diag e */
            exhaustive.unknown = spellings_start(reader);
            spelling_add(reader, &exhaustive.unknown, kid_of(reader, id, at + 1));
            exhaustive.unknown_diag = (int16_t)diag_named(reader, kid_of(reader, id, at + 3));
            at += 3;
        } else if (leaf_is(reader, word, "redundant")) { /* redundant diag r */
            exhaustive.redundant_diag = (int16_t)diag_named(reader, kid_of(reader, id, at + 2));
            at += 2;
        } else if (leaf_is(reader, word, "values")) {
            exhaustive.values = spellings_start(reader);

            while (at + 1 < nkids(reader, id) && is_string(reader, kid_of(reader, id, at + 1))) {
                spelling_add(reader, &exhaustive.values, kid_of(reader, id, ++at));
            }
        } else if (leaf_is(reader, word, "optional")) {
            exhaustive.optional = spellings_start(reader);

            for (uint32_t spelling = 1; spelling <= 4; spelling++) {
                spelling_add(reader, &exhaustive.optional, kid_of(reader, id, at + spelling));
            }

            at += 4;
        } else if (leaf_is(reader, word, "tuple")) {
            exhaustive.tuple = (int16_t)node_kind(reader, kid_of(reader, id, ++at));
        } else if (leaf_is(reader, word, "guard")) {
            exhaustive.guard = (int16_t)node_kind(reader, kid_of(reader, id, ++at));
        }
    }

    reader->exhaustive = exhaustive;
}
