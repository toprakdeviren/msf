/* A scalar diagnostic must preserve NUL as visible text and report the full message length. */
#include <stdio.h>
#include <string.h>

#include "msf/lexer.h"
#include "msf/swift.h"

int main(void) {
    const MsfLexerDiag diagnostic = {
        .diag = SWIFTD_num_digit_hex,
        .arg = 0,
        .arg_kind = ARG_SCALAR
    };
    const char expected[] = "'\\0' is not a valid hexadecimal digit (0-9, A-F) in integer literal";
    char message[sizeof expected];
    char short_message[3];
    size_t length = msf_lexer_diag_message(&msf_lexer_tables_swift, &diagnostic,
                                          message, sizeof message);
    size_t truncated = msf_lexer_diag_message(&msf_lexer_tables_swift, &diagnostic,
                                             short_message, sizeof short_message);
    size_t measured = msf_lexer_diag_message(&msf_lexer_tables_swift, &diagnostic, NULL, 0);
    if (length != sizeof expected - 1 || truncated != length || measured != length ||
        strcmp(message, expected) != 0 || strcmp(short_message, "'\\") != 0) {
        puts("FAIL lexer diagnostic NUL and truncation");
        return 1;
    }
    puts("ok   lexer diagnostic NUL and truncation");
    return 0;
}
