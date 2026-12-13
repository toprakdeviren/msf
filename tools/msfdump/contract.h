/* contract.h — msfdump -pr (contract.c): a result's records as the API gives them. */
#ifndef MSFDUMP_CONTRACT_H
#define MSFDUMP_CONTRACT_H

#include <stdio.h>

#include "msf/sema.h"

void print_contract(const MsfSemaTables *rules, const MsfSemaResult *result,
                    const MsfLexerToken *tokens, const MsfParserResult *tree,
                    const char *path, FILE *out);

#endif
