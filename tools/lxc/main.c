/*
 * main.c
 *
 * lxc, the spec compiler: the command line.
 *
 *   lxc SPEC.lx NAME PREFIX DIR   writes DIR/NAME.gen.c and DIR/NAME.gen.h:
 *                                 `const MsfLexerTables msf_lexer_tables_NAME` and the ids
 *                                 PREFIXK_*, PREFIXKW_*, PREFIXD_*
 *   lxc -s SPEC.lx                reports the compiled spec (modes, stop sets …)
 *   lxc -p SYNTAX SPEC.lx NAME PREFIX DIR
 *                                 a .syntax file over the tokens of SPEC.lx: writes
 *                                 DIR/NAME_syntax.gen.c and .h, `const MsfParserTables
 *                                 msf_parser_tables_NAME` and the node kinds PREFIXN_* (the
 *                                 fields PREFIXF_*)
 *   lxc -n SCOPE SYNTAX SPEC.lx NAME DIR
 *                                 a .scope file over the trees of SYNTAX:
 *                                 writes DIR/NAME_scope.gen.c and .h, `const MsfSemaTables
 *                                 msf_sema_tables_NAME`
 *
 * lxc reads every .lx file with the engine (src/) and lx.lx's tables (tools/lxc/boot/lx.gen.c),
 * which it made itself: `make check-boot` checks they are a fixed point.
 *
 * NAME and PREFIX begin C names (msf_lexer_tables_NAME, PREFIXK_KIND, the header guards): each
 * must be a C identifier, checked before anything is read.
 *
 * The output pair. Each file is written as DIR/NAME.gen.{c,h}.PID.tmp, PID this process's, so
 * two runs never write into each other's files. When both are whole they are published under a
 * lock on DIR, the header first, then the code: make asks for the code, so the code is new only
 * once the header is too. A failed run leaves the old pair and no temporary file; a run that
 * publishes to DIR while another does waits for it, so a published pair is always one run's.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "lexer/lexer.h"
#include "parser/parser.h"
#include "sema/sema.h"


/* ============================================================
 * THE OUTPUT FILES
 * ============================================================ */

/* One output file: its path, and this process's files beside it. */
typedef struct {
    char *final;        /* DIR/BASE.gen.EXT */
    char *temporary;    /* FINAL.PID.tmp: written, then renamed to FINAL */
    char *previous;     /* FINAL.PID.old: the old header, kept aside until the code is in place */
    FILE *stream;       /* the temporary's, until it is closed */
} Output;

/* DIR/BASE.gen.c, .gen.h, and optional companion fast matcher .gen.c. */
typedef struct {
    const char *dir;
    Output code, header, fast;
    bool has_fast;
} Outputs;

/* The run's outputs (open_outputs): their temporary files are removed when lxc exits. */
static Outputs *pending;


/* The run's temporary files removed, at its exit: a published one is gone already (renamed),
   and a failed run (die) leaves none. The old header kept aside is not touched: when it
   could not be put back, it is the only copy (publish). */
static void remove_temporaries(void) {
    Output *outputs[] = { &pending->code, &pending->header, &pending->fast };

    for (int index = 0; index < 3; index++) {
        if (outputs[index]->temporary != NULL) {
            remove(outputs[index]->temporary);
        }
    }
}


/* OUTPUT's paths, DIR/BASE.gen.EXT and the two beside it, each as long as it is (xformat), and
   its temporary opened for writing; exits when it cannot be, saying why (a path too long, a
   folder that is not there). */
static void open_output(Output *output, const char *dir, const char *base,
                        const char *extension) {
    long process = (long)getpid();

    output->final = xformat("%s/%s.gen.%s", dir, base, extension);
    output->temporary = xformat("%s.%ld.tmp", output->final, process);
    output->previous = xformat("%s.%ld.old", output->final, process);
    output->stream = fopen(output->temporary, "w");

    if (output->stream == NULL) {
        die("cannot write %s: %s", output->temporary, strerror(errno));
    }
}


/* The .c, then the .h, open as their temporary files, removed when lxc exits. The outputs live
   as long as the process: the exit reads them. */
static Outputs *open_outputs(const char *dir, const char *base) {
    Outputs *outputs = xcalloc(1, sizeof *outputs);

    outputs->dir = dir;
    pending = outputs;

    if (atexit(remove_temporaries) != 0) {
        die("cannot arrange for the temporary files to be removed");
    }

    open_output(&outputs->code, dir, base, "c");
    open_output(&outputs->header, dir, base, "h");
    return outputs;
}


/* Whether OUTPUT's temporary was written whole: no error on its stream, none at its close. The
   stream is closed either way. */
static bool close_output(Output *output) {
    bool written = !ferror(output->stream);

    written = fclose(output->stream) == 0 && written;
    output->stream = NULL;
    return written;
}


/* DIR locked for this process: another lxc publishing to DIR waits until the descriptor
   returned is closed (or the process ends). Exits when it cannot be locked: a pair is not
   published unlocked. */
static int lock_folder(const char *dir) {
    int folder = open(dir, O_RDONLY);

    if (folder < 0 || flock(folder, LOCK_EX) != 0) {
        die("cannot lock %s: %s", dir, strerror(errno));
    }

    return folder;
}


/* The old header moved aside to its previous path, unless there is none or it is a folder
   (rename would move a folder too; the new header cannot replace one anyway). Whether it was;
   exits when it cannot be, before anything has changed. */
static bool keep_old_header(const Output *header) {
    struct stat status;
    bool is_file = stat(header->final, &status) == 0 && !S_ISDIR(status.st_mode);

    if (!is_file) {
        return false;
    }

    if (rename(header->final, header->previous) != 0) {
        die("cannot rename %s: %s", header->final, strerror(errno));
    }

    return true;
}


/* Exits after FAILED's temporary could not be renamed (ERROR), the header put back as it was
   before publishing began: the old one from its previous path when it was kept aside
   (KEPT_OLD), else the new one removed when it is in place (NEW_IN_PLACE). The message says
   whether that could be done. */
__attribute__((noreturn)) static void undo_header(const Output *failed, int error,
                                                  const Output *header, bool kept_old,
                                                  bool new_in_place) {
    const char *outcome = "";

    if (kept_old) {
        outcome = rename(header->previous, header->final) == 0
                      ? "; the old header was put back"
                      : xformat("; the old header could not be put back (%s): it is %s",
                                strerror(errno), header->previous);
    } else if (new_in_place) {
        outcome = remove(header->final) == 0
                      ? "; the new header was removed"
                      : xformat("; the new header could not be removed (%s)", strerror(errno));
    }

    die("cannot rename %s: %s%s", failed->temporary, strerror(error), outcome);
}


/* The pair published under the lock on DIR: the header first, then the code. The old header is
   kept aside until the code is in place; when the code's rename fails, it is put back (or the
   new header removed, when there was none), so the old pair stays. */
static void publish(Outputs *outputs) {
    int folder = lock_folder(outputs->dir);
    const Output *code = &outputs->code, *header = &outputs->header;
    bool kept_old = keep_old_header(header);

    if (rename(header->temporary, header->final) != 0) {
        undo_header(header, errno, header, kept_old, false);
    }

    if (outputs->has_fast && rename(outputs->fast.temporary, outputs->fast.final) != 0) {
        undo_header(&outputs->fast, errno, header, kept_old, true);
    }

    if (rename(code->temporary, code->final) != 0) {
        undo_header(code, errno, header, kept_old, true);
    }

    if (kept_old && remove(header->previous) != 0) {
        die("cannot remove %s (the old header; the new pair is in place): %s", header->previous,
            strerror(errno));
    }

    close(folder);
}


/* Both temporaries closed, then the pair published. Exits naming the first one not written
   whole (an error on its stream or at its close): the old pair stays, the temporaries are
   removed. */
static void close_outputs(Outputs *outputs) {
    bool code_written = close_output(&outputs->code);
    bool header_written = close_output(&outputs->header);
    bool fast_written = !outputs->has_fast || close_output(&outputs->fast);

    if (!code_written || !header_written || !fast_written) {
        const char *failed = !code_written ? outputs->code.temporary
                             : !header_written ? outputs->header.temporary
                                               : outputs->fast.temporary;
        die("cannot write %s", failed);
    }

    publish(outputs);
}


/* ============================================================
 * THE COMMANDS
 * ============================================================ */

/* Exits unless TEXT, the command line's WHAT (NAME, PREFIX), is a C identifier: it is written
   into the generated C as USE says. Checked before anything is read. */
static void check_c_name(const char *what, const char *text, const char *use) {
    if (!is_c_identifier(text)) {
        die("%s '%s' is not a C name (letters, digits and '_', not a digit first): %s", what,
            text, use);
    }
}

/* lxc -s SPEC.lx */
static int report(const char *spec_path) {
    Spec *spec;
    const MsfLexerTables *tables = lxc_load(spec_path, &spec);

    lxc_report(spec, tables, stdout);
    return 0;
}


/* lxc -p [-O] SYNTAX SPEC.lx NAME PREFIX DIR */
static int compile_syntax(char **argv, bool with_fast) {
    int shift = with_fast ? 1 : 0;
    const char *syntax_path = argv[2 + shift], *spec_path = argv[3 + shift];
    const char *name = argv[4 + shift], *prefix = argv[5 + shift], *dir = argv[6 + shift];

    check_c_name("NAME", name, "it makes msf_parser_tables_NAME");
    check_c_name("PREFIX", prefix, "it begins the node kinds' ids, PREFIXN_KIND");

    const MsfLexerTables *lexer = lxc_load(spec_path, NULL);
    const MsfParserTables *syntax = syntax_load(syntax_path, lexer);
    Outputs *outputs = open_outputs(dir, xformat("%s_syntax", name));

    if (with_fast) {
        outputs->has_fast = true;
        open_output(&outputs->fast, dir, xformat("%s_syntax_fast", name), "c");
        syntax_emit_fast(syntax, lexer, name, syntax_path, outputs->fast.stream);
    }

    syntax_emit_with_fast(syntax, name, prefix, syntax_path, outputs->code.stream,
                          outputs->header.stream, with_fast);
    close_outputs(outputs);
    return 0;
}


/* lxc -n SCOPE SYNTAX SPEC.lx NAME DIR */
static int compile_scope(char **argv) {
    const char *scope_path = argv[2], *syntax_path = argv[3], *spec_path = argv[4];
    const char *name = argv[5], *dir = argv[6];

    check_c_name("NAME", name, "it makes msf_sema_tables_NAME");

    const MsfLexerTables *lexer = lxc_load(spec_path, NULL);
    const MsfSemaTables *rules = scope_load(scope_path, syntax_load(syntax_path, lexer), lexer);
    Outputs *outputs = open_outputs(dir, xformat("%s_scope", name));

    scope_emit(rules, name, scope_path, outputs->code.stream, outputs->header.stream);
    close_outputs(outputs);
    return 0;
}


/* lxc SPEC.lx NAME PREFIX DIR */
static int compile_lexer(char **argv) {
    const char *spec_path = argv[1], *name = argv[2], *prefix = argv[3], *dir = argv[4];

    check_c_name("NAME", name, "it makes msf_lexer_tables_NAME");
    check_c_name("PREFIX", prefix, "it begins the token kinds' ids, PREFIXK_KIND");

    const MsfLexerTables *tables = lxc_load(spec_path, NULL);
    Outputs *outputs = open_outputs(dir, name);

    lxc_emit(tables, name, prefix, spec_path, outputs->code.stream, outputs->header.stream);
    close_outputs(outputs);
    return 0;
}


int main(int argc, char **argv) {

    if (argc == 3 && strcmp(argv[1], "-s") == 0) {
        return report(argv[2]);
    }

    if (argc == 7 && strcmp(argv[1], "-p") == 0) {
        return compile_syntax(argv, false);
    }

    if (argc == 8 && strcmp(argv[1], "-p") == 0 && strcmp(argv[2], "-O") == 0) {
        return compile_syntax(argv, true);
    }

    if (argc == 7 && strcmp(argv[1], "-n") == 0) {
        return compile_scope(argv);
    }

    if (argc != 5) {
        die("usage: lxc SPEC.lx NAME PREFIX DIR | lxc -s SPEC.lx | "
            "lxc -p [-O] SYNTAX SPEC.lx NAME PREFIX DIR | lxc -n SCOPE SYNTAX SPEC.lx NAME DIR");
    }

    return compile_lexer(argv);
}
