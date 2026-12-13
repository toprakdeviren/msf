/*
 * messages.c
 *
 * Diagnostic message rendering (`msf_sema_diag_message`).
 *
 * Expands the spec's diagnostic template (`MsfSemaDiagDef.message`) into a caller-supplied fixed
 * buffer without heap allocation, substituting `{name}`, `{other}`, `{third}`, and `{file}` and
 * appending `aka` type-alias annotations (`'X.Input' (aka 'Int')`) recorded in `result->akas`.
 */

#include "internal.h"


/*
 * Appends an `aka` annotation right after a substituted type name. If the template's closing
 * quote immediately follows the placeholder, emits the closing quote before the `aka` marks so
 * `'Alias' (aka 'Concrete')` places `(aka ...)` outside the quotes.
 */
static const char *append_aka_suffix(
    const MsfSemaTables *rules,
    const MsfNames *names,
    uint32_t aka_name,
    const char *cursor,
    Writer *writer
) {
    MsfSemaList close_mark = rules->marks[MSF_SEMA_MARK_QUOTED_CLOSE];
    if (close_mark.n != 0) {
        const char *quote = rules->text + rules->spellings[2 * close_mark.at];
        uint32_t quote_length = rules->spellings[2 * close_mark.at + 1];

        if (strncmp(cursor + 1, quote, quote_length) == 0) {
            write_bytes(writer, quote, quote_length);
            cursor += quote_length;
        }
    }

    uint32_t aka_length = 0;
    const uint8_t *aka_text = msf_sema_name_shown(names, aka_name, &aka_length);

    write_mark(rules, writer, MSF_SEMA_MARK_AKA_OPEN);
    write_bytes(writer, aka_text, aka_length);
    write_mark(rules, writer, MSF_SEMA_MARK_AKA_CLOSE);
    return cursor;
}


size_t msf_sema_diag_message(
    const MsfSemaTables *rules,
    const MsfSemaResult *result,
    size_t diag_index,
    const char *file,
    char *text,
    size_t room
) {
    if (diag_index >= result->ndiags) {
        if (room != 0) {
            text[0] = '\0';
        }
        return 0;
    }

    const MsfSemaDiag *diag = &result->diags[diag_index];
    Writer writer = {
        .text = text,
        .room = room,
        .fixed = true
    };

    const char *template_text = rules->diags[diag->diag].message;
    for (const char *cursor = template_text; *cursor != '\0'; cursor++) {
        if (strncmp(cursor, "{file}", 6) == 0) {
            const char *slash = file != NULL ? strrchr(file, '/') : NULL;
            const char *basename = slash != NULL ? slash + 1 : (file != NULL ? file : "");

            write_bytes(&writer, basename, strlen(basename));
            cursor += 5;
            continue;
        }

        bool is_name = strncmp(cursor, "{name}", 6) == 0;
        bool is_other = strncmp(cursor, "{other}", 7) == 0;
        bool is_third = strncmp(cursor, "{third}", 7) == 0;
        uint32_t slot_name = is_name
            ? diag->name
            : is_other
                ? diag->other
                : is_third
                    ? diag->third
                    : MSF_SEMA_NO_NAME;

        if ((is_name || is_other || is_third) && slot_name != MSF_SEMA_NO_NAME) {
            uint32_t shown_length = 0;
            const uint8_t *shown_text = msf_sema_name_shown(result->names, slot_name, &shown_length);

            write_bytes(&writer, shown_text, shown_length);
            cursor += is_name ? 5 : 6;

            for (size_t i = 0; i < result->nakas; i++) {
                if (result->akas[i].name == slot_name) {
                    cursor = append_aka_suffix(
                        rules,
                        result->names,
                        result->akas[i].aka,
                        cursor,
                        &writer
                    );
                }
            }
        } else {
            write_bytes(&writer, cursor, 1);
        }
    }

    return finish_fixed_text(text, room, writer.length);
}
