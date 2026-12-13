/*
 * imports.c
 *
 * What a source imports, read from its tokens (msf_scan_imports, frontend.h).
 *
 * An import is the keyword `import`, then on the same line any import kind (`import struct
 * A.B`: keywords), then the module's name. It is re-exported when `_exported` (of
 * `@_exported`) is before it on its line. Not an import:
 *
 *   - a token spelled `import` of the identifier kind,
 *   - a label right after `(` or `,` on its line (`f(a, import b: Bool)`).
 *
 * No tree is needed: the module pass and the operators' pass read the imports from the tokens
 * a parse lexes anyway, or from a lex alone.
 *
 * The words and the token kinds (`identifier`, `keyword`) are Swift's module system, which the
 * driver knows.
 */

#include "internal.h"


/* No token: an import that has no name after it. */
static const size_t NO_TOKEN = SIZE_MAX;


/* The lexer's token kind of the name; -1 none. */
static int token_kind_named(const MsfLexerTables *tables, const char *name) {
    for (uint32_t kind = 0; kind < tables->nkinds; kind++) {
        if (strcmp(tables->kinds[kind].name, name) == 0) {
            return (int)kind;
        }
    }

    return -1;
}


static bool spelled(const uint8_t *text, const MsfLexerToken *token, const char *word) {
    size_t length = strlen(word);

    return token->len == length && memcmp(text + token->pos, word, length) == 0;
}


/* Does the token at `at` begin an import: the keyword, not a parameter label? */
static bool begins_import(const uint8_t *text, const MsfLexerResult *lexed, size_t at,
                          int identifier) {
    const MsfLexerToken *token = &lexed->toks[at];

    if (!spelled(text, token, "import") || token->kind == identifier) {
        return false;
    }

    if (at == 0) {
        return true;
    }

    const MsfLexerToken *before = &lexed->toks[at - 1];
    bool after_open_or_comma = before->len == 1 &&
                               (text[before->pos] == ',' || text[before->pos] == '(');

    return !after_open_or_comma;
}


/* Valid Swift import declaration kinds (at most one may appear between `import` and the module
   name). */
static bool is_import_kind(const uint8_t *text, const MsfLexerToken *token) {
    static const char *const kinds[] = {
        "typealias", "struct", "class", "enum", "protocol", "let", "var", "func",
    };

    for (size_t index = 0; index < sizeof kinds / sizeof kinds[0]; index++) {
        if (spelled(text, token, kinds[index])) {
            return true;
        }
    }

    return false;
}


/* The module's name of the import at `at`: past at most one valid import kind, on the same line,
   and not followed by `:` (a parameter label). NO_TOKEN when there is none. */
static size_t name_of_import(const uint8_t *text, const MsfLexerResult *lexed, size_t at,
                             int identifier, int keyword) {
    size_t name = at + 1;

    if (name < lexed->ntoks && lexed->toks[name].kind == keyword && !lexed->toks[name].nl &&
        is_import_kind(text, &lexed->toks[name])) {
        name++;
    }

    bool is_name = name < lexed->ntoks && lexed->toks[name].kind == identifier &&
                   !lexed->toks[name].nl;

    if (!is_name) {
        return NO_TOKEN;
    }

    if (name + 1 < lexed->ntoks && !lexed->toks[name + 1].nl &&
        spelled(text, &lexed->toks[name + 1], ":")) {
        return NO_TOKEN;
    }

    return name;
}


/* Access modifiers that may appear between attributes (`@_exported`) and `import`. */
static bool is_import_modifier(const uint8_t *text, const MsfLexerToken *token) {
    static const char *const modifiers[] = {
        "public", "internal", "fileprivate", "private", "package",
    };

    for (size_t index = 0; index < sizeof modifiers / sizeof modifiers[0]; index++) {
        if (spelled(text, token, modifiers[index])) {
            return true;
        }
    }

    return false;
}


/* Is `@_exported` among the attributes/modifiers immediately preceding `import` at `at`
   (allowing line breaks between attributes and `import`, stopping at `;` or any other token)? */
static bool exported_for_import(const uint8_t *text, const MsfLexerResult *lexed, size_t at) {
    size_t cursor = at;

    while (cursor > 0) {
        cursor--;
        const MsfLexerToken *token = &lexed->toks[cursor];

        if (is_import_modifier(text, token)) {
            continue;
        }

        if (spelled(text, token, ")")) {
            /* Skip an attribute's parenthesized argument list, e.g. `@_spi(Foo)`. */
            int depth = 1;

            while (cursor > 0 && depth > 0) {
                cursor--;
                if (spelled(text, &lexed->toks[cursor], ")")) {
                    depth++;
                } else if (spelled(text, &lexed->toks[cursor], "(")) {
                    depth--;
                }
            }

            if (depth != 0) {
                return false;
            }
            continue;
        }

        if (cursor > 0 && spelled(text, &lexed->toks[cursor - 1], "@")) {
            if (spelled(text, token, "_exported")) {
                return true;
            }
            cursor--; /* step past `@` */
            continue;
        }

        break;
    }

    return false;
}


void msf_scan_imports(const MsfLexerTables *tables, const uint8_t *text,
                      const MsfLexerResult *lexed, MsfImportFound found, void *context) {
    int identifier = token_kind_named(tables, "identifier");
    int keyword = token_kind_named(tables, "keyword");

    if (identifier < 0) {
        return;
    }

    for (size_t at = 0; at + 1 < lexed->ntoks; at++) {
        if (!begins_import(text, lexed, at, identifier)) {
            continue;
        }

        size_t name = name_of_import(text, lexed, at, identifier, keyword);

        if (name == NO_TOKEN) {
            continue;
        }

        const MsfLexerToken *name_token = &lexed->toks[name];
        MsfImport import = {
            .name = text + name_token->pos,
            .length = name_token->len,
            .exported = exported_for_import(text, lexed, at),
            .token = (uint32_t)at,
        };

        if (!found(context, &import)) {
            return;
        }
    }
}


/* ============================================================
 * A FILE'S IMPORTS
 * ============================================================ */

/* Is the token in a branch of an `#if` not compiled? */
static bool in_skipped_branch(const FileImports *found, uint32_t token) {
    for (size_t index = 0; index + 1 < found->skipped_count; index += 2) {
        if (token >= found->skipped[index] && token < found->skipped[index + 1]) {
            return true;
        }
    }

    return false;
}


/* msf_scan_imports' callback for a file: each import kept, its name copied. False when memory
   ran out: the scan stops. */
static bool keep_import(void *context, const MsfImport *import) {
    FileImports *found = context;

    if (in_skipped_branch(found, import->token)) {
        return true;
    }

    char *name = copy_text(&found->owner, (const char *)import->name, import->length);

    if (name == NULL) {
        return false;
    }

    size_t count_before = found->names.n;
    VPUSH(&found->owner, found->names, name);

    bool name_kept = found->names.n > count_before;

    if (!name_kept) {
        free(name);
        return false;
    }

    VPUSH(&found->owner, found->exported, import->exported);

    /* The names and their flags are kept together: without its flag, the name goes again. */
    bool flag_kept = found->exported.n == found->names.n;

    if (!flag_kept) {
        found->names.n--;
        free(found->names.v[found->names.n]);
        return false;
    }

    return true;
}


void scan_file_imports(const MsfLexerTables *tables, const uint8_t *text,
                       const MsfLexerResult *lexed, FileImports *found) {
    msf_scan_imports(tables, text, lexed, keep_import, found);
}


bool text_may_reexport(const char *text, size_t length) {
    static const char REEXPORT_ATTR[] = "_exported";
    size_t needle_len = sizeof(REEXPORT_ATTR) - 1;

    if (length < needle_len) {
        return false;
    }

    for (size_t at = 0; at + needle_len <= length; at++) {
        if (text[at] == REEXPORT_ATTR[0] &&
            memcmp(text + at, REEXPORT_ATTR, needle_len) == 0) {
            return true;
        }
    }

    return false;
}


void file_imports_free(FileImports *found) {
    strings_free(&found->names);
    free(found->exported.v);
    found->exported = (Flags) { 0 };
}
