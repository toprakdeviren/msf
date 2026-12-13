/* Source coordinates and raw-byte rendering at the public diagnostic boundary. */
#include <stdio.h>
#include <string.h>

#include "msf/parser.h"

static bool covers_eof_and_multiline(void) {
    const MsfParserTables syntax = {
        .diags = (const MsfParserDiagDef[]) { { .place = MSF_PARSER_AT_AFTER } }
    };
    MsfLexerToken tokens[] = {
        { .pos = 0, .len = 4, .line = 1, .col = 1 },
        { .pos = 7, .line = 3, .col = 1 }
    };
    uint32_t lines[] = { 2, 7 };
    const MsfLexerResult lexed = {
        .toks = tokens, .ntoks = 2, .line_starts = lines, .nline_starts = 2
    };
    MsfParserDiag diag = { .token = 1 };
    MsfParserLocation after = msf_parser_diag_location(&syntax, &lexed, &diag);
    diag.token = 2;
    MsfParserLocation past = msf_parser_diag_location(&syntax, &lexed, &diag);
    diag.token = UINT32_MAX;
    MsfParserLocation invalid = msf_parser_diag_location(&syntax, &lexed, &diag);
    return after.pos == 4 && after.length == 0 && after.line == 2 && after.column == 3 &&
           past.pos == 7 && past.length == 0 && past.line == 3 && past.column == 1 &&
           invalid.pos == 0 && invalid.length == 0 && invalid.line == 1 && invalid.column == 1;
}

static bool escapes_source(void) {
    const MsfParserTables syntax = {
        .diags = (const MsfParserDiagDef[]) { { .message = "{token}/{next}" } }
    };
    const MsfLexerTables lexer = { 0 };
    const uint8_t source[] = { 0, 0x80, '\n', 0xc3, 0xa9, 0xff };
    MsfLexerToken tokens[] = { { .len = 5 }, { .pos = 5, .len = 1 } };
    const MsfLexerResult lexed = { .toks = tokens, .ntoks = 2 };
    const MsfParserDiag diag = { 0 };
    const MsfParserResult parsed = { .ntokens = 2, .expected = { -1 } };
    char message[128];
    char short_message[12];
    const char expected[] = "\\x00\\x80\n\xc3\xa9/\\xff";
    size_t needed = msf_parser_diag_message(&syntax, source, &lexed, &diag, short_message,
                                            sizeof short_message);
    msf_parser_diag_message(&syntax, source, &lexed, &diag, message, sizeof message);
    bool substitution = strcmp(message, expected) == 0 && needed == strlen(expected) &&
                        memcmp(short_message, expected, sizeof short_message - 1) == 0 &&
                        short_message[sizeof short_message - 1] == 0;

    msf_parser_failure_message(&syntax, &lexer, source, &lexed, &parsed, 0, message, sizeof message);
    return substitution && strcmp(message, "cannot parse at '\\x00\\x80 \xc3\xa9'") == 0;
}

int main(void) {
    bool coordinates = covers_eof_and_multiline();
    bool source = escapes_source();
    printf("%s parser diagnostic coordinates agree at multiline and EOF boundaries\n",
           coordinates ? "ok  " : "FAIL");
    printf("%s parser messages escape invalid UTF-8 and embedded NUL\n", source ? "ok  " : "FAIL");
    return coordinates && source ? 0 : 1;
}
