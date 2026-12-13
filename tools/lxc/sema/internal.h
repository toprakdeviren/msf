/*
 * sema/internal.h
 *
 * tools/lxc/sema/: a .scope file to name tables (sema.h,
 * src/internal/msf/sema_tables.h), and the tables as C (scope_emit).
 *
 * No hand-written lexer or parser: the text is cut by the engine with lx.lx's tables and parsed by
 * the parser with sema.syntax's (tools/lxc/boot/scope_syntax.gen.c, made by lxc); the folder walks
 * the tree. Every name in it is resolved against the language's own tables, the one source of the
 * vocabulary: a node kind or a field of its .syntax, a token kind or form of its .lx. Each
 * top-level line of the file is one rule: read_RULE reads it into the Reader, whose fields are
 * named after the tables'; the tables are made from the Reader once every line is read.
 *
 * The files, in the order to read them:
 *
 *   internal.h      the Reader; what the files share, under the file that defines it
 *   load.c          scope_load: the file read, each line to its reader, the tables made
 *   tree.c          the tree, the error, names and lists: what every reader uses
 *   names.c         names, scopes, declarations seen, diagnostics, levels
 *   types.c         typed, type, optional; step, tuple, expects; chain, through, pairs, bounds
 *   calls.c         when, signature, call, candidates, converts, operators
 *   declarations.c  redeclare, unused, kind, inherits; requirements; writes, keypath; throws;
 *                   classes
 *   checks.c        fact, context, reset, relation, check, exhaustive
 *   literals.c      literal, conditional, builder
 *   emit_arrays.c   the tables as C: values, the header, the arrays of rows
 *   emit.c          the tables as C: the definition, scope_emit
 *
 * Only the files of this folder include this header; main.c sees sema.h. The functions declared
 * below are shared by the folder's files, so they are not static; each is under the file that
 * defines it, with its comment.
 */

#ifndef LX_SEMA_INTERNAL_H
#define LX_SEMA_INTERNAL_H

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "lx.gen.h" /* lx.lx's tables: a .scope file is lexed like a .lx file */
#include "msf/lexer.h"
#include "common/util.h"
#include "msf/parser.h"
#include "sema.h"
#include "scope_syntax.gen.h" /* sema.syntax's tables: gen/, made by lxc */


/* ============================================================
 * THE READER
 * ============================================================ */

/*
 * What is read of a .scope file so far, and what it is read with. scope_load makes it the
 * MsfSemaTables of the same field names (src/internal/msf/sema_tables.h says what each is): a line
 * adds an entry to a table or fills a field. A list (MsfSemaList) is a run of `selectors` (node
 * kinds, fields) or of `spellings`, the (offset, length) pairs of words in `text`. A field that
 * may say "none" with -1 is set so by scope_load.
 */
typedef struct {
    /* The .scope file: its name, its text, its tokens and its tree (sema.syntax's nodes). */
    const char *file;
    const char *src;
    const MsfLexerToken *tokens;
    const MsfParserResult *tree;

    /* The language's tables, which every name in the file is resolved against: its .syntax's
       node kinds and fields, its .lx's token kinds and their forms and flags. */
    const MsfParserTables *syntax;
    const MsfLexerTables *lexer;

    /* Rules kept as tables: an entry per line, or per node kind of the line's KINDS. */
    VEC(MsfSemaScope) scopes;
    VEC(MsfDeclare) declares;
    VEC(MsfSemaPattern) patterns;
    VEC(MsfSemaSkip) skips;
    VEC(MsfSemaImplicit) implicits;
    VEC(MsfSemaMembers) members;
    VEC(MsfSemaAlias) aliases;
    VEC(MsfSemaSame) sames;
    VEC(MsfSemaFixity) fixities;
    VEC(MsfSemaRedeclare) redeclares;
    VEC(MsfSemaWrites) writes;
    VEC(MsfSemaRelation) relations;
    VEC(MsfSemaUnused) unuseds;
    VEC(MsfSemaNeeds) needs;
    VEC(char *) relation_names;   /* each relation's name, by its number (a `check` names one) */
    VEC(MsfSemaTyped) typeds;
    VEC(MsfSemaTypeOf) type_ofs;
    VEC(MsfSemaLiteral) literals;
    VEC(MsfSemaStep) steps;

    /* `through KINDS optional 's'… [flat]`: a word that makes a node's type an optional of its
       kid's; with `flat`, an optional's the same, not one deeper. */
    MsfSemaList through_optional;
    MsfSemaList through_optional_kinds;
    bool through_flat;
    MsfSemaList through_pack_elements;
    MsfSemaList through_pack_expansions;
    int16_t pack_shape_diag;

    /* Lists of node kinds (MSF_SEMA_KIND selectors) or of spellings, each of its own kind of
       line: `optional`, `chain`, `through`, `arguments`, `apply`, `spelled`, `none`, `top`,
       `bottom`, `covariant`, `erases`, `bridges`, `closures`, `bounds`, `equates`, `explicit`. */
    MsfSemaList optional_kinds;
    MsfSemaList implicit_kinds;
    MsfSemaList metatype_kinds;
    MsfSemaList metatype_words;
    MsfSemaList chains;
    MsfSemaList throughs;
    MsfSemaList through_exprs;
    MsfSemaList arguments;
    MsfSemaList applies;
    MsfSemaList apply_literals;
    MsfSemaList spelled;
    MsfSemaList nones;
    MsfSemaList discards;
    MsfSemaList tops;
    MsfSemaList bottoms;
    MsfSemaList covariants;
    MsfSemaList erases;
    MsfSemaList bridges;
    MsfSemaList implicit_bridges;
    MsfSemaList interconverts;
    MsfSemaList closures;
    bool closures_captures_said;
    MsfSemaFacts capture_facts;
    MsfSemaFacts capture_but;
    MsfSemaList all_pointers;
    MsfSemaList pointer_elements;
    MsfSemaList readonly_pointers;
    uint32_t dynamic_self_text;
    uint32_t dynamic_self_ntext;
    uint32_t empty_tuple_text;
    uint32_t empty_tuple_ntext;
    MsfSemaList dynamic_self_kinds;
    MsfSemaList all_inert_types;
    MsfSemaList all_pack_words;
    MsfSemaList all_sealed_kinds;
    MsfSemaList all_requires_texts;
    MsfSemaList all_conforms_names;
    MsfSemaList enclosing_implicit_names;
    MsfSemaList implied_synth_protocols;
    MsfSemaList all_step_itself;
    MsfSemaList bounds;
    MsfSemaList bounds_unless;
    MsfSemaList equates;
    MsfSemaList equates_by;
    MsfSemaList explicit_protocols;
    MsfSemaList explicit_kinds;

    /* `write WORD 'mark'…`: one spelling per mark (MSF_SEMA_MARK_*). */
    MsfSemaList marks[MSF_SEMA_NMARKS];

    /* Calls: their signatures, arguments, the engine's decisions (`when`), what a place
       expects and converts. `… reports d`: the diag, -1 none. */
    VEC(MsfSemaSignature) signatures;
    VEC(MsfSemaCall) calls;
    VEC(MsfSemaTrailing) trailings;
    VEC(MsfSemaWhen) whens;
    MsfSemaList contextuals;
    int contextual_reports;
    int arguments_reports;
    VEC(MsfSemaExpects) expects;
    VEC(MsfSemaTupleOf) tuples;
    VEC(MsfSemaConverts) converts;

    /* Rules of one line each: `circular`, `opaque K unless R "w"`, `typedthrow`,
       `constrains`, `conditional`, `builder`, `interpolation`. */
    int circular;
    int opaque;
    int opaque_unless;
    uint32_t opaque_word;
    uint32_t nopaque_word;
    struct {
        MsfSemaList kinds;
        MsfSemaList except;
        uint16_t field;
        MsfSemaFactId throws;
        MsfSemaFactId typed;
        int16_t diag;
        uint32_t any;
        uint32_t nany;
        MsfSemaList infers;
        MsfSemaList but;
        MsfSemaFlags under;
    } typedthrow;
    struct {
        int16_t node;
        int16_t diag;
        int16_t conflicting;
    } constrains;
    MsfSemaConditional conditional;
    uint32_t conditional_said; /* the spelling words of `conditional` said: one bit each */
    MsfSemaBuilder builder;
    struct {
        int16_t literal;
        int16_t part;
        uint32_t via;
        uint32_t nvia;
        uint32_t append;
        uint32_t nappend;
        uint32_t append_literal;
        uint32_t nappend_literal;
        uint32_t init;
        uint32_t ninit;
    } interpolation;

    /* Kinds of types: what they inherit, what they require, what is synthesized for them. */
    VEC(MsfSemaKind) kinds;
    VEC(MsfSemaInherits) inherit_rules;
    VEC(MsfSemaTwins) twins;
    VEC(MsfSemaUnfound) unfounds;
    MsfSemaRequirements requirements;
    VEC(MsfSemaSynthesizes) synthesizes;
    VEC(MsfSemaSuppression) suppressions;
    MsfSemaRawType rawtype;
    MsfSemaMemberTypes membertypes;
    MsfSemaStored stored;

    /* Facts and flags (numbered by their names' order in fact_names, flag_names); contexts,
       resets and the `check` lines with their clauses. */
    VEC(MsfSemaFact) facts;
    VEC(char *) fact_names;
    VEC(MsfSemaContext) contexts;
    VEC(char *) flag_names;
    VEC(MsfSemaReset) resets;
    VEC(MsfSemaCheck) checks;
    VEC(MsfSemaClause) clauses;

    /* Where a declaration is seen from and what a choice finds: `fileonly`, `moduleonly`,
       `witnessed`. */
    MsfSemaFacts fileonly;
    MsfSemaFacts fileonly_but;
    MsfSemaFacts moduleonly;
    bool witnessed;
    MsfSemaFacts witnessed_but;
    int moduleonly_unless;

    /* How a call's candidates are chosen; where an associated type's witness is found. */
    uint8_t rank;                          /* `rank`: MSF_SEMA_RANK_* */
    uint8_t rank_by[MSF_SEMA_NBY];         /* `rank by …` */
    uint8_t nrank_by;
    uint8_t rank_when[MSF_SEMA_NBY];       /* `rank when …` */
    uint8_t rank_specialized[MSF_SEMA_NSPEC]; /* `rank specialized …` */
    uint8_t nrank_specialized;
    uint8_t rank_shadowed;                 /* `rank shadowed …` */
    MsfSemaFacts rank_avoided;             /* `rank by FACT…`: candidates declared with one
                                              are worse */
    MsfSemaFacts rank_disfavored;          /* `rank disfavored FACT…` */
    uint8_t force_phases[MSF_SEMA_NFORCE]; /* `force …` */
    uint8_t nforce_phases;
    uint8_t force_ripen_before;
    uint8_t witness_by[MSF_SEMA_NWITNESS]; /* `witness …` */
    uint8_t nwitness_by;

    /* `again ["P"…] diag D`, `metatyped "name"`, `said KIND "word" [renamed …] [version …]`. */
    MsfSemaList again_names;
    int16_t again_named_diag;
    int16_t again_diag;
    uint32_t metatyped;
    uint32_t nmetatyped;
    int16_t said_node;
    uint32_t said_word;
    uint32_t nsaid_word;
    uint32_t renamed_word;
    uint32_t nrenamed_word;
    uint32_t renamed_before;
    uint32_t nrenamed_before;
    uint32_t renamed_after;
    uint32_t nrenamed_after;
    MsfSemaFacts said_version;

    /* More rules of one line each (or a few: `succeeds`, `holds`, `effect`, `conforms`). */
    MsfSemaExhaustive exhaustive;
    MsfSemaKeyPath keypath;
    MsfSemaSucceeds succeeds[MSF_SEMA_MAX_SUCCEEDS];
    uint32_t nsucceeds;
    MsfSemaInitializers initializers;
    MsfSemaInitCalls init_calls;
    MsfSemaOverrides overrides;
    MsfSemaMemberwise memberwise;
    MsfSemaTypeValue typevalue;
    MsfSemaHolds holds[MSF_SEMA_MAX_HOLDS];
    uint8_t nholds;
    MsfSemaEffect effects[MSF_SEMA_MAX_EFFECTS];
    uint8_t neffects;
    MsfSemaLevels levels;
    VEC(MsfSemaConforms) conforms;

    /* `operators KIND [unfound D] ['op' D]…`: the token kind of operators; the diag of one no
       candidate takes, and of these spellings (up to 4). */
    int operators_kind;
    int operator_unfound;
    MsfSemaList unfound_ops;
    int16_t unfound_op_diags[4];

    /* Type names in `text`: of the literals by spelling (`spelled`), of the protocol a type
       adopts to take `nil` (`none … as`), of the type an optional's members are of. */
    uint32_t spelled_text;
    uint32_t spelled_ntext;
    uint32_t none_text;
    uint32_t none_ntext;
    uint32_t optional_text;
    uint32_t optional_ntext;

    /* The diagnostics, by name. A `same` rule's diag is found by its name once all are read:
       the rule's node and the name, one each per entry of `sames`. */
    VEC(MsfSemaDiagDef) diags;
    VEC(uint32_t) same_lines; /* a same rule's diag, by name until all are read */
    VEC(char *) same_diags;

    /* What the lists are runs of: selectors; spellings, (offset, length) pairs into text. */
    VEC(MsfSemaSelector) selectors;
    VEC(uint32_t) spellings;
    VEC(char) text;

    /* `names KIND [FORM] [except 's'…] [declares KIND 's'…] [modules] [implicit "M"…]`. */
    int names_kind;
    int names_quoted;
    int names_declared;
    bool names_modules;
    MsfSemaList names_refer;
    MsfSemaList names_except;
    MsfSemaList implicit_modules;
} Reader;



/* ============================================================
 * tree.c
 * ============================================================ */

/* The fact the leaf names, added to `facts`. */
void add_fact_named(Reader *reader, MsfSemaFacts *facts, uint32_t id);

/* The strings that follow the node's kid `index`, up to kid `end`, added to the list; the
   index of the last one (`index` when there is none). */
uint32_t add_strings_after(Reader *reader, uint32_t id, uint32_t index, uint32_t end,
                           MsfSemaList *list);

/* The text added to the text table (MsfSemaTables.text); where it starts there. */
uint32_t add_text(Reader *reader, const char *text);

/* The leaf's text added to `text`: its offset; its length into *length. */
uint32_t add_text_of(Reader *reader, uint32_t id, uint32_t *length);

/* The diag the leaf names (a `diag` line before its use). */
int diag_named(Reader *reader, uint32_t id);

/* The node kinds a Kinds node names (`Block, Closure`), one per kid, as a new array of
   exactly that many (the caller frees it); how many into *count. */
int *each_kind(Reader *reader, uint32_t kinds, size_t *count);

/* The fact the leaf names; with `add`, a new one when it names none. */
int fact_of(Reader *reader, uint32_t id, bool add);

/* The facts the kids of a node name, from kid *at on, up to a leaf spelled `stop` or
   `other_stop` (NULL: none) or the last kid; *at is left at the stop. */
MsfSemaFacts facts_until(Reader *reader, uint32_t id, uint32_t *at, const char *stop,
                         const char *other_stop);

/* Ends the program with the message, said at the line of the node `id`: `file:line: message`. */
__attribute__((noreturn, format(printf, 3, 4)))
void fail(const Reader *reader, uint32_t id, const char *format, ...);

/* The field the leaf names, numbered from 1; an error when it names none. */
uint16_t field(const Reader *reader, uint32_t id);

/* A new list of the fields the node's kids name (MSF_SEMA_FIELD). */
MsfSemaList fields_list(Reader *reader, uint32_t node);

/* The bit of the flag the leaf names. */
MsfSemaFlags flag_bit_named(Reader *reader, uint32_t id);

/* The flag the leaf names; with `add`, a new one when it names none. */
int flag_of(Reader *reader, uint32_t id, bool add);

/* Whether the leaf's text is a whole number in decimal: one digit or more. */
bool is_decimal(const Reader *reader, uint32_t id);

/* Whether the leaf names a fact (a `fact` line before it). */
bool is_fact(const Reader *reader, uint32_t id);

/* Whether the node is a leaf, one token. */
bool is_leaf(const Reader *reader, uint32_t id);

/* Whether the node is a string leaf ('…', "…"). */
bool is_string(const Reader *reader, uint32_t id);

/* Whether the node is a leaf that is no string: a word or a name. */
bool is_unquoted_leaf(const Reader *reader, uint32_t id);

/* Whether the leaf is the word: a name spelled so, not a string. */
bool is_word(const Reader *reader, uint32_t id, const char *word);

/* The node's kid at `index`. */
uint32_t kid_of(const Reader *reader, uint32_t id, uint32_t index);

/* The node kinds a Kinds node names, added to the list (MSF_SEMA_KIND). A list written on
   several lines is one list: the lines must follow one another, nothing added in between. */
void kinds_list(Reader *reader, uint32_t kinds, MsfSemaList *list);

/* Whether the node is the word: a leaf that is no string (or a node starting with that word); a
   string is never a word. */
bool leaf_is(const Reader *reader, uint32_t id, const char *word);

/* Whether the leaf is a string of that content (its quotes aside). */
bool string_is(const Reader *reader, uint32_t id, const char *content);

/* The bit of the token kind's flag of that name (the last, should two have it); 0: none. */
uint32_t lexer_flag(const Reader *reader, int32_t kind, const char *name);

/* The token kind's form of that name (the last, should two have it); -1: none. */
int lexer_form(const Reader *reader, int32_t kind, const char *name);

/* The lexer's token kind of that name; -1: none. */
int32_t lexer_kind(const Reader *reader, const char *name);

/* The text of the line the node starts on (a `check`'s head), a new string. */
char *line_of(Reader *reader, uint32_t id);

/* One selector added to the list: what it selects (MSF_SEMA_KIND, MSF_SEMA_FIELD, …) and
   which. */
void list_add(Reader *reader, MsfSemaList *list, uint8_t what, uint16_t id);

/* An empty list of selectors. A list is one run of list_adds: nothing else is added to
   `selectors` in between. */
MsfSemaList list_start(const Reader *reader);

/* A new list of the node kinds a Kinds node names (MSF_SEMA_KIND): never joined to a list of
   an earlier line (kinds_list starts a new one when the list is empty). */
MsfSemaList new_kinds_list(Reader *reader, uint32_t kinds);

/* How many kids the node has. */
uint32_t nkids(const Reader *reader, uint32_t id);

/* The node kind of the language's .syntax the leaf names; an error when it names none. */
int node_kind(const Reader *reader, uint32_t id);

/* The node `id` of the tree. */
const MsfParserNode *node_of(const Reader *reader, uint32_t id);

/* A word of a pattern or of `unless`, added to the list: `kids` and `leaves` (where `words`),
   a field, or a node kind. */
void selector(Reader *reader, MsfSemaList *list, uint32_t id, bool words);

/* The leaf's text added to the list of spellings (its offset and length; the text to `text`). */
void spelling_add(Reader *reader, MsfSemaList *list, uint32_t id);

/* A new list of the spellings of the node's kids from kid `from` on. */
MsfSemaList spelling_list(Reader *reader, uint32_t id, uint32_t from);

/* An empty list of spellings. A list is one run of spelling_adds: nothing else is added to
   `spellings` in between. */
MsfSemaList spellings_start(const Reader *reader);

/* Whether the node's first token is a string: a string leaf, or a node that starts with one. */
bool starts_with_string(const Reader *reader, uint32_t id);

/* A leaf's text, a new string; a string's without its quotes. */
char *text_of(const Reader *reader, uint32_t id);

/* The leaf names a token kind of the lexer (into *token_kind), or else a node kind (into
   *node); an error when it names neither. */
void token_or_node_kind(const Reader *reader, uint32_t id, int16_t *token_kind,
                        int16_t *node);

/* Where a rule's node is, for MSF_WHY: `file:line: its line`, or `file:line: head / its line`
   with a head (a clause's, after the line of the rule it is in). The text is added to `text`:
   its offset into *where, its length into *nwhere. */
void where_of(Reader *reader, uint32_t id, const char *head, uint32_t *where,
              uint32_t *nwhere);

/* The index of the word among `words` the leaf is; -1: none. */
int word_index(const Reader *reader, uint32_t id, const char *const *words, int count);


/* ============================================================
 * names.c
 * ============================================================ */

/* alias KIND NAME_FIELD TYPE_FIELD: another name of a type, the node kind, the field of the
   name, the field of the type it names */
void read_alias(Reader *reader, uint32_t id);

/* `declare KIND [FIELD | FIELD…] [as pattern] [after …] [except KIND FIELD] [everywhere]
   [overloads] [hides] [refers [without FIELD]] [unless …] [through KIND]`: where a node of the
   kind declares a name, and where the name is seen. */
void read_declare(Reader *reader, uint32_t id);

/* `diag NAME [warning [body FLAG] | sil | inner | outer] "message"`: a diagnostic, named by
   the rules after it. */
void read_diag(Reader *reader, uint32_t id);

/* fileonly FACT… [but FACT…]: declarations seen from their own file only. */
void read_fileonly(Reader *reader, uint32_t id);

/* implicit [numbered] "name" in KINDS [at FIELD | past KINDS] [within KIND] [typed …]
   [when 'w'…] [unless …]: a scope node of those kinds declares a name the source does not
   spell (`numbered "$"`: every name of the prefix and digits) */
void read_implicit(Reader *reader, uint32_t id);

/* levels LEVEL… [but FACT…] [outermost F G "w"] [around KIND… 'w'…]: the levels a declaration
   is seen at, narrowest first; one of them the default. `but`: with one of the facts, a
   declaration's narrowest is its setter's. */
void read_levels(Reader *reader, uint32_t id);

/* `members KIND NAME_FIELD MEMBERS_FIELD INHERITS_FIELD [extends] [around] [requires FIELD KIND
   'spelling']`: a type's declaration, the fields of its name, its members and what it
   inherits. */
void read_members(Reader *reader, uint32_t id);

/* moduleonly FACT… [unless FACT]: the levels a declaration of another module is not seen at,
   but in a file with a node of the `unless` fact. */
void read_moduleonly(Reader *reader, uint32_t id);

/* `names KIND [FORM] [except 's'…] [declares KIND 's'…] [modules]`: the token kind that is a
   name, its quoted form, the spellings of it that are no name, the token kind that is a name
   only where declared; `modules`: a module's name is a name too. */
void read_names(Reader *reader, uint32_t id);

/* pattern KINDS SELECTOR… [unless …]: in a pattern, where a node of those kinds binds names
   (its kids, its leaves, the kids in a field, the kids of a kind) */
void read_pattern(Reader *reader, uint32_t id);

/* said KIND "word" [renamed 'w' "before" "after"] [version FACT…]: the string a declaration
   says, in a node of the kind whose first word is that; `renamed`: with none, the string of
   one whose first word is w, between the two texts; `version`: the facts of the version it is
   gated by. */
void read_said(Reader *reader, uint32_t id);

/* `same KINDS [FIELD] diag NAME [typed NAME]`: every kid of a node of the kinds (in the field)
   binds the same names. The diag is found by its name once all are read (same_diags). */
void read_same(Reader *reader, uint32_t id);

/* `scope KINDS ordered|unordered [over FIELD…]`: a node of the kinds is a scope; `over`: only
   its kids in those fields are in it. */
void read_scope(Reader *reader, uint32_t id);

/* skip KINDS (deep | FIELD…) [except KINDS]: the leaves of a node of those kinds (in those
   fields; `deep`: at any depth) are no references; a node of the `except` kinds in the fields
   is no name */
void read_skip(Reader *reader, uint32_t id);

/* unfound KINDS [diag D] [modules [own D]] [unless FLAG…] [except "s"…]: a name no lookup
   finds, a kid of a node of those kinds (`any`: of any kind), is D, but for the `except`
   spellings and where one of the flags is */
void read_unfound(Reader *reader, uint32_t id);

/* `write WORD 'mark'… …`: the marks a message writes a type with, each word's in the order its
   MSF_SEMA_MARK_* say. */
void read_write(Reader *reader, uint32_t id);


/* ============================================================
 * declarations.c
 * ============================================================ */

/* again ["P"…] diag D: a type that inherits a name an earlier declaration of it inherits
   already: D, of the names given (again_named_diag), or of the others (again_diag). */
void read_again(Reader *reader, uint32_t id);

/* conforms KINDS 'word' when inherits "Name": a type declared with the word that inherits
   anything inherits the type of the name too */
void read_conforms(Reader *reader, uint32_t id);

/* effect KINDS FLAG… [but FLAG…] words 'w'… [declared FACT…] reports D "word" [where D
   otherwise D]: a node of the kinds with a node of a `has` flag under it (none of `but`), where
   a function type written without the words is expected: D. Four lines at most (bit e of
   MsfSemaTy.effects: the e-th). */
void read_effect(Reader *reader, uint32_t id);

/* explicit "P"… in 'kind'…: a type of those kinds conforms to those protocols only as a
   declaration or an extension says. */
void read_explicit(Reader *reader, uint32_t id);

/* holds FLAG HAS but FLAG… [direct]: a call's flag, set when a node under its arguments has
   flag HAS and none of the others. Four lines at most. */
void read_holds(Reader *reader, uint32_t id);

/* inherits [extension] 'w'… from (final | named "N" | 'w'…) diag D [past KINDS]: a type of
   those kinds (an extension of one) that inherits a type of those kinds (a final one; the
   name N) is D */
void read_inherits(Reader *reader, uint32_t id);

/* init_calls THROWS super "b" delegate "d" diag F G: what a class's initializers call (the
   superclass's, `super.init`; another of its own, `self.init`) and the diags of that. */
void read_init_calls(Reader *reader, uint32_t id);

/* initializers INIT 'k'… CONVENIENCE REQUIRED OVERRIDE "member" diag D E [required R]
   [at end|next_line]: the initializers of a class of the kind words and of its superclass;
   their facts, the word they are named by, the diags. */
void read_initializers(Reader *reader, uint32_t id);

/* keypath KIND types "R" "W" "RW" members FACT… [indexed FACT…] writable FACT… [but FACT…]
   [or FACT…] reference 'k'… erased "T"… [function [D]] [applied "label"…] [plain D]
   [rootless D [erased D in KINDS]] [method FACT… diag D E] [unsettable L G [R]]: key paths
   (`\S.x`), a node of the kind; one line */
void read_keypath(Reader *reader, uint32_t id);

/* kind KINDS 'w'… [final 'f'…] [sealed 's'…]: a type's kind is the word of those it is
   declared with; final with a `final` word; a type of a `sealed` kind is inherited by none */
void read_kind(Reader *reader, uint32_t id);

/* membertypes FACT… [but FACT…] in FIELD by FIELD cases KIND FIELD [never function [tuple]]
   [structural "P"…]: the types a type's members have, for a `members` synthesis */
void read_membertypes(Reader *reader, uint32_t id);

/* memberwise 'k'… STORED but F… unless F… skip F… (default F…)+ [empty 'k'…]
   [alongside 'k'…] diag D [redeclared D [E]]: the initializers a type of the kind words with
   none of its own has. A word says what the names after it are; facts go to the last word's
   set. */
void read_memberwise(Reader *reader, uint32_t id);

/* overrides 'k'… OVERRIDE of OVERRIDABLE but F… agree F… diag D [records F…] [untyped F…]
   [covariant F…]: a member that overrides a superclass's without saying so: D. A word says
   which set the facts after it go to. */
void read_overrides(Reader *reader, uint32_t id);

/* rawtype ELEMENT PARAMS literal "P"… equatable "P" diag A B C D: the raw type of an enum must
   conform to one of the `literal` protocols and to the `equatable` one */
void read_rawtype(Reader *reader, uint32_t id);

/* redeclare KINDS diag D [apart KIND branches KINDS] [words 's'…] [key F, …] [labels]: a
   second declaration of a name by a node of those kinds is D */
void read_redeclare(Reader *reader, uint32_t id);

/* requirements 'kind' in "M"… raw 'k'… optional FACT… [operator FACT] diag D E: a type that
   inherits a type of the kind must have what it requires; not met: D, labels that differ: E */
void read_requirements(Reader *reader, uint32_t id);


/* stored KIND type F value F unless F: a stored property, its type and its value in those
   fields; not one with a kid in the `unless` field */
void read_stored(Reader *reader, uint32_t id);

/* suppression NODE "word" in FIELD 'kind'… diag D: a type of those kinds has the capability
   unless a node of the kind in the field suppresses it (`~Copyable`) */
void read_suppression(Reader *reader, uint32_t id);

/* synthesizes "P"… in 'kind'… [when raw | unless raw | unless has KIND KIND] [only "r"…]
   [with FACT] [members] [implied]: what the protocols require is made by the compiler for a
   type of those kinds */
void read_synthesizes(Reader *reader, uint32_t id);

/* twins KINDS "p"… [when KIND [value "m"] [member "m"]]: each name a node of those kinds
   declares (with a kid of kind KIND) has twins, the name with each prefix */
void read_twins(Reader *reader, uint32_t id);

/* typedthrow KINDS FIELD THROWS except KINDS reports D "any" …: a call (not under a node of
   the `except` kinds) of a declaration that throws another type than the one the node's field
   names: D. "any": what one throws with no type written. */
void read_typed_throw(Reader *reader, uint32_t id);

/* unused KINDS in KINDS except F, … [determined F] diag D: a name a node of those kinds
   declares in a node of the `in` kinds that no reference there finds (but in the `except`
   fields) is D */
void read_unused(Reader *reader, uint32_t id);

/* writes FLAG … | writes through 'k'… [but FACT…] | writes expected FACT | writes enclosing:
   what a write changes */
void read_writes(Reader *reader, uint32_t id);


/* ============================================================
 * types.c
 * ============================================================ */

/* arguments KINDS [reports D]: a node whose kids are the arguments of the type it is in; D: an
   argument that does not conform to what its parameter is constrained to. */
void read_arguments(Reader *reader, uint32_t id);

/* bottom "T"…: the types whose values convert to every type. */
void read_bottom(Reader *reader, uint32_t id);

/* bounds KINDS [unless 'w'…]: a requirement that gives a type parameter a constraint; not one
   with a token spelled as one of the words. */
void read_bounds(Reader *reader, uint32_t id);

/* bridges "T" "U"…: pairs, where a value is cast, one of a type reaching the first is the
   second. */
void read_bridges(Reader *reader, uint32_t id);
void read_interconverts(Reader *reader, uint32_t id);

/* chain KINDS: an expression of a base, then steps on its type, kid by kid. */
void read_chain(Reader *reader, uint32_t id);

/* circular diag D: declarations typed by their values whose values come back to them: D. */
void read_circular(Reader *reader, uint32_t id);

/* force PHASE…: solver forcing phases in order (`ripen` marks force_ripen_before). */
void read_force(Reader *reader, uint32_t id);

/* closures KINDS: a node of these kinds is a function's value. */
void read_closures(Reader *reader, uint32_t id);

/* contextual KINDS [reports D]: a node whose name is a member of the type its place expects;
   D: a name the type has not. */
void read_contextual(Reader *reader, uint32_t id);

/* covariant "T"…: the generic types whose values convert where their arguments do. */
void read_covariant(Reader *reader, uint32_t id);

/* equates KINDS 'w'…: a requirement with a token spelled as one of the words says its two
   types are one. */
void read_equates(Reader *reader, uint32_t id);

/* erases "T" "P"…: pairs, a type a value converts to when its type conforms to the protocol. */
void read_erases(Reader *reader, uint32_t id);

/* expects KINDS (operands [without KIND] | PLACE outer [with KIND] | PLACE elementwise |
   PLACE from [KINDS] FIELD [expr]) [alone] [in KINDS] [match 'op' [casts KIND KIND]]
   [differs D]: the type an expression of a node of those kinds expects */
void read_expects(Reader *reader, uint32_t id);

/* interpolation LITERAL PART via "s" append "s" literal "s" init "s": a literal of the first
   kind with kids of the second is made through the members of those names (the strings after
   the words: kids 3, 5, 7, 9). */
void read_interpolation(Reader *reader, uint32_t id);

/* metatyped "name": a call of a function of the name is of the metatype of its argument's
   type. */
void read_metatyped(Reader *reader, uint32_t id);

/* none 'w'… [as "P"] [discard 'w'…]: a leaf spelled so is no value (of the optional type its
   place expects); `as`: the protocol a type adopts to take it; `discard`: a leaf spelled so,
   an operand, is of the type of the other one. */
void read_none(Reader *reader, uint32_t id);

/* opaque KIND unless KIND "w": a value of a type parameter of the file converts to no plain
   value type, unless a node of the second kind in the file has the word (`where T == Int`). */
void read_opaque(Reader *reader, uint32_t id);

/* `optional KINDS "Name" [implicit KINDS] [metatype KINDS 's'…]`: a kid of the kinds makes a
   type node's type optional; the type an optional's members are of; `metatype`: a kid that
   makes it the type itself (`T.Type`), and the members that do so where an expression is. */
void read_optional(Reader *reader, uint32_t id);

/* spelled 'w'… as "T": literals by their spelling, of the type (the last kid). */
void read_spelled(Reader *reader, uint32_t id);

/* step KINDS (member … | subscript … | call ["name"] | operator | trailing | chain | unwrap):
   what a node of those kinds, a step of a chain (`a.b`, `a()`, `a[i]`, `a!`), makes of the
   type before it */
void read_step(Reader *reader, uint32_t id);

/* succeeds KIND 'w'… reports D: a node of the kind whose words are these (`x as? T`) that
   surely succeeds is D */
void read_succeeds(Reader *reader, uint32_t id);

/* through KINDS [optional 'w'… [flat]]: a node of one kid has its kid's type; with a word kid
   spelled as one of the words, an optional of it (`try? x`); `flat`: an optional's the same,
   not one deeper. One `optional` line in all. */
void read_through(Reader *reader, uint32_t id);

/* top "T"…: the types every value converts to. */
void read_top(Reader *reader, uint32_t id);

/* tuple KINDS [element KIND] [label FIELD] [value FIELD]: a node of those kinds is a tuple, its
   kids its elements; a kid of the `element` kind one with its label and its value in those
   fields */
void read_tuple(Reader *reader, uint32_t id);

/* `type KINDS (first | last | function [KIND "->" "()"] | each [inert "w"…] | none | "Name"…)
   [marks 's'…] [optional 's'…] [coerces 's'…] [pack 's'…] [opaque 's'…] [test 's' "Type"]
   [concurrent KIND 's'… [isolated capital]]`: the type a type node of the kinds names. */
void read_type_of(Reader *reader, uint32_t id);

/* `typed KINDS (itself | enclosing [calls F] | self [calls F] | matched | referred | "Name"
   [calls] | FIELD [expr] [calls] [unwraps] [element "E"]) [parameter] [bound F] [optional FACT]
   [default F]`: the type of a declaration of the kinds. */
void read_typed(Reader *reader, uint32_t id);

/* typevalue FACT within KINDS in KINDS diag D: a name every target of which has the fact (a
   type) used as a value, where a value goes: D. */
void read_typevalue(Reader *reader, uint32_t id);


/* ============================================================
 * calls.c
 * ============================================================ */

/* apply KINDS [literals KINDS]: a node whose operator leaf is applied to its other kids;
   `literals`: an apply whose literals wait while their own types differ. */
void read_apply(Reader *reader, uint32_t id);

/* call KINDS ARG_KIND LABEL_FIELD [unlabeled KINDS [within KINDS]] [hidden "_"]: a call's
   arguments, its kids of the kind labeled by their leaf in the field */
void read_call(Reader *reader, uint32_t id);

/* constrains KIND reports D [conflicting D]: an argument of a call of an outermost function of
   the kind that does not conform to its parameter's constraint: D; two sure arguments of
   different plain types for one type parameter: the `conflicting` one. */
void read_constrains(Reader *reader, uint32_t id);

/* converts KINDS (FIELD | WORD) [with KIND] [in KINDS] reports D [unwrap D] values "T"… …: the
   expression in the field (or the kids the word says) must be of the type its place expects;
   D where it is not. One rule per kind, each read from the whole line. */
void read_converts(Reader *reader, uint32_t id);

/* fixity KINDS FACT [reports D]: the operator applied in a node of the kinds is one of its
   candidates with the fact; D: none of them has it. One rule per kind. */
void read_fixity(Reader *reader, uint32_t id);

/* needs KINDS FIELD "P" reports D [when|unless 'w'…]: the expression in the field must
   conform to the protocol, else D; only a node with (`when`) or without a word kid of those
   spellings. One rule per kind, sharing the spellings. */
void read_needs(Reader *reader, uint32_t id);

/* operators KIND [unfound D ('op' D)…]: the token kind of operators; D: one with no candidate
   at all, or the diag of its spelling (4 spellings at most, the others passed over). */
void read_operators(Reader *reader, uint32_t id);

/* rank [by MEASURE… FACT…] [labels] [results]: how a call's candidates are chosen and
   reported. The measures after `by` in order (MSF_SEMA_NBY kept at most, the rest passed
   over); a fact after them, a candidate declared with it the worse. */
void read_rank(Reader *reader, uint32_t id);

/* signature KINDS PARAMS_FIELD PARAM_KIND LABEL_FIELD [any] [twice FIELD] [ROLE FACT]…: what a
   declaration of those kinds takes, the kids of the kind in the field, each labeled by its
   leaf in the label field; a parameter with a role's fact has that role */
void read_signature(Reader *reader, uint32_t id);

/* trailing KINDS LABELED_KIND LABEL_FIELD [forward]: trailing closures, the node's kids, the
   labeled ones of the kind, their labels in the field */
void read_trailing(Reader *reader, uint32_t id);

/* `when TOPIC WORD… -> RESULT [at PLACE] [cheapest]`: one decision of the engine's; the first
   line of the topic whose words all hold says. */
void read_when(Reader *reader, uint32_t id);

/* witness MEASURE…: where a type's witness of an associated type is found, in order
   (MSF_SEMA_NWITNESS measures at most). */
void read_witness(Reader *reader, uint32_t id);

/* witnessed [but FACT…]: a requirement a choice finds on a concrete type stands for the type's
   witness of it; not one with a fact after `but`. */
void read_witnessed(Reader *reader, uint32_t id);


/* ============================================================
 * checks.c
 * ============================================================ */

/* check (calls | refs | decls | uses | nodes | levels | writes | cycles) HEAD…, then clauses:
   CONDITION… -> (DIAG | none) REPORT…: at each subject the head names, the first clause whose
   condition holds says the diag */
void read_check(Reader *reader, uint32_t id);

/* context FLAG [in KINDS] [FIELD] [after FLAG] [except KINDS] [preceded] [when …]: a flag a
   place has under a node of those kinds */
void read_context(Reader *reader, uint32_t id);

/* exhaustive NODE CASE LABEL 'default' ELEMENT_FACT diag D [unknown 'w' diag E] [values 's'…]
   [optional 'nil' "Type" 'none' 'some'] [tuple KIND] [guard KIND]: a switch with no `default`
   whose labels' patterns do not cover all values is D */
void read_exhaustive(Reader *reader, uint32_t id);

/* fact NAME ('w' | FIELD | is KINDS | before 'w'… | words 'w'… | in FIELD 'w'… |
   has FACT… [but FACT…] [in FIELD] | conforms "P"… | lacks "P"… | of 'w'… | …)…: a fact a
   node has when it is so; a new fact, named once */
void read_fact(Reader *reader, uint32_t id);

/* relation NAME FACT… [but FACT…] through FACT… [but FACT…] in FIELD by FIELD: from a type
   declaration with the facts to the types its members with the `through` facts name (for
   `check cycles`) */
void read_relation(Reader *reader, uint32_t id);

/* reset (KINDS | once FLAG…) [for FLAG…]: the flags (all with no `for`) pass in from around
   no node of those kinds; `once`: once one of them is set, none of them is farther out */
void read_reset(Reader *reader, uint32_t id);


/* ============================================================
 * literals.c
 * ============================================================ */

/* `builder FACT WORD what… …`: as `conditional`, each word says what the names or strings
   after it are (sema.syntax: builder). FACT: that of a result builder type's declaration. */
void read_builder(Reader *reader, uint32_t id);

/* `conditional WORD what… WORD what…`: each word says what the names or strings after it are
   (sema.syntax). A word of node kinds takes one kind (`branches`: several); a word of spellings
   takes the strings after it. */
void read_conditional(Reader *reader, uint32_t id);

/* `literal KINDS "Type" [of "A" [captures …]] [with KIND] [spelled 's'… [values "n"…]]
   [contextual] [coerced] [elements "E"…] [negates] [digits "_" [radix "p" "n"…]] [as "P"…
   [inits "l"…] [single …]] [text KIND FORM [margin …]]`: a literal of a node kind or a token
   kind of the lexer, and its type. Each kind is a literal of its own, its clauses read for it. */
void read_literal(Reader *reader, uint32_t id);


/* ============================================================
 * emit_arrays.c
 * ============================================================ */

/* signatures[], calls[], whens[], trailings[], tuples[], expects[], converts[]. */
void write_call_arrays(const MsfSemaTables *tables, FILE *code);

/* synthesizes[], suppressions[], conforms[]. */
void write_conformance_arrays(const MsfSemaTables *tables, FILE *code);

/* diags[], patterns[], skips[], implicits[]. */
void write_diagnostic_and_pattern_arrays(const MsfSemaTables *tables, FILE *code);

/* facts[], contexts[], resets[], checks[], clauses[]. */
void write_fact_and_check_arrays(const MsfSemaTables *tables, FILE *code);

/* scopes[], declares[], members[], aliases[]. */
void write_name_arrays(const MsfSemaTables *tables, FILE *code);

/* typeds[], type_ofs[], literals[], steps[]. */
void write_node_type_arrays(const MsfSemaTables *tables, FILE *code);

/* NAME_scope.gen.h: the tables' extern, msf_sema_tables_NAME. */
void write_scope_header(const char *name, const char *source, FILE *header);

/* selectors[], spellings[], text[]. */
void write_text_arrays(const MsfSemaTables *tables, FILE *code);

/* kinds[], inherits[], twins[], unfounds[]. */
void write_type_kind_arrays(const MsfSemaTables *tables, FILE *code);

/* sames[], redeclares[], writes[], needs[], unuseds[], relations[], fixities[]. */
void write_use_and_relation_arrays(const MsfSemaTables *tables, FILE *code);

/* Precompiled AOT index, dependency, and mask arrays. */
void write_aot_arrays(const MsfSemaTables *tables, FILE *code);

/* compile.c: static AOT rule compilation into MsfSemaTables. */
void compile_aot_tables(const Reader *reader, MsfSemaTables *tables);

#endif
