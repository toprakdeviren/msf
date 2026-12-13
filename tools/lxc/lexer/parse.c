/*
 * parse.c
 *
 * A .lx text read into a Spec (spec.h): every declaration of the .lx format.
 *
 * Some names are resolved here, as they are read: a token kind and its forms, flags and
 * table entries (`kind.form.flag.entry`), a diagnostic, a keyword (`keywords` aliases,
 * `contextual`), the table of `op=lookup(TABLE)`. These must be declared before they are used.
 * The others are left to compile.c, and may be used before they are declared: classes,
 * patterns, predicates, decision tables, modes, margins, captures, marks, parameters.
 *
 * A declaration or a field is written once: a name is declared once in its
 * namespace, a field of a rule, an action or a margin is written once, an item of a list
 * declaration once. So a lookup never chooses between two of a name.
 *
 * The tokens come from reader.c, which cuts the text with the engine running lx.lx's tables. A
 * word of the format is compared by its id (LXKW_*), never by its spelling. The words are
 * contextual: a position decides whether a name is read as a word.
 *
 *   WRITTEN ONCE      a field written twice, a name declared twice
 *   RANGES            `low..high`, written from low to high
 *   CLASSES           a class expression: items and ranges, `except` and `also` steps
 *   PATTERNS          atoms, captures and repeats, sequences, alternatives, `without`
 *   REFERENCES        a declared token kind or diagnostic by its name; `kind.form.flag.entry`
 *   GUARDS            `when`, `unless`, `if` and the rest: or, and, not, comparisons, atoms
 *   ACTIONS           emit, push, pop, rescan, continue, end region, diag, mark, drop held,
 *                     check; a position
 *   RULES AND MODES   a rule's modifiers and actions, `each keyword`, a mode's body
 *   DECLARATIONS      lines, class, pattern, token, trivia, leading_newline, keywords,
 *                     contextual, operators, punct, diag, mode, rules, predicate, table, margin
 *   THE FILE          spec_parse: a declaration at the start of each line
 *   LOOKUPS           a declaration's index by its name
 */

#include <limits.h>

#include <stdlib.h>
#include <string.h>

#include <encoding.h>

#include "lx.gen.h"     /* lx.lx's ids (LXKW_*): tools/lxc/boot, made by lxc itself */
#include "msf/lexer.h"  /* the engine's: MSF_LEXER_TABLE_KEYWORDS, MSF_LEXER_MAX_PARAMS */
#include "reader.h"
#include "spec.h"


/* ============================================================
 * WRITTEN ONCE
 * ============================================================ */

/* A field is written once: fails at `token`, its second writing, when it is `written` already
   (`what`: the field, for the message). */
static void write_once(const Reader *reader, const SpecToken *token, bool written,
                       const char *what) {
    if (written) {
        fail_at(reader, token, "%s is written twice", what);
    }
}


/* A name is declared once in its namespace: fails at `name`, its token, when it is `taken`
   already (`what`: the namespace, for the message). */
static void declare_once(const Reader *reader, const SpecToken *name, const char *what,
                         bool taken) {
    if (taken) {
        fail_at(reader, name, "%s '%.*s' is declared twice", what, (int)name->length, name->text);
    }
}


/* Whether the name is one of the list's. */
static bool in_names(char *const *names, size_t count, const char *name) {
    for (size_t index = 0; index < count; index++) {
        if (strcmp(names[index], name) == 0) {
            return true;
        }
    }

    return false;
}


/* ============================================================
 * RANGES
 * ============================================================ */

/* A range is written from low to high (a class item, a code point or byte range, a repeat's
   `n..m`): fails at `end`, the token of `high`, when it is reversed. */
static void check_range_order(const Reader *reader, const SpecToken *end, uint32_t low,
                              uint32_t high) {
    if (high < low) {
        fail_at(reader, end, "a reversed range");
    }
}


/* ============================================================
 * CLASSES
 * ============================================================ */

/* The one character a quoted class item spells; fails when it spells more or less. */
static uint32_t scalar_of_string(Reader *reader, SpecToken *token) {
    decoder_utf8_unit_t unit = decoder_utf8_read((const uint8_t *)token->text, token->length, 0);

    if (unit.status != DECODER_UTF8_OK || unit.length != token->length) {
        fail_at(reader, token, "a class item must be one character");
    }

    return unit.scalar;
}


/* Whether a token starts a class item: a string, U+XXXX, a class's name, or `scalar`. */
static bool starts_class_item(const SpecToken *token) {
    return token->kind == TOKEN_STRING || token->kind == TOKEN_CODE_POINT ||
           (token->kind == TOKEN_NAME && (token->keyword < 0 || token->keyword == LXKW_scalar));
}


/* After `..`: the end of a range, a string or U+XXXX, not below `low`. */
static uint32_t read_range_end(Reader *reader, uint32_t low) {
    SpecToken *token = next(reader);
    uint32_t high;

    if (token->kind == TOKEN_STRING) {
        high = scalar_of_string(reader, token);
    } else if (token->kind == TOKEN_CODE_POINT) {
        high = token->value;
    } else {
        fail_at(reader, token, "expected the end of a range");
    }

    check_range_order(reader, token, low, high);
    return high;
}


/*
 * One class item (starts_class_item holds for the next token): `scalar`, a class's name, or a
 * character or U+XXXX with `..` and the end of a range after it.
 */
static ClassItem read_class_item(Reader *reader) {
    SpecToken *token = next(reader);
    ClassItem item = {0};

    if (is_keyword(token, LXKW_scalar)) {
        item.is_scalar = true;
        return item;
    }

    if (token->kind == TOKEN_NAME) {
        item.is_name = true;
        item.name = xstrndup(token->text, token->length);
        return item;
    }

    /* starts_class_item lets nothing else through: a string or U+XXXX. */
    item.lo = token->kind == TOKEN_STRING ? scalar_of_string(reader, token) : token->value;
    item.hi = item.lo;

    if (is_punct(peek(reader), "..")) {
        next(reader);
        item.hi = read_range_end(reader, item.lo);
    }

    return item;
}


/*
 * A class expression into `expression`: items, with or without ',' between them, in steps;
 * `except` starts a step that removes, `also` one that adds; `measured "…"` is skipped. It
 * ends at the next declaration, or at ')' when `inside_parens` (a class written in a pattern).
 */
static void read_class_expr(Reader *reader, ClassExpr *expression, bool inside_parens) {
    ClassStep step = {0};

    for (;;) {
        bool at_end = inside_parens ? is_punct(peek(reader), ")") : at_top(reader);

        if (at_end) {
            break;
        }

        SpecToken *token = peek(reader);

        if (is_keyword(token, LXKW_measured)) {
            next(reader);

            if (peek(reader)->kind == TOKEN_STRING) {
                next(reader);
            }
            continue;
        }

        if (is_keyword(token, LXKW_except) || is_keyword(token, LXKW_also)) {
            if (step.items.n) {
                VPUSH(expression->steps, step);
            }

            step = (ClassStep){ .remove = is_keyword(token, LXKW_except) };
            next(reader);
            continue;
        }

        if (is_punct(token, ",")) {
            next(reader);
            continue;
        }

        if (!starts_class_item(token)) {
            fail_at(reader, token, "expected a class item");
        }

        VPUSH(step.items, read_class_item(reader));
    }

    if (step.items.n) {
        VPUSH(expression->steps, step);
    }
}


/* ============================================================
 * PATTERNS
 * ============================================================ */

/* A new pattern of the kind, at the line; its other fields zero. */
static Pattern *new_pattern(int kind, int line) {
    Pattern *pattern = xcalloc(1, sizeof *pattern);

    pattern->kind = kind;
    pattern->line = line;
    return pattern;
}


/* `kid` as the one kid of `parent`: the pattern a repeat repeats. */
static void set_only_kid(Pattern *parent, Pattern *kid) {
    parent->kids = xcalloc(1, sizeof *parent->kids);
    parent->kids[0] = kid;
    parent->nkids = 1;
}


/* A name that may start a pattern atom: a plain name, or one of the atom words. Every other
   word ends the pattern (when, unless, eager, ->, …): no second list of them. */
static bool is_atom_name(const SpecToken *token) {
    return token->kind == TOKEN_NAME &&
           (token->keyword < 0 || token->keyword == LXKW_any || token->keyword == LXKW_eof ||
            token->keyword == LXKW_bof);
}


/* Whether the next token starts a pattern atom, and no declaration starts there. */
static bool at_atom_start(Reader *reader) {
    SpecToken *token = peek(reader);

    if (at_top(reader)) {
        return false;
    }

    return token->kind == TOKEN_STRING || token->kind == TOKEN_CODE_POINT ||
           token->kind == TOKEN_BYTE || is_punct(token, "(") || is_atom_name(token);
}


static Pattern *read_alternatives(Reader *reader);


/* 'text': the bytes, exactly. */
static Pattern *literal_atom(const SpecToken *token) {
    Pattern *literal = new_pattern(P_LIT, token->line);

    literal->bytes = (uint8_t *)xstrndup(token->text, token->length);
    literal->nbytes = token->length;
    return literal;
}


/* U+XXXX, taken, and `..U+YYYY` if written: a class of the code point, or of the range. Both
   ends are scalars (tokenize); a range across the surrogates holds the scalars on each side. */
static Pattern *read_code_point_atom(Reader *reader, const SpecToken *token) {
    Pattern *code_points = new_pattern(P_CLASS, token->line);
    uint32_t high = token->value;

    if (is_punct(peek(reader), "..")) {
        next(reader);

        SpecToken *end = next(reader);

        if (end->kind != TOKEN_CODE_POINT) {
            fail_at(reader, end, "expected U+…");
        }

        high = end->value;
        check_range_order(reader, end, token->value, high);
    }

    cpset_add(&code_points->own_set, token->value, high);
    code_points->set = &code_points->own_set;
    return code_points;
}


/* 0xNN, taken, and `..0xMM` if written: one byte, of the value or in the range. */
static Pattern *read_byte_atom(Reader *reader, const SpecToken *token) {
    Pattern *bytes = new_pattern(P_BYTES, token->line);

    bytes->blo = bytes->bhi = (uint8_t)token->value;

    if (is_punct(peek(reader), "..")) {
        next(reader);

        SpecToken *end = next(reader);

        if (end->kind != TOKEN_BYTE) {
            fail_at(reader, end, "expected 0x…");
        }

        check_range_order(reader, end, token->value, end->value);
        bytes->bhi = (uint8_t)end->value;
    }

    return bytes;
}


/* A name: `eof`, `bof`, `any`, or a reference to a class or a named pattern. */
static Pattern *named_atom(const SpecToken *token) {
    if (token->keyword == LXKW_eof) {
        return new_pattern(P_EOF, token->line);
    }

    if (token->keyword == LXKW_bof) {
        return new_pattern(P_BOF, token->line);
    }

    if (token->keyword == LXKW_any) {
        return new_pattern(P_ANY, token->line);
    }

    Pattern *reference = new_pattern(P_REF, token->line);

    reference->name = xstrndup(token->text, token->length);
    return reference;
}


/* After '(': `class except …`, a class expression written inline, or a pattern; then ')'. */
static Pattern *read_parenthesized_atom(Reader *reader, const SpecToken *open) {
    bool inline_class = peek(reader)->kind == TOKEN_NAME &&
                        is_keyword(peek_second(reader), LXKW_except);

    if (inline_class) {
        Pattern *code_points = new_pattern(P_CLASS, open->line);

        code_points->class_expr = xcalloc(1, sizeof *code_points->class_expr);
        code_points->class_expr->line = open->line;
        read_class_expr(reader, code_points->class_expr, true);
        expect_punct(reader, ")");
        return code_points;
    }

    Pattern *inner = read_alternatives(reader);

    expect_punct(reader, ")");
    return inner;
}


/* One atom: a literal, a code point or byte (or a range of them), a name, or `( … )`. */
static Pattern *read_atom(Reader *reader) {
    SpecToken *token = next(reader);

    switch (token->kind) {

        case TOKEN_STRING:
            return literal_atom(token);

        case TOKEN_CODE_POINT:
            return read_code_point_atom(reader, token);

        case TOKEN_BYTE:
            return read_byte_atom(reader, token);

        case TOKEN_NAME:
            return named_atom(token);

        case TOKEN_PUNCT:
            if (is_punct(token, "(")) {
                return read_parenthesized_atom(reader, token);
            }
            break;

        default:
            break;
    }

    fail_at(reader, token, "expected a pattern");
}


static Pattern *read_postfix(Reader *reader);


/* `name:x`: a capture of the postfix pattern x. */
static Pattern *read_capture(Reader *reader) {
    SpecToken *name = next(reader);

    next(reader); /* ':' */

    Pattern *capture = new_pattern(P_CAPTURE, name->line);

    capture->name = xstrndup(name->text, name->length);
    check_declared_name(reader, name, "capture", capture->name);
    capture->kids = xcalloc(1, sizeof *capture->kids);
    capture->kids[0] = read_postfix(reader);
    capture->nkids = 1;
    return capture;
}


/* After `{`: `h}`, a mode parameter, or `#h}`, a capture's length: that many of `kid`, which
   the matcher counts. */
static Pattern *read_counted_repeat(Reader *reader, const SpecToken *open, Pattern *kid) {
    Pattern *repeat = new_pattern(P_PARAMREP, open->line);

    repeat->count_kind = is_punct(peek(reader), "#") ? 1 : 0;

    if (repeat->count_kind) {
        next(reader);
    }

    repeat->name = read_name(reader);
    expect_punct(reader, "}");
    set_only_kid(repeat, kid);
    return repeat;
}


/*
 * After `{`: `n}`, `n..m}` or `n..}`: between n and m of `kid`, n <= m (`n..`: max -1, no
 * bound). A written count is at most INT32_MAX (tokenize), so it fits an int and is never -1.
 */
static Pattern *read_bounded_repeat(Reader *reader, const SpecToken *open, Pattern *kid) {
    Pattern *repeat = new_pattern(P_REP, open->line);
    SpecToken *count = next(reader);

    if (count->kind != TOKEN_NUMBER) {
        fail_at(reader, count, "expected a number, a parameter or #capture");
    }

    repeat->min = repeat->max = (int)count->value;

    if (is_punct(peek(reader), "..")) {
        next(reader);
        repeat->max = -1;

        if (peek(reader)->kind == TOKEN_NUMBER) {
            SpecToken *bound = next(reader);

            check_range_order(reader, bound, count->value, bound->value);
            repeat->max = (int)bound->value;
        }
    }

    expect_punct(reader, "}");
    set_only_kid(repeat, kid);
    return repeat;
}


/* `{…}` after `kid`: a repeat counted by a parameter or a capture, or a bounded one. */
static Pattern *read_braced_repeat(Reader *reader, Pattern *kid) {
    SpecToken *open = next(reader);
    bool counted = peek(reader)->kind == TOKEN_NAME || is_punct(peek(reader), "#");

    if (counted) {
        return read_counted_repeat(reader, open, kid);
    }

    return read_bounded_repeat(reader, open, kid);
}


/* A postfix pattern: a capture `name:x`, or an atom with any number of `*`, `+`, `?` and
   `{…}` after it. */
static Pattern *read_postfix(Reader *reader) {
    bool is_capture = peek(reader)->kind == TOKEN_NAME && peek(reader)->keyword < 0 &&
                      is_punct(peek_second(reader), ":");

    if (is_capture) {
        return read_capture(reader);
    }

    Pattern *pattern = read_atom(reader);

    for (;;) {
        SpecToken *token = peek(reader);
        PKind kind;

        if (is_punct(token, "{")) {
            pattern = read_braced_repeat(reader, pattern);
            continue;
        }

        if (is_punct(token, "*")) {
            kind = P_STAR;
        } else if (is_punct(token, "+")) {
            kind = P_PLUS;
        } else if (is_punct(token, "?")) {
            kind = P_OPT;
        } else {
            return pattern;
        }

        next(reader);

        Pattern *repeat = new_pattern(kind, token->line);

        set_only_kid(repeat, pattern);
        pattern = repeat;
    }
}


/* Postfix patterns, while one can start: a sequence of them, or the one alone. */
static Pattern *read_sequence(Reader *reader) {
    VEC(Pattern *) kids = {0};
    int line = peek(reader)->line;

    while (at_atom_start(reader)) {
        VPUSH(kids, read_postfix(reader));
    }

    if (kids.n == 0) {
        fail_at(reader, peek(reader), "expected a pattern");
    }

    if (kids.n == 1) {
        return kids.v[0];
    }

    Pattern *sequence = new_pattern(P_SEQ, line);

    sequence->kids = kids.v;
    sequence->nkids = (uint32_t)kids.n;
    return sequence;
}


/* `without B` after the pattern `kept` (B a postfix pattern): what matches kept but contains
   no B. */
static Pattern *read_without(Reader *reader, Pattern *kept) {
    SpecToken *word = next(reader);
    Pattern *without = new_pattern(P_WITHOUT, word->line);

    without->kids = xcalloc(2, sizeof *without->kids);
    without->kids[0] = kept;
    without->kids[1] = read_postfix(reader);
    without->nkids = 2;
    return without;
}


/* A whole pattern: sequences separated by '|', then `without B` (the lowest precedence). */
static Pattern *read_alternatives(Reader *reader) {
    VEC(Pattern *) kids = {0};
    int line = peek(reader)->line;

    VPUSH(kids, read_sequence(reader));

    while (is_punct(peek(reader), "|")) {
        next(reader);
        VPUSH(kids, read_sequence(reader));
    }

    Pattern *pattern = kids.v[0];

    if (kids.n > 1) {
        pattern = new_pattern(P_ALT, line);
        pattern->kids = kids.v;
        pattern->nkids = (uint32_t)kids.n;
    }

    if (is_keyword(peek(reader), LXKW_without)) {
        return read_without(reader, pattern);
    }

    return pattern;
}


/* ============================================================
 * REFERENCES
 * ============================================================ */

/* A declared token kind, by its name: its index. */
static int read_kind_ref(Reader *reader) {
    SpecToken *token = peek(reader);
    char *name = read_name(reader);
    int kind = spec_find_kind(reader->spec, name);

    if (kind < 0) {
        fail_at(reader, token, "unknown token kind '%s'", name);
    }

    return kind;
}


/* A declared diagnostic, by its name: its index. */
static int read_diag_ref(Reader *reader) {
    SpecToken *token = peek(reader);
    char *name = read_name(reader);
    int diag = spec_find_diag(reader->spec, name);

    if (diag < 0) {
        fail_at(reader, token, "unknown diagnostic '%s'", name);
    }

    return diag;
}


/* What a part after a kind's dot names: a form of the kind, a flag of it, an entry of its table
   (the table of the same name). The three are one namespace (decl_token, decl_table), so a
   part names at most one. */
typedef enum {
    PART_FORM,
    PART_FLAG,
    PART_ENTRY,
} KindPart;


/* The text of a dotted name from `start` to its next dot or `end`, copied; *dot: that dot, or
   NULL at the end. */
static char *copy_to_dot(const char *start, const char *end, const char **dot) {
    *dot = memchr(start, '.', (size_t)(end - start));
    return xstrndup(start, (size_t)((*dot ? *dot : end) - start));
}


/* The kind a dotted token name begins with (`kind` of `kind.form.flag`): its index; *dot: the
   first dot, or NULL. */
static int find_dotted_kind(Reader *reader, const SpecToken *token, const char **dot) {
    char *kind_name = copy_to_dot(token->text, token->text + token->length, dot);
    int kind = spec_find_kind(reader->spec, kind_name);

    if (kind < 0) {
        fail_at(reader, token, "unknown token kind '%s'", kind_name);
    }

    return kind;
}


/* What `part` names in the token kind (`table`: the kind's table, or -1); *index: its index
   there. Fails at `token` when it names nothing. */
static KindPart find_kind_part(Reader *reader, const SpecToken *token, const TokenKind *kind,
                               int table, const char *part, int *index) {
    for (size_t form = 0; form < kind->forms.n; form++) {
        if (strcmp(kind->forms.v[form], part) == 0) {
            *index = (int)form;
            return PART_FORM;
        }
    }

    for (size_t flag = 0; flag < kind->flags.n; flag++) {
        if (strcmp(kind->flags.v[flag], part) == 0) {
            *index = (int)flag;
            return PART_FLAG;
        }
    }

    if (table >= 0) {
        const Table *kind_table = &reader->spec->tables.v[table];

        for (size_t entry = 0; entry < kind_table->entries.n; entry++) {
            if (strcmp(kind_table->entries.v[entry].key, part) == 0) {
                *index = (int)entry;
                return PART_ENTRY;
            }
        }
    }

    fail_at(reader, token, "'%s' is no form, flag or entry of %s", part, kind->name);
}


/* The parts a dotted token name writes after its kind (`kind.form.flag.entry`). */
typedef struct {
    int form;           /* -1: none written */
    uint32_t flags;
    int table;          /* the kind's table (the table of its name), or -1 */
    int entry;          /* an entry of `table`; -1: none written */
} KindParts;


/* The parts of the dotted name `token` after its kind's first dot, `dot` (NULL: none): at most
   one form and one entry, each flag once. */
static KindParts read_kind_parts(Reader *reader, const SpecToken *token, int kind_index,
                                 const char *dot) {
    const TokenKind *kind = &reader->spec->kinds.v[kind_index];
    const char *end = token->text + token->length;
    KindParts parts = { .form = -1, .table = spec_find_table(reader->spec, kind->name),
                        .entry = -1 };

    while (dot) {
        char *part = copy_to_dot(dot + 1, end, &dot);
        int index;

        switch (find_kind_part(reader, token, kind, parts.table, part, &index)) {

            case PART_FORM:
                write_once(reader, token, parts.form >= 0, "a form");
                parts.form = index;
                break;

            case PART_FLAG:
                write_once(reader, token, (parts.flags & (1u << index)) != 0, "a flag");
                parts.flags |= 1u << index;
                break;

            case PART_ENTRY:
                write_once(reader, token, parts.entry >= 0, "an entry");
                parts.entry = index;
                break;
        }
    }

    return parts;
}


/* After `prev is`: `nothing`, or `kind[.form|.flag|.entry]*`; only the parts written are
   compared. */
static TokenMatch read_token_match(Reader *reader) {
    SpecToken *token = next(reader);
    TokenMatch match = { .form = -1, .aux_table = -1, .aux = -1 };

    if (is_keyword(token, LXKW_nothing)) {
        match.nothing = true;
        return match;
    }

    if (token->kind != TOKEN_NAME) {
        fail_at(reader, token, "expected a token kind or `nothing`");
    }

    const char *dot;

    match.kind = find_dotted_kind(reader, token, &dot);

    KindParts parts = read_kind_parts(reader, token, match.kind, dot);

    match.form = parts.form;
    match.flags = parts.flags;

    if (parts.entry >= 0) {
        match.aux_table = parts.table;
        match.aux = parts.entry;
    }

    return match;
}


/* After `emit`, `region` or `as`: `kind[.form|.flag|.entry]*`, the token made (form 0 when none
   is written). */
static TokenSpec read_token_spec(Reader *reader) {
    SpecToken *token = next(reader);

    if (token->kind != TOKEN_NAME) {
        fail_at(reader, token, "expected a token kind");
    }

    TokenSpec made = { .aux_kind = AUX_NONE };
    const char *dot;

    made.kind = find_dotted_kind(reader, token, &dot);

    KindParts parts = read_kind_parts(reader, token, made.kind, dot);

    made.form = parts.form >= 0 ? parts.form : 0;
    made.flags = parts.flags;

    if (parts.entry >= 0) {
        made.aux_kind = AUX_FIXED;
        made.aux_table = parts.table;
        made.aux = parts.entry;
    }

    return made;
}


/* ============================================================
 * GUARDS
 * ============================================================ */

/* A new guard of the kind, at the line; it refers to nothing yet (ref -1). */
static Guard *new_guard(GKind kind, int line) {
    Guard *guard = xcalloc(1, sizeof *guard);

    guard->kind = kind;
    guard->line = line;
    guard->ref = -1;
    return guard;
}


static Guard *read_guard(Reader *reader);


/* `hex_value(capture)`: the number the capture's digits spell in hex. */
static Guard *read_hex_value(Reader *reader) {
    SpecToken *word = next(reader);

    expect_punct(reader, "(");

    Guard *guard = new_guard(G_HEX, word->line);

    guard->name = read_name(reader);
    expect_punct(reader, ")");
    return guard;
}


/* `is_scalar(G)`: whether the number G is a Unicode scalar value. */
static Guard *read_is_scalar(Reader *reader) {
    SpecToken *word = next(reader);

    expect_punct(reader, "(");

    Guard *guard = new_guard(G_IS_SCALAR, word->line);

    guard->a = read_guard(reader);
    expect_punct(reader, ")");
    return guard;
}


/* `before is P`, `after is P`: whether P matches right before the match, or right after. */
static Guard *read_before_or_after(Reader *reader) {
    SpecToken *word = next(reader);

    expect_keyword(reader, LXKW_is);

    Guard *guard = new_guard(is_keyword(word, LXKW_before) ? G_BEFORE : G_AFTER, word->line);

    guard->pattern = read_postfix(reader);
    return guard;
}


/* `prev is T` or `prev is (T | T …)`: whether the last significant token is one of them. */
static Guard *read_prev(Reader *reader) {
    SpecToken *word = next(reader);

    expect_keyword(reader, LXKW_is);

    Guard *guard = new_guard(G_PREV, word->line);

    if (is_punct(peek(reader), "(")) {
        next(reader);

        for (;;) {
            VPUSH(guard->prev, read_token_match(reader));

            if (!is_punct(peek(reader), "|")) {
                break;
            }

            next(reader);
        }

        expect_punct(reader, ")");
    } else {
        VPUSH(guard->prev, read_token_match(reader));
    }

    return guard;
}


/* `capture is P`: whether the capture's text is P. */
static Guard *read_capture_is(Reader *reader) {
    SpecToken *name = next(reader);

    next(reader); /* is */

    Guard *guard = new_guard(G_CAP_IS, name->line);

    guard->name = xstrndup(name->text, name->length);
    guard->pattern = read_postfix(reader);
    return guard;
}


/* A number. */
static Guard *read_number_guard(Reader *reader) {
    SpecToken *number = next(reader);
    Guard *guard = new_guard(G_INT, number->line);

    guard->value = number->value;
    return guard;
}


/* `#capture`: the capture's length. */
static Guard *read_length_guard(Reader *reader) {
    SpecToken *hash = next(reader);
    Guard *guard = new_guard(G_LEN, hash->line);

    guard->name = read_name(reader);
    return guard;
}


/* A plain name: a predicate, a parameter, a mark or a capture (the compiler decides). */
static Guard *read_name_guard(Reader *reader) {
    SpecToken *name = next(reader);
    Guard *guard = new_guard(G_NAME, name->line);

    guard->name = xstrndup(name->text, name->length);
    return guard;
}


/*
 * A guard atom: a number, `#capture` (its length), `hex_value(…)`, `hinted`, `is_scalar(…)`,
 * `( G )`, `before is`, `after is`, `prev is`, `capture is`, or a name (a predicate, a
 * parameter, a mark or a capture).
 */
static Guard *read_guard_atom(Reader *reader) {
    SpecToken *token = peek(reader);
    bool plain_name = token->kind == TOKEN_NAME && token->keyword < 0;

    if (token->kind == TOKEN_NUMBER) {
        return read_number_guard(reader);
    }

    if (is_punct(token, "#")) {
        return read_length_guard(reader);
    }

    if (is_keyword(token, LXKW_hex_value)) {
        return read_hex_value(reader);
    }

    /* The caller marked this place (msf_lexer_run_hinted). */
    if (is_keyword(token, LXKW_hinted)) {
        next(reader);
        return new_guard(G_HINTED, token->line);
    }

    if (is_keyword(token, LXKW_is_scalar)) {
        return read_is_scalar(reader);
    }

    if (is_punct(token, "(")) {
        next(reader);

        Guard *inner = read_guard(reader);

        expect_punct(reader, ")");
        return inner;
    }

    if (is_keyword(token, LXKW_before) || is_keyword(token, LXKW_after)) {
        return read_before_or_after(reader);
    }

    if (is_keyword(token, LXKW_prev)) {
        return read_prev(reader);
    }

    if (plain_name && is_keyword(peek_second(reader), LXKW_is)) {
        return read_capture_is(reader);
    }

    if (plain_name) {
        return read_name_guard(reader);
    }

    fail_at(reader, token,
            "expected a guard: before is, after is, prev is, a predicate, or ( … )");
}


/* An atom, and `op atom` when a comparison follows it. */
static Guard *read_guard_comparison(Reader *reader) {
    static const struct {
        const char *spelling;
        GKind kind;
    } comparisons[] = {
        { "!=", G_NE }, { "==", G_EQ }, { "<=", G_LE },
        { ">=", G_GE }, { "<", G_LT },  { ">", G_GT },
    };

    Guard *left = read_guard_atom(reader);
    SpecToken *token = peek(reader);

    for (size_t index = 0; index < sizeof comparisons / sizeof comparisons[0]; index++) {
        if (is_punct(token, comparisons[index].spelling)) {
            next(reader);

            Guard *comparison = new_guard(comparisons[index].kind, token->line);

            comparison->a = left;
            comparison->b = read_guard_atom(reader);
            return comparison;
        }
    }

    return left;
}


/* `not` (any number of them) before a comparison. */
static Guard *read_guard_negation(Reader *reader) {
    SpecToken *token = peek(reader);

    if (is_keyword(token, LXKW_not)) {
        next(reader);

        Guard *negation = new_guard(G_NOT, token->line);

        negation->a = read_guard_negation(reader);
        return negation;
    }

    return read_guard_comparison(reader);
}


/* Negations joined by `and`, left to right. */
static Guard *read_guard_conjunction(Reader *reader) {
    Guard *left = read_guard_negation(reader);

    while (is_keyword(peek(reader), LXKW_and)) {
        SpecToken *word = next(reader);
        Guard *conjunction = new_guard(G_AND, word->line);

        conjunction->a = left;
        conjunction->b = read_guard_negation(reader);
        left = conjunction;
    }

    return left;
}


/* A whole guard: conjunctions joined by `or`, left to right. */
static Guard *read_guard(Reader *reader) {
    Guard *left = read_guard_conjunction(reader);

    while (is_keyword(peek(reader), LXKW_or)) {
        SpecToken *word = next(reader);
        Guard *disjunction = new_guard(G_OR, word->line);

        disjunction->a = left;
        disjunction->b = read_guard_conjunction(reader);
        left = disjunction;
    }

    return left;
}


/* ============================================================
 * ACTIONS
 * ============================================================ */

/* After a position's base: `+n` or `-n`; 0 when neither is written. n is at most INT32_MAX
   (tokenize), so both fit an int. */
static int read_position_offset(Reader *reader) {
    if (!is_punct(peek(reader), "+") && !is_punct(peek(reader), "-")) {
        return 0;
    }

    bool minus = is_punct(next(reader), "-");
    SpecToken *number = next(reader);

    if (number->kind != TOKEN_NUMBER) {
        fail_at(reader, number, "expected a number");
    }

    return minus ? -(int)number->value : (int)number->value;
}


/* A position: `start`, `end`, `open`, `first(P)`, a capture or a mark; and its offset. */
static Position read_position(Reader *reader) {
    SpecToken *token = next(reader);
    Position position = {0};

    if (is_keyword(token, LXKW_start)) {
        position.base = POS_START;
    } else if (is_keyword(token, LXKW_end)) {
        position.base = POS_END;
    } else if (is_keyword(token, LXKW_open)) {
        position.base = POS_OPEN;
    } else if (is_keyword(token, LXKW_first)) {
        /* first(P): where P first matches inside the match */
        position.base = POS_FIRST;
        expect_punct(reader, "(");
        position.pattern = read_alternatives(reader);
        expect_punct(reader, ")");
    } else if (token->kind == TOKEN_NAME && token->keyword < 0) {
        /* a capture or a mark: the compiler decides */
        position.base = POS_CAP;
        position.name = xstrndup(token->text, token->length);
    } else {
        fail_at(reader, token,
                "expected a position: start, end, open, a capture, a mark, first(…)");
    }

    position.off = read_position_offset(reader);
    return position;
}


/* After `keyword=`: the variable of the `each keyword` rule (`variable`), whose keyword the
   token's entry becomes. */
static void read_keyword_field(Reader *reader, Action *action, const char *variable) {
    SpecToken *value = next(reader);
    bool is_variable = variable && value->kind == TOKEN_NAME &&
                       value->length == strlen(variable) &&
                       memcmp(value->text, variable, value->length) == 0;

    if (!is_variable) {
        fail_at(reader, value, "keyword= takes the variable of an `each keyword` rule");
    }

    action->token.aux_kind = AUX_FIXED;
    action->token.aux_table = MSF_LEXER_TABLE_KEYWORDS;
}


/* After `op=`: `lookup(TABLE)`, the entry of the table that the token's text spells. */
static void read_op_field(Reader *reader, Action *action, const SpecToken *field) {
    expect_keyword(reader, LXKW_lookup);
    expect_punct(reader, "(");

    char *table_name = read_name(reader);

    expect_punct(reader, ")");
    action->token.aux_kind = AUX_LOOKUP;
    action->token.aux_table = spec_find_table(reader->spec, table_name);

    if (action->token.aux_table < 0) {
        fail_at(reader, field, "unknown table '%s'", table_name);
    }
}


/* Whether `field` names the number the emitted kind carries (`value NAME` of its `token`). */
static bool is_value_field(Reader *reader, const Action *action, const SpecToken *field) {
    const char *value_name = reader->spec->kinds.v[action->token.kind].value_name;

    return field->keyword < 0 && value_name && strlen(value_name) == field->length &&
           memcmp(value_name, field->text, field->length) == 0;
}


/* One `field=value` of an emit, after its '=': keyword=, op=, form=, or the kind's number; each
   written once, and one entry of the three ways to write it (`.entry`, keyword=, op=). */
static void read_emit_field(Reader *reader, Action *action, const SpecToken *field,
                            const char *variable) {
    if (is_keyword(field, LXKW_keyword) || is_keyword(field, LXKW_op)) {
        write_once(reader, field, action->token.aux_kind != AUX_NONE,
                   "an entry (.entry, keyword=, op=)");
    }

    if (is_keyword(field, LXKW_keyword)) {
        read_keyword_field(reader, action, variable);
    } else if (is_keyword(field, LXKW_op)) {
        read_op_field(reader, action, field);
    } else if (is_keyword(field, LXKW_form)) {
        write_once(reader, field, action->form_table_name != NULL, "form=");
        action->form_table_name = read_name(reader); /* a `table`, resolved by the compiler */
    } else if (is_value_field(reader, action, field)) {
        write_once(reader, field, action->value != NULL, "the kind's value");
        action->value = read_guard_atom(reader); /* the kind's number: hashes=#h, hashes=h */
    } else {
        fail_at(reader, field, "the field '%.*s' is not supported yet", (int)field->length,
                field->text);
    }
}


/* After `emit`: the token, then `merge`, `empty` and `field=value` up to the end of the line,
   each written once. */
static void read_emit(Reader *reader, Action *action, const char *variable) {
    action->kind = A_EMIT;
    action->token = read_token_spec(reader);

    while (!peek(reader)->starts_line) {
        SpecToken *token = peek(reader);

        if (is_keyword(token, LXKW_merge)) {
            write_once(reader, token, action->merge, "merge");
            action->merge = true;
            next(reader);
        } else if (is_keyword(token, LXKW_empty)) {
            write_once(reader, token, action->empty, "empty");
            action->empty = true;
            next(reader);
        } else if (token->kind == TOKEN_NAME && is_punct(peek_second(reader), "=")) {
            SpecToken *field = next(reader);

            next(reader); /* '=' */
            read_emit_field(reader, action, field, variable);
        } else {
            break;
        }
    }
}


/* After `push MODE`: `(n, …)`, the mode's parameters (numbers), if written. */
static void read_push_arguments(Reader *reader, Action *action) {
    if (!is_punct(peek(reader), "(")) {
        return;
    }

    next(reader);

    for (;;) {
        VPUSH(action->args, read_guard_atom(reader));

        if (!is_punct(peek(reader), ",")) {
            break;
        }

        next(reader);
    }

    expect_punct(reader, ")");
}


/* After `push`: the mode and its arguments, then `open = POS` and `region T`, each written
   once. */
static void read_push(Reader *reader, Action *action) {
    action->kind = A_PUSH;
    action->mode_name = read_name(reader);
    read_push_arguments(reader, action);

    while (!peek(reader)->starts_line) {
        if (is_keyword(peek(reader), LXKW_open)) {
            write_once(reader, next(reader), action->has_open, "open=");
            expect_punct(reader, "=");
            action->has_open = true;
            action->open = read_position(reader);
        } else if (is_keyword(peek(reader), LXKW_region)) {
            write_once(reader, next(reader), action->region, "region");
            action->region = true;
            action->token = read_token_spec(reader);
        } else {
            break;
        }
    }
}


/* After `end`: `region`, then `as T` and `unterminated`, each written once. */
static void read_end_region(Reader *reader, Action *action) {
    expect_keyword(reader, LXKW_region);
    action->kind = A_END_REGION;

    while (!peek(reader)->starts_line) {
        if (is_keyword(peek(reader), LXKW_as)) {
            write_once(reader, next(reader), action->has_as, "as");
            action->has_as = true;
            action->token = read_token_spec(reader);
        } else if (is_keyword(peek(reader), LXKW_unterminated)) {
            write_once(reader, next(reader), action->unterminated, "unterminated");
            action->unterminated = true;
        } else if (is_keyword(peek(reader), LXKW_at)) {
            fail_at(reader, peek(reader), "`end region at` is not supported yet");
        } else {
            break;
        }
    }
}


/* After `diag`: the diagnostic, then `at POS` (else at the start) and `arg scalar(POS)`, each
   written once. */
static void read_diag_action(Reader *reader, Action *action) {
    bool has_at = false;

    action->kind = A_DIAG;
    action->diag = read_diag_ref(reader);
    action->at.base = POS_START;

    while (!peek(reader)->starts_line) {
        if (is_keyword(peek(reader), LXKW_at)) {
            write_once(reader, next(reader), has_at, "at");
            has_at = true;
            action->at = read_position(reader);
        } else if (is_keyword(peek(reader), LXKW_arg)) {
            /* arg scalar(POS): the scalar there */
            write_once(reader, next(reader), action->arg_kind != ARG_NONE, "arg");
            expect_keyword(reader, LXKW_scalar);
            expect_punct(reader, "(");
            action->arg_kind = ARG_SCALAR;
            action->arg_pos = read_position(reader);
            expect_punct(reader, ")");
        } else {
            break;
        }
    }
}


/* One action; `variable`: the variable of an `each keyword` rule, or NULL. */
static Action read_action(Reader *reader, const char *variable) {
    SpecToken *token = next(reader);
    Action action = { .form_table = -1 };

    if (is_keyword(token, LXKW_emit)) {
        read_emit(reader, &action, variable);
    } else if (is_keyword(token, LXKW_push)) {
        read_push(reader, &action);
    } else if (is_keyword(token, LXKW_pop)) {
        action.kind = A_POP;
    } else if (is_keyword(token, LXKW_rescan)) {
        action.kind = A_RESCAN;
    } else if (is_keyword(token, LXKW_continue)) {
        action.kind = A_CONTINUE;
    } else if (is_keyword(token, LXKW_end)) {
        read_end_region(reader, &action);
    } else if (is_keyword(token, LXKW_diag)) {
        read_diag_action(reader, &action);
    } else if (is_keyword(token, LXKW_mark)) {
        action.kind = A_MARK;
        action.mark_name = read_declared_name(reader, "mark");
    } else if (is_keyword(token, LXKW_drop)) {
        expect_keyword(reader, LXKW_held);
        action.kind = A_DROP_HELD;
    } else if (is_keyword(token, LXKW_check)) {
        /* check MARGIN */
        action.kind = A_CHECK;
        action.margin_name = read_name(reader);
    } else {
        fail_at(reader, token, "expected an action");
    }

    return action;
}


/* ============================================================
 * RULES AND MODES
 * ============================================================ */

/* An action, and `if G` after it on its line: the action runs only when G holds. */
static Action read_conditional_action(Reader *reader, const char *variable) {
    Action action = read_action(reader, variable);

    if (!peek(reader)->starts_line && is_keyword(peek(reader), LXKW_if)) {
        if (action.kind == A_RESCAN) {
            fail_at(reader, peek(reader), "rescan cannot have a condition");
        }
        next(reader);
        action.cond = read_guard(reader);
    }

    return action;
}


/* `-> action, action …` into the rule: a rule ends at the end of its line, or goes on after a
   ','. */
static void read_actions(Reader *reader, Rule *rule, const char *variable) {
    expect_punct(reader, "->");

    for (;;) {
        Action action = read_conditional_action(reader, variable);

        if (action.kind == A_RESCAN) {
            rule->rescan = true;
        }

        VPUSH(rule->actions, action);

        if (!is_punct(peek(reader), ",")) {
            if (!peek(reader)->starts_line) {
                fail_at(reader, peek(reader),
                        "expected ',' or the end of the line after the action");
            }
            break;
        }

        next(reader);
    }
}


/* What may stand between a rule's pattern and its `->`: `eager`, `fallback` and `cut_at P`, each
   written once, and any number of `when G` and `unless G` (all must hold). */
static void read_rule_modifiers(Reader *reader, Rule *rule) {
    for (;;) {
        SpecToken *token = peek(reader);

        if (is_keyword(token, LXKW_eager)) {
            write_once(reader, token, rule->eager, "eager");
            rule->eager = true;
            next(reader);
        } else if (is_keyword(token, LXKW_fallback)) {
            write_once(reader, token, rule->fallback, "fallback");
            rule->fallback = true;
            next(reader);
        } else if (is_keyword(token, LXKW_when) || is_keyword(token, LXKW_unless)) {
            next(reader);

            RuleGuard rule_guard = { .negate = is_keyword(token, LXKW_unless) };

            rule_guard.guard = read_guard(reader);
            VPUSH(rule->guards, rule_guard);
        } else if (is_keyword(token, LXKW_cut_at)) {
            write_once(reader, token, rule->cut != NULL, "cut_at");
            next(reader);
            rule->cut = read_postfix(reader);
        } else {
            return;
        }
    }
}


/* The rule as the mode's next item. */
static void add_rule_item(Mode *mode, Rule *rule) {
    ModeItem item = { .rule = rule, .line = rule->line };

    VPUSH(mode->items, item);
}


/*
 * A rule whose pattern is alternatives, `eof` among them, as two rules: the rule with the other
 * alternatives, then an eof rule with shared guards and actions. Whether there was an `eof`
 * alternative (if not, nothing is added). `eof` is one alternative at most: fails at `first`,
 * the rule's first token, on a second.
 */
static bool add_rule_split_at_eof(const Reader *reader, const SpecToken *first, Mode *mode,
                                  Rule *rule) {
    Pattern *alternatives = rule->pattern;
    VEC(Pattern *) rest = {0};
    bool has_eof = false;

    for (uint32_t index = 0; index < alternatives->nkids; index++) {
        if (alternatives->kids[index]->kind == P_EOF) {
            write_once(reader, first, has_eof, "an eof alternative");
            has_eof = true;
        } else {
            VPUSH(rest, alternatives->kids[index]);
        }
    }

    if (!has_eof) {
        return false;
    }

    Rule *eof_rule = xcalloc(1, sizeof *eof_rule);

    *eof_rule = *rule;
    eof_rule->is_eof = true;
    eof_rule->pattern = NULL;
    eof_rule->eager = false;
    eof_rule->fallback = false;
    eof_rule->cut = NULL;           /* at eof there is no match to cut */
    eof_rule->split_from = rule;

    if (rest.n == 1) {
        rule->pattern = rest.v[0];
    } else {
        alternatives->kids = rest.v;
        alternatives->nkids = (uint32_t)rest.n;
    }

    add_rule_item(mode, rule);
    add_rule_item(mode, eof_rule);
    return true;
}


/* The rule into the mode (`first`: its first token); a pattern that is `eof`, or has it as an
   alternative, makes an eof rule. */
static void add_rule(const Reader *reader, const SpecToken *first, Mode *mode, Rule *rule) {
    if (rule->pattern->kind == P_EOF) {
        if (rule->eager || rule->fallback) {
            fail_at(reader, first, "eager and fallback require a source alternative");
        }
        rule->is_eof = true;
        add_rule_item(mode, rule);
        return;
    }

    if (rule->pattern->kind == P_ALT && add_rule_split_at_eof(reader, first, mode, rule)) {
        return;
    }

    add_rule_item(mode, rule);
}


/* Which keywords an `each keyword` rule is made for. */
typedef enum {
    EVERY_KEYWORD,
    ONLY_CONTEXTUAL,        /* `when VAR is contextual` */
    ONLY_NOT_CONTEXTUAL,    /* `unless VAR is contextual` */
} KeywordFilter;


/* After `each keyword VAR`: `when VAR is contextual` or `unless VAR is contextual`, if
   written. */
static KeywordFilter read_keyword_filter(Reader *reader, const char *variable) {
    if (!is_keyword(peek(reader), LXKW_when) && !is_keyword(peek(reader), LXKW_unless)) {
        return EVERY_KEYWORD;
    }

    KeywordFilter filter = is_keyword(next(reader), LXKW_when) ? ONLY_CONTEXTUAL
                                                               : ONLY_NOT_CONTEXTUAL;
    char *name = read_name(reader);

    if (strcmp(name, variable) != 0) {
        fail_at(reader, peek(reader), "expected '%s'", variable);
    }

    expect_keyword(reader, LXKW_is);
    expect_keyword(reader, LXKW_contextual);
    return filter;
}


/* The `each keyword` rule made for one keyword: the template's actions copied (an emit with
   `keyword=` gets the keyword's id), and the keyword's spelling as its pattern. */
static Rule *keyword_rule(const Rule *template_rule, const Keyword *keyword) {
    Rule *rule = xcalloc(1, sizeof *rule);
    size_t actions_size = template_rule->actions.n * sizeof *template_rule->actions.v;

    *rule = *template_rule;
    rule->actions.v = xrealloc(NULL, actions_size);
    memcpy(rule->actions.v, template_rule->actions.v, actions_size);
    rule->actions.cap = template_rule->actions.n;

    for (size_t index = 0; index < rule->actions.n; index++) {
        Action *action = &rule->actions.v[index];

        if (action->kind == A_EMIT && action->token.aux_table == MSF_LEXER_TABLE_KEYWORDS) {
            action->token.aux = keyword->id;
        }
    }

    rule->pattern = new_pattern(P_LIT, template_rule->line);
    rule->pattern->bytes = (uint8_t *)keyword->spelling;
    rule->pattern->nbytes = (uint32_t)strlen(keyword->spelling);
    return rule;
}


/* `each keyword VAR [when|unless VAR is contextual] -> actions`: a rule for every keyword the
   filter lets through, in the order of the spec's keywords. */
static void read_each_keyword(Reader *reader, Mode *mode) {
    int line = next(reader)->line; /* each */

    expect_keyword(reader, LXKW_keyword);

    char *variable = read_declared_name(reader, "variable");
    KeywordFilter filter = read_keyword_filter(reader, variable);
    Rule template_rule = { .line = line };

    read_actions(reader, &template_rule, variable);

    for (size_t index = 0; index < reader->spec->keywords.n; index++) {
        const Keyword *keyword = &reader->spec->keywords.v[index];
        bool contextual = reader->spec->keyword_contextual.v[keyword->id];

        bool filtered_out = (filter == ONLY_CONTEXTUAL && !contextual) ||
                            (filter == ONLY_NOT_CONTEXTUAL && contextual);

        if (filtered_out) {
            continue;
        }

        add_rule_item(mode, keyword_rule(&template_rule, keyword));
    }
}


/* After `include`: the fragment, and `(NAME, …)`, the including mode's parameters passed on
   by name. */
static void read_include(Reader *reader, Mode *mode, int line) {
    ModeItem item = { .is_include = true, .include = read_name(reader), .line = line };

    if (is_punct(peek(reader), "(")) {
        next(reader);

        for (;;) {
            VPUSH(item.include_args, read_name(reader));

            if (!is_punct(peek(reader), ",")) {
                break;
            }

            next(reader);
        }

        expect_punct(reader, ")");
    }

    VPUSH(mode->items, item);
}


/* A rule: its pattern, its modifiers, `->` and its actions. */
static void read_rule(Reader *reader, Mode *mode) {
    const SpecToken *first = peek(reader);
    Rule *rule = xcalloc(1, sizeof *rule);

    rule->line = first->line;
    rule->pattern = read_alternatives(reader);
    read_rule_modifiers(reader, rule);
    read_actions(reader, rule, NULL);
    add_rule(reader, first, mode, rule);
}


/* A mode's items, up to the next declaration: `include`, `each keyword`, `hold diagnostics`
   (once), rules. */
static void read_mode_body(Reader *reader, Mode *mode) {
    while (!at_top(reader)) {
        SpecToken *token = peek(reader);

        if (is_keyword(token, LXKW_include)) {
            next(reader);
            read_include(reader, mode, token->line);
        } else if (is_keyword(token, LXKW_each)) {
            read_each_keyword(reader, mode);
        } else if (is_keyword(token, LXKW_hold)) {
            /* hold diagnostics: the frame below keeps them */
            write_once(reader, token, mode->holds, "hold diagnostics");
            next(reader);
            expect_keyword(reader, LXKW_diagnostics);
            mode->holds = true;
        } else {
            read_rule(reader, mode);
        }
    }
}


/* ============================================================
 * DECLARATIONS
 * ============================================================ */

/* The name of a class or pattern: a pattern refers to it, and there a word is a word. */
static char *read_definition_name(Reader *reader) {
    SpecToken *token = peek(reader);

    if (token->kind == TOKEN_NAME && token->keyword >= 0) {
        fail_at(reader, token,
                "'%.*s' is a word of the format (lx.lx); a class or pattern cannot have its name",
                (int)token->length, token->text);
    }

    return read_declared_name(reader, "class or pattern");
}


/* Whether a class or a pattern has the name: the two are one namespace, as a pattern names
   either. */
static bool is_class_or_pattern(const Spec *spec, const char *name) {
    return spec_find_class(spec, name) >= 0 || spec_find_pattern(spec, name) >= 0;
}


/* `class NAME = items …` (`line`: the declaration's). */
static void decl_class(Reader *reader, int line) {
    const SpecToken *name = peek(reader);
    ClassDef class_def = { .name = read_definition_name(reader) };

    declare_once(reader, name, "class or pattern", is_class_or_pattern(reader->spec,
                                                                       class_def.name));
    class_def.expr.line = line;
    expect_punct(reader, "=");
    read_class_expr(reader, &class_def.expr, false);
    VPUSH(reader->spec->classes, class_def);
}


/* `pattern NAME = P` */
static void decl_pattern(Reader *reader) {
    const SpecToken *name = peek(reader);
    PatternDef pattern_def = { .name = read_definition_name(reader) };

    declare_once(reader, name, "class or pattern", is_class_or_pattern(reader->spec,
                                                                       pattern_def.name));

    expect_punct(reader, "=");
    pattern_def.pattern = read_alternatives(reader);
    VPUSH(reader->spec->patterns, pattern_def);
}


/* Whether the name is a form or a flag of the kind (NULL: none declared), or an entry of its
   table (the table of the kind's name; NULL: none declared). */
static bool is_kind_member(const TokenKind *kind, const Table *table, const char *name) {
    if (kind && (in_names(kind->forms.v, kind->forms.n, name) ||
                 in_names(kind->flags.v, kind->flags.n, name))) {
        return true;
    }

    for (size_t entry = 0; table && entry < table->entries.n; entry++) {
        if (strcmp(table->entries.v[entry].key, name) == 0) {
            return true;
        }
    }

    return false;
}


/* A form, a flag or an entry of the kind `kind_name` is declared once: the three are one
   namespace (`kind.name` names one), checked whichever of the kind and its table comes first. */
static void declare_member_once(const Reader *reader, const SpecToken *token,
                                const char *kind_name, const TokenKind *kind, const Table *table,
                                const char *name) {
    if (is_kind_member(kind, table, name)) {
        fail_at(reader, token, "'%s' is declared twice in %s: a kind's forms, flags and table "
                "entries are one namespace", name, kind_name);
    }
}


/* `token NAME forms … flags … value NAME`, to the end of the line. NAME becomes part of a C
   name, PREFIXK_NAME (read_generated_name); a form or flag is declared once in the kind's
   namespace (declare_member_once), `value` written once. */
static void decl_token(Reader *reader) {
    Spec *spec = reader->spec;
    const SpecToken *name = peek(reader);
    TokenKind kind = { .name = read_generated_name(reader, "token kind"), .table = -1 };

    declare_once(reader, name, "token kind", spec_find_kind(spec, kind.name) >= 0);

    int table_index = spec_find_table(spec, kind.name);
    const Table *table = table_index >= 0 ? &spec->tables.v[table_index] : NULL;

    /* The list a name goes to: the one its last `forms` or `flags` began. */
    enum { LIST_NONE, LIST_FORMS, LIST_FLAGS } list = LIST_NONE;

    while (!peek(reader)->starts_line) {
        SpecToken *token = peek(reader);

        if (is_keyword(token, LXKW_forms)) {
            list = LIST_FORMS;
            next(reader);
        } else if (is_keyword(token, LXKW_flags)) {
            list = LIST_FLAGS;
            next(reader);
        } else if (is_keyword(token, LXKW_value)) {
            write_once(reader, token, kind.value_name != NULL, "value");
            next(reader);
            kind.value_name = read_declared_name(reader, "value");
            list = LIST_NONE;
        } else if (list == LIST_FORMS || list == LIST_FLAGS) {
            char *member = read_declared_name(reader, list == LIST_FORMS ? "form" : "flag");

            declare_member_once(reader, token, kind.name, &kind, table, member);

            if (list == LIST_FORMS) {
                VPUSH(kind.forms, member);
            } else {
                VPUSH(kind.flags, member);
            }
        } else {
            fail_at(reader, token, "expected forms or flags");
        }
    }

    if (kind.flags.n > 32) {
        fail_at(reader, peek(reader), "at most 32 flags");
    }

    VPUSH(reader->spec->kinds, kind);
}


/* Whether the kind is listed in `trivia` already. */
static bool is_trivia_kind(const Spec *spec, int kind) {
    for (size_t index = 0; index < spec->trivia.n; index++) {
        if (spec->trivia.v[index] == kind) {
            return true;
        }
    }

    return false;
}


/* `trivia KIND, KIND …`; a kind is written once, in any of the `trivia` lines. */
static void decl_trivia(Reader *reader) {
    for (;;) {
        const SpecToken *token = peek(reader);
        int kind = read_kind_ref(reader);

        write_once(reader, token, is_trivia_kind(reader->spec, kind), "a kind in trivia");
        VPUSH(reader->spec->trivia, kind);

        if (!is_punct(peek(reader), ",")) {
            break;
        }

        next(reader);
    }
}


/* Whether the kind has a `leading_newline` rule already. */
static bool has_lead_rule(const Spec *spec, int kind) {
    for (size_t index = 0; index < spec->leading.n; index++) {
        if (spec->leading.v[index].kind == kind) {
            return true;
        }
    }

    return false;
}


/* `leading_newline after KIND [containing P], …`: the token after trivia of KIND (that
   contains P) starts a line. A kind is written once, in any of the `leading_newline` lines
   (`containing (P | Q)` says both P and Q). */
static void decl_leading_newline(Reader *reader) {
    expect_keyword(reader, LXKW_after);

    for (;;) {
        const SpecToken *token = peek(reader);
        LeadRule lead_rule = { .kind = read_kind_ref(reader) };

        write_once(reader, token, has_lead_rule(reader->spec, lead_rule.kind),
                   "a kind in leading_newline");

        if (is_keyword(peek(reader), LXKW_containing)) {
            next(reader);
            lead_rule.containing = read_alternatives(reader);
        }

        VPUSH(reader->spec->leading, lead_rule);

        if (!is_punct(peek(reader), ",")) {
            break;
        }

        next(reader);
    }
}


/* The id of the keyword declared as the word (Spec.keyword_ids, each declared once); -1:
   none. */
static int find_keyword_id(const Spec *spec, const char *word) {
    for (size_t index = 0; index < spec->keyword_ids.n; index++) {
        if (strcmp(spec->keyword_ids.v[index], word) == 0) {
            return (int)index;
        }
    }

    return -1;
}


/* Whether the spelling is a keyword's already: a word's, or another spelling's (Spec.keywords). */
static bool is_keyword_spelling(const Spec *spec, const char *spelling) {
    for (size_t index = 0; index < spec->keywords.n; index++) {
        if (strcmp(spec->keywords.v[index].spelling, spelling) == 0) {
            return true;
        }
    }

    return false;
}


/* After `SPELLING =` in `keywords`: the keyword it is another spelling of, one declared
   before. */
static void read_keyword_alias(Reader *reader, char *spelling) {
    Spec *spec = reader->spec;
    SpecToken *token = peek(reader);
    char *target = read_name(reader);
    int id = find_keyword_id(spec, target);

    if (id < 0) {
        fail_at(reader, token, "unknown keyword '%s'", target);
    }

    Keyword keyword = { spelling, id };

    VPUSH(spec->keywords, keyword);
}


/* `keywords WORD … SPELLING = WORD …`, to the next declaration: a word is a new keyword (it
   becomes part of a C name, PREFIXKW_WORD: check_generated_name), a `SPELLING = WORD` another
   spelling of one. A spelling is declared once, in any of the `keywords` blocks. */
static void decl_keywords(Reader *reader) {
    Spec *spec = reader->spec;

    while (!at_top(reader)) {
        const SpecToken *token = peek(reader);
        char *spelling = read_name(reader);

        declare_once(reader, token, "keyword", is_keyword_spelling(spec, spelling));

        if (is_punct(peek(reader), "=")) {
            next(reader);
            read_keyword_alias(reader, spelling);
            continue;
        }

        check_generated_name(reader, token, "keyword", spelling);

        Keyword keyword = { spelling, (int)spec->keyword_ids.n };

        VPUSH(spec->keyword_ids, spelling);
        VPUSH(spec->keyword_contextual, false);
        VPUSH(spec->keywords, keyword);
    }
}


/* `contextual WORD …`, to the end of the line: keywords declared before, marked contextual;
   each written once, in any of the `contextual` lines. */
static void decl_contextual(Reader *reader) {
    Spec *spec = reader->spec;

    while (!peek(reader)->starts_line) {
        SpecToken *token = peek(reader);
        char *spelling = read_name(reader);
        int id = find_keyword_id(spec, spelling);

        if (id < 0) {
            fail_at(reader, token, "unknown keyword '%s'", spelling);
        }

        write_once(reader, token, spec->keyword_contextual.v[id], "a contextual keyword");
        spec->keyword_contextual.v[id] = true;
    }
}


/* `operators` or `punct` (`word`, the table's name): `KEY 'spelling'` entries, to the next
   declaration. The table is declared once; a key is declared once in the namespace of the kind
   of the table's name (declare_member_once). */
static void decl_table(Reader *reader, const SpecToken *word) {
    Spec *spec = reader->spec;
    Table table = { .name = xstrndup(word->text, word->length) };

    declare_once(reader, word, "table", spec_find_table(spec, table.name) >= 0);

    int kind_index = spec_find_kind(spec, table.name);
    const TokenKind *kind = kind_index >= 0 ? &spec->kinds.v[kind_index] : NULL;

    while (!at_top(reader)) {
        const SpecToken *key = peek(reader);
        TableEntry entry = { .key = read_declared_name(reader, "table entry") };

        declare_member_once(reader, key, table.name, kind, &table, entry.key);

        SpecToken *token = next(reader);

        if (token->kind != TOKEN_STRING) {
            fail_at(reader, token, "expected a spelling");
        }

        entry.spelling = xstrndup(token->text, token->length);
        VPUSH(table.entries, entry);
    }

    VPUSH(reader->spec->tables, table);
}


/* A diagnostic's message: a string, joined with the strings after it on its line. Quotes take
   no escapes, so a message with both quote characters is written in pieces: "use '" '"' "'" */
static char *read_message(Reader *reader) {
    SpecToken *token = next(reader);

    if (token->kind != TOKEN_STRING) {
        fail_at(reader, token, "expected the message");
    }

    VEC(char) message = {0};

    for (;;) {
        for (uint32_t index = 0; index < token->length; index++) {
            VPUSH(message, token->text[index]);
        }

        if (peek(reader)->kind != TOKEN_STRING || peek(reader)->starts_line) {
            break;
        }

        token = next(reader);
    }

    VPUSH(message, '\0');
    return message.v;
}


/* `diag NAME error|warning "message"`; NAME becomes part of a C name, PREFIXD_NAME
   (read_generated_name), and is declared once. */
static void decl_diag(Reader *reader) {
    const SpecToken *name = peek(reader);
    DiagDef diag = { .name = read_generated_name(reader, "diagnostic") };

    declare_once(reader, name, "diagnostic", spec_find_diag(reader->spec, diag.name) >= 0);

    SpecToken *severity = next(reader);

    if (is_keyword(severity, LXKW_warning)) {
        diag.warning = true;
    } else if (!is_keyword(severity, LXKW_error)) {
        fail_at(reader, severity, "expected error or warning");
    }

    diag.message = read_message(reader);
    const char *placeholder = strstr(diag.message, "{arg}");
    if (placeholder != NULL) {
        if (strstr(placeholder + sizeof "{arg}" - 1, "{arg}") != NULL) {
            fail_at(reader, name, "a diagnostic can have at most one {arg}");
        }
        if (placeholder - diag.message >= INT_MAX) {
            fail_at(reader, name, "diagnostic text before {arg} is too long");
        }
        diag.arg_at = (uint32_t)(placeholder - diag.message) + 1;
    }
    VPUSH(reader->spec->diags, diag);
}


/* After `mode NAME` or `rules NAME`: `(NAME, …)`, the mode's parameters, if written, each
   declared once (at most MSF_LEXER_MAX_PARAMS; `word`: the declaration's word, where that error
   is said). */
static void read_mode_params(Reader *reader, Mode *mode, const SpecToken *word) {
    if (!is_punct(peek(reader), "(")) {
        return;
    }

    next(reader);

    for (;;) {
        const SpecToken *name = peek(reader);
        char *param = read_declared_name(reader, "mode parameter");

        declare_once(reader, name, "mode parameter", in_names(mode->params.v, mode->params.n,
                                                              param));
        VPUSH(mode->params, param);

        if (!is_punct(peek(reader), ",")) {
            break;
        }

        next(reader);
    }

    expect_punct(reader, ")");

    if (mode->params.n > MSF_LEXER_MAX_PARAMS) {
        fail_at(reader, word, "at most %d mode parameters", MSF_LEXER_MAX_PARAMS);
    }
}


/* `mode NAME(params)`, or `rules NAME(params)` (a fragment, only included): then its body. A
   mode and a fragment are one namespace (`push` and `include` find either). */
static void decl_mode(Reader *reader, const SpecToken *word) {
    const SpecToken *name = peek(reader);
    Mode mode = {
        .name = read_declared_name(reader, is_keyword(word, LXKW_rules) ? "rules" : "mode"),
        .fragment = is_keyword(word, LXKW_rules),
        .line = word->line,
        .plain = -1,
    };

    declare_once(reader, name, "mode or rules", spec_find_mode(reader->spec, mode.name) >= 0);

    read_mode_params(reader, &mode, word);
    read_mode_body(reader, &mode);
    VPUSH(reader->spec->modes, mode);
}


/* `predicate NAME = G` (`line`: the declaration's). */
static void decl_predicate(Reader *reader, int line) {
    const SpecToken *name = peek(reader);
    PredicateDef predicate = { .name = read_declared_name(reader, "predicate"), .line = line };

    declare_once(reader, name, "predicate", spec_find_predicate(reader->spec,
                                                                predicate.name) >= 0);

    expect_punct(reader, "=");
    predicate.guard = read_guard(reader);
    VPUSH(reader->spec->predicates, predicate);
}


/* `table NAME`, then rows `G -> VALUE` or `else -> VALUE`, to the next declaration (`line`:
   the declaration's). `else` is the last row: one after it would never be read. */
static void decl_decision_table(Reader *reader, int line) {
    const SpecToken *name = peek(reader);
    DecisionTable table = { .name = read_declared_name(reader, "decision table"), .line = line };
    bool has_else = false;

    declare_once(reader, name, "decision table", spec_find_decision_table(reader->spec,
                                                                         table.name) >= 0);

    while (!at_top(reader)) {
        TableRow row = {0};

        if (has_else) {
            fail_at(reader, peek(reader), "a row after else is never read");
        }

        if (is_keyword(peek(reader), LXKW_else)) {
            next(reader);
            has_else = true;
        } else {
            row.guard = read_guard(reader);
        }

        expect_punct(reader, "->");
        row.value = read_name(reader);
        VPUSH(table.rows, row);
    }

    VPUSH(reader->spec->decision_tables, table);
}


/* After `differ`: `P diag D lines D2`, what a checked line that differs at P is reported as. */
static MarginRow read_margin_row(Reader *reader) {
    MarginRow row = { .pattern = read_alternatives(reader) };

    expect_keyword(reader, LXKW_diag);
    row.diag = read_diag_ref(reader);
    expect_keyword(reader, LXKW_lines);
    row.diag_lines = read_diag_ref(reader);
    return row;
}


/*
 * margin NAME = P
 *   after P                      (optional: what a checked line begins after)
 *   closer diag D
 *   differ P diag D lines D2     (one row per pattern; the first that matches)
 *
 * `line`: the declaration's. `after` and `closer` are written once.
 */
static void decl_margin(Reader *reader, int line) {
    const SpecToken *name = peek(reader);
    MarginDef margin = { .name = read_declared_name(reader, "margin"), .closer = -1, .line = line };

    declare_once(reader, name, "margin", spec_find_margin(reader->spec, margin.name) >= 0);
    expect_punct(reader, "=");
    margin.pattern = read_alternatives(reader);

    while (!at_top(reader)) {
        SpecToken *word = next(reader);

        if (is_keyword(word, LXKW_closer)) {
            write_once(reader, word, margin.closer >= 0, "closer");
            expect_keyword(reader, LXKW_diag);
            margin.closer = read_diag_ref(reader);
        } else if (is_keyword(word, LXKW_after)) {
            write_once(reader, word, margin.after != NULL, "after");
            margin.after = read_alternatives(reader);
        } else if (is_keyword(word, LXKW_differ)) {
            MarginRow row = read_margin_row(reader);

            VPUSH(margin.rows, row);
        } else {
            fail_at(reader, word, "expected after, closer or differ");
        }
    }

    if (margin.closer < 0 || !margin.rows.n) {
        fail_at(reader, peek(reader), "margin %s needs a closer row and at least one differ row",
                margin.name);
    }

    VPUSH(reader->spec->margins, margin);
}


/* ============================================================
 * THE FILE
 * ============================================================ */

/* One declaration, after its word (taken). */
static void read_declaration(Reader *reader, const SpecToken *word) {
    if (is_keyword(word, LXKW_class)) {
        decl_class(reader, word->line);
    } else if (is_keyword(word, LXKW_pattern)) {
        decl_pattern(reader);
    } else if (is_keyword(word, LXKW_lines)) {
        write_once(reader, word, reader->spec->lines != NULL, "lines");
        reader->spec->lines = read_alternatives(reader);
    } else if (is_keyword(word, LXKW_token)) {
        decl_token(reader);
    } else if (is_keyword(word, LXKW_trivia)) {
        decl_trivia(reader);
    } else if (is_keyword(word, LXKW_leading_newline)) {
        decl_leading_newline(reader);
    } else if (is_keyword(word, LXKW_keywords)) {
        decl_keywords(reader);
    } else if (is_keyword(word, LXKW_contextual)) {
        decl_contextual(reader);
    } else if (is_keyword(word, LXKW_operators) || is_keyword(word, LXKW_punct)) {
        decl_table(reader, word);
    } else if (is_keyword(word, LXKW_diag)) {
        decl_diag(reader);
    } else if (is_keyword(word, LXKW_mode) || is_keyword(word, LXKW_rules)) {
        decl_mode(reader, word);
    } else if (is_keyword(word, LXKW_predicate)) {
        decl_predicate(reader, word->line);
    } else if (is_keyword(word, LXKW_table)) {
        decl_decision_table(reader, word->line);
    } else if (is_keyword(word, LXKW_margin)) {
        decl_margin(reader, word->line);
    } else {
        fail_at(reader, word, "unknown declaration");
    }
}


/* The declarations, each beginning with its word at the start of a line. */
void spec_parse(Spec *spec, const char *file, const char *text) {
    memset(spec, 0, sizeof *spec);
    spec->file = file;

    Reader reader = { .spec = spec, .file = file };

    tokenize(&reader, text);

    while (peek(&reader)->kind != TOKEN_END) {
        SpecToken *word = peek(&reader);

        if (!at_top(&reader) || word->kind != TOKEN_NAME) {
            fail_at(&reader, word, "expected a declaration at the start of a line");
        }

        next(&reader);
        read_declaration(&reader, word);
    }

    free(reader.tokens.v);
}


/* ============================================================
 * LOOKUPS
 * ============================================================ */

int spec_find_class(const Spec *spec, const char *name) {
    for (size_t index = 0; index < spec->classes.n; index++) {
        if (strcmp(spec->classes.v[index].name, name) == 0) {
            return (int)index;
        }
    }

    return -1;
}


int spec_find_pattern(const Spec *spec, const char *name) {
    for (size_t index = 0; index < spec->patterns.n; index++) {
        if (strcmp(spec->patterns.v[index].name, name) == 0) {
            return (int)index;
        }
    }

    return -1;
}



int spec_find_kind(const Spec *spec, const char *name) {
    for (size_t index = 0; index < spec->kinds.n; index++) {
        if (strcmp(spec->kinds.v[index].name, name) == 0) {
            return (int)index;
        }
    }

    return -1;
}


int spec_find_mode(const Spec *spec, const char *name) {
    for (size_t index = 0; index < spec->modes.n; index++) {
        if (strcmp(spec->modes.v[index].name, name) == 0) {
            return (int)index;
        }
    }

    return -1;
}


int spec_find_table(const Spec *spec, const char *name) {
    for (size_t index = 0; index < spec->tables.n; index++) {
        if (strcmp(spec->tables.v[index].name, name) == 0) {
            return (int)index;
        }
    }

    return -1;
}


int spec_find_diag(const Spec *spec, const char *name) {
    for (size_t index = 0; index < spec->diags.n; index++) {
        if (strcmp(spec->diags.v[index].name, name) == 0) {
            return (int)index;
        }
    }

    return -1;
}


int spec_find_predicate(const Spec *spec, const char *name) {
    for (size_t index = 0; index < spec->predicates.n; index++) {
        if (strcmp(spec->predicates.v[index].name, name) == 0) {
            return (int)index;
        }
    }

    return -1;
}


int spec_find_decision_table(const Spec *spec, const char *name) {
    for (size_t index = 0; index < spec->decision_tables.n; index++) {
        if (strcmp(spec->decision_tables.v[index].name, name) == 0) {
            return (int)index;
        }
    }

    return -1;
}


int spec_find_margin(const Spec *spec, const char *name) {
    for (size_t index = 0; index < spec->margins.n; index++) {
        if (strcmp(spec->margins.v[index].name, name) == 0) {
            return (int)index;
        }
    }

    return -1;
}
