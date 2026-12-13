/*
 * sema/literals.c
 *
 * The rules of literals, of conditional compilation (#if) and of result builders.
 *
 *   LITERALS                 literal
 *   CONDITIONAL COMPILATION  conditional
 *   RESULT BUILDERS          builder
 */

#include "internal.h"


/* ============================================================
 * LITERALS
 * ============================================================ */

/* `captures K [labeled F] [maybe A, B] [closed F]`: what a literal's node holds that adds to its
   type. */
static void read_captures(Reader *reader, uint32_t captures, MsfSemaLiteral *literal) {
    literal->capture = (int16_t)node_kind(reader, kid_of(reader, captures, 0));

    for (uint32_t index = 1; index < nkids(reader, captures); index++) {
        uint32_t word = kid_of(reader, captures, index);

        if (leaf_is(reader, word, "labeled")) {
            index++;
            literal->capture_label = field(reader, kid_of(reader, captures, index));
        } else if (leaf_is(reader, word, "maybe")) {
            index++;
            kinds_list(reader, kid_of(reader, captures, index), &literal->capture_maybe);
        } else if (leaf_is(reader, word, "closed")) {
            index++;
            literal->capture_closed = field(reader, kid_of(reader, captures, index));
        }
    }
}


/* `margin KIND FLAG "s" ["s"]` of a literal's `text` clause, its word at kid `at`: a text whose
   begin token (of that kind) has the flag loses its margin; a line ending in the first string
   is joined to the next (the second: of a raw text, its '#'s). */
static void read_literal_margin(Reader *reader, uint32_t id, uint32_t at,
                                MsfSemaLiteral *literal) {
    uint32_t kind = kid_of(reader, id, at + 1);
    uint32_t flag = kid_of(reader, id, at + 2);
    char *kind_name = text_of(reader, kind);
    char *flag_name = text_of(reader, flag);

    literal->margin_kind = (int16_t)lexer_kind(reader, kind_name);

    if (literal->margin_kind < 0) {
        fail(reader, kind, "literal margin: '%s' is no token kind of the lexer", kind_name);
    }

    literal->margin_flags = lexer_flag(reader, literal->margin_kind, flag_name);

    if (!literal->margin_flags) {
        fail(reader, flag, "literal margin: '%s' is no flag of '%s'", flag_name, kind_name);
    }

    literal->continuation = spellings_start(reader);
    spelling_add(reader, &literal->continuation, kid_of(reader, id, at + 3));

    /* `"\" "#"`: of a raw text, then its '#'s */
    if (at + 4 < nkids(reader, id) && is_string(reader, kid_of(reader, id, at + 4))) {
        spelling_add(reader, &literal->continuation, kid_of(reader, id, at + 4));
    }

    free(kind_name);
    free(flag_name);
}


/* `text KIND FORM [margin …]`, the clause that ends a literal line: the token kind of its text,
   the form of an escape (one scalar, the token's value). The index of its word, where the
   line's other clauses end; nkids when there is none. */
static uint32_t read_literal_text(Reader *reader, uint32_t id, uint32_t start,
                                  MsfSemaLiteral *literal) {
    uint32_t count = nkids(reader, id);

    for (uint32_t index = start; index + 2 < count; index++) {
        if (!is_word(reader, kid_of(reader, id, index), "text")) {
            continue;
        }

        /* `margin string_begin multiline "\\"` */
        if (index + 6 < count && leaf_is(reader, kid_of(reader, id, index + 3), "margin")) {
            read_literal_margin(reader, id, index + 3, literal);
        }

        uint32_t kind = kid_of(reader, id, index + 1);
        uint32_t form = kid_of(reader, id, index + 2);
        char *kind_name = text_of(reader, kind);
        char *form_name = text_of(reader, form);

        literal->text_kind = (int16_t)lexer_kind(reader, kind_name);

        if (literal->text_kind < 0) {
            fail(reader, kind, "literal text: '%s' is no token kind of the lexer", kind_name);
        }

        literal->text_escape = (int16_t)lexer_form(reader, literal->text_kind, form_name);

        if (literal->text_escape < 0) {
            fail(reader, form, "literal text: '%s' is no form of '%s'", form_name, kind_name);
        }

        free(kind_name);
        free(form_name);
        return index;
    }

    return count;
}


/* `single grapheme|scalar …` after `as`, its word at kid `at`, up to `end`: for each protocol of
   `as` after the first, a text of one grapheme or of one scalar only. */
static void read_literal_single(Reader *reader, uint32_t id, uint32_t at, uint32_t end,
                                MsfSemaLiteral *literal) {
    uint32_t word = 0;

    for (uint32_t index = at + 1; index < end; index++) {
        uint32_t kid = kid_of(reader, id, index);
        uint8_t one = leaf_is(reader, kid, "grapheme") ? MSF_SEMA_SINGLE_GRAPHEME
                      : leaf_is(reader, kid, "scalar") ? MSF_SEMA_SINGLE_SCALAR
                                                       : MSF_SEMA_SINGLE_ANY;

        if (one == MSF_SEMA_SINGLE_ANY || word + 1 >= literal->as.n || word >= 4) {
            fail(reader, kid,
                 "single: 'grapheme' or 'scalar', one for each of as's after the first");
        }

        literal->single[word] = one;
        word++;
    }

    if (word + 1 != literal->as.n) {
        fail(reader, kid_of(reader, id, at),
             "single: 'grapheme' or 'scalar', one for each of as's after the first");
    }
}


/* `as "P"… [inits "l"…] [single …]` from kid `at` (after `as`) up to `end`: the protocols a type
   the literal may be of conforms to; per protocol, the label of the initializer its value is
   made with. */
static void read_literal_as(Reader *reader, uint32_t id, uint32_t at, uint32_t end,
                            MsfSemaLiteral *literal) {
    literal->as = spellings_start(reader);

    for (uint32_t index = at; index < end; index++) {
        uint32_t part = kid_of(reader, id, index);

        /* `inits "integerLiteral"`: one each */
        if (!starts_with_string(reader, part) && leaf_is(reader, part, "inits")) {
            literal->inits = spellings_start(reader);
            index = add_strings_after(reader, id, index, end, &literal->inits);

            if (literal->inits.n != literal->as.n) {
                fail(reader, kid_of(reader, id, index),
                     "inits: one label for each of as's protocols");
            }
            continue;
        }

        if (!starts_with_string(reader, part) && leaf_is(reader, part, "single")) {
            read_literal_single(reader, id, index, end, literal);
            return;
        }

        spelling_add(reader, &literal->as, part);
    }
}


/* `values "1" "0"` after `spelled`, its word at kid `at`: the literal's value by its spelling,
   a whole number in decimal for each. The index of the last kid it read. */
static uint32_t read_literal_values(Reader *reader, uint32_t id, uint32_t at, uint32_t end,
                                    MsfSemaLiteral *literal) {
    uint32_t index = at;

    literal->values = spellings_start(reader);

    while (index + 1 < end && is_string(reader, kid_of(reader, id, index + 1))) {
        uint32_t value = kid_of(reader, id, index + 1);

        if (!is_decimal(reader, value)) {
            fail(reader, value, "values: a whole number in decimal");
        }

        index++;
        spelling_add(reader, &literal->values, value);
        {
            uint32_t slot = literal->values.at + literal->values.n - 1;
            const char *digits = reader->text.v + reader->spellings.v[2 * slot];
            uint32_t n = reader->spellings.v[2 * slot + 1];
            uint64_t mag = 0;
            for (uint32_t d = 0; d < n; d++) {
                uint64_t digit = (uint64_t)(digits[d] - '0');
                if (mag > (UINT64_MAX - digit) / 10) {
                    fail(reader, value, "values: exceeds 64-bit unsigned integer range");
                }
                mag = mag * 10 + digit;
            }
        }
    }

    if (literal->values.n != literal->spelled.n) {
        fail(reader, kid_of(reader, id, at), "values: one for each of spelled's");
    }

    return index;
}


/* `spelled 'true' 'false' [values …]`, its word at kid `at`: only a token spelled one of these.
   The index of the last kid it read. */
static uint32_t read_literal_spelled(Reader *reader, uint32_t id, uint32_t at, uint32_t end,
                                     MsfSemaLiteral *literal) {
    literal->spelled = spellings_start(reader);

    uint32_t index = add_strings_after(reader, id, at, end, &literal->spelled);

    /* `values "1" "0"`: one per spelling */
    if (index + 1 < end && is_word(reader, kid_of(reader, id, index + 1), "values")) {
        index = read_literal_values(reader, id, index + 1, end, literal);
    }

    return index;
}


/* `digits "_" [radix "0x" "16" …]`, its word at kid `at`: the separator dropped from a number's
   text; pairs of a prefix and its base. The index of the last kid it read. */
static uint32_t read_literal_digits(Reader *reader, uint32_t id, uint32_t at, uint32_t end,
                                    MsfSemaLiteral *literal) {
    uint32_t index = at + 1;

    literal->digits = spellings_start(reader);
    spelling_add(reader, &literal->digits, kid_of(reader, id, index));

    if (index + 1 < end && is_word(reader, kid_of(reader, id, index + 1), "radix")) {
        uint32_t radix_word = kid_of(reader, id, index + 1);
        uint32_t first = index + 2;

        index++;
        literal->radix = spellings_start(reader);
        index = add_strings_after(reader, id, index, end, &literal->radix);

        if (literal->radix.n % 2 != 0) {
            fail(reader, radix_word, "radix: pairs of prefix and base");
        }

        for (uint32_t pair = 0; pair < literal->radix.n; pair += 2) {
            uint32_t prefix_id = kid_of(reader, id, first + pair);
            uint32_t base_id = kid_of(reader, id, first + pair + 1);
            uint32_t prefix_off = reader->spellings.v[(literal->radix.at + pair) * 2];
            uint32_t prefix_len = reader->spellings.v[(literal->radix.at + pair) * 2 + 1];
            uint32_t base_off = reader->spellings.v[(literal->radix.at + pair + 1) * 2];
            uint32_t base_len = reader->spellings.v[(literal->radix.at + pair + 1) * 2 + 1];
            const char *prefix = reader->text.v + prefix_off;
            const char *base_text = reader->text.v + base_off;
            unsigned base = 0;

            if (!is_decimal(reader, base_id)) {
                fail(reader, base_id, "radix: base must be a whole number in 2..36");
            }

            for (uint32_t pos = 0; pos < base_len; pos++) {
                base = base * 10u + (unsigned)(base_text[pos] - '0');
                if (base > 36u) {
                    break;
                }
            }

            if (base < 2u || base > 36u) {
                fail(reader, base_id, "radix: base must be in 2..36");
            }

            for (uint32_t prev = 0; prev < pair; prev += 2) {
                uint32_t prev_off = reader->spellings.v[(literal->radix.at + prev) * 2];
                uint32_t prev_len = reader->spellings.v[(literal->radix.at + prev) * 2 + 1];

                if (prev_len == prefix_len &&
                    memcmp(reader->text.v + prev_off, prefix, prefix_len) == 0) {
                    fail(reader, prefix_id, "radix: prefix '%.*s' is written twice",
                         (int)prefix_len, prefix);
                }
            }
        }
    }

    return index;
}


/* The clauses of a literal line from kid `start` up to `end` (its `text` clause), into `literal`. */
static void read_literal_clauses(Reader *reader, uint32_t id, uint32_t start, uint32_t end,
                                 MsfSemaLiteral *literal) {
    for (uint32_t index = start; index < end; index++) {
        uint32_t part = kid_of(reader, id, index);

        if (node_of(reader, part)->kind == SCPN_Captures) {
            read_captures(reader, part, literal);
        } else if (leaf_is(reader, part, "as")) {
            read_literal_as(reader, id, index + 1, end, literal);
            return; /* the kids after `as` are all its */
        } else if (is_word(reader, part, "of") && index + 1 < end) {
            index++;
            literal->of = add_text_of(reader, kid_of(reader, id, index), &literal->nof);
        } else if (leaf_is(reader, part, "with")) { /* a node kind, or a token kind */
            index++;
            token_or_node_kind(reader, kid_of(reader, id, index), &literal->with_token,
                               &literal->with);
        } else if (is_word(reader, part, "spelled")) {
            index = read_literal_spelled(reader, id, index, end, literal);
        } else if (is_word(reader, part, "negates")) {
            literal->negates = true;
        } else if (is_word(reader, part, "digits") && index + 1 < end) {
            index = read_literal_digits(reader, id, index, end, literal);
        } else if (leaf_is(reader, part, "contextual")) {
            literal->contextual = true;
        } else if (leaf_is(reader, part, "coerced")) {
            literal->coerced = true;
        } else if (is_word(reader, part, "elements")) {
            /* `elements "Key" "Value"`: the associated types its kids expect */
            literal->elements = true;
            literal->element_names = spellings_start(reader);
            index = add_strings_after(reader, id, index, end, &literal->element_names);
        }
    }
}


/* `literal KINDS "Type" [of "A" [captures …]] [with KIND] [spelled 's'… [values "n"…]]
   [contextual] [coerced] [elements "E"…] [negates] [digits "_" [radix "p" "n"…]] [as "P"…
   [inits "l"…] [single …]] [text KIND FORM [margin …]]`: a literal of a node kind or a token
   kind of the lexer, and its type. Each kind is a literal of its own, its clauses read for it. */
void read_literal(Reader *reader, uint32_t id) {
    uint32_t kinds = kid_of(reader, id, 0);
    MsfSemaLiteral shared = { .node = -1,
                              .token_kind = -1,
                              .with = -1,
                              .capture = -1,
                              .with_token = -1,
                              .text_kind = -1,
                              .text_escape = -1,
                              .margin_kind = -1 };

    shared.text = add_text_of(reader, kid_of(reader, id, 1), &shared.ntext);
    shared.fallbacks = spellings_start(reader);

    uint32_t start = 2;

    while (start < nkids(reader, id) && is_string(reader, kid_of(reader, id, start))) {
        spelling_add(reader, &shared.fallbacks, kid_of(reader, id, start));
        start++;
    }

    uint32_t end = read_literal_text(reader, id, start, &shared);

    for (uint32_t index = 0; index < nkids(reader, kinds); index++) {
        MsfSemaLiteral literal = shared;

        read_literal_clauses(reader, id, start, end, &literal);
        token_or_node_kind(reader, kid_of(reader, kinds, index), &literal.token_kind,
                           &literal.node);
        VPUSH(reader->literals, literal);
    }
}


/* ============================================================
 * CONDITIONAL COMPILATION
 * ============================================================ */

/* The words of a `conditional` line: those that take a node kind (in the order of
   read_conditional_word's `kinds`), those that take spellings (of its `spellings`). */
static const char *const conditional_kind_words[] = {
    "node", "test", "infix", "prefix", "group", "call", "arguments",
};

static const char *const conditional_spelling_words[] = {
    "and", "or", "not", "true", "false", "at_least", "below", "value", "version", "module",
    "platform",
};


/* What the word read last says the names or strings after it are: a node kind (into `kind`,
   one), spellings (into `list`), or the node kinds of `branches` (several). */
typedef struct {
    int16_t *kind;
    MsfSemaList *list;
    bool branches;
} ConditionalWord;


/* Whether the leaf is a word of a `conditional` line; if so, what it says comes next, into
   `after`. A word of spellings said twice is an error. */
static bool read_conditional_word(Reader *reader, uint32_t part, ConditionalWord *after) {
    MsfSemaConditional *conditional = &reader->conditional;
    int16_t *kinds[] = { &conditional->node, &conditional->test, &conditional->infix,
                         &conditional->prefix, &conditional->group, &conditional->call,
                         &conditional->arguments };
    MsfSemaList *spellings[] = { &conditional->and_words, &conditional->or_words,
                                 &conditional->not_words, &conditional->true_words,
                                 &conditional->false_words, &conditional->at_least,
                                 &conditional->below, &conditional->values,
                                 &conditional->versions, &conditional->modules,
                                 &conditional->platform };
    int nkind_words = (int)(sizeof conditional_kind_words / sizeof *conditional_kind_words);
    int nspelling_words =
        (int)(sizeof conditional_spelling_words / sizeof *conditional_spelling_words);
    int word = word_index(reader, part, conditional_kind_words, nkind_words);

    if (word >= 0) {
        if (*kinds[word] >= 0) {
            fail(reader, part, "'%s' is said twice", conditional_kind_words[word]);
        }

        *after = (ConditionalWord){ .kind = kinds[word] };
        return true;
    }

    word = word_index(reader, part, conditional_spelling_words, nspelling_words);

    /* (each word once over all the lines: a list said empty is said too) */
    if (word >= 0) {
        if (reader->conditional_said & (1u << word)) {
            fail(reader, part, "'%s' is said twice", conditional_spelling_words[word]);
        }

        reader->conditional_said |= 1u << word;

        *spellings[word] = spellings_start(reader);
        *after = (ConditionalWord){ .list = spellings[word] };
        return true;
    }

    if (leaf_is(reader, part, "branches")) {
        if (conditional->branches.n) {
            fail(reader, part, "'branches' is said twice");
        }

        conditional->branches = list_start(reader);
        *after = (ConditionalWord){ .branches = true };
        return true;
    }

    return false;
}


/* A name or a string of a `conditional` line that is no word: what the word before it says
   it is. */
static void read_conditional_value(Reader *reader, uint32_t part, bool string,
                                   ConditionalWord *after) {
    MsfSemaConditional *conditional = &reader->conditional;

    if (after->list && string) {
        spelling_add(reader, after->list, part);
    } else if (after->kind && !string) {
        *after->kind = (int16_t)node_kind(reader, part);
        after->kind = NULL;
    } else if (after->branches && !string) {
        if (conditional->branches.at + conditional->branches.n != reader->selectors.n) {
            fail(reader, part, "write the branches one after another");
        }

        list_add(reader, &conditional->branches, MSF_SEMA_KIND, (uint16_t)node_kind(reader, part));
    } else {
        fail(reader, part, "what this is, a word before it says (sema.syntax: conditional)");
    }
}


/* `conditional WORD what… WORD what…`: each word says what the names or strings after it are
   (sema.syntax). A word of node kinds takes one kind (`branches`: several); a word of spellings
   takes the strings after it. */
void read_conditional(Reader *reader, uint32_t id) {
    ConditionalWord after = { NULL, NULL, false };

    for (uint32_t index = 0; index < nkids(reader, id); index++) {
        uint32_t part = kid_of(reader, id, index);
        bool string = starts_with_string(reader, part);

        /* a word of node kinds takes the name after it, whatever it is spelled (`node call`:
           the kind `call`, not the word) */
        if (!string && !after.kind && read_conditional_word(reader, part, &after)) {
            continue;
        }

        read_conditional_value(reader, part, string, &after);
    }

    if (after.kind) {
        fail(reader, id, "conditional: the last word takes a node kind after it");
    }
}


/* ============================================================
 * RESULT BUILDERS
 * ============================================================ */

/* The words of a `builder` line: those that take spellings (in the order of
   read_builder_word's `spellings`), those that take one name (or, `in`, node kinds). */
static const char *const builder_spelling_words[] = {
    "expression", "combine", "optional", "either", "array", "final", "partial", "limited",
};

static const char *const builder_name_words[] = {
    "in", "body", "result", "if", "loop", "block", "attribute", "given",
};


/* What the word read last says the names or strings after it are: spellings (into `list`), or
   the name of `last` (one of builder_name_words). */
typedef struct {
    MsfSemaList *list;
    const char *last;
    uint32_t said; /* the words said on the line: builder_spelling_words' bits, then the others' */
} BuilderWord;


/* Whether the leaf is a word of a `builder` line; if so, what it says comes next, into
   `after`. */
static bool read_builder_word(Reader *reader, uint32_t part, BuilderWord *after) {
    MsfSemaBuilder *builder = &reader->builder;
    MsfSemaList *spellings[] = { &builder->expression, &builder->combine, &builder->optional,
                                 &builder->either, &builder->array, &builder->final,
                                 &builder->partial, &builder->limited };
    int nspelling_words = (int)(sizeof builder_spelling_words / sizeof *builder_spelling_words);
    int nname_words = (int)(sizeof builder_name_words / sizeof *builder_name_words);
    int word = word_index(reader, part, builder_spelling_words, nspelling_words);
    int name_word = word >= 0 ? -1 : word_index(reader, part, builder_name_words, nname_words);
    int bit = word >= 0 ? word : nspelling_words + name_word;

    if (word >= 0 || name_word >= 0) { /* a word: once a line */
        if (after->said & (1u << bit)) {
            char *text = text_of(reader, part);
            fail(reader, part, "builder: '%s' is said twice", text);
        }

        after->said |= 1u << bit;
    }

    if (word >= 0) {
        *spellings[word] = spellings_start(reader);
        after->list = spellings[word];
        after->last = NULL;
        return true;
    }

    word = word_index(reader, part, builder_name_words, nname_words);

    if (word >= 0) {
        after->last = builder_name_words[word];
        after->list = NULL;

        if (strcmp(after->last, "in") == 0) {
            builder->kinds = list_start(reader);
        }
        return true;
    }

    return false;
}


/* The name after a builder word that takes one (`body body`, `if If`): a field or a node
   kind. */
static void read_builder_named(Reader *reader, const char *word, uint32_t part) {
    MsfSemaBuilder *builder = &reader->builder;

    if (strcmp(word, "body") == 0) {
        builder->body = field(reader, part);
    } else if (strcmp(word, "result") == 0) {
        builder->result = field(reader, part);
    } else if (strcmp(word, "if") == 0) {
        builder->branch = (int16_t)node_kind(reader, part);
    } else if (strcmp(word, "loop") == 0) {
        builder->loop = (int16_t)node_kind(reader, part);
    } else if (strcmp(word, "attribute") == 0) {
        builder->attribute = (int16_t)node_kind(reader, part);
    } else if (strcmp(word, "given") == 0) {
        builder->given = (int16_t)node_kind(reader, part);
    } else {
        builder->block = (int16_t)node_kind(reader, part);
    }
}


/* A name or a string of a `builder` line that is no word: what the word before it says it
   is. */
static void read_builder_value(Reader *reader, uint32_t part, bool string, BuilderWord *after) {
    MsfSemaBuilder *builder = &reader->builder;

    if (string && after->list) {
        spelling_add(reader, after->list, part);
    } else if (!string && after->list == &builder->limited) {
        builder->availability = (int16_t)node_kind(reader, part); /* `limited "l" Availability` */
        after->list = NULL;
    } else if (!string && after->last && strcmp(after->last, "in") == 0) {
        list_add(reader, &builder->kinds, MSF_SEMA_KIND, (uint16_t)node_kind(reader, part));
    } else if (!string && after->last) {
        read_builder_named(reader, after->last, part);
        after->last = NULL;
    } else {
        fail(reader, part, "what this is, a word before it says (sema.syntax: builder)");
    }
}


/* `builder FACT WORD what… …`: as `conditional`, each word says what the names or strings
   after it are (sema.syntax: builder). FACT: that of a result builder type's declaration. */
void read_builder(Reader *reader, uint32_t id) {
    BuilderWord after = { NULL, NULL, 0 };

    reader->builder.type = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, 0), false);

    for (uint32_t index = 1; index < nkids(reader, id); index++) {
        uint32_t part = kid_of(reader, id, index);
        bool string = starts_with_string(reader, part);

        /* `body body`: the second is its value */
        bool value_wanted = after.last && strcmp(after.last, "in") != 0;

        if (!string && !value_wanted && read_builder_word(reader, part, &after)) {
            continue;
        }

        read_builder_value(reader, part, string, &after);
    }

    if (after.last && strcmp(after.last, "in") != 0) {
        fail(reader, id, "builder: '%s' takes a name after it", after.last);
    }
}
