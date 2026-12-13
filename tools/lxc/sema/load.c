/*
 * sema/load.c
 *
 * scope_load: the Reader made with its defaults, the file lexed and parsed, each top-level line
 * handed to its reader (declaration_readers), the tables made from the Reader.
 *
 *   THE FILE: READ, LEXED, PARSED, EACH DECLARATION READ
 *                                   the Reader's defaults; the text lexed and parsed; each line to
 *                                   its read_RULE
 *   THE TABLES MADE FROM THE READER
 *                                   new_tables: what was read handed over, group by group
 *   THE WHOLE                       scope_load
 */

#include "internal.h"


/* ============================================================
 * THE FILE: READ, LEXED, PARSED, EACH DECLARATION READ
 * ============================================================ */

/* A new Reader of the file: what no declaration has said yet is -1 (none) where 0 would name
   something (a node kind, a diag, a fact, a token kind, a level). */
static Reader *new_reader(const char *path, const MsfParserTables *syntax,
                          const MsfLexerTables *lexer) {
    Reader *reader = xcalloc(1, sizeof *reader);

    reader->file = path;
    reader->syntax = syntax;
    reader->lexer = lexer;

    reader->requirements = (MsfSemaRequirements){
        .not_met = -1, .labels_differ = -1, .operator_name = -1, .primary = -1,
        .refine = -1, .near_miss = -1, .near_miss_but = -1,
    };
    reader->rawtype.element = -1;
    reader->rawtype.value_field = UINT16_MAX;
    reader->membertypes.element = -1;
    reader->stored.node = -1;

    reader->levels.default_ = -1;
    reader->levels.outer_from = -1;
    reader->levels.outer_to = -1;

    /* A slot no level takes: no fact, compared as itself (the writer writes every slot). */
    for (int level = 0; level < MSF_SEMA_MAX_LEVELS; level++) {
        reader->levels.fact[level] = -1;
        reader->levels.like[level] = (int8_t)level;
    }

    reader->memberwise.diag = -1;
    reader->memberwise.stored = -1;
    reader->memberwise.redeclared = -1;
    reader->memberwise.redeclared_empty = -1;

    reader->typevalue.fact = -1;
    reader->said_node = -1;
    reader->again_named_diag = -1;
    reader->again_diag = -1;

    reader->exhaustive.node = -1;
    reader->exhaustive.unknown_diag = -1;
    reader->exhaustive.tuple = -1;
    reader->exhaustive.guard = -1;

    reader->keypath.node = -1;
    reader->keypath.plain = -1;
    reader->keypath.rootless = -1;
    reader->keypath.rootless_erased = -1;
    reader->keypath.function_arity = -1;
    reader->keypath.method = -1;
    reader->keypath.method_dynamic = -1;
    reader->keypath.unsettable_constant = -1;
    reader->keypath.unsettable_getonly = -1;
    reader->keypath.unsettable_reference = -1;

    reader->initializers.init = -1;
    reader->init_calls.throws = -1;
    reader->force_ripen_before = UINT8_MAX;
    reader->overrides.override_ = -1;
    reader->overrides.overridable = -1;
    reader->overrides.diag = -1;

    reader->names_kind = -1;
    reader->names_quoted = -1;
    reader->names_declared = -1;
    reader->operators_kind = -1;
    reader->operator_unfound = -1;
    reader->circular = -1;
    reader->pack_shape_diag = -1;
    reader->contextual_reports = -1;
    reader->arguments_reports = -1;
    reader->opaque = -1;
    reader->opaque_unless = -1;

    reader->typedthrow.diag = -1;
    reader->typedthrow.throws = -1;
    reader->typedthrow.typed = -1;
    reader->constrains.node = -1;
    reader->constrains.diag = -1;
    reader->constrains.conflicting = -1;

    reader->conditional.node = -1;
    reader->conditional.test = -1;
    reader->conditional.infix = -1;
    reader->conditional.prefix = -1;
    reader->conditional.group = -1;
    reader->conditional.call = -1;
    reader->conditional.arguments = -1;

    reader->interpolation.literal = -1;
    reader->interpolation.part = -1;

    reader->builder.type = -1;
    reader->builder.branch = -1;
    reader->builder.loop = -1;
    reader->builder.block = -1;
    reader->builder.attribute = -1;
    reader->builder.given = -1;
    reader->builder.availability = -1;

    reader->moduleonly_unless = -1;

    return reader;
}


/* The text cut into tokens with lx.lx's tables, the significant ones kept. The engine stopping,
   or a quote left open or ill-formed UTF-8 (a `bad` token), ends the program. */
static MsfLexerResult lex_scope_text(const char *path, const char *text) {
    const uint8_t *bytes = (const uint8_t *)text;
    MsfLexerResult lexed;

    msf_lexer_run(&msf_lexer_tables_lx, bytes, (uint32_t)strlen(text), &lexed);

    if (lexed.internal_error || lexed.out_of_memory) {
        die("%s: the engine stopped while lexing it (lx.lx)", path);
    }

    msf_lexer_significant(&msf_lexer_tables_lx, bytes, &lexed);

    for (size_t index = 0; index < lexed.ntoks; index++) {
        if (lexed.toks[index].kind == LXK_bad) {
            die("%s:%u:%u: an unterminated quote or ill-formed UTF-8", path,
                lexed.toks[index].line, lexed.toks[index].col);
        }
    }

    return lexed;
}


/* The tokens parsed with sema.syntax's tables (scope_syntax.gen.c). What cannot be read ends
   the program, quoting up to 40 bytes of the token the parser stopped at. */
static MsfParserResult *parse_scope_tokens(const char *path, const char *text,
                                           const MsfLexerResult *lexed) {
    MsfParserResult *tree = xcalloc(1, sizeof *tree);

    msf_parser_parse(&msf_parser_tables_scope, &msf_lexer_tables_lx, (const uint8_t *)text,
                     lexed->toks, lexed->ntoks, NULL, tree);

    if (!tree->ok) {
        if (tree->out_of_memory) {
            die("%s: out of memory", path);
        }

        if (tree->too_deep) {
            die("%s: nested more than %d levels deep", path, MSF_PARSER_DEFAULT_DEPTH);
        }

        size_t stopped_at = tree->error_token < lexed->ntoks ? tree->error_token : 0;
        const MsfLexerToken *at = &lexed->toks[stopped_at];

        die("%s:%u:%u: cannot read this (sema.syntax) at '%.*s'", path, at->line, at->col,
            (int)(at->len > 40 ? 40 : at->len), text + at->pos);
    }

    return tree;
}


/* The file read, lexed and parsed: the Reader's source, tokens and tree. */
static void parse_scope_file(Reader *reader, const char *path) {
    char *text = lxc_read_text(path);

    reader->src = text;

    MsfLexerResult lexed = lex_scope_text(path, text);
    MsfParserResult *tree = parse_scope_tokens(path, text, &lexed);

    reader->tokens = lexed.toks;
    reader->tree = tree;
}


/* A reader of a top-level declaration: what the node says, into the Reader. */
typedef void DeclarationReader(Reader *reader, uint32_t id);


/* The reader of each top-level declaration, by its node kind (sema.syntax); a node of a kind
   with none is an internal error: sema.syntax accepts a declaration no reader handles. */
static DeclarationReader *const declaration_readers[] = {
    [SCPN_Names] = read_names,
    [SCPN_Scope] = read_scope,
    [SCPN_Declare] = read_declare,
    [SCPN_Members] = read_members,
    [SCPN_Alias] = read_alias,
    [SCPN_Diag] = read_diag,
    [SCPN_Same] = read_same,
    [SCPN_Redeclare] = read_redeclare,
    [SCPN_Writes] = read_writes,
    [SCPN_Relation] = read_relation,
    [SCPN_Unused] = read_unused,
    [SCPN_Fixity] = read_fixity,
    [SCPN_Typed] = read_typed,
    [SCPN_TypeOf] = read_type_of,
    [SCPN_OptionalOf] = read_optional,
    [SCPN_Literal] = read_literal,
    [SCPN_Chain] = read_chain,
    [SCPN_Step] = read_step,
    [SCPN_Through] = read_through,
    [SCPN_Circular] = read_circular,
    [SCPN_Opaque] = read_opaque,
    [SCPN_Needs] = read_needs,
    [SCPN_Constrains] = read_constrains,
    [SCPN_TypedThrow] = read_typed_throw,
    [SCPN_Witness] = read_witness,
    [SCPN_Rank] = read_rank,
    [SCPN_Converts] = read_converts,
    [SCPN_Arguments] = read_arguments,
    [SCPN_Signature] = read_signature,
    [SCPN_CallArgs] = read_call,
    [SCPN_When] = read_when,
    [SCPN_TrailingArgs] = read_trailing,
    [SCPN_Contextual] = read_contextual,
    [SCPN_Expects] = read_expects,
    [SCPN_TupleOf] = read_tuple,
    [SCPN_KindRule] = read_kind,
    [SCPN_InheritsRule] = read_inherits,
    [SCPN_Twins] = read_twins,
    [SCPN_Unfound] = read_unfound,
    [SCPN_Requirements] = read_requirements,
    [SCPN_Synthesizes] = read_synthesizes,
    [SCPN_Suppression] = read_suppression,
    [SCPN_RawType] = read_rawtype,
    [SCPN_MemberTypes] = read_membertypes,
    [SCPN_Stored] = read_stored,
    [SCPN_Fact] = read_fact,
    [SCPN_Context] = read_context,
    [SCPN_Reset] = read_reset,
    [SCPN_Check] = read_check,
    [SCPN_Exhaustive] = read_exhaustive,
    [SCPN_KeyPathOf] = read_keypath,
    [SCPN_Initializers] = read_initializers,
    [SCPN_InitCalls] = read_init_calls,
    [SCPN_ForceOrder] = read_force,
    [SCPN_Overrides] = read_overrides,
    [SCPN_Again] = read_again,
    [SCPN_Metatyped] = read_metatyped,
    [SCPN_Said] = read_said,
    [SCPN_Holds] = read_holds,
    [SCPN_Effect] = read_effect,
    [SCPN_TypeValue] = read_typevalue,
    [SCPN_Memberwise] = read_memberwise,
    [SCPN_Levels] = read_levels,
    [SCPN_ModuleOnly] = read_moduleonly,
    [SCPN_Conditional] = read_conditional,
    [SCPN_Builder] = read_builder,
    [SCPN_InterpolationOf] = read_interpolation,
    [SCPN_Witnessed] = read_witnessed,
    [SCPN_FileOnly] = read_fileonly,
    [SCPN_Conforms] = read_conforms,
    [SCPN_Apply] = read_apply,
    [SCPN_Operators] = read_operators,
    [SCPN_Spelled] = read_spelled,
    [SCPN_Write] = read_write,
    [SCPN_Top] = read_top,
    [SCPN_Explicit] = read_explicit,
    [SCPN_Closures] = read_closures,
    [SCPN_Bounds] = read_bounds,
    [SCPN_Equates] = read_equates,
    [SCPN_Bottom] = read_bottom,
    [SCPN_Covariant] = read_covariant,
    [SCPN_Erases] = read_erases,
    [SCPN_Bridges] = read_bridges,
    [SCPN_Interconverts] = read_interconverts,
    [SCPN_Succeeds] = read_succeeds,
    [SCPN_None] = read_none,
    [SCPN_Pattern] = read_pattern,
    [SCPN_Skip] = read_skip,
    [SCPN_Implicit] = read_implicit,
};


/* The declarations written once: each sets one rule of the tables (a struct, a word, a list)
   that a second line would overwrite or half merge into. Every other declaration adds a row of
   its own (`diag`, `fact`, `check`, …), is meant to be written over several lines
   (`conditional`, `rank`, `chain`), or says itself which of its parts are once (`through …
   optional`). */
static const bool written_once[] = {
    [SCPN_Names] = true,         [SCPN_OptionalOf] = true,
    [SCPN_Circular] = true,      [SCPN_Opaque] = true,        [SCPN_Constrains] = true,
    [SCPN_TypedThrow] = true,    [SCPN_Witness] = true,       [SCPN_Arguments] = true,
    [SCPN_Contextual] = true,    [SCPN_Requirements] = true,  [SCPN_RawType] = true,
    [SCPN_MemberTypes] = true,   [SCPN_Stored] = true,        [SCPN_Exhaustive] = true,
    [SCPN_KeyPathOf] = true,     [SCPN_Initializers] = true,  [SCPN_InitCalls] = true,
    [SCPN_ForceOrder] = true,    [SCPN_Overrides] = true,
    [SCPN_Metatyped] = true,     [SCPN_Said] = true,          [SCPN_TypeValue] = true,
    [SCPN_Memberwise] = true,    [SCPN_Levels] = true,        [SCPN_ModuleOnly] = true,
    [SCPN_Builder] = true,       [SCPN_InterpolationOf] = true, [SCPN_Witnessed] = true,
    [SCPN_FileOnly] = true,      [SCPN_Apply] = true,         [SCPN_Operators] = true,
    [SCPN_Spelled] = true,       [SCPN_Write] = true,         [SCPN_Top] = true,
    [SCPN_Explicit] = true,      [SCPN_Bounds] = true,
    [SCPN_Equates] = true,       [SCPN_Bottom] = true,        [SCPN_Covariant] = true,
    [SCPN_Erases] = true,        [SCPN_None] = true,
};


/* Each top-level declaration handed to its reader, in the order written; one written once
   (written_once) a second time is an error. */
static void read_declarations(Reader *reader) {
    uint32_t root = (uint32_t)reader->tree->root;
    size_t nreaders = sizeof declaration_readers / sizeof declaration_readers[0];
    size_t nonce = sizeof written_once / sizeof written_once[0];
    bool *seen = xcalloc(nreaders, sizeof *seen);

    for (uint32_t index = 0; index < nkids(reader, root); index++) {
        uint32_t id = kid_of(reader, root, index);
        int32_t kind = node_of(reader, id)->kind;

        if (kind < 0 || (size_t)kind >= nreaders || !declaration_readers[kind]) {
            fail(reader, id, "internal: node kind %d has no reader", kind);
        }

        if ((size_t)kind < nonce && written_once[kind]) {
            if (seen[kind]) {
                char *word = text_of(reader, id);
                fail(reader, id, "`%s` is written once", word);
            }

            seen[kind] = true;
        }

        declaration_readers[kind](reader, id);
    }

    free(seen);
}


/* The `names` declaration is required: it says which token kind is a name. */
static void require_names(const Reader *reader) {
    if (reader->names_kind < 0) {
        die("%s: a `names` declaration is required (the token kind that is a name)",
            reader->file);
    }
}


/* Each `same` rule's diag found by its name, now that every diag is read: a diag may be
   declared after the rule that uses it. */
static void resolve_same_diags(Reader *reader) {
    for (size_t same = 0; same < reader->sames.n; same++) {
        const char *name = reader->same_diags.v[same];
        size_t diag = 0;

        while (diag < reader->diags.n && strcmp(reader->diags.v[diag].name, name) != 0) {
            diag++;
        }

        if (diag == reader->diags.n) {
            fail(reader, reader->same_lines.v[same], "same: no diag %s", name);
        }
        if (diag > UINT16_MAX) {
            fail(reader, reader->same_lines.v[same], "same: diag %s (%zu) exceeds uint16_t limit",
                 name, diag);
        }

        reader->sames.v[same].diag = (uint16_t)diag;
    }
}


/* ============================================================
 * THE TABLES MADE FROM THE READER
 * ============================================================ */

/* Names: what a name is, the scopes, what declares names, where they are found, what may not
   be declared twice, names a declaration brings along, names found nowhere. */
static void hand_over_names(const Reader *reader, MsfSemaTables *tables) {
    if (reader->names_kind < 0 || reader->names_kind > UINT16_MAX) {
        die("%s: names token kind %d out of uint16_t range", reader->file, reader->names_kind);
    }
    tables->names_kind = (uint16_t)reader->names_kind;
    tables->names_quoted = (int16_t)reader->names_quoted;
    tables->names_declared = (int16_t)reader->names_declared;
    tables->names_refer = reader->names_refer;
    tables->names_except = reader->names_except;
    tables->names_modules = reader->names_modules;
    tables->implicit_modules = reader->implicit_modules;

    tables->scopes = reader->scopes.v;
    tables->nscopes = (uint32_t)reader->scopes.n;
    tables->declares = reader->declares.v;
    tables->ndeclares = (uint32_t)reader->declares.n;
    tables->patterns = reader->patterns.v;
    tables->npatterns = (uint32_t)reader->patterns.n;
    tables->skips = reader->skips.v;
    tables->nskips = (uint32_t)reader->skips.n;
    tables->implicits = reader->implicits.v;
    tables->nimplicits = (uint32_t)reader->implicits.n;
    tables->members = reader->members.v;
    tables->nmembers = (uint32_t)reader->members.n;
    tables->aliases = reader->aliases.v;
    tables->naliases = (uint32_t)reader->aliases.n;
    tables->sames = reader->sames.v;
    tables->nsames = (uint32_t)reader->sames.n;
    tables->redeclares = reader->redeclares.v;
    tables->nredeclares = (uint32_t)reader->redeclares.n;
    tables->twins = reader->twins.v;
    tables->ntwins = (uint32_t)reader->twins.n;
    tables->unfounds = reader->unfounds.v;
    tables->nunfounds = (uint32_t)reader->unfounds.n;
}


/* Types: how a node's type is found (typed nodes, type nodes, optionals and metatypes,
   literals, chains and their steps, `through` nodes, tuples, key paths), conditional
   compilation, result builders, interpolation, types used as values. */
static void hand_over_types(const Reader *reader, MsfSemaTables *tables) {
    tables->conditional = reader->conditional;
    tables->builder = reader->builder;
    tables->interpolation.literal = reader->interpolation.literal;
    tables->interpolation.part = reader->interpolation.part;
    tables->interpolation.via = reader->interpolation.via;
    tables->interpolation.nvia = reader->interpolation.nvia;
    tables->interpolation.append = reader->interpolation.append;
    tables->interpolation.nappend = reader->interpolation.nappend;
    tables->interpolation.append_literal = reader->interpolation.append_literal;
    tables->interpolation.nappend_literal = reader->interpolation.nappend_literal;
    tables->interpolation.init = reader->interpolation.init;
    tables->interpolation.ninit = reader->interpolation.ninit;

    tables->typeds = reader->typeds.v;
    tables->ntypeds = (uint32_t)reader->typeds.n;
    tables->type_ofs = reader->type_ofs.v;
    tables->ntype_ofs = (uint32_t)reader->type_ofs.n;
    tables->literals = reader->literals.v;
    tables->nliterals = (uint32_t)reader->literals.n;
    tables->steps = reader->steps.v;
    tables->nsteps = (uint32_t)reader->steps.n;
    tables->metatype_words = reader->metatype_words;
    tables->optional_text = reader->optional_text;
    tables->optional_ntext = reader->optional_ntext;
    tables->chains = reader->chains;
    tables->through_optional = reader->through_optional;
    tables->through_flat = reader->through_flat;
    tables->pack_shape_diag = reader->pack_shape_diag;
    tables->tuples = reader->tuples.v;
    tables->ntuples = (uint32_t)reader->tuples.n;
    tables->keypath = reader->keypath;
    tables->typevalue = reader->typevalue;
}


/* Calls: how candidates are ranked, where witnesses are found, the arguments of a type,
   signatures, calls, `when` rules, trailing closures, contextual members, what a place
   expects. */
static void hand_over_calls(const Reader *reader, MsfSemaTables *tables) {
    tables->rank = reader->rank;
    memcpy(tables->rank_by, reader->rank_by, sizeof tables->rank_by);
    tables->nrank_by = reader->nrank_by;
    memcpy(tables->rank_when, reader->rank_when, sizeof tables->rank_when);
    memcpy(tables->rank_specialized, reader->rank_specialized, sizeof tables->rank_specialized);
    tables->nrank_specialized = reader->nrank_specialized;
    tables->rank_shadowed = reader->rank_shadowed;
    tables->rank_avoided = reader->rank_avoided;
    tables->rank_disfavored = reader->rank_disfavored;
    memcpy(tables->force_phases, reader->force_phases, sizeof tables->force_phases);
    tables->nforce_phases = reader->nforce_phases;
    tables->force_ripen_before = reader->force_ripen_before;
    memcpy(tables->witness_by, reader->witness_by, sizeof tables->witness_by);
    tables->nwitness_by = reader->nwitness_by;
    tables->witnessed = reader->witnessed;
    tables->witnessed_but = reader->witnessed_but;

    tables->arguments = reader->arguments;
    tables->arguments_reports = (int16_t)reader->arguments_reports;
    tables->signatures = reader->signatures.v;
    tables->nsignatures = (uint32_t)reader->signatures.n;
    tables->calls = reader->calls.v;
    tables->ncalls = (uint32_t)reader->calls.n;
    tables->whens = reader->whens.v;
    tables->nwhens = (uint32_t)reader->whens.n;
    tables->trailings = reader->trailings.v;
    tables->ntrailings = (uint32_t)reader->trailings.n;
    tables->contextual_reports = (int16_t)reader->contextual_reports;
    tables->expects = reader->expects.v;
    tables->nexpects = (uint32_t)reader->expects.n;
}


/* Conversions: what an expression must convert to, the types that convert to every one or
   from it, pairs of types, casts, closures, the requirements of type parameters, literals by
   spelling, `nil`, throws and effects. */
static void hand_over_conversions(const Reader *reader, MsfSemaTables *tables) {
    tables->converts = reader->converts.v;
    tables->nconverts = (uint32_t)reader->converts.n;
    tables->needs = reader->needs.v;
    tables->nneeds = (uint32_t)reader->needs.n;
    tables->circular = (int16_t)reader->circular;
    tables->opaque = (int16_t)reader->opaque;
    tables->constrains.node = reader->constrains.node;
    tables->constrains.diag = reader->constrains.diag;
    tables->constrains.conflicting = reader->constrains.conflicting;

    tables->tops = reader->tops;
    tables->bottoms = reader->bottoms;
    tables->covariants = reader->covariants;
    tables->erases = reader->erases;
    tables->bridges = reader->bridges;
    tables->implicit_bridges = reader->implicit_bridges;
    tables->interconverts = reader->interconverts;
    memcpy(tables->succeeds, reader->succeeds, sizeof tables->succeeds);
    tables->nsucceeds = reader->nsucceeds;
    tables->closures = reader->closures;
    tables->capture_facts = reader->capture_facts;
    tables->capture_but = reader->capture_but;
    tables->all_pointers = reader->all_pointers;
    tables->pointer_elements = reader->pointer_elements;
    tables->readonly_pointers = reader->readonly_pointers;
    tables->dynamic_self_kinds = reader->dynamic_self_kinds;
    tables->all_inert_types = reader->all_inert_types;
    tables->all_pack_words = reader->all_pack_words;
    tables->all_sealed_kinds = reader->all_sealed_kinds;
    tables->all_requires_texts = reader->all_requires_texts;
    tables->all_conforms_names = reader->all_conforms_names;
    tables->enclosing_implicit_names = reader->enclosing_implicit_names;
    tables->implied_synth_protocols = reader->implied_synth_protocols;
    tables->all_step_itself = reader->all_step_itself;
    tables->bounds = reader->bounds;
    tables->bounds_unless = reader->bounds_unless;
    tables->equates = reader->equates;
    tables->equates_by = reader->equates_by;

    tables->spelled = reader->spelled;
    tables->nones = reader->nones;
    tables->discards = reader->discards;

    tables->typedthrow.kinds = reader->typedthrow.kinds;
    tables->typedthrow.except = reader->typedthrow.except;
    tables->typedthrow.field = reader->typedthrow.field;
    tables->typedthrow.throws = reader->typedthrow.throws;
    tables->typedthrow.typed = reader->typedthrow.typed;
    tables->typedthrow.diag = reader->typedthrow.diag;
    tables->typedthrow.any = reader->typedthrow.any;
    tables->typedthrow.nany = reader->typedthrow.nany;
    tables->typedthrow.infers = reader->typedthrow.infers;
    tables->typedthrow.but = reader->typedthrow.but;
    tables->typedthrow.under = reader->typedthrow.under;
    memcpy(tables->holds, reader->holds, sizeof tables->holds);
    tables->nholds = reader->nholds;
    memcpy(tables->effects, reader->effects, sizeof tables->effects);
    tables->neffects = reader->neffects;
}


/* Operators: the nodes they are applied in, their token kind, the diags of one not found,
   fixities. */
static void hand_over_operators(const Reader *reader, MsfSemaTables *tables) {
    tables->operators_kind = (int16_t)reader->operators_kind;
    tables->operator_unfound = (int16_t)reader->operator_unfound;
    tables->unfound_ops = reader->unfound_ops;
    memcpy(tables->unfound_op_diags, reader->unfound_op_diags, sizeof tables->unfound_op_diags);
    tables->fixities = reader->fixities.v;
    tables->nfixities = (uint32_t)reader->fixities.n;
}


/* Type declarations: kinds of types and what they may inherit, conformances and what they
   require, synthesized and suppressed ones, raw types, member types, stored properties,
   initializers, overrides, names inherited again. */
static void hand_over_type_declarations(const Reader *reader, MsfSemaTables *tables) {
    tables->kinds = reader->kinds.v;
    tables->nkinds = (uint32_t)reader->kinds.n;
    tables->inherits = reader->inherit_rules.v;
    tables->ninherits = (uint32_t)reader->inherit_rules.n;
    tables->conforms = reader->conforms.v;
    tables->nconforms = (uint32_t)reader->conforms.n;
    tables->requirements = reader->requirements;
    tables->synthesizes = reader->synthesizes.v;
    tables->nsynthesizes = (uint32_t)reader->synthesizes.n;
    tables->suppressions = reader->suppressions.v;
    tables->nsuppressions = (uint32_t)reader->suppressions.n;
    tables->explicit_protocols = reader->explicit_protocols;
    tables->explicit_kinds = reader->explicit_kinds;
    tables->rawtype = reader->rawtype;
    tables->membertypes = reader->membertypes;
    tables->stored = reader->stored;

    tables->initializers = reader->initializers;
    tables->init_calls = reader->init_calls;
    tables->overrides = reader->overrides;
    tables->memberwise = reader->memberwise;
    tables->again_names = reader->again_names;
    tables->again_named_diag = reader->again_named_diag;
    tables->again_diag = reader->again_diag;
}


/* Facts and checks: facts, contexts, resets, checks and their clauses, writes, relations,
   names not used, what a switch covers; levels, what is seen from one file or module only,
   what a declaration says. */
static void hand_over_facts_and_checks(const Reader *reader, MsfSemaTables *tables) {
    tables->facts = reader->facts.v;
    tables->nfacts = (uint32_t)reader->facts.n;
    tables->contexts = reader->contexts.v;
    tables->ncontexts = (uint32_t)reader->contexts.n;
    tables->checks = reader->checks.v;
    tables->nchecks = (uint32_t)reader->checks.n;
    tables->clauses = reader->clauses.v;
    tables->nclauses = (uint32_t)reader->clauses.n;
    tables->writes = reader->writes.v;
    tables->nwrites = (uint32_t)reader->writes.n;
    tables->relations = reader->relations.v;
    tables->nrelations = (uint32_t)reader->relations.n;
    tables->unuseds = reader->unuseds.v;
    tables->nunuseds = (uint32_t)reader->unuseds.n;
    tables->exhaustive = reader->exhaustive;

    tables->levels = reader->levels;
    tables->fileonly = reader->fileonly;
    tables->fileonly_but = reader->fileonly_but;
    tables->moduleonly = reader->moduleonly;
    tables->moduleonly_unless = (MsfSemaFactId)reader->moduleonly_unless;
    tables->said_node = reader->said_node;
    tables->said_word = reader->said_word;
    tables->nsaid_word = reader->nsaid_word;
    tables->said_version = reader->said_version;
    tables->renamed_word = reader->renamed_word;
    tables->nrenamed_word = reader->nrenamed_word;
    tables->renamed_before = reader->renamed_before;
    tables->nrenamed_before = reader->nrenamed_before;
    tables->renamed_after = reader->renamed_after;
    tables->nrenamed_after = reader->nrenamed_after;
}


/* What the other tables index into: the diags, the marks a message writes types with, the
   selectors, the spellings and the text, which ends with a NUL (not counted). */
static void hand_over_shared(Reader *reader, MsfSemaTables *tables) {
    tables->diags = reader->diags.v;
    tables->ndiags = (uint32_t)reader->diags.n;
    memcpy(tables->marks, reader->marks, sizeof tables->marks);
    tables->selectors = reader->selectors.v;
    tables->nselectors = (uint32_t)reader->selectors.n;
    tables->spellings = reader->spellings.v;
    tables->nspellings = (uint32_t)reader->spellings.n / 2;

    VPUSH(reader->text, '\0');
    tables->text = reader->text.v;
    tables->ntext = (uint32_t)reader->text.n - 1;
}


/* Append a single deduplicated `(offset, length)` spelling pair to `target`. */
static void append_unique_spelling(Reader *reader, MsfSemaList *target, uint32_t offset,
                                   uint32_t length) {
    for (uint32_t j = 0; j < target->n; j++) {
        uint32_t seen_offset = reader->spellings.v[2 * (target->at + j)];
        uint32_t seen_length = reader->spellings.v[2 * (target->at + j) + 1];

        if (seen_length == length &&
            memcmp(reader->text.v + seen_offset, reader->text.v + offset, length) == 0) {
            return;
        }
    }

    VPUSH(reader->spellings, offset);
    VPUSH(reader->spellings, length);
    target->n++;
}


/* Append deduplicated `(offset, length)` spelling pairs from `source` to `target`. */
static void append_unique_spellings(Reader *reader, MsfSemaList *target, MsfSemaList source) {
    for (uint32_t i = 0; i < source.n; i++) {
        uint32_t offset = reader->spellings.v[2 * (source.at + i)];
        uint32_t length = reader->spellings.v[2 * (source.at + i) + 1];

        append_unique_spelling(reader, target, offset, length);
    }
}


/* Flatten cross-rule spelling lists once at compile time so the runtime engine never scans
   `nconverts`, `ntype_ofs`, `nkinds`, `nmembers`, `nconforms`, `nimplicits`, or `nsynthesizes`
   linearly for vocabulary membership. */
static void flatten_rule_lists(Reader *reader) {
    reader->all_pointers = spellings_start(reader);
    for (size_t i = 0; i < reader->converts.n; i++) {
        append_unique_spellings(reader, &reader->all_pointers, reader->converts.v[i].pointers);
        append_unique_spellings(reader, &reader->all_pointers, reader->converts.v[i].readonly);
    }

    reader->pointer_elements = spellings_start(reader);
    for (size_t i = 0; i < reader->converts.n; i++) {
        append_unique_spellings(reader, &reader->pointer_elements, reader->converts.v[i].elements);
    }

    reader->readonly_pointers = spellings_start(reader);
    for (size_t i = 0; i < reader->converts.n; i++) {
        append_unique_spellings(reader, &reader->readonly_pointers, reader->converts.v[i].readonly);
    }

    reader->dynamic_self_kinds = spellings_start(reader);
    for (size_t i = 0; i < reader->converts.n; i++) {
        MsfSemaList dynamic = reader->converts.v[i].dynamic;

        if (!dynamic.n) {
            continue;
        }

        uint32_t self_offset = reader->spellings.v[2 * dynamic.at];
        uint32_t self_length = reader->spellings.v[2 * dynamic.at + 1];

        if (!reader->dynamic_self_ntext) {
            reader->dynamic_self_text = self_offset;
            reader->dynamic_self_ntext = self_length;
        } else if (reader->dynamic_self_ntext != self_length ||
                   memcmp(reader->text.v + reader->dynamic_self_text,
                          reader->text.v + self_offset, self_length) != 0) {
            die("%s: conflicting `converts … dynamic` Self names", reader->file);
        }

        for (uint32_t w = 1; w < dynamic.n; w++) {
            uint32_t kind_offset = reader->spellings.v[2 * (dynamic.at + w)];
            uint32_t kind_length = reader->spellings.v[2 * (dynamic.at + w) + 1];

            append_unique_spelling(reader, &reader->dynamic_self_kinds, kind_offset, kind_length);
        }
    }

    reader->all_inert_types = spellings_start(reader);
    for (size_t i = 0; i < reader->type_ofs.n; i++) {
        append_unique_spellings(reader, &reader->all_inert_types, reader->type_ofs.v[i].inert);
    }

    reader->all_pack_words = spellings_start(reader);
    for (size_t i = 0; i < reader->type_ofs.n; i++) {
        append_unique_spellings(reader, &reader->all_pack_words, reader->type_ofs.v[i].pack);
    }

    reader->all_sealed_kinds = spellings_start(reader);
    for (size_t i = 0; i < reader->kinds.n; i++) {
        append_unique_spellings(reader, &reader->all_sealed_kinds, reader->kinds.v[i].sealed);
    }

    reader->all_requires_texts = spellings_start(reader);
    for (size_t i = 0; i < reader->members.n; i++) {
        const MsfSemaMembers *member_rule = &reader->members.v[i];

        if (member_rule->requires_ntext) {
            append_unique_spelling(reader, &reader->all_requires_texts,
                                   member_rule->requires_text, member_rule->requires_ntext);
        }
    }

    reader->all_conforms_names = spellings_start(reader);
    for (size_t i = 0; i < reader->conforms.n; i++) {
        const MsfSemaConforms *conforms_rule = &reader->conforms.v[i];

        if (conforms_rule->nname) {
            append_unique_spelling(reader, &reader->all_conforms_names,
                                   conforms_rule->name, conforms_rule->nname);
        }
    }

    reader->enclosing_implicit_names = spellings_start(reader);
    for (size_t i = 0; i < reader->implicits.n; i++) {
        const MsfSemaImplicit *implicit_rule = &reader->implicits.v[i];

        if (implicit_rule->enclosing && implicit_rule->ntext) {
            append_unique_spelling(reader, &reader->enclosing_implicit_names,
                                   implicit_rule->text, implicit_rule->ntext);
        }
    }

    reader->implied_synth_protocols = spellings_start(reader);
    for (size_t i = 0; i < reader->synthesizes.n; i++) {
        const MsfSemaSynthesizes *synth_rule = &reader->synthesizes.v[i];

        if (synth_rule->implied) {
            append_unique_spellings(reader, &reader->implied_synth_protocols,
                                    synth_rule->protocols);
        }
    }

    reader->all_step_itself = spellings_start(reader);
    for (size_t i = 0; i < reader->steps.n; i++) {
        const MsfSemaStep *step_rule = &reader->steps.v[i];

        if (step_rule->how == MSF_SEMA_STEP_MEMBER && step_rule->itself.n) {
            append_unique_spellings(reader, &reader->all_step_itself, step_rule->itself);
        }
    }

    MsfSemaList open = reader->marks[MSF_SEMA_MARK_LIST_OPEN];
    MsfSemaList close = reader->marks[MSF_SEMA_MARK_LIST_CLOSE];
    if (open.n && close.n) {
        const uint32_t *first = &reader->spellings.v[2 * open.at];
        const uint32_t *last = &reader->spellings.v[2 * close.at];
        size_t total = (size_t)first[1] + (size_t)last[1];
        char *buf = xcalloc(total + 1, 1);
        memcpy(buf, reader->text.v + first[0], first[1]);
        memcpy(buf + first[1], reader->text.v + last[0], last[1]);
        buf[total] = '\0';
        reader->empty_tuple_text = add_text(reader, buf);
        reader->empty_tuple_ntext = (uint32_t)total;
        free(buf);
    }
}


/* The tables of the file, named by its path: everything read, handed over. */
static MsfSemaTables *new_tables(Reader *reader, const char *path) {
    MsfSemaTables *tables = xcalloc(1, sizeof *tables);

    tables->name = path;
    flatten_rule_lists(reader);

    hand_over_names(reader, tables);
    hand_over_types(reader, tables);
    hand_over_calls(reader, tables);
    hand_over_conversions(reader, tables);
    hand_over_operators(reader, tables);
    hand_over_type_declarations(reader, tables);
    hand_over_facts_and_checks(reader, tables);
    hand_over_shared(reader, tables);
    compile_aot_tables(reader, tables);

    return tables;
}


/* ============================================================
 * THE WHOLE
 * ============================================================ */

/* A .scope file read into name tables: the file lexed and parsed, each declaration read in the
   order written, the `same` diags resolved, the tables made. An error in it ends the
   program. */
const MsfSemaTables *scope_load(const char *path, const MsfParserTables *syntax,
                                const MsfLexerTables *lexer) {
    Reader *reader = new_reader(path, syntax, lexer);

    parse_scope_file(reader, path);
    read_declarations(reader);
    require_names(reader);
    resolve_same_diags(reader);

    return new_tables(reader, path);
}

