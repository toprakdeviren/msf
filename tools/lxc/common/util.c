/*
 * util.c
 *
 * Allocation that ends lxc when memory runs out (and a printf of its own length), the spec's
 * error, a spec's text (a file, or a folder read as one text, its lines said as its files'), the
 * C text writers (a string literal, a comment's text, the generated files' first line), and
 * what may become a C name (util.h).
 */

#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>


/* ============================================================
 * MEMORY
 * ============================================================ */

void *xrealloc(void *pointer, size_t size) {
    void *grown = realloc(pointer, size ? size : 1);

    if (grown == NULL) {
        die("out of memory");
    }

    return grown;
}


void *xcalloc(size_t count, size_t size) {
    void *zeroed = calloc(count ? count : 1, size ? size : 1);

    if (zeroed == NULL) {
        die("out of memory");
    }

    return zeroed;
}


char *xstrndup(const char *text, size_t length) {
    char *copy = xrealloc(NULL, length + 1);

    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}


char *xformat(const char *format, ...) {
    va_list arguments;

    va_start(arguments, format);
    int length = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);

    if (length < 0) {
        die("cannot format '%s'", format);
    }

    char *text = xrealloc(NULL, (size_t)length + 1);

    va_start(arguments, format);
    vsnprintf(text, (size_t)length + 1, format, arguments);
    va_end(arguments);
    return text;
}


/* ============================================================
 * A SPEC'S TEXT: A FILE, OR A FOLDER READ AS ONE
 * ============================================================ */

/* The parts of the folders read as one text, in the order read (source_part). */
typedef struct {
    const char *folder;
    const char *file;
    unsigned first;     /* the folder text's line where the file begins */
} SourcePart;

static VEC(SourcePart) parts;


void source_part(const char *folder, const char *file, unsigned first) {
    SourcePart part = { folder, file, first };

    VPUSH(parts, part);
}


/* The part of the folder a line of its text is in: the one that begins last at or before it.
   parts.n: none (not a folder read as one text, or before its first part). */
static size_t part_of_line(const char *folder, unsigned line) {
    size_t best = parts.n;

    for (size_t index = 0; index < parts.n; index++) {
        bool in_folder = strcmp(parts.v[index].folder, folder) == 0;
        bool begins_by_line = line >= parts.v[index].first;
        bool begins_later = best == parts.n || parts.v[index].first >= parts.v[best].first;

        if (in_folder && begins_by_line && begins_later) {
            best = index;
        }
    }

    return best;
}


void source_where(const char *folder, unsigned line, char *buffer, size_t room) {
    size_t part = part_of_line(folder, line);

    if (part < parts.n) {
        snprintf(buffer, room, "%s:%u", parts.v[part].file, line - parts.v[part].first + 1);
    } else {
        snprintf(buffer, room, "%s:%u", folder, line);
    }
}


/*
 * Whether the message begins `FOLDER:LINE` of a part's folder: the part the line is in, and
 * the line. parts.n: it does not.
 */
static size_t part_of_message(const char *message, unsigned *line) {
    size_t best = parts.n;

    for (size_t index = 0; index < parts.n; index++) {
        size_t folder_length = strlen(parts.v[index].folder);

        /* In this order: the digit is read only once the folder and the colon matched. */
        bool begins_with_folder = strncmp(message, parts.v[index].folder, folder_length) == 0 &&
                                  message[folder_length] == ':' &&
                                  message[folder_length + 1] >= '0' &&
                                  message[folder_length + 1] <= '9';

        if (!begins_with_folder) {
            continue;
        }

        unsigned message_line = (unsigned)strtoul(message + folder_length + 1, NULL, 10);
        bool begins_by_line = message_line >= parts.v[index].first;
        bool begins_later = best == parts.n || parts.v[index].first >= parts.v[best].first;

        if (begins_by_line && begins_later) {
            best = index;
            *line = message_line;
        }
    }

    return best;
}


/* The line breaks in text[0 .. length), matching lx.lx's `pattern nl = U+000D U+000A | U+000A |
   U+000D`: the lines a part of a folder takes (append_part), the line of a byte less one
   (read_file). */
static unsigned line_breaks(const char *text, size_t length) {
    unsigned count = 0;

    for (size_t index = 0; index < length; index++) {
        if (text[index] == '\r') {
            count++;

            if (index + 1 < length && text[index + 1] == '\n') {
                index++;
            }
        } else if (text[index] == '\n') {
            count++;
        }
    }

    return count;
}


/* Exits when a spec's text (a file's, or a folder's read as one) is too long for the engine
   that reads it: msf_lexer_run takes a uint32_t length. */
static void check_length(const char *path, size_t length) {
    if (length >= UINT32_MAX) {
        die("%s: too large for the lexer (4 GiB)", path);
    }
}


/*
 * A file's whole text (heap, NUL-terminated). Exits when it is no regular file (a folder, a FIFO,
 * a device: looked at before it is opened, so a FIFO never blocks lxc), when it cannot be read,
 * when it is too long (check_length), or when it holds a NUL byte: a spec is text, and its
 * readers take its length as strlen's, so all after the NUL would be lost without a word.
 */
static char *read_file(const char *path) {
    struct stat status;

    if (stat(path, &status) != 0) {
        die("cannot open %s", path);
    }

    if (!S_ISREG(status.st_mode)) {
        die("%s: not a file (a spec is a file, or a folder of files)", path);
    }

    FILE *file = fopen(path, "rb");

    if (file == NULL) {
        die("cannot open %s", path);
    }

    long size = -1;

    if (fseek(file, 0, SEEK_END) == 0) {
        size = ftell(file);
    }

    if (size < 0 || fseek(file, 0, SEEK_SET) != 0) {
        die("cannot read %s", path);
    }

    check_length(path, (size_t)size);

    char *text = xrealloc(NULL, (size_t)size + 1);

    if (fread(text, 1, (size_t)size, file) != (size_t)size) {
        die("cannot read %s", path);
    }

    text[size] = '\0';
    fclose(file);

    const char *nul = memchr(text, '\0', (size_t)size);

    if (nul != NULL) {
        die("%s:%u: a NUL byte: a spec is text (write the byte as 0x00)", path,
            1 + line_breaks(text, (size_t)(nul - text)));
    }

    return text;
}


static int by_name(const void *left, const void *right) {
    return strcmp(*(char *const *)left, *(char *const *)right);
}


/* The names of a folder's entries, hidden ones (a leading '.') left out, sorted by name (each
   must be a file: read_file). Exits when the folder cannot be opened or read to its end, or has
   no entry: a folder read in part would compile as a smaller spec. */
static char **file_names(const char *folder, size_t *count) {
    DIR *directory = opendir(folder);

    if (directory == NULL) {
        die("cannot open %s", folder);
    }

    char **names = NULL;
    size_t found = 0;

    for (;;) {
        errno = 0; /* readdir's NULL is the end, or an error when it sets errno */

        struct dirent *entry = readdir(directory);

        if (entry == NULL) {
            if (errno != 0) {
                die("cannot read %s", folder);
            }

            break;
        }

        bool hidden = entry->d_name[0] == '.';

        if (hidden) {
            continue;
        }

        names = xrealloc(names, (found + 1) * sizeof *names);
        names[found++] = xstrndup(entry->d_name, strlen(entry->d_name));
    }

    closedir(directory);

    if (found == 0) {
        die("%s: no file in it", folder);
    }

    qsort(names, found, sizeof *names, by_name);
    *count = found;
    return names;
}


/* The folder's text so far, and the line its next part begins at. */
typedef struct {
    char *text;
    size_t length;
    unsigned line;
} FolderText;


/*
 * A file of the folder appended to its text, as a part (source_part): its lines are said as
 * the file's. Each part ends its last line: a newline is added when the file has none.
 */
static void append_part(FolderText *folder_text, const char *folder, const char *name) {
    size_t path_room = strlen(folder) + strlen(name) + 2;
    char *path = xrealloc(NULL, path_room);

    snprintf(path, path_room, "%s/%s", folder, name);

    char *text = read_file(path);
    size_t length = strlen(text);

    /* The path lives as long as the process: die says places by it. */
    source_part(folder, path, folder_text->line);

    size_t start = folder_text->length;

    folder_text->text = xrealloc(folder_text->text, start + length + 2);
    memcpy(folder_text->text + start, text, length);
    folder_text->length += length;

    /* End the part with LF (so a trailing CR becomes CRLF and cannot merge with the next
       file's leading LF), then count line breaks on the appended slice. */
    if (length > 0 && text[length - 1] != '\n') {
        folder_text->text[folder_text->length++] = '\n';
    }

    folder_text->line += line_breaks(folder_text->text + start, folder_text->length - start);

    free(text);
}


char *lxc_read_text(const char *path) {
    struct stat status;

    bool is_folder = stat(path, &status) == 0 && S_ISDIR(status.st_mode);

    if (!is_folder) {
        return read_file(path);
    }

    size_t count = 0;
    char **names = file_names(path, &count);
    FolderText folder_text = { .text = NULL, .length = 0, .line = 1 };

    for (size_t index = 0; index < count; index++) {
        append_part(&folder_text, path, names[index]);
        free(names[index]);
    }

    free(names);
    check_length(path, folder_text.length);
    folder_text.text[folder_text.length] = '\0';
    return folder_text.text;
}


/* ============================================================
 * ERRORS
 * ============================================================ */

void die(const char *format, ...) {
    char message[4096];
    va_list arguments;

    va_start(arguments, format);
    vsnprintf(message, sizeof message, format, arguments);
    va_end(arguments);

    unsigned line = 0;
    size_t part = part_of_message(message, &line);
    const char *rest = message;

    fputs("lx: ", stderr);

    /* `FOLDER:LINE…` said as `FILE:LINE…`: the file's place, then the message after the line. */
    if (part < parts.n) {
        rest = strchr(message + strlen(parts.v[part].folder) + 1, ':');
        fprintf(stderr, "%s:%u", parts.v[part].file, line - parts.v[part].first + 1);
    }

    fputs(rest ? rest : message, stderr);
    fputc('\n', stderr);
    exit(2);
}


/* ============================================================
 * OUTPUT
 * ============================================================ */

/*
 * Whether the `?` at text[index] would end a trigraph if written bare: the byte before it was
 * written as a bare `?`, and the one after it is a trigraph's third, one of `=(/)'<!>-`. ISO C
 * (-std=c11) replaces trigraphs before anything else: two `?` and a `!` would compile as `|`.
 */
static bool ends_trigraph(const char *text, size_t length, size_t index, bool after_bare_mark) {
    bool has_third = index + 1 < length && text[index + 1] != '\0' &&
                     strchr("=(/)'<!>-", text[index + 1]) != NULL;

    return text[index] == '?' && after_bare_mark && has_third;
}


void c_string(FILE *out, const char *text, size_t length) {
    bool after_bare_mark = false;   /* the last byte written was a bare `?` */

    fputc('"', out);

    for (size_t index = 0; index < length; index++) {
        unsigned char byte = (unsigned char)text[index];
        bool escaped_mark = ends_trigraph(text, length, index, after_bare_mark);

        if (escaped_mark) {
            fputs("\\?", out);
        } else if (byte == '"' || byte == '\\') {
            fprintf(out, "\\%c", byte);
        } else if (byte < 0x20 || byte >= 0x7F) {
            fprintf(out, "\\%03o", byte);
        } else {
            fputc(byte, out);
        }

        after_bare_mark = byte == '?' && !escaped_mark;
    }

    fputc('"', out);
}


void c_comment_text(FILE *out, const char *text) {
    char previous = '\0';

    for (const char *cursor = text; *cursor != '\0'; cursor++) {
        unsigned char byte = (unsigned char)*cursor;
        bool closes = byte == '/' && previous == '*';
        bool opens = byte == '*' && previous == '/';

        if (byte < 0x20 || byte == 0x7F) {
            fprintf(out, "\\%03o", byte);
        } else if (closes || opens) {
            fprintf(out, "\\%c", byte);
        } else {
            fputc(byte, out);
        }

        previous = *cursor;
    }
}


void write_generated_comment(FILE *out, const char *name, const char *suffix,
                             const char *source) {
    fprintf(out, "/* %s%s — GENERATED by lxc from ", name, suffix);
    c_comment_text(out, source);
    fputs("; do not edit. */\n", out);
}


/* ============================================================
 * C NAMES
 * ============================================================ */

static bool is_c_name_byte(char byte) {
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
           (byte >= '0' && byte <= '9') || byte == '_';
}


bool is_c_identifier(const char *text) {
    if (text[0] == '\0' || (text[0] >= '0' && text[0] <= '9')) {
        return false;
    }

    for (const char *cursor = text; *cursor != '\0'; cursor++) {
        if (!is_c_name_byte(*cursor)) {
            return false;
        }
    }

    return true;
}


const char *generated_name_problem(const char *name) {
    for (const char *cursor = name; *cursor != '\0'; cursor++) {
        unsigned char byte = (unsigned char)*cursor;

        if (is_c_name_byte(*cursor)) {
            continue;
        }

        return byte > 0x20 && byte < 0x7F
                   ? xformat("has a '%c': it becomes part of a C name (letters, digits and '_')",
                             byte)
                   : xformat("has the byte 0x%02X: it becomes part of a C name (letters, digits "
                             "and '_')", byte);
    }

    bool reserved = strcmp(name, LXC_COUNT_NAME) == 0 || strcmp(name, LXC_NONE_NAME) == 0;

    if (reserved) {
        return "is reserved: the generated headers name their own enumerators " LXC_COUNT_NAME
               " and " LXC_NONE_NAME;
    }

    return NULL;
}
