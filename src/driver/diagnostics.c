/*
 * diagnostics.c
 *
 * A file's diagnostics, each with its message, in the order the stages give them:
 *
 *   1. the lexer's,
 *   2. the parser's, or why the file does not parse (its failure),
 *   3. sema's. None for an interface: what a compiler made of a module is known to be good, and
 *      it declares a name twice for two platforms.
 *
 * Each stage's engine writes its own message (msf_*_diag_message): asked once for its length,
 * then into the room made for it. The messages are kept one after another in one text; each
 * diagnostic points into it once all are made (the text may move while it grows).
 *
 * The session keeps a list of every file's diagnostics too (msf_session_diagnostic), their text
 * copied: a file's job may be freed before the caller reads them.
 */

#include "internal.h"


/* The diagnostics made so far, and their messages' text. */
typedef struct {
    Owner owner;
    VEC(MsfDiagnostic) list;
    VEC(size_t) message_at;    /* per diagnostic: its message's offset in `text` */
    VEC(char) text;
} Diagnostics;


/* What a message is made of: the job, and the diagnostic whose message it is. */
typedef struct {
    const struct MsfSession *session;
    const FileJob *job;
    const char *path;
    const MsfLexerDiag *lexer;
    const MsfParserDiag *parser;
    size_t sema;               /* the index of sema's diagnostic */
} MessageSource;


/* A message maker: snprintf-like, the message's length whatever the room. */
typedef size_t (*MakeMessage)(const MessageSource *source, char *out, size_t room);


static size_t lexer_message(const MessageSource *source, char *out, size_t room) {
    return msf_lexer_diag_message(source->session->options.lexer, source->lexer, out, room);
}


static size_t parser_message(const MessageSource *source, char *out, size_t room) {
    const FileJob *job = source->job;

    return msf_parser_diag_message(source->session->options.parser, (const uint8_t *)job->text,
                                   &job->lexed, source->parser, out, room);
}


static size_t failure_message(const MessageSource *source, char *out, size_t room) {
    const MsfSessionOptions *options = &source->session->options;
    const FileJob *job = source->job;

    if (job->operator_options_unstable) {
        return (size_t)snprintf(out, room, "cannot parse: visible operator declarations did not stabilize");
    }

    return msf_parser_failure_message(options->parser, options->lexer,
                                      (const uint8_t *)job->text, &job->lexed, &job->parsed,
                                      options->max_depth, out, room);
}


static size_t sema_message(const MessageSource *source, char *out, size_t room) {
    return msf_sema_diag_message(source->session->options.sema, &source->job->bound,
                                 source->sema, source->path, out, room);
}


static size_t plain_message(const MessageSource *source, char *out, size_t room) {
    size_t length = strlen(source->path);

    if (room != 0) {
        size_t copy = length < room - 1 ? length : room - 1;
        memcpy(out, source->path, copy);
        out[copy] = '\0';
    }

    return length;
}


/* A diagnostic added, its message made by `make` into the text. */
static void add_diagnostic(Diagnostics *diagnostics, MsfDiagnostic diagnostic, MakeMessage make,
                           const MessageSource *source) {
    size_t length = make(source, NULL, 0);

    if (length == SIZE_MAX) {
        diagnostics->owner.out_of_memory = true;
        return;
    }

    size_t from = diagnostics->text.n;

    MAKE_ROOM_FOR(&diagnostics->owner, diagnostics->text.v, diagnostics->text.n,
                  diagnostics->text.cap, length + 1);

    bool room_made = !diagnostics->owner.out_of_memory &&
                     diagnostics->text.n + length + 1 <= diagnostics->text.cap;

    if (!room_made) {
        return;
    }

    make(source, diagnostics->text.v + from, length + 1);
    diagnostics->text.n += length + 1;

    VPUSH(&diagnostics->owner, diagnostics->list, diagnostic);
    VPUSH(&diagnostics->owner, diagnostics->message_at, from);
}


typedef struct {
    Diagnostics *diagnostics;
    MsfDiagnostic base;
    const FileJob *job;
} OperatorDiagContext;


static void report_operator_diagnostic(void *context, uint32_t token, const char *message) {
    OperatorDiagContext *diag_ctx = context;
    MsfDiagnostic one = diag_ctx->base;
    one.stage = MSF_STAGE_BIND;
    one.severity = MSF_ERROR;
    one.name = "operator_declaration";

    if (token < diag_ctx->job->lexed.ntoks) {
        const MsfLexerToken *at = &diag_ctx->job->lexed.toks[token];
        one.pos = at->pos;
        one.length = at->len;
        msf_lexer_locate(&diag_ctx->job->lexed, at->pos, &one.line, &one.column);
    }

    MessageSource source = { .path = message };
    add_diagnostic(diag_ctx->diagnostics, one, plain_message, &source);
}


/* ============================================================
 * EACH STAGE'S
 * ============================================================ */

static bool quiet_syntax_at(const FileJob *job, uint32_t position) {
    for (size_t index = 0; index < job->compiled.nquiet_syntax; index++) {
        MsfSemaSourceRange range = job->compiled.quiet_syntax[index];

        if (position >= range.start && position < range.end) {
            return true;
        }
    }
    return false;
}


static void lexer_diagnostics(Diagnostics *diagnostics, MsfDiagnostic base,
                              MessageSource *source) {
    const MsfLexerTables *lexer = source->session->options.lexer;
    const FileJob *job = source->job;

    for (size_t index = 0; index < job->lexed.ndiags; index++) {
        const MsfLexerDiag *diag = &job->lexed.diags[index];
        if (quiet_syntax_at(job, diag->pos)) {
            continue;
        }
        MsfDiagnostic one = base;

        one.stage = MSF_STAGE_LEX;
        one.pos = diag->pos;
        msf_lexer_locate(&job->lexed, diag->pos, &one.line, &one.column);

        bool known = diag->diag >= 0 && (uint32_t)diag->diag < lexer->ndiags;
        one.name = known ? lexer->diags[diag->diag].name : NULL;
        one.severity = known && lexer->diags[diag->diag].warning ? MSF_WARNING : MSF_ERROR;

        source->lexer = diag;
        add_diagnostic(diagnostics, one, lexer_message, source);
    }
}


static void parser_diagnostics(Diagnostics *diagnostics, MsfDiagnostic base,
                               MessageSource *source) {
    const MsfParserTables *parser = source->session->options.parser;
    const FileJob *job = source->job;

    for (size_t index = 0; index < job->parsed.ndiags; index++) {
        const MsfParserDiag *diag = &job->parsed.diags[index];
        MsfDiagnostic one = base;

        one.stage = MSF_STAGE_PARSE;
        MsfParserLocation location = msf_parser_diag_location(parser, &job->lexed, diag);
        if (quiet_syntax_at(job, location.pos)) {
            continue;
        }
        one.line = location.line;
        one.column = location.column;
        one.pos = location.pos;
        one.length = location.length;
        one.name = parser->diags[diag->diag].name;
        one.severity = parser->diags[diag->diag].warning ? MSF_WARNING : MSF_ERROR;

        source->parser = diag;
        add_diagnostic(diagnostics, one, parser_message, source);
    }
}


/* Why the file does not parse: one error, at the farthest failure. */
static void parse_failure(Diagnostics *diagnostics, MsfDiagnostic base,
                          const MessageSource *source) {
    const FileJob *job = source->job;
    MsfDiagnostic one = base;

    one.stage = MSF_STAGE_PARSE;
    one.parse_failure = true;
    one.name = job->operator_options_unstable ? "operator_options_unstable"
               : job->parsed.relex_limit ? "relex_limit" : "parse_failure";
    MsfParserLocation location = msf_parser_failure_location(&job->lexed, &job->parsed);
    one.line = location.line;
    one.column = location.column;
    one.pos = location.pos;
    one.length = location.length;

    add_diagnostic(diagnostics, one, failure_message, source);
}


static void sema_diagnostics(Diagnostics *diagnostics, MsfDiagnostic base,
                             MessageSource *source) {
    const MsfSemaTables *sema = source->session->options.sema;
    const FileJob *job = source->job;

    for (size_t index = 0; index < job->bound.ndiags; index++) {
        const MsfSemaDiag *diag = &job->bound.diags[index];
        const MsfLexerToken *at = &job->lexed.toks[diag->token];
        MsfDiagnostic one = base;

        one.stage = MSF_STAGE_BIND;
        one.line = at->line;
        one.column = at->col;
        one.pos = at->pos;
        one.length = at->len;
        one.name = sema->diags[diag->diag].name;
        one.severity = sema->diags[diag->diag].warning ? MSF_WARNING : MSF_ERROR;

        source->sema = index;
        add_diagnostic(diagnostics, one, sema_message, source);
    }
}


static void folded_operator_diagnostics(Diagnostics *diagnostics, MsfDiagnostic base, const FileJob *job) {
    const MsfParserResult *tree = &job->parsed;

    for (size_t index = 0; index < tree->nnodes; index++) {
        const MsfParserNode *node = &tree->nodes[index];

        bool unordered = node->kind != MSF_PARSER_LEAF && node->unordered_precedence;
        if (!node->non_assoc && !unordered) {
            continue;
        }

        uint32_t op_token = node->first;
        if (unordered) {
            op_token = node->precedence_conflict;
        } else if (node->nkids >= 2) {
            uint32_t op_node = tree->kids[node->kids + 1];
            if (op_node < tree->nnodes) {
                op_token = tree->nodes[op_node].first;
            }
        }

        MsfDiagnostic one = base;
        one.stage = MSF_STAGE_BIND;
        one.severity = MSF_ERROR;
        one.name = unordered ? "unrelated_precedence_groups" : "non_associative_operators";

        if (op_token < job->lexed.ntoks) {
            const MsfLexerToken *at = &job->lexed.toks[op_token];
            one.pos = at->pos;
            one.length = at->len;
            msf_lexer_locate(&job->lexed, at->pos, &one.line, &one.column);
        }

        MessageSource source = { .path = unordered ? "adjacent operators are in unordered precedence groups"
                                                   : "adjacent operators are in non-associative precedence group" };
        add_diagnostic(diagnostics, one, plain_message, &source);
    }
}


/* ============================================================
 * A FILE'S, THE SESSION'S
 * ============================================================ */

void make_file_diagnostics(const struct MsfSession *session, size_t index, FileJob *job) {
    const Source *file = &session->sources.v[index];
    Diagnostics diagnostics = { 0 };
    MsfDiagnostic base = { .file = (uint32_t)index, .path = file->path };
    MessageSource source = { .session = session, .job = job, .path = file->path };

    lexer_diagnostics(&diagnostics, base, &source);

    if (job->parse_made && job->parsed_ok) {
        parser_diagnostics(&diagnostics, base, &source);
    }

    if (job->parse_made && !job->parsed_ok) {
        parse_failure(&diagnostics, base, &source);
    }

    if (job->bind_made && job->bound_ok && !file->interface) {
        sema_diagnostics(&diagnostics, base, &source);

        if (job->parse_made && job->parsed_ok) {
            folded_operator_diagnostics(&diagnostics, base, job);

            if (session->operators != NULL) {
                OperatorDiagContext op_ctx = {
                    .diagnostics = &diagnostics,
                    .base = base,
                    .job = job,
                };
                if (!check_file_operators(session, job, report_operator_diagnostic, &op_ctx)) {
                    diagnostics.owner.out_of_memory = true;
                }
            }
        }
    }

    bool lists_together = diagnostics.list.n == diagnostics.message_at.n;

    for (size_t at = 0; lists_together && at < diagnostics.list.n; at++) {
        diagnostics.list.v[at].message = diagnostics.text.v + diagnostics.message_at.v[at];
    }

    if (diagnostics.owner.out_of_memory || !lists_together) {
        job->owner.out_of_memory = true;
        free(diagnostics.list.v);
        free(diagnostics.text.v);
    } else {
        job->diagnostics = diagnostics.list.v;
        job->diagnostic_count = diagnostics.list.n;
        job->messages = diagnostics.text.v;
        job->messages_length = diagnostics.text.n;
    }

    free(diagnostics.message_at.v);
}


void keep_session_diagnostics(struct MsfSession *session, FileJob *job, bool keep_job) {
    if (job->diagnostic_count == 0) {
        return;
    }

    Owner owner = { 0 };

    /* Transfer the file's message block as a whole when the job will be freed; when the job is
       kept in session->kept, its messages already outlive the session with zero copies. */
    if (!keep_job && job->messages != NULL) {
        size_t before = session->diagnostic_texts.n;
        VPUSH(&owner, session->diagnostic_texts, job->messages);

        if (session->diagnostic_texts.n > before) {
            job->messages = NULL;
            job->messages_length = 0;
        }
    }

    for (size_t index = 0; index < job->diagnostic_count && !owner.out_of_memory; index++) {
        VPUSH(&owner, session->diagnostics, job->diagnostics[index]);
    }

    session_check_memory(session, &owner, job->file.path);
}
