/*
 * sema/names.c
 *
 * The rules of names: what is a name and where a scope is, what a node declares and from where it
 * is seen, names bound elsewhere and names not found; the diagnostics and how a message writes a
 * type; what a declaration says and the levels it is seen at.
 *
 *   NAMES AND SCOPES                names, scope, declare, members, same
 *   DIAGNOSTICS, AND HOW A MESSAGE WRITES A TYPE
 *                                   diag, write
 *   NAMES BOUND AND NOT FOUND       alias, pattern, skip, implicit, unfound
 *   WHAT A DECLARATION SAYS, WHERE IT IS SEEN
 *                                   said, levels, fileonly, moduleonly
 */

#include "internal.h"


/* Defined further on, with `pattern` and `implicit` (NAMES BOUND AND NOT FOUND); `declare`
   uses it before. */
static MsfSemaList unless_list(Reader *reader, uint32_t id);


/* ============================================================
 * NAMES AND SCOPES
 * ============================================================ */

/* `declares KIND 's'…` of a `names` line: a token kind that is a name where a declaration has
   one, a reference only in those spellings. */
static void read_names_declares(Reader *reader, uint32_t id, uint32_t declares) {
    char *declared = text_of(reader, kid_of(reader, declares, 0));

    reader->names_declared = (int)lexer_kind(reader, declared);

    if (reader->names_declared < 0) {
        fail(reader, id, "names: '%s' is no token kind of the lexer", declared);
    }

    free(declared);
    reader->names_refer = spelling_list(reader, declares, 1);
}


/* The FORM of a `names` line (its kid 1): the form of the names' token kind, `kind`, whose
   first and last byte are quotes. */
static void read_names_form(Reader *reader, uint32_t id, const char *kind) {
    char *form = text_of(reader, kid_of(reader, id, 1));
    int quoted = lexer_form(reader, reader->names_kind, form);

    if (quoted < 0) { /* this line's form, not one read before */
        fail(reader, id, "names: '%s' is no form of %s", form, kind);
    }

    reader->names_quoted = quoted;
    free(form);
}


/* `names KIND [FORM] [except 's'…] [declares KIND 's'…] [modules] [implicit "M"…]`: the token
   kind that is a name, its quoted form, the spellings of it that are no name, the token kind that
   is a name only where declared; `modules`: a module's name is a name too; `implicit`: modules
   imported without an explicit import. */
void read_names(Reader *reader, uint32_t id) {
    char *kind = text_of(reader, kid_of(reader, id, 0));

    reader->names_kind = (int)lexer_kind(reader, kind);

    if (reader->names_kind < 0) {
        fail(reader, id, "names: '%s' is no token kind of the lexer", kind);
    }

    for (uint32_t index = 1; index < nkids(reader, id); index++) {
        uint32_t part = kid_of(reader, id, index);
        int32_t part_kind = node_of(reader, part)->kind;

        if (part_kind == SCPN_ExceptNames) {
            reader->names_except = spelling_list(reader, part, 0);
        } else if (part_kind == SCPN_Declares) {
            read_names_declares(reader, id, part);
        } else if (part_kind == SCPN_ImplicitModules) {
            reader->implicit_modules = spelling_list(reader, part, 0);
        } else if (is_leaf(reader, part) && leaf_is(reader, part, "modules")) {
            reader->names_modules = true;
        } else if (index == 1 && is_leaf(reader, part)) {
            read_names_form(reader, id, kind);
        }
    }

    free(kind);
}


/* Whether a scope rule has the node kind already. */
static bool is_scope(const Reader *reader, int kind) {
    for (size_t index = 0; index < reader->scopes.n; index++) {
        if (reader->scopes.v[index].node == kind) {
            return true;
        }
    }

    return false;
}


/* `scope KINDS ordered|unordered [over FIELD…]`: a node of the kinds is a scope; `over`: only
   its kids in those fields are in it. */
void read_scope(Reader *reader, uint32_t id) {
    size_t count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &count);

    bool ordered = leaf_is(reader, kid_of(reader, id, 1), "ordered");
    MsfSemaList over = list_start(reader);

    if (nkids(reader, id) == 3) {
        over = fields_list(reader, kid_of(reader, id, 2));
    }

    for (size_t index = 0; index < count; index++) {
        if (is_scope(reader, kinds[index])) {
            fail(reader, id, "%s is a scope twice", reader->syntax->nodes[kinds[index]]);
        }

        MsfSemaScope scope = { (int16_t)kinds[index], ordered, over };

        VPUSH(reader->scopes, scope);
    }

    free(kinds);
}


/* `after KIND | KIND… [past FIELD]` of a `declare` line: the name is seen after the first node
   of those kinds that is the node or around it; `past value`: after its kid in that field. */
static void read_declare_after(Reader *reader, uint32_t after, MsfDeclare *declare) {
    declare->after = list_start(reader);

    for (uint32_t index = 0; index < nkids(reader, after); index++) {
        uint32_t kind = kid_of(reader, after, index);

        if (is_leaf(reader, kind) && leaf_is(reader, kind, "past") &&
            index + 1 < nkids(reader, after)) {
            index++;
            declare->after_past = field(reader, kid_of(reader, after, index)); /* `past value` */
            continue;
        }

        list_add(reader, &declare->after, MSF_SEMA_KIND, (uint16_t)node_kind(reader, kind));
    }
}


/* One part of a `declare` line after its node kind (a node of sema.syntax), into `declare`. */
static void read_declare_part(Reader *reader, uint32_t part, MsfDeclare *declare) {
    switch (node_of(reader, part)->kind) {

        case SCPN_Fields:
            declare->fields = fields_list(reader, part);
            break;

        case SCPN_AsPattern:
            declare->pattern = true;
            break;

        case SCPN_After:
            read_declare_after(reader, part, declare);
            break;

        case SCPN_Except:
            declare->except_node = (int16_t)node_kind(reader, kid_of(reader, part, 0));
            declare->except_field = field(reader, kid_of(reader, part, 1));
            break;

        case SCPN_Everywhere:
            declare->everywhere = true;
            break;

        case SCPN_Overloads:
            declare->overloads = true;
            break;

        case SCPN_Hides:
            declare->hides = true;
            break;

        case SCPN_Refers:
            declare->refers = true;

            if (nkids(reader, part) > 1) {
                declare->refers_without = field(reader, kid_of(reader, part, 1));
            }
            break;

        case SCPN_Unless:
            declare->unless = unless_list(reader, part);
            break;

        case SCPN_DeclareThrough:
            declare->through = (int16_t)node_kind(reader, kid_of(reader, part, 0));
            break;

        default:
            fail(reader, part, "internal: declare: node kind %d has no reader",
                 node_of(reader, part)->kind);
    }
}


/* `declare KIND [FIELD | FIELD…] [as pattern] [after …] [except KIND FIELD] [everywhere]
   [overloads] [hides] [refers [without FIELD]] [unless …] [through KIND]`: where a node of the
   kind declares a name, and where the name is seen. */
void read_declare(Reader *reader, uint32_t id) {
    MsfDeclare declare = { .node = (int16_t)node_kind(reader, kid_of(reader, id, 0)),
                           .except_node = -1,
                           .through = -1 };

    declare.fields = declare.after = declare.unless = list_start(reader);

    for (uint32_t index = 1; index < nkids(reader, id); index++) {
        read_declare_part(reader, kid_of(reader, id, index), &declare);
    }

    if (declare.fields.n == 0 && !declare.pattern) {
        fail(reader, id, "declare %s: a field, or `as pattern` (the node itself is the pattern)",
             reader->syntax->nodes[declare.node]);
    }

    VPUSH(reader->declares, declare);
}


/* `members KIND NAME_FIELD MEMBERS_FIELD INHERITS_FIELD [extends] [around] [requires FIELD KIND
   'spelling']`: a type's declaration, the fields of its name, its members and what it
   inherits. */
void read_members(Reader *reader, uint32_t id) {
    MsfSemaMembers members = { .node = (int16_t)node_kind(reader, kid_of(reader, id, 0)),
                               .name = field(reader, kid_of(reader, id, 1)),
                               .members = field(reader, kid_of(reader, id, 2)),
                               .inherits = field(reader, kid_of(reader, id, 3)) };

    for (uint32_t index = 4; index < nkids(reader, id); index++) {
        uint32_t part = kid_of(reader, id, index);

        if (is_leaf(reader, part) && leaf_is(reader, part, "around")) {
            members.around = true;
        } else if (is_leaf(reader, part)) { /* ^'extends' */
            members.extends = true;
        } else { /* requires FIELD KIND 'spelling' */
            members.requires = field(reader, kid_of(reader, part, 0));
            members.requires_kind = (int16_t)node_kind(reader, kid_of(reader, part, 1));
            members.requires_text = add_text_of(reader, kid_of(reader, part, 2),
                                                &members.requires_ntext);
        }
    }

    VPUSH(reader->members, members);
}


/* `same KINDS [FIELD] diag NAME [typed NAME]`: every kid of a node of the kinds (in the field)
   binds the same names. The diag is found by its name once all are read (same_diags). */
void read_same(Reader *reader, uint32_t id) {
    size_t count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &count);

    /* `same Catch pattern diag d` */
    bool fielded = node_of(reader, kid_of(reader, id, 1))->kind == SCPN_SameField;
    uint16_t in_field = fielded ? field(reader, kid_of(reader, kid_of(reader, id, 1), 0)) : 0;
    uint32_t diag_at = fielded ? 2 : 1;
    int16_t typed = -1;

    if (nkids(reader, id) > diag_at + 2) {
        typed = (int16_t)diag_named(reader, kid_of(reader, id, diag_at + 2));
    }

    for (size_t index = 0; index < count; index++) {
        MsfSemaSame same = { .node = (int16_t)kinds[index], .diag = 0, .field = in_field,
                             .typed = typed };

        VPUSH(reader->sames, same);
        VPUSH(reader->same_diags, text_of(reader, kid_of(reader, id, diag_at)));
        VPUSH(reader->same_lines, id);
    }

    free(kinds);
}


/* ============================================================
 * DIAGNOSTICS, AND HOW A MESSAGE WRITES A TYPE
 * ============================================================ */

/* Whether the mark of a diag line (NULL: none) is `word`. */
static bool mark_is(const char *mark, const char *word) {
    return mark && strcmp(mark, word) == 0;
}


/* `diag NAME [warning [body FLAG] | sil | inner | outer] "message"`: a diagnostic, named by
   the rules after it. */
void read_diag(Reader *reader, uint32_t id) {
    uint32_t count = nkids(reader, id);
    char *mark = count > 2 ? text_of(reader, kid_of(reader, id, 1)) : NULL;
    MsfSemaDiagDef diag = { .name = text_of(reader, kid_of(reader, id, 0)),
                            .message = text_of(reader, kid_of(reader, id, count - 1)),
                            .warning = mark_is(mark, "warning"),
                            .sil = mark_is(mark, "sil"),
                            .body = -1,
                            .inner = mark_is(mark, "inner"),
                            .outer = mark_is(mark, "outer") };

    if (count == 5) {
        diag.body = (int8_t)flag_of(reader, kid_of(reader, id, 3), false);
    }

    free(mark);

    for (size_t index = 0; index < reader->diags.n; index++) {
        if (strcmp(reader->diags.v[index].name, diag.name) == 0) {
            fail(reader, id, "diag %s is written twice", diag.name);
        }
    }

    VPUSH(reader->diags, diag);
}


/* `write WORD 'mark'… …`: the marks a message writes a type with, each word's in the order its
   MSF_SEMA_MARK_* say. */
void read_write(Reader *reader, uint32_t id) {
    static const struct {
        const char *word;
        int first;
        int count;
    } words[] = {
        { "optional", MSF_SEMA_MARK_OPTIONAL, 1 },
        { "metatype", MSF_SEMA_MARK_METATYPE, 1 },
        { "arguments", MSF_SEMA_MARK_ARGUMENTS_OPEN, 3 },
        { "sugared", MSF_SEMA_MARK_SUGARED_OPEN, 3 },
        { "existential", MSF_SEMA_MARK_EXISTENTIAL, 1 },
        { "list", MSF_SEMA_MARK_LIST_OPEN, 3 },
        { "label", MSF_SEMA_MARK_LABEL, 1 },
        { "result", MSF_SEMA_MARK_RESULT, 1 },
        { "unlabeled", MSF_SEMA_MARK_UNLABELED, 1 },
        { "compound", MSF_SEMA_MARK_COMPOUND_OPEN, 3 },
        { "quoted", MSF_SEMA_MARK_QUOTED_OPEN, 2 },
        { "numbered", MSF_SEMA_MARK_NUMBERED, 1 },
        { "items", MSF_SEMA_MARK_ITEMS, 1 },
        { "variadic", MSF_SEMA_MARK_VARIADIC, 1 },
        { "aka", MSF_SEMA_MARK_AKA_OPEN, 2 },
        { "opaque", MSF_SEMA_MARK_OPAQUE, 1 },
        { "convention", MSF_SEMA_MARK_CONVENTION_ATTR, 3 },
        { "pack", MSF_SEMA_MARK_PACK, 1 },
        { "expansion", MSF_SEMA_MARK_PACK_EXPANSION, 1 },
    };
    size_t nwords = sizeof words / sizeof *words;

    for (uint32_t index = 0; index < nkids(reader, id); index++) {
        uint32_t mark = kid_of(reader, id, index);
        char *word = text_of(reader, kid_of(reader, mark, 0));
        size_t found = 0;

        while (found < nwords && strcmp(words[found].word, word) != 0) {
            found++;
        }

        if (found == nwords || nkids(reader, mark) != (uint32_t)words[found].count + 1) {
            fail(reader, mark, "write: '%s' is no word, or not with as many marks as it takes",
                 word);
        }

        free(word);

        for (int each = 0; each < words[found].count; each++) {
            MsfSemaList *to = &reader->marks[words[found].first + each];

            *to = spellings_start(reader);
            spelling_add(reader, to, kid_of(reader, mark, (uint32_t)each + 1));
        }
    }
}


/* ============================================================
 * NAMES BOUND AND NOT FOUND
 * ============================================================ */

/* alias KIND NAME_FIELD TYPE_FIELD: another name of a type, the node kind, the field of the
   name, the field of the type it names */
void read_alias(Reader *reader, uint32_t id) {
    MsfSemaAlias alias = { (int16_t)node_kind(reader, kid_of(reader, id, 0)),
                           field(reader, kid_of(reader, id, 1)),
                           field(reader, kid_of(reader, id, 2)) };

    VPUSH(reader->aliases, alias);
}


/* unless (FIELD | KIND [having KIND])…, of a pattern or an implicit name: not when the node has
   a kid in that field or of that kind (`having K`: one that has a kid of kind K). The
   selectors. */
static MsfSemaList unless_list(Reader *reader, uint32_t id) {
    MsfSemaList list = list_start(reader);

    for (uint32_t at = 0; at < nkids(reader, id); at++) {
        if (leaf_is(reader, kid_of(reader, id, at), "having") && at > 0 &&
            at + 1 < nkids(reader, id)) {
            /* `unless ClosureHead having ClosureParam` */
            list_add(reader, &list, MSF_SEMA_HAVING,
                     (uint16_t)node_kind(reader, kid_of(reader, id, ++at)));
            continue;
        }

        selector(reader, &list, kid_of(reader, id, at), false);
    }

    return list;
}


/* pattern KINDS SELECTOR… [unless …]: in a pattern, where a node of those kinds binds names
   (its kids, its leaves, the kids in a field, the kids of a kind) */
void read_pattern(Reader *reader, uint32_t id) {
    size_t kind_count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &kind_count);

    uint32_t selectors = kid_of(reader, id, 1);
    MsfSemaList select = list_start(reader);

    for (uint32_t at = 0; at < nkids(reader, selectors); at++) {
        selector(reader, &select, kid_of(reader, selectors, at), true);
    }

    MsfSemaList unless = nkids(reader, id) == 3 ? unless_list(reader, kid_of(reader, id, 2))
                                                : list_start(reader);

    for (size_t index = 0; index < kind_count; index++) {
        MsfSemaPattern pattern = { (int16_t)kinds[index], select, unless };

        VPUSH(reader->patterns, pattern);
    }

    free(kinds);
}


/* skip KINDS (deep | FIELD…) [except KINDS]: the leaves of a node of those kinds (in those
   fields; `deep`: at any depth) are no references; a node of the `except` kinds in the fields
   is no name */
void read_skip(Reader *reader, uint32_t id) {
    size_t kind_count;
    int *kinds = each_kind(reader, kid_of(reader, id, 0), &kind_count);

    MsfSemaList fields = list_start(reader);
    MsfSemaList except = { 0, 0 };
    bool deep = false;
    uint32_t end = nkids(reader, id);
    bool excepted = end > 2 && leaf_is(reader, kid_of(reader, id, end - 2), "except");

    if (excepted) {
        end -= 2;
    }

    for (uint32_t at = 1; at < end; at++) {
        if (leaf_is(reader, kid_of(reader, id, at), "deep")) {
            deep = true;
        } else {
            list_add(reader, &fields, MSF_SEMA_FIELD, field(reader, kid_of(reader, id, at)));
        }
    }

    if (excepted) {
        kinds_list(reader, kid_of(reader, id, nkids(reader, id) - 1), &except);
    }

    for (size_t index = 0; index < kind_count; index++) {
        MsfSemaSkip skip = { (int16_t)kinds[index], fields, deep, except };

        VPUSH(reader->skips, skip);
    }

    free(kinds);
}


/* typed (enclosing [dynamic F] [type G] | superclass | itself [parameter] | declared |
   from KINDS FIELD [else "T"]): the type of an implicit name. */
static void read_implicit_typed(Reader *reader, uint32_t typed, MsfSemaImplicit *implicit) {
    for (uint32_t at = 0; at < nkids(reader, typed); at++) {
        uint32_t word = kid_of(reader, typed, at);

        implicit->superclass |= leaf_is(reader, word, "superclass");
        implicit->itself |= leaf_is(reader, word, "itself");
        /* `typed itself parameter` */
        implicit->itself_parameter |= leaf_is(reader, word, "parameter");
        implicit->declared |= leaf_is(reader, word, "declared");

        if (leaf_is(reader, word, "dynamic") && at + 1 < nkids(reader, typed)) {
            /* `typed enclosing dynamic F` */
            implicit->dynamic = (int16_t)fact_of(reader, kid_of(reader, typed, ++at), false);
        } else if (leaf_is(reader, word, "type") && at + 1 < nkids(reader, typed)) {
            /* `… type G` */
            implicit->metatype = (int16_t)fact_of(reader, kid_of(reader, typed, ++at), false);
        } else if (leaf_is(reader, word, "from") && at + 2 < nkids(reader, typed)) {
            /* `typed from KINDS FIELD [else "T"]` */
            kinds_list(reader, kid_of(reader, typed, ++at), &implicit->from_around);
            implicit->from_field = field(reader, kid_of(reader, typed, ++at));
        } else if (leaf_is(reader, word, "else") && at + 1 < nkids(reader, typed)) {
            implicit->fallback = add_text_of(reader, kid_of(reader, typed, ++at), &implicit->nfallback);
        }
    }

    implicit->enclosing = !implicit->superclass && !implicit->itself && !implicit->declared &&
                          !implicit->from_field && !implicit->nfallback;
}


/* One part of an implicit line after its kinds: `at FIELD`, `past KIND…`, `within KIND`,
   `typed …`, `when 'w'…`, `unless …`. */
static void read_implicit_part(Reader *reader, uint32_t part, MsfSemaImplicit *implicit) {
    switch (node_of(reader, part)->kind) {

        case SCPN_At:
            implicit->at = field(reader, kid_of(reader, part, 0));
            break;

        case SCPN_Within:
            implicit->within = (int16_t)node_kind(reader, kid_of(reader, part, 0));
            break;

        case SCPN_TypedEnclosing:
            read_implicit_typed(reader, part, implicit);
            break;

        case SCPN_Past:
            implicit->past = list_start(reader);

            for (uint32_t at = 0; at < nkids(reader, part); at++) {
                list_add(reader, &implicit->past, MSF_SEMA_KIND,
                         (uint16_t)node_kind(reader, kid_of(reader, part, at)));
            }
            break;

        case SCPN_When:
            implicit->when = spelling_list(reader, part, 0);
            break;

        case SCPN_Unless:
            implicit->unless = unless_list(reader, part);
            break;

        default:
            fail(reader, part, "internal: implicit: node kind %d has no reader",
                 node_of(reader, part)->kind);
    }
}


/* implicit [numbered] "name" in KINDS [at FIELD | past KINDS] [within KIND] [typed …]
   [when 'w'…] [unless …]: a scope node of those kinds declares a name the source does not
   spell (`numbered "$"`: every name of the prefix and digits) */
void read_implicit(Reader *reader, uint32_t id) {
    MsfSemaImplicit implicit = { .within = -1, .dynamic = -1, .metatype = -1 };
    uint32_t at = 0;

    if (!is_string(reader, kid_of(reader, id, 0))) {
        implicit.numbered = true; /* ^'numbered' */
        at = 1;
    }

    implicit.text = add_text_of(reader, kid_of(reader, id, at), &implicit.ntext);

    size_t kind_count;
    int *kinds = each_kind(reader, kid_of(reader, id, at + 1), &kind_count);
    implicit.when = implicit.unless = implicit.past = list_start(reader);

    for (uint32_t part_at = at + 2; part_at < nkids(reader, id); part_at++) {
        read_implicit_part(reader, kid_of(reader, id, part_at), &implicit);
    }

    for (size_t index = 0; index < kind_count; index++) {
        implicit.node = (int16_t)kinds[index];

        if (!is_scope(reader, implicit.node)) {
            fail(reader, id, "implicit: %s is no scope (a `scope` line before this one)",
                 reader->syntax->nodes[implicit.node]);
        }

        VPUSH(reader->implicits, implicit);
    }

    free(kinds);
}


/* unfound KINDS [diag D] [modules [own D]] [unless FLAG…] [except "s"…]: a name no lookup
   finds, a kid of a node of those kinds (`any`: of any kind), is D, but for the `except`
   spellings and where one of the flags is */
void read_unfound(Reader *reader, uint32_t id) {
    uint32_t kinds = kid_of(reader, id, 0);
    MsfSemaUnfound unfound = { .diag = -1, .own = -1 };

    unfound.except = spellings_start(reader);

    for (uint32_t at = 1; at < nkids(reader, id); at++) {
        uint32_t part = kid_of(reader, id, at);

        if (leaf_is(reader, part, "diag")) {
            unfound.diag = (int16_t)diag_named(reader, kid_of(reader, id, ++at));
        } else if (leaf_is(reader, part, "modules") && !is_string(reader, part)) {
            unfound.modules = true;
        } else if (leaf_is(reader, part, "own") && !is_string(reader, part)) {
            unfound.own = (int16_t)diag_named(reader, kid_of(reader, id, ++at));
        } else if (leaf_is(reader, part, "unless") && !is_string(reader, part)) {
            while (at + 1 < nkids(reader, id) && !is_string(reader, kid_of(reader, id, at + 1)) &&
                   !leaf_is(reader, kid_of(reader, id, at + 1), "except")) {
                unfound.unless = msf_sema_flags_or(
                    unfound.unless, flag_bit_named(reader, kid_of(reader, id, ++at)));
            }
        } else if (!leaf_is(reader, part, "except")) {
            spelling_add(reader, &unfound.except, part);
        }
    }

    for (uint32_t at = 0; at < nkids(reader, kinds); at++) {
        uint32_t kind = kid_of(reader, kinds, at);

        unfound.node = leaf_is(reader, kind, "any") ? -1 : (int16_t)node_kind(reader, kind);
        VPUSH(reader->unfounds, unfound);
    }
}


/* ============================================================
 * WHAT A DECLARATION SAYS, WHERE IT IS SEEN
 * ============================================================ */

/* said KIND "word" [renamed 'w' "before" "after"] [version FACT…]: the string a declaration
   says, in a node of the kind whose first word is that; `renamed`: with none, the string of
   one whose first word is w, between the two texts; `version`: the facts of the version it is
   gated by. */
void read_said(Reader *reader, uint32_t id) {
    reader->said_node = (int16_t)node_kind(reader, kid_of(reader, id, 0));
    reader->said_word = add_text_of(reader, kid_of(reader, id, 1), &reader->nsaid_word);

    uint32_t version_at = nkids(reader, id);

    for (uint32_t index = 2; index < nkids(reader, id); index++) {
        uint32_t kid = kid_of(reader, id, index);

        if (leaf_is(reader, kid, "version") && !is_string(reader, kid)) {
            version_at = index;
        }
    }

    for (uint32_t index = version_at + 1; index < nkids(reader, id); index++) {
        unsigned fact = (unsigned)fact_of(reader, kid_of(reader, id, index), false);

        reader->said_version = msf_sema_facts_or(reader->said_version, msf_sema_fact(fact));
    }

    if (version_at >= 6) { /* renamed 'w' "before" "after" */
        reader->renamed_word = add_text_of(reader, kid_of(reader, id, 3), &reader->nrenamed_word);
        reader->renamed_before = add_text_of(reader, kid_of(reader, id, 4),
                                             &reader->nrenamed_before);
        reader->renamed_after = add_text_of(reader, kid_of(reader, id, 5), &reader->nrenamed_after);
    }
}


/* One level of a `levels` line at *index: [default] FACT "word" "uses" [like FACT]; *index
   moved past it. `like`: compared as that earlier level. */
static void read_level(Reader *reader, uint32_t id, uint32_t *index) {
    MsfSemaLevels *levels = &reader->levels;

    if (levels->n == MSF_SEMA_MAX_LEVELS) {
        fail(reader, id, "levels: more than %d", MSF_SEMA_MAX_LEVELS);
    }

    if (leaf_is(reader, kid_of(reader, id, *index), "default")) {
        if (levels->default_ >= 0) {
            fail(reader, id, "levels: one default");
        }

        levels->default_ = (int8_t)levels->n;
        *index += 1;
    }

    uint8_t level = levels->n;
    MsfSemaFactId fact = (MsfSemaFactId)fact_of(reader, kid_of(reader, id, *index), false);

    for (uint8_t existing = 0; existing < level; existing++) {
        if (levels->fact[existing] == fact) {
            fail(reader, id, "levels: duplicate level fact");
        }
    }

    levels->fact[level] = fact;
    levels->word[level] = add_text_of(reader, kid_of(reader, id, *index + 1),
                                      &levels->nword[level]);
    levels->uses[level] = add_text_of(reader, kid_of(reader, id, *index + 2),
                                      &levels->nuses[level]);
    levels->like[level] = (int8_t)level;
    levels->n++;
    *index += 3;

    if (*index + 1 < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, *index), "like")) {
        int like = fact_of(reader, kid_of(reader, id, *index + 1), false);

        for (uint8_t other = 0; other < levels->n; other++) {
            if (levels->fact[other] == like) {
                levels->like[level] = (int8_t)other;
            }
        }

        if (levels->like[level] == level) {
            fail(reader, id, "levels: like names no earlier level");
        }

        *index += 2;
    }
}


/* outermost F G "w" of a `levels` line at *index: at a file's outermost scope level F is level
   G, and needing G there is said "w"; *index moved past it. */
static void read_levels_outermost(Reader *reader, uint32_t id, uint32_t *index) {
    MsfSemaLevels *levels = &reader->levels;
    if (levels->outer_from >= 0) {
        fail(reader, id, "levels: one outermost");
    }
    int from = fact_of(reader, kid_of(reader, id, *index + 1), false);
    int to = fact_of(reader, kid_of(reader, id, *index + 2), false);

    for (uint8_t level = 0; level < levels->n; level++) {
        if (levels->fact[level] == from) {
            levels->outer_from = (int8_t)level;
        }

        if (levels->fact[level] == to) {
            levels->outer_to = (int8_t)level;
        }
    }

    if (levels->outer_from < 0 || levels->outer_to < 0) {
        fail(reader, id, "levels: outermost names no two of the levels");
    }

    levels->outer_word = add_text_of(reader, kid_of(reader, id, *index + 3), &levels->nouter_word);
    *index += 4;
}


/* around KIND… 'w'… of a `levels` line, from kid `first` on: the node kinds, then the words,
   each in a list of its own. */
static void read_levels_around(Reader *reader, uint32_t id, uint32_t first) {
    MsfSemaLevels *levels = &reader->levels;

    levels->around = list_start(reader);

    for (uint32_t index = first; index < nkids(reader, id); index++) {
        uint32_t kid = kid_of(reader, id, index);

        if (!is_string(reader, kid)) {
            list_add(reader, &levels->around, MSF_SEMA_KIND, (uint16_t)node_kind(reader, kid));
        }
    }

    levels->around_words = spellings_start(reader);

    for (uint32_t index = first; index < nkids(reader, id); index++) {
        uint32_t kid = kid_of(reader, id, index);

        if (is_string(reader, kid)) {
            spelling_add(reader, &levels->around_words, kid);
        }
    }
}


/* Whether the kid at `index` of a `levels` line begins one of its clauses (`but`, `outermost`,
   `around`): the levels end there. */
static bool levels_clause_at(const Reader *reader, uint32_t id, uint32_t index) {
    uint32_t kid = kid_of(reader, id, index);

    return leaf_is(reader, kid, "but") || leaf_is(reader, kid, "outermost") ||
           leaf_is(reader, kid, "around");
}


/* levels LEVEL… [but FACT…] [outermost F G "w"] [around KIND… 'w'…]: the levels a declaration
   is seen at, narrowest first; one of them the default. `but`: with one of the facts, a
   declaration's narrowest is its setter's. */
void read_levels(Reader *reader, uint32_t id) {
    MsfSemaLevels *levels = &reader->levels;
    uint32_t index = 0;

    while (index < nkids(reader, id) && !levels_clause_at(reader, id, index)) {
        read_level(reader, id, &index);
    }

    if (index < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, index), "but")) {
        index++;

        while (index < nkids(reader, id) && !levels_clause_at(reader, id, index)) {
            add_fact_named(reader, &levels->but, kid_of(reader, id, index));
            index++;
        }
    }

    if (index < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, index), "outermost")) {
        read_levels_outermost(reader, id, &index);
    }

    if (index < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, index), "around")) {
        read_levels_around(reader, id, index + 1);
    }

    if (levels->default_ < 0) {
        fail(reader, id, "levels: no default");
    }
}


/* fileonly FACT… [but FACT…]: declarations seen from their own file only. */
void read_fileonly(Reader *reader, uint32_t id) {
    uint32_t index = 0;

    reader->fileonly = facts_until(reader, id, &index, "but", NULL);

    if (index < nkids(reader, id)) {
        index++;
        reader->fileonly_but = facts_until(reader, id, &index, "but", NULL);
    }
}


/* moduleonly FACT… [unless FACT]: the levels a declaration of another module is not seen at,
   but in a file with a node of the `unless` fact. */
void read_moduleonly(Reader *reader, uint32_t id) {
    uint32_t index = 0;

    reader->moduleonly = facts_until(reader, id, &index, "unless", NULL);

    if (index + 1 < nkids(reader, id) && leaf_is(reader, kid_of(reader, id, index), "unless")) {
        reader->moduleonly_unless = fact_of(reader, kid_of(reader, id, index + 1), false);
    }
}
