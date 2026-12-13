/*
 * sema/tree.c
 *
 * What every reader of a line uses: the tree's nodes and leaves, the error and the line it is said
 * at, the language's names (node kinds and fields of the .syntax, token kinds of the .lx) and the
 * file's own (facts, flags, diags), the lists of selectors and spellings, the text.
 *
 *   THE TREE                        a node's kids, a leaf's text and line
 *   ERRORS, AND WHERE A RULE IS     fail (`FILE:LINE: message`); a rule's source line
 *   THE LANGUAGE'S NAMES            node kinds and fields (.syntax); token kinds, forms, flags
 *                                   (.lx)
 *   LISTS OF SELECTORS              kinds and fields as one run of selectors
 *   SPELLINGS AND TEXT              quoted words as spellings; text into the tables' text
 *   THE FILE'S OWN NAMES: FACTS, FLAGS, DIAGS; TEXT
 *                                   a fact, a flag, a diag by name
 */

#include "internal.h"


/* ============================================================
 * THE TREE
 * ============================================================ */

/* The node `id` of the tree. */
const MsfParserNode *node_of(const Reader *reader, uint32_t id) {
    return &reader->tree->nodes[id];
}


/* The node's kid at `index`. */
uint32_t kid_of(const Reader *reader, uint32_t id, uint32_t index) {
    return reader->tree->kids[node_of(reader, id)->kids + index];
}


/* How many kids the node has. */
uint32_t nkids(const Reader *reader, uint32_t id) {
    return node_of(reader, id)->nkids;
}


/* Whether the node is a leaf, one token. */
bool is_leaf(const Reader *reader, uint32_t id) {
    return node_of(reader, id)->kind == MSF_PARSER_LEAF;
}


/* The line the node starts on. */
static unsigned node_line(const Reader *reader, uint32_t id) {
    return reader->tokens[node_of(reader, id)->first].line;
}


/* A leaf's text, a new string; a string's without its quotes. */
char *text_of(const Reader *reader, uint32_t id) {
    const MsfLexerToken *token = &reader->tokens[node_of(reader, id)->first];

    if (token->kind == LXK_string) {
        return xstrndup(reader->src + token->pos + 1, token->len - 2);
    }

    return xstrndup(reader->src + token->pos, token->len);
}


/* Whether the node is the word `word`: a leaf that is no string, or a node whose first token is
   that word. A string is never a word (`"diag"` is a string, `diag` the word): the grammar
   accepts strings where it accepts words only in lists, and a reader asking for a word must not
   take a string for one. A string's content: string_is. */
bool leaf_is(const Reader *reader, uint32_t id, const char *word) {
    if (is_string(reader, id)) {
        return false;
    }

    char *text = text_of(reader, id);
    bool same = strcmp(text, word) == 0;

    free(text);
    return same;
}


/* Whether the leaf is a string whose content (its quotes aside) is `content`. */
bool string_is(const Reader *reader, uint32_t id, const char *content) {
    if (!is_string(reader, id)) {
        return false;
    }

    char *text = text_of(reader, id);
    bool same = strcmp(text, content) == 0;

    free(text);
    return same;
}


/* Whether the node's first token is a string: a string leaf, or a node that starts with one. */
bool starts_with_string(const Reader *reader, uint32_t id) {
    return reader->tokens[node_of(reader, id)->first].kind == LXK_string;
}


/* Whether the leaf is the word: a name spelled so, not a string. */
bool is_word(const Reader *reader, uint32_t id, const char *word) {
    return !is_string(reader, id) && leaf_is(reader, id, word);
}


/* The index of the word among `words` the leaf is; -1: none. */
int word_index(const Reader *reader, uint32_t id, const char *const *words, int count) {
    for (int index = 0; index < count; index++) {
        if (leaf_is(reader, id, words[index])) {
            return index;
        }
    }

    return -1;
}


/* Whether the leaf's text is a whole number in decimal: one digit or more. */
bool is_decimal(const Reader *reader, uint32_t id) {
    char *text = text_of(reader, id);
    bool decimal = *text != 0;

    for (const char *character = text; *character; character++) {
        decimal &= *character >= '0' && *character <= '9';
    }

    free(text);
    return decimal;
}


/* ============================================================
 * ERRORS, AND WHERE A RULE IS
 * ============================================================ */

/* Ends the program with the message, said at the line of the node `id`: `file:line: message`. */
__attribute__((noreturn, format(printf, 3, 4)))
void fail(const Reader *reader, uint32_t id, const char *format, ...) {
    char message[512];
    va_list arguments;

    va_start(arguments, format);
    vsnprintf(message, sizeof message, format, arguments);
    va_end(arguments);

    die("%s:%u: %s", reader->file, node_line(reader, id), message);
}


/* Where the line of the node `id` starts in the source (the lexer's col is 1-based bytes from
   the start of its line, matching CRLF, LF and CR). */
static const char *node_line_start(const Reader *reader, uint32_t id) {
    const MsfLexerToken *token = &reader->tokens[node_of(reader, id)->first];

    return reader->src + token->pos - (token->col - 1);
}


/* Where a rule's node is, for MSF_WHY: `file:line: its line`, or `file:line: head / its line`
   with a head (a clause's, after the line of the rule it is in). The text is added to `text`:
   its offset into *where, its length into *nwhere. */
void where_of(Reader *reader, uint32_t id, const char *head, uint32_t *where,
                     uint32_t *nwhere) {
    unsigned line = node_line(reader, id);
    char at[512];

    source_where(reader->file, line, at, sizeof at);

    const char *start = node_line_start(reader, id);

    start += strspn(start, " ");

    size_t length = strcspn(start, "\r\n");
    size_t size = strlen(at) + (head ? strlen(head) + 3 : 0) + length + 3;
    char *text = xrealloc(NULL, size);

    if (head) {
        snprintf(text, size, "%s: %s / %.*s", at, head, (int)length, start);
    } else {
        snprintf(text, size, "%s: %.*s", at, (int)length, start);
    }

    *nwhere = (uint32_t)strlen(text);
    *where = add_text(reader, text);
    free(text);
}


/* The text of the line the node starts on (a `check`'s head), a new string. */
char *line_of(Reader *reader, uint32_t id) {
    const char *start = node_line_start(reader, id);

    return xstrndup(start, strcspn(start, "\r\n"));
}


/* ============================================================
 * THE LANGUAGE'S NAMES
 * ============================================================ */

/* The node kind of the language's .syntax of that name; -1: none. */
static int node_kind_named(const Reader *reader, const char *name) {
    for (uint32_t kind = 0; kind < reader->syntax->nnodes; kind++) {
        if (strcmp(reader->syntax->nodes[kind], name) == 0) {
            return (int)kind;
        }
    }

    return -1;
}


/* The node kind of the language's .syntax the leaf names; an error when it names none. */
int node_kind(const Reader *reader, uint32_t id) {
    char *name = text_of(reader, id);
    int kind = node_kind_named(reader, name);

    if (kind >= 0) {
        if (kind > INT16_MAX) {
            fail(reader, id, "node kind '%s' (%d) exceeds int16_t limit", name, kind);
        }
        free(name);
        return kind;
    }

    fail(reader, id, "'%s' is no node kind of %s", name, reader->syntax->name);
}


/* The field of the language's .syntax of that name, numbered from 1; 0: none. */
static int field_named(const Reader *reader, const char *name) {
    for (uint32_t index = 0; index < reader->syntax->nfields; index++) {
        if (strcmp(reader->syntax->fields[index], name) == 0) {
            return (int)index + 1;
        }
    }

    return 0;
}


/* The field the leaf names, numbered from 1; an error when it names none. */
uint16_t field(const Reader *reader, uint32_t id) {
    char *name = text_of(reader, id);
    int number = field_named(reader, name);

    if (!number) {
        fail(reader, id, "'%s' is no field of %s", name, reader->syntax->name);
    }
    if (number >= UINT16_MAX) {
        fail(reader, id, "field '%s' (%d) collides with uint16_t sentinel", name, number);
    }

    free(name);
    return (uint16_t)number;
}


/* The lexer's token kind of that name; -1: none. */
int32_t lexer_kind(const Reader *reader, const char *name) {
    for (uint32_t kind = 0; kind < reader->lexer->nkinds; kind++) {
        if (strcmp(reader->lexer->kinds[kind].name, name) == 0) {
            if (kind > INT16_MAX) {
                die("%s: lexer token kind '%s' (%u) exceeds int16_t limit", reader->file, name,
                    kind);
            }
            return (int32_t)kind;
        }
    }

    return -1;
}


/* The token kind's form of that name (the last, should two have it); -1: none. */
int lexer_form(const Reader *reader, int32_t kind, const char *name) {
    const MsfLexerKind *token_kind = &reader->lexer->kinds[kind];
    int found = -1;

    for (uint16_t form = 0; form < token_kind->nforms; form++) {
        if (strcmp(token_kind->forms[form], name) == 0) {
            found = form;
        }
    }

    return found;
}


/* The bit of the token kind's flag of that name (the last, should two have it); 0: none. */
uint32_t lexer_flag(const Reader *reader, int32_t kind, const char *name) {
    const MsfLexerKind *token_kind = &reader->lexer->kinds[kind];
    uint32_t bit = 0;

    for (uint16_t flag = 0; flag < token_kind->nflags; flag++) {
        if (strcmp(token_kind->flags[flag], name) == 0) {
            if (flag >= 32) {
                die("%s: lexer token kind %s flag %s at index %u exceeds 32-bit mask",
                    reader->file, token_kind->name, name, (unsigned)flag);
            }
            bit = 1u << flag;
        }
    }

    return bit;
}


/* The leaf names a token kind of the lexer (into *token_kind), or else a node kind (into
   *node); an error when it names neither. */
void token_or_node_kind(const Reader *reader, uint32_t id, int16_t *token_kind,
                               int16_t *node) {
    char *name = text_of(reader, id);

    *token_kind = (int16_t)lexer_kind(reader, name);

    if (*token_kind < 0) {
        *node = (int16_t)node_kind(reader, id);
    }

    free(name);
}


/* ============================================================
 * LISTS OF SELECTORS
 * ============================================================ */

/* An empty list of selectors. A list is one run of list_adds: nothing else is added to
   `selectors` in between. */
MsfSemaList list_start(const Reader *reader) {
    return (MsfSemaList){ (uint32_t)reader->selectors.n, 0 };
}


/* One selector added to the list: what it selects (MSF_SEMA_KIND, MSF_SEMA_FIELD, …) and
   which. */
void list_add(Reader *reader, MsfSemaList *list, uint8_t what, uint16_t id) {
    MsfSemaSelector added = { what, id };

    VPUSH(reader->selectors, added);
    list->n++;
}


/* A word of a pattern or of `unless`, added to the list: `kids` and `leaves` (where `words`),
   a field, or a node kind. */
void selector(Reader *reader, MsfSemaList *list, uint32_t id, bool words) {
    char *name = text_of(reader, id);

    if (words && strcmp(name, "kids") == 0) {
        list_add(reader, list, MSF_SEMA_KIDS, 0);
    } else if (words && strcmp(name, "leaves") == 0) {
        list_add(reader, list, MSF_SEMA_LEAVES, 0);
    } else {
        int field_id = field_named(reader, name);
        int kind_id = node_kind_named(reader, name);

        if (field_id && kind_id >= 0) {
            fail(reader, id, "'%s' is both a field and a node kind of %s", name,
                 reader->syntax->name);
        }

        if (field_id) {
            if (field_id >= UINT16_MAX) {
                fail(reader, id, "field '%s' (%d) collides with uint16_t sentinel", name,
                     field_id);
            }
            list_add(reader, list, MSF_SEMA_FIELD, (uint16_t)field_id);
        } else {
            list_add(reader, list, MSF_SEMA_KIND, (uint16_t)node_kind(reader, id));
        }
    }

    free(name);
}


/* The node kinds a Kinds node names (`Block, Closure`), one per kid, as a new array of
   exactly that many (the caller frees it); how many into *count. A line may name any number:
   each kind is a row of its own in the tables. */
int *each_kind(Reader *reader, uint32_t kinds, size_t *count) {
    *count = nkids(reader, kinds);

    int *out = xcalloc(*count, sizeof *out);

    for (uint32_t index = 0; index < *count; index++) {
        out[index] = node_kind(reader, kid_of(reader, kinds, index));
    }

    return out;
}


/* The node kinds a Kinds node names, added to the list (MSF_SEMA_KIND). A list written on
   several lines is one list: the lines must follow one another, nothing added in between. */
void kinds_list(Reader *reader, uint32_t kinds, MsfSemaList *list) {
    if (list->n == 0) {
        *list = list_start(reader);
    } else if (list->at + list->n != reader->selectors.n) {
        fail(reader, kinds, "write these on one line, or one after another");
    }

    for (uint32_t index = 0; index < nkids(reader, kinds); index++) {
        list_add(reader, list, MSF_SEMA_KIND,
                 (uint16_t)node_kind(reader, kid_of(reader, kinds, index)));
    }
}


/* A new list of the node kinds a Kinds node names (MSF_SEMA_KIND): never joined to a list of
   an earlier line (kinds_list starts a new one when the list is empty). */
MsfSemaList new_kinds_list(Reader *reader, uint32_t kinds) {
    MsfSemaList list = { 0, 0 };

    kinds_list(reader, kinds, &list);
    return list;
}


/* A new list of the fields the node's kids name (MSF_SEMA_FIELD). */
MsfSemaList fields_list(Reader *reader, uint32_t node) {
    MsfSemaList list = list_start(reader);

    for (uint32_t index = 0; index < nkids(reader, node); index++) {
        list_add(reader, &list, MSF_SEMA_FIELD, field(reader, kid_of(reader, node, index)));
    }

    return list;
}


/* ============================================================
 * SPELLINGS AND TEXT
 * ============================================================ */

/* The leaf's text added to `text`: its offset; its length into *length. */
uint32_t add_text_of(Reader *reader, uint32_t id, uint32_t *length) {
    char *text = text_of(reader, id);
    uint32_t offset = add_text(reader, text);

    *length = (uint32_t)strlen(text);
    free(text);
    return offset;
}


/* An empty list of spellings. A list is one run of spelling_adds: nothing else is added to
   `spellings` in between. */
MsfSemaList spellings_start(const Reader *reader) {
    return (MsfSemaList){ (uint32_t)reader->spellings.n / 2, 0 };
}


/* The leaf's text added to the list of spellings (its offset and length; the text to `text`). */
void spelling_add(Reader *reader, MsfSemaList *list, uint32_t id) {
    char *text = text_of(reader, id);

    VPUSH(reader->spellings, (uint32_t)reader->text.n);
    VPUSH(reader->spellings, (uint32_t)strlen(text));
    add_text(reader, text);
    free(text);
    list->n++;
}


/* A new list of the spellings of the node's kids from kid `from` on. */
MsfSemaList spelling_list(Reader *reader, uint32_t id, uint32_t from) {
    MsfSemaList list = spellings_start(reader);

    for (uint32_t index = from; index < nkids(reader, id); index++) {
        spelling_add(reader, &list, kid_of(reader, id, index));
    }

    return list;
}


/* The strings that follow the node's kid `index`, up to kid `end`, added to the list; the
   index of the last one (`index` when there is none). */
uint32_t add_strings_after(Reader *reader, uint32_t id, uint32_t index, uint32_t end,
                                  MsfSemaList *list) {
    while (index + 1 < end && is_string(reader, kid_of(reader, id, index + 1))) {
        index++;
        spelling_add(reader, list, kid_of(reader, id, index));
    }

    return index;
}


/* ============================================================
 * THE FILE'S OWN NAMES: FACTS, FLAGS, DIAGS; TEXT
 * ============================================================ */

/* Whether the node is a string leaf ('…', "…"). */
bool is_string(const Reader *reader, uint32_t id) {
    return is_leaf(reader, id) && reader->tokens[node_of(reader, id)->first].kind == LXK_string;
}


/* Whether the node is a leaf that is no string: a word or a name. */
bool is_unquoted_leaf(const Reader *reader, uint32_t id) {
    return is_leaf(reader, id) && !is_string(reader, id);
}


/* The index of the leaf's name among the `count` names; with `add`, a name not there is added
   (up to `max` names). `what` names the list in the errors. */
static int fact_or_flag_index(Reader *reader, uint32_t id, char ***names, size_t *count,
                              size_t max, bool add, const char *what) {
    char *name = text_of(reader, id);

    for (size_t index = 0; index < *count; index++) {
        if (strcmp((*names)[index], name) == 0) {
            free(name);
            return (int)index;
        }
    }

    if (!add) {
        fail(reader, id, "no %s %s", what, name);
    }

    if (*count == max) {
        fail(reader, id, "more than %zu %ss", max, what);
    }

    *names = xrealloc(*names, (*count + 1) * sizeof **names);
    (*names)[(*count)++] = name;
    return (int)*count - 1;
}


/* Whether the leaf names a fact (a `fact` line before it). */
bool is_fact(const Reader *reader, uint32_t id) {
    for (size_t index = 0; index < reader->fact_names.n; index++) {
        if (leaf_is(reader, id, reader->fact_names.v[index])) {
            return true;
        }
    }

    return false;
}


/* The fact the leaf names; with `add`, a new one when it names none. */
int fact_of(Reader *reader, uint32_t id, bool add) {
    return fact_or_flag_index(reader, id, &reader->fact_names.v, &reader->fact_names.n,
                              MSF_SEMA_MAX_FACTS, add, "fact");
}


/* The flag the leaf names; with `add`, a new one when it names none. */
int flag_of(Reader *reader, uint32_t id, bool add) {
    return fact_or_flag_index(reader, id, &reader->flag_names.v, &reader->flag_names.n,
                              MSF_SEMA_MAX_FLAGS, add, "flag");
}


/* The fact the leaf names, added to `facts`. */
void add_fact_named(Reader *reader, MsfSemaFacts *facts, uint32_t id) {
    *facts = msf_sema_facts_or(*facts, msf_sema_fact((unsigned)fact_of(reader, id, false)));
}


/* The bit of the flag the leaf names. */
MsfSemaFlags flag_bit_named(Reader *reader, uint32_t id) {
    return msf_sema_flag((unsigned)flag_of(reader, id, false));
}


/* The facts the kids of a node name, from kid *at on, up to a leaf spelled `stop` or
   `other_stop` (NULL: none) or the last kid; *at is left at the stop. */
MsfSemaFacts facts_until(Reader *reader, uint32_t id, uint32_t *at, const char *stop,
                                const char *other_stop) {
    MsfSemaFacts facts = { { 0 } };

    for (; *at < nkids(reader, id); (*at)++) {
        uint32_t kid = kid_of(reader, id, *at);

        if (leaf_is(reader, kid, stop) || (other_stop && leaf_is(reader, kid, other_stop))) {
            break;
        }

        add_fact_named(reader, &facts, kid);
    }

    return facts;
}


/* The diag the leaf names (a `diag` line before its use). */
int diag_named(Reader *reader, uint32_t id) {
    char *name = text_of(reader, id);

    for (size_t index = 0; index < reader->diags.n; index++) {
        if (strcmp(reader->diags.v[index].name, name) == 0) {
            if (index > INT16_MAX) {
                fail(reader, id, "diag '%s' (%zu) exceeds int16_t limit", name, index);
            }
            free(name);
            return (int)index;
        }
    }

    fail(reader, id, "no diag %s (declared before it is used)", name);
}


/* The text added to the text table (MsfSemaTables.text); where it starts there. */
uint32_t add_text(Reader *reader, const char *text) {
    uint32_t at = (uint32_t)reader->text.n;

    for (const char *character = text; *character; character++) {
        VPUSH(reader->text, *character);
    }

    return at;
}
