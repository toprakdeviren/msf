/*
 * messages.c
 *
 * What a lexer diagnostic says, and where a byte of the source is (msf/lexer.h).
 *
 *   msf_lexer_diag_message  the table's message, its {arg} filled in
 *   msf_lexer_locate        the line and column of a byte: the line starts the run kept
 *                           (cursor.c), searched
 *
 * The words are the tables'. Nothing here knows a language.
 */

#include <stdio.h>

#include "internal.h"


/* The diagnostic's argument as text: a scalar in UTF-8, or a number. */
static void argument_text(const MsfLexerDiag *diag, char *out, size_t room) {
    if (room == 0) {
        return;
    }

    if (diag->arg_kind == ARG_SCALAR) {
        if (diag->arg == 0) {
            snprintf(out, room, "%s", "\\0");
            return;
        }
        uint8_t bytes[4];
        size_t length = decoder_utf8_encode_scalar(diag->arg, bytes);

        if (length >= room) {
            length = 0;
        }
        memcpy(out, bytes, length);
        out[length] = '\0';
        return;
    }

    snprintf(out, room, "%u", diag->arg);
}


size_t msf_lexer_diag_message(const MsfLexerTables *tables, const MsfLexerDiag *diag, char *out, size_t room) {
    /* The engine's own (ENGINE_DIAGNOSTIC): no rule of the spec says it. */
    if (diag->diag < 0) {
        return snprintf_length(snprintf(out, room, "internal: no rule matched"));
    }

    const MsfLexerDiagDef *definition = &tables->diags[diag->diag];
    const char *message = definition->msg;

    if (definition->arg_at == 0) {
        return snprintf_length(snprintf(out, room, "%s", message));
    }

    int before_length = (int)(definition->arg_at - 1);
    const char *after = message + before_length + sizeof "{arg}" - 1;

    /* No argument: nothing in its place (a `0x` at the end then reads as swiftc's ''). */
    char argument[16] = "";

    if (diag->arg_kind != ARG_NONE) {
        argument_text(diag, argument, sizeof argument);
    }

    return snprintf_length(snprintf(out, room, "%.*s%s%s", before_length, message, argument, after));
}


void msf_lexer_locate(const MsfLexerResult *result, uint32_t position, uint32_t *line, uint32_t *column) {
    const uint32_t *line_starts = result->line_starts;
    size_t count = result->nline_starts;

    /*
     * The lines after the first that begin at or before the position. The starts ascend, none
     * twice: the first start at or after the position, stepped past when it is the position
     * itself (a search for position + 1 would wrap at UINT32_MAX).
     */
    size_t begun = positions_from(line_starts, count, position);

    if (begun < count && line_starts[begun] == position) {
        begun++;
    }

    uint32_t line_start = begun > 0 ? line_starts[begun - 1] : 0;

    *line = (uint32_t)begun + 1;
    *column = position - line_start + 1;
}
