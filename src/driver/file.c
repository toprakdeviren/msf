/*
 * file.c
 *
 * One file's work in a pass, on a worker (a FileJob):
 *
 *   - its text: the source's own, or its file's,
 *   - its parse, with the operators it sees (operators.c), and its `#if`s decided: the branches
 *     not compiled taken out of the tree,
 *   - for the module pass and the SDK's interfaces, its declarations alone (the bodies skipped),
 *   - for the last pass, its binding, with its module and what it sees outside it (modules.c).
 *
 * A job tells when memory ran out (job->owner), and when its file could not be read
 * (job->status); the pass's take turns that into the session's failure. Nothing here fails the
 * session itself.
 */

#include <time.h>

#include "internal.h"


typedef VEC(const char *) ModuleNames;


static double seconds_now(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);

    return now.tv_sec + now.tv_nsec / 1e9;
}


bool read_source_text(struct MsfSession *session, size_t index, FileJob *job) {
    Source *source = &session->sources.v[index];

    if (source->text != NULL) {
        job->text = source->text;
        job->length = source->length;
        job->owns_text = false;
        return true;
    }

    job->text = read_whole_file(source->path, &job->length, &job->status);
    job->owns_text = job->text != NULL;

    if (job->text == NULL) {
        return false;
    }

    uint64_t fingerprint = hash_bytes(FNV1A_OFFSET, job->text, job->length);

    if (!source->has_fingerprint) {
        source->fingerprint = fingerprint;
        source->fingerprint_length = job->length;
        source->has_fingerprint = true;
    } else if (job->length != source->fingerprint_length || fingerprint != source->fingerprint) {
        free(job->text);
        job->text = NULL;
        job->length = 0;
        job->owns_text = false;
        job->status = MSF_ERROR_READ;
        return false;
    }

    return true;
}


/* Did memory run out or the lexer stop with an internal error? */
static bool results_whole(FileJob *job) {
    if (job->lexed.out_of_memory || (job->parse_made && job->parsed.out_of_memory)) {
        job->owner.out_of_memory = true;
    }

    if (job->lexed.internal_error != 0 && job->status == MSF_OK) {
        job->status = MSF_ERROR_USAGE;
    }

    return !job->owner.out_of_memory && job->status == MSF_OK;
}


/* ============================================================
 * THE PARSE
 * ============================================================ */

uint32_t parse_start_flags(const struct MsfSession *session, const char *path) {
    bool interface = path != NULL && text_ends_with(path, ".swiftinterface");

    return session->bare_regex_flag | (interface ? session->interface_flag : 0);
}


bool parse_without_operators(struct MsfSession *session, const char *path, uint32_t extra,
                             FileJob *job) {
    MsfParserOptions options = {
        .flags = parse_start_flags(session, path) | extra,
        .max_depth = session->options.max_depth,
    };

    bool parsed = msf_parser_run(session->options.parser, session->options.lexer,
                                 (const uint8_t *)job->text, (uint32_t)job->length, &options,
                                 &job->lexed, &job->parsed);
    job->parse_made = true;

    return results_whole(job) && parsed && !job->parsed.relex_limit;
}


/* The tokens of each branch not compiled kept in job->dropped_tokens. True: there are some. */
static bool keep_dropped_tokens(FileJob *job) {
    const MsfParserResult *tree = &job->parsed;
    bool any = false;

    for (size_t node = 0; node < tree->nnodes; node++) {
        if (job->compiled.dropped[node]) {
            any = true;
            VPUSH(&job->owner, job->dropped_tokens, tree->nodes[node].first);
            VPUSH(&job->owner, job->dropped_tokens, tree->nodes[node].end);
        }
    }

    return any;
}


/*
 * The file's `#if`s decided (msf_sema_conditions), and the branches not compiled taken out of
 * the tree (msf_parser_prune); their tokens kept in job->dropped_tokens. False when memory ran
 * out.
 */
bool compile_conditions(struct MsfSession *session, FileJob *job) {
    MsfParserResult *tree = &job->parsed;

    if (tree->root < 0) {
        return true;
    }

    const MsfSessionOptions *options = &session->options;
    MsfSemaConditions given = {
        .values = options->config_values,
        .nvalues = options->nconfig_values,
        .flags = options->config_flags,
        .nflags = options->nconfig_flags,
        .target = session->has_target ? &session->target : NULL,
        .can_import = has_outside_modules(session) ? can_import : NULL,
        .context = session,
        .complete = (options->flags & MSF_SESSION_CONFIG_COMPLETE) != 0,
    };

    MsfSemaCompiled *compiled = &job->compiled;

    if (!msf_sema_conditions(options->sema, (const uint8_t *)job->text, job->lexed.toks, tree,
                             &given, compiled)) {
        job->owner.out_of_memory = true;
        return false;
    }

    if (!keep_dropped_tokens(job)) {
        return !job->owner.out_of_memory;
    }

    uint32_t *new_ids = malloc((tree->nnodes != 0 ? tree->nnodes : 1) * sizeof *new_ids);

    if (new_ids == NULL) {
        job->owner.out_of_memory = true;
        return false;
    }

    msf_parser_prune(tree, compiled->dropped, new_ids);

    for (size_t index = 0; index < compiled->nbranches; index++) { /* (none was taken out) */
        compiled->branches[index].node = new_ids[compiled->branches[index].node];
    }

    free(new_ids);
    return !job->owner.out_of_memory;
}


/*
 * The options the source is parsed with. With modules: those of what it imports, read from the
 * tokens lexed here (the parse goes on from them). NULL: memory ran out.
 */
static const MsfParserOptions *options_of_source(struct MsfSession *session, size_t index,
                                                 FileJob *job) {
    OperatorPass *operators = session->operators;

    if (!operators->by_imports) {
        return operators->every_file_options;
    }

    const MsfLexerTables *lexer = session->options.lexer;
    const uint8_t *text = (const uint8_t *)job->text;

    msf_lexer_run_significant(lexer, text, (uint32_t)job->length, &job->lexed);

    if (!results_whole(job)) {
        return NULL;
    }

    FileImports found = { 0 };
    scan_file_imports(lexer, text, &job->lexed, &found);

    const MsfParserOptions *options = NULL;

    if (!found.owner.out_of_memory) {
        options = options_for_file(operators, index, &found.names);
    }

    file_imports_free(&found);
    return options;
}


/* Operators come from the last token stream's visible imports. A different set needs a fresh
 * lex so hints from a different parse cannot decide how the source is tokenized. */
bool parse_source(struct MsfSession *session, size_t index, uint32_t extra, FileJob *job) {
    enum { MAX_OPERATOR_OPTION_PASSES = 8 };
    const OperatorPass *operators = session->operators;
    const MsfLexerTables *lexer = session->options.lexer;
    const uint8_t *text = (const uint8_t *)job->text;
    uint32_t length = (uint32_t)job->length;
    const MsfParserOptions *used[MAX_OPERATOR_OPTION_PASSES];
    const MsfParserOptions *options = options_of_source(session, index, job);

    if (options == NULL) {
        if (job->status == MSF_OK) {
            job->owner.out_of_memory = true;
        }
        return false;
    }

    for (size_t round = 0; round < MAX_OPERATOR_OPTION_PASSES; round++) {
        used[round] = options;
        job->options = options;

        MsfParserOptions with_flags = *options;
        with_flags.flags |= parse_start_flags(session, session->sources.v[index].path) | extra;
        with_flags.max_depth = session->options.max_depth;

        bool parsed = round == 0 && operators->by_imports
                      ? msf_parser_run_lexed(session->options.parser, lexer, text, length,
                                             &with_flags, &job->lexed, &job->parsed)
                      : msf_parser_run(session->options.parser, lexer, text, length,
                                       &with_flags, &job->lexed, &job->parsed);
        job->parse_made = true;

        if (!results_whole(job) || !parsed || job->parsed.relex_limit || !compile_conditions(session, job)) {
            return false;
        }
        if (!operators->by_imports || (round == 0 && job->parsed.relexes == 0 && job->dropped_tokens.n == 0)) {
            return true;
        }

        FileImports active = {
            .skipped = job->dropped_tokens.v,
            .skipped_count = job->dropped_tokens.n,
        };
        scan_file_imports(lexer, text, &job->lexed, &active);

        options = active.owner.out_of_memory ? NULL : options_for_file(session->operators, index, &active.names);
        file_imports_free(&active);

        if (options == NULL) {
            job->owner.out_of_memory = true;
            return false;
        }
        if (options == used[round]) {
            return true;
        }
        if (round + 1 == MAX_OPERATOR_OPTION_PASSES) {
            break;
        }
        for (size_t prior = 0; prior < round; prior++) {
            if (options == used[prior]) {
                job->operator_options_unstable = true;
                return false;
            }
        }

        msf_parser_free(&job->parsed);
        msf_lexer_free(&job->lexed);
        msf_sema_compiled_free(&job->compiled);
        job->compiled = (MsfSemaCompiled) { 0 };
        job->dropped_tokens.n = 0;
    }

    job->operator_options_unstable = true;
    return false;
}


/* ============================================================
 * DECLARING (THE MODULE PASS, THE SDK'S INTERFACES)
 * ============================================================ */

/* The job's names made, for its declarations. */
static void start_names(FileJob *job) {
    msf_names_init(&job->names);
    job->names_made = true;
}


/* What the parsed file imports, outside the branches not compiled. */
static void scan_imports_of_job(const struct MsfSession *session, FileJob *job) {
    job->imports.skipped = job->dropped_tokens.v;
    job->imports.skipped_count = job->dropped_tokens.n;
    scan_file_imports(session->options.lexer, (const uint8_t *)job->text, &job->lexed,
                      &job->imports);
}


/* The parsed file declared (spelled: the modules a qualified name may begin with). */
static bool declare_tree(struct MsfSession *session, FileJob *job, const char *const *spelled,
                         size_t spelled_count) {
    const MsfSessionOptions *options = &session->options;
    const MsfSemaTarget *target = session->has_target ? &session->target : NULL;

    return msf_sema_declare(options->sema, options->parser, (const uint8_t *)job->text,
                            job->lexed.toks, &job->parsed, &job->names, target, spelled,
                            spelled_count, &job->bound);
}


/* After the declarations: the tree let go (a table needs no more), and memory checked. */
static bool finish_declaring(FileJob *job, bool declared) {
    job->bind_made = true;

    msf_parser_free(&job->parsed);
    job->parsed = (MsfParserResult) { 0 };

    if (job->bound.out_of_memory) {
        job->owner.out_of_memory = true;
    }

    return declared && !job->owner.out_of_memory;
}


/*
 * The modules a qualified name of a source may begin with: its own, the implicit one, and what
 * it imports. (An interface's table drops a leading module name instead.)
 */
static bool spelled_modules(const struct MsfSession *session, size_t index, const FileJob *job,
                            Owner *owner, ModuleNames *spelled) {
    const Source *source = &session->sources.v[index];

    if (*source->module != '\0') {
        VPUSH(owner, *spelled, source->module);
    }

    for (size_t name = 0; name < session->implicit_modules.n; name++) {
        VPUSH(owner, *spelled, session->implicit_modules.v[name]);
    }

    for (size_t name = 0; name < job->imports.names.n; name++) {
        VPUSH(owner, *spelled, job->imports.names.v[name]);
    }

    return !owner->out_of_memory;
}


bool declare_source(struct MsfSession *session, size_t index, FileJob *job) {
    read_source_text(session, index, job);

    if (job->text == NULL) {
        return false;
    }

    start_names(job);

    /* What a module's table needs: the bodies skipped. */
    bool parsed = parse_source(session, index, session->signatures_flag, job);

    if (job->owner.out_of_memory) {
        return false;
    }

    scan_imports_of_job(session, job);

    if (!parsed || job->parsed.root < 0) {
        return false;
    }

    ModuleNames spelled = { 0 };
    bool declared = spelled_modules(session, index, job, &job->owner, &spelled) &&
                    declare_tree(session, job, spelled.v, spelled.n);

    free(spelled.v);
    return finish_declaring(job, declared);
}


bool declare_interface(struct MsfSession *session, const char *path, FileJob *job) {
    job->text = read_whole_file(path, &job->length, &job->status);
    job->owns_text = job->text != NULL;

    if (job->text == NULL) {
        return false;
    }

    start_names(job);

    bool parsed = parse_without_operators(session, path, session->signatures_flag, job);

    if (job->owner.out_of_memory || !compile_conditions(session, job)) {
        return false;
    }

    scan_imports_of_job(session, job);

    if (!parsed || job->parsed.root < 0) {
        return false;
    }

    bool declared = declare_tree(session, job, NULL, 0);
    return finish_declaring(job, declared);
}


/* ============================================================
 * THE LAST PASS
 * ============================================================ */

static void lex_only(struct MsfSession *session, FileJob *job) {
    double started = seconds_now();
    msf_lexer_run(session->options.lexer, (const uint8_t *)job->text, (uint32_t)job->length,
                  &job->lexed);
    job->parse_seconds = seconds_now() - started;

    results_whole(job);
}


/* The file bound with its module and what it sees outside it (when the session has modules),
   and what of that is known. */
static void bind_file(struct MsfSession *session, size_t index, FileJob *job) {
    const Source *source = &session->sources.v[index];
    const Modules *modules = &session->modules;
    const MsfSessionOptions *options = &session->options;
    bool with_modules = modules->ready;

    unsigned known = with_modules ? known_flags(session, index) : 0;

    if (source->library) {
        known &= ~MSF_SEMA_SCRIPT;
    }

    if (options->flags & MSF_SESSION_STRICT_CONCURRENCY) {
        known |= MSF_SEMA_STRICT;
    }
    if (options->flags & MSF_SESSION_SWIFT_6) {
        known |= MSF_SEMA_STRICT | MSF_SEMA_ENFORCED;
    }

    start_names(job);

    double started = seconds_now();
    job->bound_ok = msf_sema_bind_branched(
        options->sema, options->parser, (const uint8_t *)job->text, job->lexed.toks,
        &job->parsed, &job->names, with_modules ? modules->of_file[index] : NULL, (uint32_t)index,
        with_modules ? modules->outside[index] : NULL,
        with_modules ? modules->outside_flags[index] : NULL,
        with_modules ? modules->outside_count[index] : 0, known | options->sema_flags,
        session->has_target ? &session->target : NULL, job->compiled.branches,
        job->compiled.nbranches, &job->bound);
    job->bind_seconds = seconds_now() - started;
    job->bind_made = true;

    /* A result without what memory cut would be wrong. */
    if (job->bound.out_of_memory) {
        job->owner.out_of_memory = true;
    }
}


void run_file(struct MsfSession *session, size_t index, FileJob *job) {
    if (session->options.stage == MSF_STAGE_LEX) {
        lex_only(session, job);
        return;
    }

    double started = seconds_now();
    job->parsed_ok = parse_source(session, index, 0, job);
    job->parse_seconds = seconds_now() - started;

    if (job->parsed_ok && session->options.stage >= MSF_STAGE_BIND) {
        bind_file(session, index, job);
    }
}


void file_job_free(FileJob *job) {
    if (job->bind_made) {
        msf_sema_free(&job->bound);
    }

    if (job->names_made) {
        msf_names_free(&job->names);
    }

    if (job->parse_made) {
        msf_parser_free(&job->parsed);
    }

    msf_lexer_free(&job->lexed);
    file_imports_free(&job->imports);
    msf_sema_compiled_free(&job->compiled);
    free(job->dropped_tokens.v);

    if (job->owns_text) {
        free_large(job->text, job->length + 1);
    }

    free(job->diagnostics);
    free(job->messages);
    *job = (FileJob) { 0 };
}
