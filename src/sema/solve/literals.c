/*
 * literals.c
 *
 * Each literal's value (MSF_SEMA_DECISIONS: sema.h MsfSemaLiteralValue), read once everything is
 * solved, as its `literal` rule says to read it:
 *
 *   numbers  `digits SEP radix PREFIX BASE …`: the text, the separator dropped, its digits in the
 *            base of its prefix (none: ten); a rule of digits and no radix: a float, as C's strtod
 *            reads one (decimal, or hex with a `p` exponent); `negates`: the negation of its token
 *            kid's (`-5`)
 *   spelled  `spelled 'true' 'false' values "1" "0"`: the value of its token's spelling, an integer
 *   texts    `text K F`: its tokens of kind K in order (an escape, of form F: the scalar the lexer
 *            read, as UTF-8), and between them each interpolation (its node); `margin K F "s"`: a
 *            text whose begin token (of kind K) has flag F loses, from each line, the closing
 *            line's leading space, and its last line break; a line ending in `s` is joined to
 *            the next
 *
 * With its value, a literal's record names the initializer its type makes it with (`literal …
 * inits`: `init(integerLiteral:)`) and, for a text with interpolations, the type that makes it and
 * that type's member the text parts are appended with. The solver types a literal without choosing
 * its initializer, so these are found here among the type's members (one_labeled_member), by a
 * preference of this file's own.
 *
 * The literal's type is the solver's (Solver.of_node); the type that makes an interpolated text
 * was noted by visit.c (Solver.interpolated). keep_literals owns the three result arrays it fills
 * (MsfSemaResult.literals, string_parts, literal_text).
 */

#include "internal.h"

#include <errno.h>
#include <math.h>


/* The room for a number's text, its separators dropped. A text that fills it is taken to be cut:
   its value is not known. */
enum { MAX_NUMBER_TEXT = 512 };

/* The room for a multiline text's continuation (`\`, a raw text's `\#`, one `#` per delimiter). A
   longer one leaves the text not read (continuation_of). */
enum { MAX_CONTINUATION = 64 };


/* The result arrays keep_literals fills: the values, the text parts and the texts' bytes. */
typedef struct {
    MsfSemaLiteralValue *values;
    size_t nvalues, cvalues;
    MsfSemaStringPart *parts;
    size_t nparts, cparts;
    char *text;
    size_t ntext, ctext;
    bool out_of_memory;
} LiteralResults;


static void add_text(LiteralResults *results, const void *bytes, size_t length) {
    MAKE_ROOM_FOR(results, results->text, results->ntext, results->ctext, length);
    if (results->out_of_memory) {
        return;
    }
    memcpy(results->text + results->ntext, bytes, length);
    results->ntext += length;
}


/* A scalar as UTF-8, clamped to U+FFFD if out of Unicode scalar range or surrogate. */
static void add_scalar(LiteralResults *results, uint32_t scalar) {
    if (scalar > 0x10FFFF || (scalar >= 0xD800 && scalar <= 0xDFFF)) {
        scalar = 0xFFFD;
    }
    uint8_t bytes[4];
    size_t length = scalar < 0x80 ? 1 : scalar < 0x800 ? 2 : scalar < 0x10000 ? 3 : 4;

    if (length == 1) {
        bytes[0] = (uint8_t)scalar;
    } else if (length == 2) {
        bytes[0] = (uint8_t)(0xC0 | scalar >> 6), bytes[1] = (uint8_t)(0x80 | (scalar & 0x3F));
    } else if (length == 3) {
        bytes[0] = (uint8_t)(0xE0 | scalar >> 12), bytes[1] = (uint8_t)(0x80 | (scalar >> 6 & 0x3F)),
        bytes[2] = (uint8_t)(0x80 | (scalar & 0x3F));
    } else {
        bytes[0] = (uint8_t)(0xF0 | scalar >> 18), bytes[1] = (uint8_t)(0x80 | (scalar >> 12 & 0x3F)),
        bytes[2] = (uint8_t)(0x80 | (scalar >> 6 & 0x3F)), bytes[3] = (uint8_t)(0x80 | (scalar & 0x3F));
    }
    add_text(results, bytes, length);
}


/* ── Numbers ───────────────────────────────────────────────────────────── */

/*
 * The text of a number token without the rule's separator (`digits "_"`: `1_000` is `1000`), into
 * text (room bytes, room > 0), terminated; its length. At most room - 1 bytes are copied: a text
 * of that length may have been cut.
 */
static size_t number_text(
    const Bind *bind, const MsfSemaLiteral *rule, const MsfLexerToken *token, char *text, size_t room
) {
    const MsfSemaTables *rules = bind->rules;
    const uint32_t *separator = &rules->spellings[2 * rule->digits.at];
    size_t length = 0;

    for (uint32_t i = 0; i < token->len && length + 1 < room; i++) {
        const uint8_t *at = bind->src + token->pos + i;
        if (separator[1] && i + separator[1] <= token->len &&
            !memcmp(at, rules->text + separator[0], separator[1])) {
            i += separator[1] - 1;
            continue;
        }
        text[length++] = (char)*at;
    }
    text[length] = 0;
    return length;
}


/*
 * The base of a number's text by the rule's `radix` pairs (`"0x" "16"`): the first pair whose
 * prefix the text starts with; *digits is then the text after it. Ten when none does (*digits
 * the whole text).
 */
static int number_base(
    const MsfSemaTables *rules,
    const MsfSemaLiteral *rule,
    const char *text,
    size_t length,
    const char **digits
) {
    *digits = text;
    uint32_t rule_idx = (uint32_t)(rule - rules->literals);
    uint32_t base_off = rules->literal_radix_offs[rule_idx];
    for (uint32_t i = 0; i + 1 < rule->radix.n; i += 2) {
        const uint32_t *prefix = &rules->spellings[2 * (rule->radix.at + i)];
        if (prefix[1] <= length && !memcmp(text, rules->text + prefix[0], prefix[1])) {
            *digits = text + prefix[1];
            return (int)rules->literal_radix_bases[base_off + i / 2];
        }
    }
    return 10;
}


/*
 * The number a token is as its rule reads it, into the value: a rule of no `radix` reads a float
 * (strtod: its value, overflow when out of a double's range), one with `radix` an integer
 * (strtoull in the base its prefix says: its magnitude, overflow past 64 bits). Not known when the
 * text was too long to keep, or an integer's digits are none or not all read.
 */
static void read_number(
    const Bind *bind, const MsfSemaLiteral *rule, const MsfLexerToken *token, MsfSemaLiteralValue *value
) {
    char text[MAX_NUMBER_TEXT];
    size_t length = number_text(bind, rule, token, text, sizeof text);
    value->known = length + 1 < sizeof text;

    if (!rule->radix.n) {
        int saved_errno = errno;
        char *end;
        errno = 0;
        value->value = strtod(text, &end);
        value->overflow = errno == ERANGE && isinf(value->value);
        errno = saved_errno;
        value->known &= *text && !*end;
        return;
    }

    value->integer = true;
    const char *digits;
    int base = number_base(bind->rules, rule, text, length, &digits);

    int saved_errno = errno;
    errno = 0;
    char *end;
    value->magnitude = strtoull(digits, &end, base);
    value->overflow = errno == ERANGE;
    errno = saved_errno;
    value->known &= *digits && !*end;
    value->value = (double)value->magnitude;
}


/* The first token of a leaf kid of the token kind (a `negates` rule's: `-5`'s 5); UINT32_MAX none. */
static uint32_t token_kid(const Bind *bind, const MsfParserNode *literal, int16_t kind) {
    for (uint32_t i = 0; i < literal->nkids; i++) {
        const MsfParserNode *kid_node = node(bind, kid(bind, literal, i));
        if (kid_node->kind == MSF_PARSER_LEAF && bind->tokens[kid_node->first].kind == (uint16_t)kind) {
            return kid_node->first;
        }
    }
    return UINT32_MAX;
}


/* The literal rule of a token kind (`literal int_lit …`), matching `spelled` when given; NULL none. */
static const MsfSemaLiteral *token_rule(
    const Bind *bind,
    int16_t kind,
    const MsfLexerToken *token
) {
    for (int32_t idx = msf_sema_chain_first(&bind->rules->by_literal_token, kind);
         idx >= 0;
         idx = bind->rules->by_literal_token.next[idx]) {
        const MsfSemaLiteral *lit = &bind->rules->literals[idx];
        if (!lit->spelled.n || (token != NULL && spelled_as(bind, token, lit->spelled))) {
            return lit;
        }
    }
    return NULL;
}


/* ── Texts ─────────────────────────────────────────────────────────────── */

/*
 * A line continuation at `bytes` (up to `end`): the rule's `continuation` marker, optional
 * horizontal whitespace (` ` / `\t`), and a line break (`\n`, `\r\n`, or `\r`). Returns the
 * byte count to skip, or 0 when `bytes` does not start a continuation.
 */
static size_t continuation_span(
    const uint8_t *bytes, const uint8_t *end, const uint8_t *continuation, uint32_t ncontinuation
) {
    if (!ncontinuation || (size_t)(end - bytes) <= ncontinuation ||
        memcmp(bytes, continuation, ncontinuation) != 0) {
        return 0;
    }
    const uint8_t *cursor = bytes + ncontinuation;
    while (cursor < end && (*cursor == ' ' || *cursor == '\t')) {
        cursor++;
    }
    if (cursor >= end) {
        return 0;
    }
    if (*cursor == '\n') {
        return (size_t)(cursor + 1 - bytes);
    }
    if (*cursor == '\r') {
        cursor++;
        if (cursor < end && *cursor == '\n') {
            cursor++;
        }
        return (size_t)(cursor - bytes);
    }
    return 0;
}


/*
 * A raw text token's bytes as a multiline text keeps them: where a line begins, its margin is
 * dropped when it starts with it; a line ending in the continuation (with optional trailing
 * horizontal whitespace before the line break) is joined to the next (the continuation, trailing
 * spaces, and line break dropped). *line_start says a line begins at the first byte (the source's
 * last byte was a line break; the begin token ends one), and is left saying it of the byte after
 * the last.
 */
static void add_lines(
    LiteralResults *results,
    const uint8_t *bytes,
    uint32_t length,
    const uint8_t *margin,
    uint32_t nmargin,
    const uint8_t *continuation,
    uint32_t ncontinuation,
    bool *line_start
) {
    const uint8_t *end = bytes + length;
    while (bytes < end) {
        if (*line_start && (size_t)(end - bytes) >= nmargin && !memcmp(bytes, margin, nmargin)) {
            bytes += nmargin;
        }
        *line_start = false;
        if (bytes >= end) {
            break;
        }

        size_t skip = continuation_span(bytes, end, continuation, ncontinuation);
        if (skip) {
            bytes += skip;
            *line_start = true;
            continue;
        }

        uint8_t byte = *bytes++;
        add_text(results, &byte, 1);
        *line_start = byte == '\n';
    }
}


/*
 * A multiline text's margin: the bytes of its last raw token after that token's last line break
 * (the closing line's leading space); its length. *margin_token is that token, *dropped the bytes
 * of it from that line break on (the last line break and the closing line go). 0 when there is
 * none: no text token, the last one an escape or with no line break (*margin_token UINT32_MAX).
 */
static uint32_t margin_of(
    const Bind *bind,
    const MsfSemaLiteral *rule,
    const MsfParserNode *literal,
    uint32_t *margin_token,
    uint32_t *dropped
) {
    *margin_token = UINT32_MAX, *dropped = 0;
    for (uint32_t i = literal->nkids; i-- > 0;) {
        const MsfParserNode *kid_node = node(bind, kid(bind, literal, i));
        const MsfLexerToken *token =
            kid_node->kind == MSF_PARSER_LEAF ? &bind->tokens[kid_node->first] : NULL;
        if (!token || token->kind != (uint16_t)rule->text_kind) {
            continue;
        }
        if (token->form == (uint16_t)rule->text_escape) {
            return 0;
        }

        const uint8_t *bytes = bind->src + token->pos;
        uint32_t after_break = token->len;
        while (after_break > 0 && bytes[after_break - 1] != '\n') {
            after_break--;
        }
        if (!after_break) {
            return 0;
        }
        *margin_token = kid_node->first;
        uint32_t break_len = after_break >= 2 && bytes[after_break - 2] == '\r' ? 2 : 1;
        *dropped = token->len - after_break + break_len;
        return token->len - after_break;
    }
    return 0;
}


/*
 * A multiline text's continuation (MsfSemaLiteral.continuation), into text (room bytes): its first
 * spelling, then its second as many times as the begin token's value (a raw text's delimiter:
 * `\#`); its length. 0 when the rule has none, and also when the first spelling alone is longer
 * than room (the text is then read as if it had none). UINT32_MAX when the repeated part does not
 * fit (the text is then not read).
 */
static uint32_t continuation_of(
    const Bind *bind,
    const MsfSemaLiteral *rule,
    const MsfLexerToken *begin,
    uint8_t *text,
    uint32_t room
) {
    if (!rule->continuation.n) {
        return 0;
    }

    const uint32_t *first = &bind->rules->spellings[2 * rule->continuation.at];
    uint32_t length = first[1];
    if (length > room) {
        return 0;
    }
    memcpy(text, bind->rules->text + first[0], length);
    if (rule->continuation.n < 2) {
        return length;
    }

    const uint32_t *each = &bind->rules->spellings[2 * (rule->continuation.at + 1)];
    for (uint32_t k = 0; k < begin->value; k++) {
        if (length + each[1] > room) {
            return UINT32_MAX;
        }
        memcpy(text + length, bind->rules->text + each[0], each[1]);
        length += each[1];
    }
    return length;
}


/*
 * A text literal's parts into the results: its text tokens' bytes in order (an escape as its
 * scalar's UTF-8; a multiline text's lines as add_lines keeps them, the margin token cut before
 * its last line break), one text part until an interpolation, and each interpolation a part of
 * its own (its node). Its quotes are skipped. The value's parts and multiline are set; it is
 * known, unless its continuation does not fit (then nothing is read).
 */
static void read_text(
    const Bind *bind,
    const MsfSemaLiteral *rule,
    const MsfParserNode *literal,
    LiteralResults *results,
    MsfSemaLiteralValue *value
) {
    value->parts = (uint32_t)results->nparts;
    const MsfLexerToken *begin = &bind->tokens[literal->first];
    bool multiline = rule->margin_kind >= 0 && begin->kind == (uint16_t)rule->margin_kind &&
                     (begin->flags & rule->margin_flags);

    uint32_t margin_token = UINT32_MAX, dropped = 0;
    uint32_t nmargin = multiline ? margin_of(bind, rule, literal, &margin_token, &dropped) : 0;
    const uint8_t *margin = NULL;
    if (margin_token != UINT32_MAX) {
        margin = bind->src + bind->tokens[margin_token].pos + bind->tokens[margin_token].len - nmargin;
    }

    uint8_t continuation[MAX_CONTINUATION];
    uint32_t ncontinuation =
        multiline ? continuation_of(bind, rule, begin, continuation, sizeof continuation) : 0;
    if (ncontinuation == UINT32_MAX) {
        value->known = false;
        return;
    }

    /* The begin token of a multiline text ends its line. */
    bool line_start = true;
    for (uint32_t i = 0; i < literal->nkids; i++) {
        uint32_t kid_id = kid(bind, literal, i);
        const MsfParserNode *kid_node = node(bind, kid_id);
        const MsfLexerToken *token =
            kid_node->kind == MSF_PARSER_LEAF ? &bind->tokens[kid_node->first] : NULL;
        if (token && token->kind != (uint16_t)rule->text_kind) {
            continue;
        }

        MsfSemaStringPart part = { .interpolation = !token,
                                   .text = (uint32_t)results->ntext,
                                   .node = kid_id };
        if (token && token->form == (uint16_t)rule->text_escape) {
            add_scalar(results, token->value);
            line_start = false;
        } else if (token) {
            uint32_t length = kid_node->first == margin_token ? token->len - dropped : token->len;
            if (multiline) {
                add_lines(
                    results, bind->src + token->pos, length, margin, nmargin, continuation,
                    ncontinuation, &line_start
                );
            } else {
                add_text(results, bind->src + token->pos, length);
            }
        } else {
            line_start = false;
        }

        part.length = (uint32_t)(results->ntext - part.text);
        bool last_part_is_text =
            results->nparts > value->parts && !results->parts[results->nparts - 1].interpolation;
        if (token && last_part_is_text) {
            results->parts[results->nparts - 1].length += part.length;
        } else {
            PUSH(results, results->parts, results->nparts, results->cparts, part);
        }
    }

    value->multiline = multiline;
    value->nparts = (uint32_t)results->nparts - value->parts;
    value->known = true;
}


/* ── Initializers ──────────────────────────────────────────────────────── */

/*
 * The member of the type `type` named `name` with the labels `labels` (`init(integerLiteral:)`).
 * Of several, the one no other takes the place of (candidate_supersedes); else the one the type
 * itself declares (Para's own over the protocol's requirement, whose parameter is its associated
 * type); else the one that is not a protocol's bare requirement (Int's: the default of an
 * extension of the protocol, its witness). NONE when there is none such or no one of them is
 * preferred; *none tells which (true: none such). Looks up the type's members (members_on).
 */
static uint32_t one_labeled_member(
    Solver *solver, uint32_t type, uint32_t name, const uint32_t *labels, uint32_t nlabels, bool *none
) {
    Bind *bind = solver->bind;
    U32Buf targets = { 0 }, labeled = { 0 };
    bool open, meta;
    uint32_t count = members_on(solver, type, name, NONE, &targets, &open, &meta);
    uint32_t wanted = compound_name(bind, bind->names, name, labels, nlabels);
    const uint32_t *target_items = u32_buf_cdata(&targets);
    for (uint32_t k = 0; k < count; k++) {
        if (target_labels_name(bind, target_items[k]) == wanted) {
            u32_buf_push(&labeled, target_items[k], &solver->out_of_memory);
        }
    }
    u32_buf_free(&targets);
    uint32_t nlabeled = labeled.count;
    const uint32_t *labeled_items = u32_buf_cdata(&labeled);
    *none = nlabeled == 0;

    /* Of those no other supersedes: the last, the type's own, the last not a bare requirement. */
    uint32_t standing = NONE, nstanding = 0;
    uint32_t own = NONE, nown = 0;
    uint32_t implemented = NONE, nimplemented = 0;
    for (uint32_t k = 0; k < nlabeled; k++) {
        bool superseded = false;
        for (uint32_t j = 0; j < nlabeled && !superseded; j++) {
            superseded = j != k && candidate_supersedes(bind, labeled_items[j], labeled_items[k]);
        }
        if (superseded) {
            continue;
        }

        standing = labeled_items[k];
        nstanding++;
        uint32_t owner = target_owner_name(bind, labeled_items[k]);
        if (owner == solver->types[type].name) {
            own = labeled_items[k];
            nown++;
        }
        bool requirement = owner != MSF_SEMA_NO_NAME && type_is_protocol(bind, owner) &&
                           !target_in_extension(bind, labeled_items[k]);
        if (!requirement) {
            implemented = labeled_items[k];
            nimplemented++;
        }
    }
    u32_buf_free(&labeled);

    if (nstanding == 1) {
        return standing;
    }
    if (nown == 1) {
        return own;
    }
    if (!nown && nimplemented == 1) {
        return implemented;
    }
    return NONE;
}


/* The literal's type, when it is known and nominal; NONE else. */
static uint32_t literal_named_type(Solver *solver, uint32_t literal_id) {
    if (!opt_has(solver->of_node[literal_id])) {
        return NONE;
    }
    uint32_t type = follow_bindings(solver, opt_get(solver->of_node[literal_id]));
    return type != NONE && solver->types[type].kind == TYPE_NOMINAL ? type : NONE;
}


/*
 * The initializer the literal's type makes its value with (`literal … inits`): for the first of
 * the rule's labels that some initializers of the type have (`init(integerLiteral:)`), the one
 * one_labeled_member prefers. NONE (the result's UINT32_MAX): its type not known, none such, or
 * no one preferred.
 */
static uint32_t literal_initializer(Solver *solver, const MsfSemaLiteral *rule, uint32_t literal_id) {
    Bind *bind = solver->bind;
    uint32_t type = literal_named_type(solver, literal_id);
    if (!rule->inits.n || type == NONE) {
        return NONE;
    }
    for (uint32_t p = 0; p < rule->inits.n; p++) {
        uint32_t label = spelling_name(bind, rule->inits, p);
        bool none;
        uint32_t found = one_labeled_member(solver, type, initializer_name(bind), &label, 1, &none);
        if (!none) {
            return found;
        }
    }
    return NONE;
}


/*
 * A text with interpolations (`interpolation`), into its value: the type that makes it (noted by
 * visit.c: Solver.interpolated, (literal, maker) pairs), the literal's initializer labeled the
 * rule's `init`, and the maker's member that appends the text parts. Each target NONE (the
 * result's UINT32_MAX) when not known. Nothing for a literal with no maker noted.
 */
static void interpolated_literal(Solver *solver, uint32_t literal_id, MsfSemaLiteralValue *value) {
    Bind *bind = solver->bind;
    uint32_t maker = NONE;
    for (size_t i = 0; i + 1 < solver->ninterpolated; i += 2) {
        if (solver->interpolated[i] == literal_id) {
            maker = follow_bindings(solver, solver->interpolated[i + 1]);
        }
    }
    if (maker == NONE) {
        return;
    }

    value->init_target = NONE;
    if (!export_type(solver, maker, &value->interpolation, 0)) {
        value->interpolation = ty_none();
    }

    bool none;
    uint32_t type = literal_named_type(solver, literal_id);
    uint32_t label = vocab_name(bind, bind->rules->vocab_interp_init);
    if (type != NONE) {
        value->init_target = one_labeled_member(solver, type, initializer_name(bind), &label, 1, &none);
    }

    if (solver->types[maker].kind != TYPE_NOMINAL) {
        return;
    }
    uint32_t unlabeled = MSF_SEMA_NO_NAME;
    uint32_t append = vocab_name(bind, bind->rules->vocab_interp_append_literal);
    value->append_literal = one_labeled_member(solver, maker, append, &unlabeled, 1, &none);
}


/* ── Spelled values ────────────────────────────────────────────────────── */

/*
 * A token spelled one of the rule's `spelled` with `values` (`true`), into the value: that
 * spelling's value, an integer (decimal digits: lxc checked them). False when it is none of them.
 */
static bool read_spelled(
    const Bind *bind, const MsfSemaLiteral *rule, const MsfLexerToken *token, MsfSemaLiteralValue *value
) {
    const MsfSemaTables *rules = bind->rules;
    uint32_t rule_idx = (uint32_t)(rule - rules->literals);
    uint32_t val_off = rules->literal_value_offs[rule_idx];
    for (uint32_t i = 0; i < rule->values.n && i < rule->spelled.n; i++) {
        const uint32_t *spelling = &rules->spellings[2 * (rule->spelled.at + i)];
        if (spelling[1] != token->len ||
            memcmp(bind->src + token->pos, rules->text + spelling[0], token->len)) {
            continue;
        }

        value->magnitude = rules->literal_spelled_values[val_off + i];
        value->value = (double)value->magnitude;
        value->integer = value->known = true;
        return true;
    }
    return false;
}


/*
 * With MSF_SEMA_DECISIONS, once everything is solved: each literal's value into
 * MsfSemaResult.literals (a number, a spelled value or a text; any other kind of literal with only
 * its initializer), its text parts into string_parts and their bytes into literal_text. A literal
 * under a skipped node (`skip … deep`: `#if swift(>=5.9)`) has none. Makes types (exporting the
 * interpolation's maker) and names. False when memory ran out (the arrays are then not whole);
 * true too without MSF_SEMA_DECISIONS.
 */
/* Whether `id` is the numeric token leaf inside a `negates` literal (`-1`'s `1`), which the parent
   literal node already records. */
static bool negated_token_leaf(const Bind *bind, uint32_t id) {
    const MsfParserNode *leaf = node(bind, id);
    if (leaf->kind != MSF_PARSER_LEAF || bind->parent[id] == UINT32_MAX) {
        return false;
    }
    uint32_t parent = bind->parent[id];
    int32_t parent_lit = literal_of(bind, parent);
    if (parent_lit < 0) {
        return false;
    }
    const MsfSemaLiteral *parent_rule = &bind->rules->literals[parent_lit];
    return parent_rule->negates &&
           token_kid(bind, node(bind, parent), parent_rule->with_token) == leaf->first;
}


bool keep_literals(Solver *solver) {
    Bind *bind = solver->bind;
    MsfSemaResult *out = bind->out;
    if (!bind->decisions) {
        return true;
    }

    LiteralResults results = { 0 };
    for (uint32_t id = 0; id < bind->tree->nnodes; id++) {
        int32_t rule_index = literal_of(bind, id);
        if (node_is_dropped(bind, id) || rule_index < 0 || (bind->marks[id] & SKIPPED) ||
            negated_token_leaf(bind, id)) {
            continue;
        }

        const MsfSemaLiteral *rule = &bind->rules->literals[rule_index];
        const MsfParserNode *literal = node(bind, id);
        MsfSemaLiteralValue value = { .node = id,
                                      .rule = rule_index,
                                      .kind = MSF_SEMA_LITERAL_OTHER,
                                      .init_target = literal_initializer(solver, rule, id),
                                      .append_literal = UINT32_MAX };
        interpolated_literal(solver, id, &value);

        /* A negation's number is its token kid's, read by that token's own rule. */
        uint32_t token = rule->negates                      ? token_kid(bind, literal, rule->with_token)
                         : literal->kind == MSF_PARSER_LEAF ? literal->first
                                                            : UINT32_MAX;
        const MsfSemaLiteral *number = rule->negates
            ? token_rule(bind, rule->with_token, token != UINT32_MAX ? &bind->tokens[token] : NULL)
            : rule;

        if (number && number->digits.n && token != UINT32_MAX) {
            value.kind = MSF_SEMA_LITERAL_NUMBER;
            read_number(bind, number, &bind->tokens[token], &value);
            value.negative = rule->negates;
            if (value.negative) {
                value.value = -value.value;
            }
        } else if (rule->values.n && literal->kind == MSF_PARSER_LEAF &&
                   read_spelled(bind, rule, &bind->tokens[literal->first], &value)) {
            value.kind = MSF_SEMA_LITERAL_NUMBER;
        } else if (rule->text_kind >= 0 && literal->kind != MSF_PARSER_LEAF) {
            value.kind = MSF_SEMA_LITERAL_TEXT;
            read_text(bind, rule, literal, &results, &value);
        }

        PUSH(&results, results.values, results.nvalues, results.cvalues, value);
    }

    out->literals = results.values, out->nliterals = results.nvalues;
    out->string_parts = results.parts, out->nstring_parts = results.nparts;
    out->literal_text = results.text, out->nliteral_text = results.ntext;
    return !results.out_of_memory;
}
