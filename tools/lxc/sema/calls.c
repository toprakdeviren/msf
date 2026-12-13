/*
 * sema/calls.c
 *
 * The rules of calls: the engine's decisions (when), signatures and calls, the candidates' ranking,
 * conversions, operators.
 *
 *   THE ENGINE'S DECISIONS: when  when
 *   CALLS                         signature, call, trailing
 *   CANDIDATES                    rank, witness, witnessed, constrains, needs
 *   CONVERSIONS                   converts
 *   OPERATORS                     operators, apply, fixity
 */

#include "internal.h"


/* ============================================================
 * THE ENGINE'S DECISIONS: when
 * ============================================================ */

/* The `when` topics: their words (a bit each, in order; `have`/`want` and the next word are one),
   their results (in order), or a diag; whether `at PLACE` follows. */
static const struct {
    const char *topic;
    const char *words[32];
    const char *results[12];
    bool diag;
    bool at;
} when_topics[] = {
    [MSF_SEMA_WHEN_CONVERT] = {
        "convert",
        { "alike", "same", "pair", "bound", "have optional", "want optional", "have parameter",
          "want parameter", "have nominal", "want nominal", "have function", "want function",
          "want top", "want concrete", "labels", "want sealed", "have bottom", "have tuple",
          "want tuple", "spread", "have none", "covariant", "open", "want erasing", "reordered" },
        { "yes", "no", "unknown", "unwrap", "reaches", "parts", "elements", "adopts", "erases", "reorder" },
        false,
        false,
    },
    [MSF_SEMA_WHEN_MISMATCH] = {
        "mismatch",
        { "differ", "left", "dropped", "one", "missing", "extra", "labeled", "alone", "order",
          "nothing", "many", "several", "outermost" },
        { NULL },
        true,
        true,
    },
};


/* The topic the leaf names (MSF_SEMA_WHEN_*). */
static size_t when_topic(const Reader *reader, uint32_t id) {
    char *name = text_of(reader, id);
    size_t topic = 0;
    size_t ntopics = sizeof when_topics / sizeof *when_topics;

    while (topic < ntopics && strcmp(when_topics[topic].topic, name) != 0) {
        topic++;
    }

    if (topic == ntopics) {
        fail(reader, id, "when: convert or mismatch");
    }

    free(name);
    return topic;
}


/* The number (the bit) of the word at the line's kid *index among the topic's words.
   `have`/`want` and the word after it are one word: *index moves to the second. */
static uint32_t when_word(const Reader *reader, uint32_t id, uint32_t *index, size_t topic) {
    char word[64];
    char *first = text_of(reader, kid_of(reader, id, *index));

    /* `want optional`: one word */
    if ((strcmp(first, "have") == 0 || strcmp(first, "want") == 0) &&
        *index + 1 < nkids(reader, id)) {
        (*index)++;

        char *second = text_of(reader, kid_of(reader, id, *index));

        snprintf(word, sizeof word, "%s %s", first, second);
        free(second);
    } else {
        snprintf(word, sizeof word, "%s", first);
    }

    free(first);

    const char *const *words = when_topics[topic].words;
    uint32_t number = 0;

    while (number < 32 && words[number] && strcmp(words[number], word) != 0) {
        number++;
    }

    if (number == 32 || !words[number]) {
        fail(reader, kid_of(reader, id, *index), "when %s: no word '%s'",
             when_topics[topic].topic, word);
    }

    return number;
}


/* The number of the result the leaf names among the topic's results (MSF_SEMA_SAYS_*). */
static int when_result(const Reader *reader, uint32_t result, size_t topic) {
    const char *const *results = when_topics[topic].results;
    int number = 0;

    while (number < 12 && results[number] && !leaf_is(reader, result, results[number])) {
        number++;
    }

    if (number == 12 || !results[number]) {
        fail(reader, result, "when %s: no result of the name", when_topics[topic].topic);
    }

    return number;
}


/* The PLACE of `at PLACE`: where a mismatch's diag is said (MSF_SEMA_AT_*). */
static uint8_t when_place(const Reader *reader, uint32_t place) {
    if (leaf_is(reader, place, "paren")) {
        return MSF_SEMA_AT_PAREN;
    }

    if (leaf_is(reader, place, "close")) {
        return MSF_SEMA_AT_CLOSE;
    }

    if (leaf_is(reader, place, "argument")) {
        return MSF_SEMA_AT_ARGUMENT;
    }

    if (leaf_is(reader, place, "callee")) {
        return MSF_SEMA_AT_CALLEE;
    }

    fail(reader, place, "at: paren, close, argument or callee");
}


/* `when TOPIC WORD… -> RESULT [at PLACE] [cheapest]`: one decision of the engine's; the first
   line of the topic whose words all hold says. */
void read_when(Reader *reader, uint32_t id) {
    MsfSemaWhen when = { 0 };
    uint32_t count = nkids(reader, id);
    size_t topic = when_topic(reader, kid_of(reader, id, 0));
    uint32_t index = 1;

    when.topic = (uint8_t)topic;

    for (; index < count && !leaf_is(reader, kid_of(reader, id, index), "->"); index++) {
        when.words |= 1u << when_word(reader, id, &index, topic);
    }

    /* index: the arrow */
    uint32_t result = kid_of(reader, id, index + 1);

    if (when_topics[topic].diag) {
        when.result = diag_named(reader, result);
    } else {
        when.result = when_result(reader, result, topic);
    }

    if (when_topics[topic].at) {
        if (index + 3 >= count || !leaf_is(reader, kid_of(reader, id, index + 2), "at")) {
            fail(reader, result, "when %s … -> d at PLACE", when_topics[topic].topic);
        }

        when.at = when_place(reader, kid_of(reader, id, index + 3));
    }

    /* after the result: `at PLACE [cheapest]` where the topic says, else nothing */
    uint32_t end = index + 2;

    if (when_topics[topic].at) {
        end = index + 4;
        when.cheapest = count > end && leaf_is(reader, kid_of(reader, id, end), "cheapest");
        end += when.cheapest;
    }

    if (topic == MSF_SEMA_WHEN_CONVERT && count >= end + 2 &&
        leaf_is(reader, kid_of(reader, id, end), "warning")) {
        when.warning = (uint32_t)diag_named(reader, kid_of(reader, id, end + 1)) + 1;
        end += 2;
    }
    if (count > end) {
        fail(reader, kid_of(reader, id, end), "when %s: nothing after %s", when_topics[topic].topic,
             when_topics[topic].at ? "`at PLACE [cheapest]`" : "the result");
    }

    where_of(reader, id, NULL, &when.where, &when.nwhere);
    VPUSH(reader->whens, when);
}


/* ============================================================
 * CALLS
 * ============================================================ */

/* The MSF_SEMA_SIG_* a signature's word names (`default`, `variadic`, …);
   MSF_SEMA_NSIG_FACTS: none. */
static int signature_role(const Reader *reader, uint32_t word) {
    static const char *const roles[MSF_SEMA_NSIG_FACTS] = {
        "default", "variadic", "inout", "closure", "escaping", "unknown", "byname", "collected"
    };
    int role = 0;

    while (role < MSF_SEMA_NSIG_FACTS && !leaf_is(reader, word, roles[role])) {
        role++;
    }

    return role;
}


/* signature KINDS PARAMS_FIELD PARAM_KIND LABEL_FIELD [any] [twice FIELD] [ROLE FACT]…: what a
   declaration of those kinds takes, the kids of the kind in the field, each labeled by its
   leaf in the label field; a parameter with a role's fact has that role */
void read_signature(Reader *reader, uint32_t id) {
    size_t kind_count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &kind_count);

    MsfSemaSignature signature = { .params = field(reader, kid_of(reader, id, 1)),
                                   .param = (int16_t)node_kind(reader, kid_of(reader, id, 2)),
                                   .label = field(reader, kid_of(reader, id, 3)) };

    for (int role = 0; role < MSF_SEMA_NSIG_FACTS; role++) {
        signature.facts[role] = -1;
    }

    for (uint32_t at = 4; at < nkids(reader, id); at++) {
        signature.any |= leaf_is(reader, kid_of(reader, id, at), "any");
        signature.opaque |= leaf_is(reader, kid_of(reader, id, at), "opaque");
    }

    for (uint32_t at = 4; at + 1 < nkids(reader, id); at += 2) {
        uint32_t word = kid_of(reader, id, at);

        if (leaf_is(reader, word, "twice")) {
            signature.twice = field(reader, kid_of(reader, id, at + 1));
            continue;
        }

        if (leaf_is(reader, word, "any") || leaf_is(reader, word, "opaque")) { /* a word alone */
            at--;
            continue;
        }

        int role = signature_role(reader, word);

        if (role == MSF_SEMA_NSIG_FACTS) {
            fail(reader, id,
                 "signature: default variadic inout closure escaping unknown byname, each a fact");
        }

        signature.facts[role] = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, at + 1), false);
    }

    for (size_t index = 0; index < kind_count; index++) {
        signature.node = (int16_t)kinds[index];
        VPUSH(reader->signatures, signature);
    }

    free(kinds);
}


/* call KINDS ARG_KIND LABEL_FIELD [unlabeled KINDS [within KINDS]] [hidden "_"]: a call's
   arguments, its kids of the kind labeled by their leaf in the field */
void read_call(Reader *reader, uint32_t id) {
    size_t kind_count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &kind_count);

    MsfSemaCall call = { .arg = (int16_t)node_kind(reader, kid_of(reader, id, 1)),
                         .label = field(reader, kid_of(reader, id, 2)) };

    if (nkids(reader, id) > 4 && leaf_is(reader, kid_of(reader, id, 3), "unlabeled")) {
        kinds_list(reader, kid_of(reader, id, 4), &call.unlabeled);
    }

    if (nkids(reader, id) > 6 && leaf_is(reader, kid_of(reader, id, 5), "within")) {
        kinds_list(reader, kid_of(reader, id, 6), &call.within);
    }

    call.hidden = spellings_start(reader);

    for (uint32_t at = 3; at + 1 < nkids(reader, id); at++) {
        if (leaf_is(reader, kid_of(reader, id, at), "hidden")) { /* hidden "_" */
            spelling_add(reader, &call.hidden, kid_of(reader, id, at + 1));
        }
    }

    for (size_t index = 0; index < kind_count; index++) {
        call.node = (int16_t)kinds[index];
        VPUSH(reader->calls, call);
    }

    free(kinds);
}


/* trailing KINDS LABELED_KIND LABEL_FIELD [forward]: trailing closures, the node's kids, the
   labeled ones of the kind, their labels in the field */
void read_trailing(Reader *reader, uint32_t id) {
    size_t kind_count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &kind_count);

    MsfSemaTrailing trailing = { .labeled = (int16_t)node_kind(reader, kid_of(reader, id, 1)),
                                 .label = field(reader, kid_of(reader, id, 2)),
                                 .forward = nkids(reader, id) > 3 };

    for (size_t index = 0; index < kind_count; index++) {
        trailing.node = (int16_t)kinds[index];
        VPUSH(reader->trailings, trailing);
    }

    free(kinds);
}


/* ============================================================
 * CANDIDATES
 * ============================================================ */

/* A fact after `rank by`: a candidate declared with it is the worse, counted where `avoided`
   stands among the measures, which must come before it. */
static void add_rank_avoided(Reader *reader, uint32_t word) {
    bool placed = false;

    for (uint8_t index = 0; index < reader->nrank_by; index++) {
        placed |= reader->rank_by[index] == MSF_SEMA_BY_AVOIDED;
    }

    if (!placed) {
        fail(reader, word, "rank: `avoided` first says where facts to avoid count");
    }

    unsigned fact = (unsigned)fact_of(reader, word, false);

    reader->rank_avoided = msf_sema_facts_or(reader->rank_avoided, msf_sema_fact(fact));
}


/* `labels` or `results` of a `rank` line: how candidates are chosen (MSF_SEMA_RANK_*). Any
   other word is no word of the line. */
static void add_rank_way(Reader *reader, uint32_t word) {
    if (leaf_is(reader, word, "labels")) {
        reader->rank |= MSF_SEMA_RANK_LABELS;
    } else if (leaf_is(reader, word, "results")) {
        reader->rank |= MSF_SEMA_RANK_RESULTS;
    } else {
        fail(reader, word, "rank: expected 'by', 'when', 'specialized', 'shadowed', 'labels', or 'results'");
    }
}

static void read_rank_when(Reader *reader, uint32_t id, const char *const *measures) {
    if (nkids(reader, id) < 3) {
        fail(reader, id, "rank when: expected measure and at least one activation condition");
    }
    uint32_t mword = kid_of(reader, id, 1);
    int measure = word_index(reader, mword, measures, MSF_SEMA_NBY);
    if (measure < 0) {
        fail(reader, mword, "rank when: unknown measure");
    }
    bool placed = false;
    for (uint8_t i = 0; i < reader->nrank_by; i++) {
        placed |= reader->rank_by[i] == (uint8_t)measure;
    }
    if (!placed) {
        fail(reader, mword, "rank when: '%s' must be listed in `rank by` first", measures[measure]);
    }
    for (uint32_t k = 2; k < nkids(reader, id); k++) {
        uint32_t w = kid_of(reader, id, k);
        if (leaf_is(reader, w, "forced")) {
            reader->rank_when[measure] |= MSF_SEMA_RANK_WHEN_FORCED;
        } else if (leaf_is(reader, w, "settled")) {
            reader->rank_when[measure] |= MSF_SEMA_RANK_WHEN_SETTLED;
        } else if (leaf_is(reader, w, "independent")) {
            reader->rank_when[measure] |= MSF_SEMA_RANK_WHEN_INDEPENDENT;
        } else if (leaf_is(reader, w, "except_none")) {
            reader->rank_when[measure] |= MSF_SEMA_RANK_WHEN_EXCEPT_NONE;
        } else {
            fail(reader, w, "rank when: expected 'forced', 'settled', 'independent', or 'except_none'");
        }
    }
}

static void read_rank_specialized(Reader *reader, uint32_t id) {
    static const char *const criteria[MSF_SEMA_NSPEC] = {
        "non_default", "owner", "requirements", "conditions", "parameters"
    };
    if (nkids(reader, id) < 2) {
        fail(reader, id, "rank specialized: expected at least one sub-criterion");
    }
    for (uint32_t k = 1; k < nkids(reader, id); k++) {
        uint32_t w = kid_of(reader, id, k);
        int crit = word_index(reader, w, criteria, MSF_SEMA_NSPEC);
        if (crit < 0) {
            fail(reader, w,
                 "rank specialized: expected 'non_default', 'owner', 'requirements', 'conditions', or 'parameters'");
        }
        for (uint8_t j = 0; j < reader->nrank_specialized; j++) {
            if (reader->rank_specialized[j] == (uint8_t)crit) {
                fail(reader, w, "rank specialized: '%s' is said twice", criteria[crit]);
            }
        }
        reader->rank_specialized[reader->nrank_specialized++] = (uint8_t)crit;
    }
}

static void read_rank_shadowed(Reader *reader, uint32_t id) {
    if (nkids(reader, id) < 2) {
        fail(reader, id, "rank shadowed: expected shadowing policy");
    }
    for (uint32_t k = 1; k < nkids(reader, id); k++) {
        uint32_t w = kid_of(reader, id, k);
        if (leaf_is(reader, w, "module")) {
            reader->rank_shadowed |= MSF_SEMA_SHADOW_MODULE;
        } else if (leaf_is(reader, w, "unless_unwitnessed")) {
            reader->rank_shadowed |= MSF_SEMA_SHADOW_UNLESS_UNWITNESSED;
        } else {
            fail(reader, w, "rank shadowed: expected 'module' or 'unless_unwitnessed'");
        }
    }
}


static void read_rank_facts(Reader *reader, uint32_t id, MsfSemaFacts *target, uint8_t measure,
                            const char *keyword) {
    if (nkids(reader, id) < 2) {
        fail(reader, id, "rank %s: expected at least one fact", keyword);
    }
    bool placed = false;
    for (uint8_t i = 0; i < reader->nrank_by; i++) {
        placed |= reader->rank_by[i] == measure;
    }
    if (!placed) {
        fail(reader, id, "rank %s: '%s' must be listed in `rank by` first", keyword, keyword);
    }
    for (uint32_t k = 1; k < nkids(reader, id); k++) {
        add_fact_named(reader, target, kid_of(reader, id, k));
    }
}


/* rank [by MEASURE… FACT…] [labels] [results]
   rank when MEASURE GATE…
   rank specialized CRITERION…
   rank shadowed POLICY…
   rank avoided FACT…
   rank disfavored FACT… */
void read_rank(Reader *reader, uint32_t id) {
    static const char *const measures[MSF_SEMA_NBY] = {
        "unknown", "plain", "exact", "literal", "unapplied", "specialized",
        "omitted", "avoided", "unmet", "shadowed", "effectful", "level", "uninferred",
        "interconverted", "variadic", "direct_init", "unbound", "narrowed",
        "optional_result", "disfavored"
    };
    if (nkids(reader, id) >= 1) {
        uint32_t sub = kid_of(reader, id, 0);
        if (leaf_is(reader, sub, "when")) {
            read_rank_when(reader, id, measures);
            return;
        }
        if (leaf_is(reader, sub, "specialized")) {
            read_rank_specialized(reader, id);
            return;
        }
        if (leaf_is(reader, sub, "shadowed")) {
            read_rank_shadowed(reader, id);
            return;
        }
        if (leaf_is(reader, sub, "avoided")) {
            read_rank_facts(reader, id, &reader->rank_avoided, MSF_SEMA_BY_AVOIDED, "avoided");
            return;
        }
        if (leaf_is(reader, sub, "disfavored")) {
            read_rank_facts(reader, id, &reader->rank_disfavored, MSF_SEMA_BY_DISFAVORED,
                            "disfavored");
            return;
        }
    }

    bool by = false;
    for (uint32_t index = 0; index < nkids(reader, id); index++) {
        uint32_t word = kid_of(reader, id, index);

        if (leaf_is(reader, word, "rank")) {
            continue;
        }

        if (leaf_is(reader, word, "by")) {
            by = true;
            continue;
        }

        if (by && (leaf_is(reader, word, "labels") || leaf_is(reader, word, "results"))) {
            by = false;
        }

        int measure = by ? word_index(reader, word, measures, MSF_SEMA_NBY) : -1;

        if (by && measure < 0 && is_fact(reader, word)) {
            add_rank_avoided(reader, word);
            continue;
        }

        if (measure >= 0) { /* each measure once, over all the lines */
            for (uint8_t other = 0; other < reader->nrank_by; other++) {
                if (reader->rank_by[other] == measure) {
                    fail(reader, word, "rank by: '%s' is said twice", measures[measure]);
                }
            }

            reader->rank_by[reader->nrank_by++] = (uint8_t)measure;
            continue;
        }

        add_rank_way(reader, word);
    }
}


/* witness MEASURE…: where a type's witness of an associated type is found, in order
   (MSF_SEMA_NWITNESS measures at most). */
void read_witness(Reader *reader, uint32_t id) {
    static const char *const measures[MSF_SEMA_NWITNESS] = {
        "parameter", "alias", "nested", "inferred", "raw", "default"
    };

    for (uint32_t index = 0; index < nkids(reader, id); index++) {
        uint32_t word = kid_of(reader, id, index);

        if (leaf_is(reader, word, "witness")) {
            continue;
        }

        int measure = word_index(reader, word, measures, MSF_SEMA_NWITNESS);
        bool again = false;

        for (uint8_t other = 0; measure >= 0 && other < reader->nwitness_by; other++) {
            again |= reader->witness_by[other] == measure;
        }

        if (measure < 0 || again) {
            fail(reader, word,
                 "witness: parameter, alias, nested, inferred, raw or default, each once");
        }

        reader->witness_by[reader->nwitness_by++] = (uint8_t)measure;
    }
}


/* witnessed [but FACT…]: a requirement a choice finds on a concrete type stands for the type's
   witness of it; not one with a fact after `but`. */
void read_witnessed(Reader *reader, uint32_t id) {
    uint32_t index = 1; /* past `but` */

    reader->witnessed = true;

    if (nkids(reader, id)) {
        reader->witnessed_but = facts_until(reader, id, &index, "but", NULL);
    }
}


/* constrains KIND reports D [conflicting D]: an argument of a call of an outermost function of
   the kind that does not conform to its parameter's constraint: D; two sure arguments of
   different plain types for one type parameter: the `conflicting` one. */
void read_constrains(Reader *reader, uint32_t id) {
    uint32_t kind = kid_of(reader, kid_of(reader, id, 0), 0);

    reader->constrains.node = (int16_t)node_kind(reader, kind);
    reader->constrains.diag = (int16_t)diag_named(reader, kid_of(reader, id, 2));

    if (nkids(reader, id) > 4 && leaf_is(reader, kid_of(reader, id, 3), "conflicting")) {
        reader->constrains.conflicting = (int16_t)diag_named(reader, kid_of(reader, id, 4));
    }
}


/* needs KINDS FIELD "P" reports D [when|unless 'w'…]: the expression in the field must
   conform to the protocol, else D; only a node with (`when`) or without a word kid of those
   spellings. One rule per kind, sharing the spellings. */
void read_needs(Reader *reader, uint32_t id) {
    size_t count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &count);

    MsfSemaList protocol = spellings_start(reader);

    spelling_add(reader, &protocol, kid_of(reader, id, 2));

    MsfSemaList words = spellings_start(reader);
    bool when_words = nkids(reader, id) > 5 && leaf_is(reader, kid_of(reader, id, 5), "when");

    for (uint32_t index = 6; index < nkids(reader, id); index++) {
        spelling_add(reader, &words, kid_of(reader, id, index));
    }

    for (size_t index = 0; index < count; index++) {
        uint16_t expression_field = field(reader, kid_of(reader, id, 1));
        int16_t diag = (int16_t)diag_named(reader, kid_of(reader, id, 4));
        MsfSemaNeeds needs = {
            .node = (int16_t)kinds[index],
            .field = expression_field,
            .protocol = protocol,
            .diag = diag,
            .words = words,
            .when_words = when_words,
        };

        VPUSH(reader->needs, needs);
    }

    free(kinds);
}


/* ============================================================
 * CONVERSIONS
 * ============================================================ */

/* A word of a `converts` tail that starts a list of spellings, the strings after it going
   there: `except`, `void`, `elements`, `readonly`, `text`, `dynamic`. A string is none of them,
   but for `except`. False: no such word. */
static bool converts_list_word(const Reader *reader, uint32_t kid, MsfSemaConverts *rule,
                               MsfSemaList **list) {
    MsfSemaList *started = NULL;

    if (leaf_is(reader, kid, "except")) {
        started = &rule->except;
    } else if (leaf_is(reader, kid, "pairs")) {
        started = &rule->pairs;
    } else if (is_string(reader, kid)) {
        return false;
    } else if (leaf_is(reader, kid, "void")) {
        started = &rule->voids;
    } else if (leaf_is(reader, kid, "elements")) {
        started = &rule->elements;
    } else if (leaf_is(reader, kid, "readonly")) {
        started = &rule->readonly;
    } else if (leaf_is(reader, kid, "text")) {
        started = &rule->text;
    } else if (leaf_is(reader, kid, "dynamic")) {
        started = &rule->dynamic;
    } else {
        return false;
    }

    *started = spellings_start(reader);
    *list = started;
    return true;
}


/* A word of a `converts` tail that is a flag of the rule alone: `contested`, `anchored`,
   `parameters`. False: no such word. */
static bool converts_flag_word(const Reader *reader, uint32_t kid, MsfSemaConverts *rule) {
    if (is_string(reader, kid)) {
        return false;
    }

    if (leaf_is(reader, kid, "contested")) {
        rule->contested = true;
    } else if (leaf_is(reader, kid, "anchored")) {
        rule->anchored = true;
    } else if (leaf_is(reader, kid, "parameters")) {
        rule->parameters = true;
    } else {
        return false;
    }

    return true;
}


/* A word of a `converts` tail at *index with a diag after it: `throwing d`, `arguments d`,
   `unfit d`, `unmet d`; *index moved to the diag. False: no such word, or nothing after it. */
static bool converts_diag_word(Reader *reader, uint32_t id, uint32_t *index,
                               MsfSemaConverts *rule) {
    uint32_t kid = kid_of(reader, id, *index);
    int16_t *diag = NULL;

    if (is_string(reader, kid) || *index + 1 >= nkids(reader, id)) {
        return false;
    }

    if (leaf_is(reader, kid, "throwing")) {
        diag = &rule->throwing;
    } else if (leaf_is(reader, kid, "arguments")) {
        diag = &rule->arguments;
    } else if (leaf_is(reader, kid, "unfit")) {
        diag = &rule->unfit;
    } else if (leaf_is(reader, kid, "unmet")) {
        diag = &rule->unmet;
    } else {
        return false;
    }

    *index += 1;
    *diag = (int16_t)diag_named(reader, kid_of(reader, id, *index));
    return true;
}


/* A word of a `converts` tail at *index with a type's name after it, added to the text: `as
   "Bool"`, `keys "AnyHashable"`; and with a diag after the name, `but "BinaryInteger" d`,
   `coerce "Any" d`. *index moved to the last kid it takes. False: no such word, or too few
   kids after it. */
static bool converts_type_word(Reader *reader, uint32_t id, uint32_t *index,
                               MsfSemaConverts *rule) {
    uint32_t kid = kid_of(reader, id, *index);
    uint32_t count = nkids(reader, id);
    uint32_t *text = NULL;
    uint32_t *length = NULL;
    int16_t *diag = NULL;

    if (is_string(reader, kid)) {
        return false;
    }

    if (leaf_is(reader, kid, "as") && *index + 1 < count) {
        text = &rule->as;
        length = &rule->nas;
    } else if (leaf_is(reader, kid, "keys") && *index + 1 < count) {
        text = &rule->keys;
        length = &rule->nkeys;
    } else if (leaf_is(reader, kid, "but") && *index + 2 < count) {
        text = &rule->but;
        length = &rule->nbut;
        diag = &rule->but_diag;
    } else if (leaf_is(reader, kid, "coerce") && *index + 2 < count) {
        text = &rule->coerce;
        length = &rule->ncoerce;
        diag = &rule->coerce_diag;
    } else {
        return false;
    }

    *index += 1;
    *text = add_text_of(reader, kid_of(reader, id, *index), length);

    if (diag) {
        *index += 1;
        *diag = (int16_t)diag_named(reader, kid_of(reader, id, *index));
    }

    return true;
}


/* A word of a `converts` tail at *index with a node kind or a fact after it: `pointer InOut`
   (the kind of an argument passed as a pointer; the pointer types follow, a list), `unless F`
   (a candidate with the fact says nothing), `of KeyPath d` (a value of the kind: d instead).
   *index moved to the last kid it takes. False: no such word, or too few kids after it. */
static bool converts_named_word(Reader *reader, uint32_t id, uint32_t *index,
                                MsfSemaConverts *rule, MsfSemaList **list) {
    uint32_t kid = kid_of(reader, id, *index);
    uint32_t count = nkids(reader, id);

    if (is_string(reader, kid)) {
        return false;
    }

    if (leaf_is(reader, kid, "pointer") && *index + 1 < count) {
        *index += 1;
        rule->pointer = (int16_t)node_kind(reader, kid_of(reader, id, *index));
        rule->pointers = spellings_start(reader);
        *list = &rule->pointers;
        return true;
    }

    if (leaf_is(reader, kid, "unless") && *index + 1 < count) {
        *index += 1;
        rule->unless = (int16_t)fact_of(reader, kid_of(reader, id, *index), false);
        return true;
    }

    if (leaf_is(reader, kid, "of") && *index + 2 < count) {
        rule->of_node = (int16_t)node_kind(reader, kid_of(reader, id, *index + 1));
        rule->of_diag = (int16_t)diag_named(reader, kid_of(reader, id, *index + 2));
        *index += 2;
        return true;
    }

    return false;
}


/* The tail of a `converts` line from kid `first` on: each word sets what it says in the rule,
   taking the kids after it it needs; any other kid is a spelling of the list being made (the
   `values`, until a word starts another). */
static void read_converts_tail(Reader *reader, uint32_t id, uint32_t first,
                               MsfSemaConverts *rule) {
    MsfSemaList *list = &rule->values;

    for (uint32_t index = first; index < nkids(reader, id); index++) {
        uint32_t kid = kid_of(reader, id, index);

        if (converts_list_word(reader, kid, rule, &list)) {
            continue;
        }

        if (converts_flag_word(reader, kid, rule)) {
            continue;
        }

        if (converts_diag_word(reader, id, &index, rule)) {
            continue;
        }

        if (converts_type_word(reader, id, &index, rule)) {
            continue;
        }

        if (converts_named_word(reader, id, &index, rule, &list)) {
            continue;
        }

        spelling_add(reader, list, kid);
    }
}


/* One `converts` rule, of a node of the kind: the field the expression is in, or the word
   (`kids`, `last`, `first`, `alone`, …) that says which kids; `with` and `in`; its diag and
   `unwrap`; then its tail; where it is written, for MSF_WHY. */
static void read_converts_rule(Reader *reader, uint32_t id, int16_t node) {
    uint32_t place = kid_of(reader, id, 1);
    bool all = leaf_is(reader, place, "kids");
    bool last = leaf_is(reader, place, "last");
    bool first_kid = leaf_is(reader, place, "first");
    bool alone = leaf_is(reader, place, "alone");
    bool operands = leaf_is(reader, place, "operands");
    bool forced = leaf_is(reader, place, "forced");
    bool ambiguous = leaf_is(reader, place, "ambiguous");
    bool mixed = leaf_is(reader, place, "mixed");
    bool uninferred = leaf_is(reader, place, "uninferred");
    bool joined = leaf_is(reader, place, "joined");
    bool place_is_word = all || last || first_kid || alone || operands || forced || ambiguous
                         || mixed || uninferred || joined;

    uint32_t at = 2;
    int16_t with = -1;

    if (leaf_is(reader, kid_of(reader, id, at), "with")) {
        with = (int16_t)node_kind(reader, kid_of(reader, id, at + 1));
        at += 2;
    }

    MsfSemaList in = { 0, 0 };

    if (leaf_is(reader, kid_of(reader, id, at), "in")) {
        kinds_list(reader, kid_of(reader, id, at + 1), &in);
        at += 2;
    }

    uint16_t expression_field = place_is_word ? 0 : field(reader, place);
    int16_t diag = (int16_t)diag_named(reader, kid_of(reader, id, at + 1));
    MsfSemaConverts rule = {
        .node = node,
        .field = expression_field,
        .diag = diag,
        .unwrap = -1,
        .kids = all,
        .last = last,
        .alone = alone,
        .operands = operands,
        .forced = forced,
        .ambiguous = ambiguous,
        .mixed = mixed,
        .with = with,
        .in = in,
        .values = spellings_start(reader),
        .but_diag = -1,
        .throwing = -1,
        .pointer = -1,
        .coerce_diag = -1,
        .unfit = -1,
        .first = first_kid,
        .uninferred = uninferred,
        .unmet = -1,
        .joined = joined,
        .arguments = -1,
        .unless = -1,
        .of_node = -1,
        .of_diag = -1,
    };
    uint32_t first = at + 3; /* past `reports D values` */

    if (leaf_is(reader, kid_of(reader, id, at + 2), "unwrap")) {
        rule.unwrap = (int16_t)diag_named(reader, kid_of(reader, id, at + 3));
        first = at + 5;
        rule.values = spellings_start(reader);
    }

    read_converts_tail(reader, id, first, &rule);
    where_of(reader, id, NULL, &rule.where, &rule.nwhere);
    VPUSH(reader->converts, rule);
}


/* converts KINDS (FIELD | WORD) [with KIND] [in KINDS] reports D [unwrap D] values "T"… …: the
   expression in the field (or the kids the word says) must be of the type its place expects;
   D where it is not. One rule per kind, each read from the whole line. */
void read_converts(Reader *reader, uint32_t id) {
    size_t count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &count);

    for (size_t index = 0; index < count; index++) {
        read_converts_rule(reader, id, (int16_t)kinds[index]);
    }

    free(kinds);
}


/* ============================================================
 * OPERATORS
 * ============================================================ */

/* operators KIND [unfound D ('op' D)…]: the token kind of operators; D: one with no candidate
   at all, or the diag of its spelling (as many spellings as the tables hold, unfound_op_diags:
   one more is an error). */
void read_operators(Reader *reader, uint32_t id) {
    char *kind = text_of(reader, kid_of(reader, id, 0));

    reader->operators_kind = (int)lexer_kind(reader, kind);

    if (reader->operators_kind < 0) {
        fail(reader, id, "operators: '%s' is no token kind of the lexer", kind);
    }

    free(kind);
    reader->unfound_ops = spellings_start(reader);

    for (uint32_t index = 1; index + 1 < nkids(reader, id); index++) {
        uint32_t part = kid_of(reader, id, index);

        if (leaf_is(reader, part, "unfound") && !is_string(reader, part)) {
            reader->operator_unfound = diag_named(reader, kid_of(reader, id, ++index));
        } else if (is_string(reader, part)) {
            size_t room = sizeof reader->unfound_op_diags / sizeof *reader->unfound_op_diags;

            if (reader->unfound_ops.n == room) {
                fail(reader, part, "operators: more than %zu spellings with a diag of their own",
                     room);
            }

            reader->unfound_op_diags[reader->unfound_ops.n] =
                (int16_t)diag_named(reader, kid_of(reader, id, index + 1));
            spelling_add(reader, &reader->unfound_ops, part);
            index++;
        }
    }
}


/* apply KINDS [literals KINDS]: a node whose operator leaf is applied to its other kids;
   `literals`: an apply whose literals wait while their own types differ. */
void read_apply(Reader *reader, uint32_t id) {
    kinds_list(reader, kid_of(reader, id, 0), &reader->applies);

    if (nkids(reader, id) > 1) {
        kinds_list(reader, kid_of(reader, kid_of(reader, id, 1), 0), &reader->apply_literals);
    }
}


/* fixity KINDS FACT [reports D]: the operator applied in a node of the kinds is one of its
   candidates with the fact; D: none of them has it. One rule per kind. */
void read_fixity(Reader *reader, uint32_t id) {
    size_t count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &count);

    int fact = fact_of(reader, kid_of(reader, id, 1), false);
    int16_t diag = -1;

    if (nkids(reader, id) > 3) {
        diag = (int16_t)diag_named(reader, kid_of(reader, id, 3));
    }

    for (size_t index = 0; index < count; index++) {
        MsfSemaFixity fixity = {
            .node = (int16_t)kinds[index],
            .fact = (int16_t)fact,
            .diag = diag,
        };

        VPUSH(reader->fixities, fixity);
    }

    free(kinds);
}
