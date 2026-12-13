/* msf — command-line Swift frontend built against <msf.h> and libmsf.a.
 *
 *   msf [-typecheck | -parse | -lex | -dump-parse | -dump-types] [-sdk DIR]
 *       [-module-name NAME] [-j N] FILE.swift ... */
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <msf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef MSF_VERSION
#  error "MSF_VERSION must be defined by the build system"
#endif

typedef enum {
    CLI_MODE_TYPECHECK,
    CLI_MODE_PARSE,
    CLI_MODE_LEX,
    CLI_MODE_DUMP_PARSE,
    CLI_MODE_DUMP_TYPES
} CliMode;

typedef enum {
    CLI_ACTION_RUN,
    CLI_ACTION_EXIT_OK,
    CLI_ACTION_EXIT_ERROR
} CliAction;

typedef struct {
    CliMode mode;
    MsfOptions options;
    const char *module_name;
    MsfInput *inputs;
    size_t file_count;
} CliConfig;

typedef struct {
    uint32_t node;
    int depth;
} TreeVisit;

static const char *const usage_text =
    "usage: msf [MODE] [OPTIONS] FILE.swift ...\n"
    "\n"
    "modes:\n"
    "  -typecheck         lex, parse, bind names and check types (the default)\n"
    "  -parse             lex and parse only\n"
    "  -lex               the tokens, as the parser reads them\n"
    "  -dump-parse        the syntax tree\n"
    "  -dump-types        each expression's type\n"
    "\n"
    "options:\n"
    "  -sdk DIR           the modules the files import: DIR/NAME.swiftinterface\n"
    "                     (without one, what is imported is not known, nor checked)\n"
    "  -module-name NAME  the files are one module, NAME (else each its own)\n"
    "  -j N               worker threads (default: one per core)\n"
    "  -h, --help         this text\n"
    "  --version          the version\n"
    "\n"
    "Diagnostics go to stderr, dumps to stdout. Exit status: 0 no error, 1 an error in\n"
    "the sources, 2 a wrong command line or a file that could not be read.\n";

static const char *severity_name(MsfSeverity severity) {
    return severity == MSF_SEVERITY_WARNING ? "warning" : "error";
}

static CliAction usage_error(const char *reason, const char *argument) {
    fprintf(stderr, "msf: %s%s%s\n%s",
            reason, argument ? ": " : "", argument ? argument : "", usage_text);
    return CLI_ACTION_EXIT_ERROR;
}

static bool parse_worker_count(const char *text, unsigned *out_jobs) {
    if (text == NULL || !isdigit((unsigned char)text[0]))
        return false;

    errno = 0;
    char *end = NULL;
    unsigned long value = strtoul(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value == 0 || value > UINT_MAX)
        return false;

    *out_jobs = (unsigned)value;
    return true;
}

static bool match_mode_flag(const char *argument, CliMode *out_mode) {
    static const struct {
        const char *flag;
        CliMode mode;
    } mode_flags[] = {
        {"-typecheck", CLI_MODE_TYPECHECK},
        {"-parse", CLI_MODE_PARSE},
        {"-lex", CLI_MODE_LEX},
        {"-dump-parse", CLI_MODE_DUMP_PARSE},
        {"-dump-types", CLI_MODE_DUMP_TYPES}
    };

    for (size_t i = 0; i < sizeof mode_flags / sizeof *mode_flags; i++) {
        if (strcmp(argument, mode_flags[i].flag) == 0) {
            *out_mode = mode_flags[i].mode;
            return true;
        }
    }
    return false;
}

static CliAction parse_arguments(int argc, char **argv, CliConfig *config) {
    memset(config, 0, sizeof *config);
    config->mode = CLI_MODE_TYPECHECK;

    if (argc > 1) {
        config->inputs = calloc((size_t)(argc - 1), sizeof *config->inputs);
        if (config->inputs == NULL) {
            fprintf(stderr, "msf: out of memory\n");
            return CLI_ACTION_EXIT_ERROR;
        }
    }

    for (int i = 1; i < argc; i++) {
        const char *argument = argv[i];

        if (match_mode_flag(argument, &config->mode))
            continue;

        if (strcmp(argument, "-h") == 0 || strcmp(argument, "--help") == 0) {
            fputs(usage_text, stdout);
            free(config->inputs);
            config->inputs = NULL;
            return CLI_ACTION_EXIT_OK;
        }

        if (strcmp(argument, "--version") == 0) {
            printf("msf %s\n", MSF_VERSION);
            free(config->inputs);
            config->inputs = NULL;
            return CLI_ACTION_EXIT_OK;
        }

        if (strcmp(argument, "-sdk") == 0 ||
            strcmp(argument, "-module-name") == 0 ||
            strcmp(argument, "-j") == 0) {
            if (i + 1 >= argc) {
                free(config->inputs);
                config->inputs = NULL;
                return usage_error("a value is wanted after", argument);
            }
            const char *value = argv[++i];
            if (strcmp(argument, "-sdk") == 0) {
                config->options.sdk = value;
            } else if (strcmp(argument, "-module-name") == 0) {
                config->module_name = value;
            } else if (!parse_worker_count(value, &config->options.jobs)) {
                free(config->inputs);
                config->inputs = NULL;
                return usage_error("not a number of workers", value);
            }
            continue;
        }

        if (argument[0] == '-' && argument[1] != '\0') {
            free(config->inputs);
            config->inputs = NULL;
            return usage_error("unknown option", argument);
        }

        config->inputs[config->file_count++] = msf_file(argument);
    }

    if (config->file_count == 0) {
        free(config->inputs);
        config->inputs = NULL;
        return usage_error("no input files", NULL);
    }

    return CLI_ACTION_RUN;
}

static MsfStatus run_analysis(const CliConfig *config,
                              const MsfResult **out_result,
                              MsfError *out_error) {
    MsfInput input = msf_inputs(config->inputs, config->file_count);
    if (config->module_name != NULL)
        input = msf_module(config->module_name, input);

    MsfOptions options = config->options;
    options.diagnostics_only = (config->mode == CLI_MODE_TYPECHECK);

    /* -lex runs through msf_parse so parser-directed relexing matches what the parser reads. */
    if (config->mode == CLI_MODE_LEX ||
        config->mode == CLI_MODE_PARSE ||
        config->mode == CLI_MODE_DUMP_PARSE) {
        return msf_parse(input, &options, out_result, out_error);
    }
    return msf_analyze(input, &options, out_result, out_error);
}

static void print_excerpt(FILE *out, const char *source, uint32_t offset, uint32_t length) {
    fputc('\'', out);
    for (uint32_t i = 0; i < length && i < 40; i++) {
        unsigned char byte = (unsigned char)source[offset + i];
        if (byte == '\n')
            fputs("\\n", out);
        else if (byte == '\'' || byte == '\\')
            fprintf(out, "\\%c", byte);
        else
            fputc(byte, out);
    }
    fputs(length > 40 ? "'…" : "'", out);
}

static void dump_tokens(const MsfFile *file, FILE *out) {
    for (size_t i = 0; i < file->tokens.count; i++) {
        const MsfToken *token = &file->tokens.items[i];
        const char *kind_name = msf_token_kind_name(token->kind);
        const char *form_name = msf_token_form_name(token->kind, token->form);

        fprintf(out, "%u:%u %s%s%s ",
                token->line, token->col,
                kind_name ? kind_name : "?",
                form_name ? "." : "",
                form_name ? form_name : "");
        print_excerpt(out, file->source, token->pos, token->len);
        fputc('\n', out);
    }
}

static bool dump_tree(const MsfFile *file, FILE *out) {
    if (file->status == MSF_FILE_PARSE_FAILED || file->syntax.root < 0)
        return true;

    if (file->syntax.node_count > SIZE_MAX / sizeof(TreeVisit) - 1) {
        fprintf(stderr, "msf: out of memory\n");
        return false;
    }

    TreeVisit *stack = malloc((file->syntax.node_count + 1) * sizeof *stack);
    if (stack == NULL) {
        fprintf(stderr, "msf: out of memory\n");
        return false;
    }

    size_t stack_count = 0;
    stack[stack_count++] = (TreeVisit){(uint32_t)file->syntax.root, 0};

    while (stack_count > 0) {
        TreeVisit visit = stack[--stack_count];
        const MsfNode *node = &file->syntax.nodes[visit.node];

        fprintf(out, "%*s", 2 * visit.depth, "");
        if (node->kind == MSF_NODE_LEAF) {
            const MsfToken *token = &file->tokens.items[node->first];
            uint32_t text_length = node->length != 0 ? node->length : token->len;
            print_excerpt(out, file->source, token->pos, text_length);
            fputc('\n', out);
            continue;
        }

        const char *kind_name = msf_node_kind_name(node->kind);
        fprintf(out, "%s\n", kind_name ? kind_name : "?");
        for (uint32_t child = node->nkids; child-- > 0;) {
            uint32_t child_node = file->syntax.children[node->kids + child];
            stack[stack_count++] = (TreeVisit){child_node, visit.depth + 1};
        }
    }

    free(stack);
    return true;
}

static void dump_types(const MsfFile *file, FILE *out) {
    if (file->semantic == NULL)
        return;

    for (size_t node_index = 0; node_index < file->syntax.node_count; node_index++) {
        MsfType type = msf_node_type(file, (uint32_t)node_index);
        const MsfNode *node = &file->syntax.nodes[node_index];
        if (msf_type_kind(type) == MSF_TYPE_NONE || node->end <= node->first)
            continue;

        char spelled[512];
        if (!msf_type_spell(type, spelled, sizeof spelled))
            continue;

        const MsfToken *first_token = &file->tokens.items[node->first];
        const MsfToken *last_token = &file->tokens.items[node->end - 1];
        uint32_t span_length = last_token->pos + last_token->len - first_token->pos;

        fprintf(out, "%s:%u:%u: %s ",
                file->path, first_token->line, first_token->col, spelled);
        print_excerpt(out, file->source, first_token->pos, span_length);
        fputc('\n', out);
    }
}

static bool print_results(const CliConfig *config, const MsfResult *result) {
    bool multiple_files = result->file_count > 1;
    bool print_headers = multiple_files &&
                         config->mode != CLI_MODE_TYPECHECK &&
                         config->mode != CLI_MODE_PARSE &&
                         config->mode != CLI_MODE_DUMP_TYPES;

    for (size_t file_index = 0; file_index < result->file_count; file_index++) {
        const MsfFile *file = &result->files[file_index];

        if (print_headers)
            printf("== %s\n", file->path);

        if (config->mode == CLI_MODE_LEX) {
            dump_tokens(file, stdout);
        } else if (config->mode == CLI_MODE_DUMP_PARSE) {
            if (!dump_tree(file, stdout))
                return false;
        } else if (config->mode == CLI_MODE_DUMP_TYPES) {
            dump_types(file, stdout);
        }

        for (size_t diag_index = 0; diag_index < file->diagnostic_count; diag_index++) {
            const MsfDiagnostic *diag = &file->diagnostics[diag_index];
            fprintf(stderr, "%s:%u:%u: %s: %s\n",
                    diag->path, diag->line, diag->column,
                    severity_name(diag->severity), diag->message);
        }
    }

    if (ferror(stdout)) {
        fprintf(stderr, "msf: failed to write output\n");
        return false;
    }

    return true;
}

int main(int argc, char **argv) {
    CliConfig config;
    CliAction action = parse_arguments(argc, argv, &config);
    if (action == CLI_ACTION_EXIT_OK)
        return 0;
    if (action == CLI_ACTION_EXIT_ERROR)
        return 2;

    const MsfResult *result = NULL;
    MsfError error;
    MsfStatus status = run_analysis(&config, &result, &error);
    free(config.inputs);
    config.inputs = NULL;

    if (status != MSF_OK) {
        fprintf(stderr, "msf: %s\n", error.message);
        return 2;
    }

    int exit_status = result->error_count > 0 ? 1 : 0;
    if (!print_results(&config, result))
        exit_status = 2;

    msf_result_free(result);
    return exit_status;
}
