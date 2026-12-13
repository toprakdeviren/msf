/*
 * parser/specialize.c
 *
 * Partial evaluation of MsfParserTables into a companion C translation unit
 * (NAME_syntax_fast.gen.c) containing one static function per grammar rule.
 *
 * The generated code runs only on the fast, non-reporting pass (`!parse->report`,
 * default step budget). Diagnostic reruns, hand-built test tables, and `boot/`
 * tables continue to use the table interpreter in src/parser/match.c.
 *
 * Nothing here knows a source language: every token test, FIRST set, choice
 * dispatch, and rule epilogue is emitted directly from MsfParserTables and
 * MsfLexerTables.
 */

#include <inttypes.h>

#include "common/emit.h"
#include "internal.h"


typedef struct {
    const MsfParserTables *tables;
    const MsfLexerTables *lexer;
    FILE *out;
    uint32_t temp_id;
    bool *rule_first_guarded;
    bool *used_first;
    bool need_aux_key;
} Emit;


static void indent(FILE *out, int depth) {
    for (int index = 0; index < depth; index++) {
        fputs("  ", out);
    }
}


/* ============================================================
 * TOKEN TESTS
 * ============================================================ */

/* Emits a byte-slice equality check against `bytes[0 .. len)`. */
static void emit_bytes_eq(FILE *out, const char *ptr_expr, const uint8_t *bytes, uint32_t len) {
    if (len <= 4) {
        fputc('(', out);
        for (uint32_t index = 0; index < len; index++) {
            if (index > 0) {
                fputs(" && ", out);
            }
            fprintf(out, "(%s)[%" PRIu32 "] == 0x%02xu", ptr_expr, index, bytes[index]);
        }
        fputc(')', out);
        return;
    }

    fprintf(out, "memcmp(%s, \"", ptr_expr);
    for (uint32_t index = 0; index < len; index++) {
        uint8_t byte = bytes[index];

        if (byte >= 0x20u && byte < 0x7fu && byte != '"' && byte != '\\') {
            fputc((char)byte, out);
        } else {
            fprintf(out, "\\x%02x", byte);
        }
    }
    fprintf(out, "\", %" PRIu32 "u) == 0", len);
}


/* Emits an inline boolean expression equivalent to `passes_from(parse, tok, offset, test, whole)`.
   When `offset_expr == NULL`, `whole` is true and offset is 0. */
static void emit_test_expr(const Emit *emit, int32_t test_index, const char *tok_var,
                           const char *offset_expr, bool whole) {
    const MsfParserTest *test = &emit->tables->tests[test_index];
    FILE *out = emit->out;
    bool wrote = false;

    fputc('(', out);
    if (test->kind >= 0) {
        fprintf(out, "%s->kind == %d", tok_var, (int)test->kind);
        wrote = true;
    }
    if (test->form >= 0) {
        if (wrote) {
            fputs(" && ", out);
        }
        fprintf(out, "%s->form == %d", tok_var, (int)test->form);
        wrote = true;
    }
    if (test->flags != 0) {
        if (wrote) {
            fputs(" && ", out);
        }
        fprintf(out, "(%s->flags & 0x%" PRIx32 "u) == 0x%" PRIx32 "u",
                tok_var, test->flags, test->flags);
        wrote = true;
    }
    if (test->aux_table != -1) {
        if (wrote) {
            fputs(" && ", out);
        }
        fprintf(out, "%s->aux_table == %d", tok_var, (int)test->aux_table);
        if (test->aux >= 0) {
            fprintf(out, " && %s->aux == %" PRId32, tok_var, test->aux);
        }
        wrote = true;
    }
    if (test->ntext != 0) {
        const uint8_t *bytes = (const uint8_t *)(emit->tables->text + test->text);

        if (wrote) {
            fputs(" && ", out);
        }
        if (offset_expr == NULL) {
            fprintf(out, "%s->len == %" PRIu32 "u && ", tok_var, test->ntext);
            char ptr[96];
            snprintf(ptr, sizeof ptr, "parse->source + %s->pos", tok_var);
            emit_bytes_eq(out, ptr, bytes, test->ntext);
        } else {
            fprintf(out, "%s->len - (%s) %s %" PRIu32 "u && ",
                    tok_var, offset_expr, whole ? "==" : ">=", test->ntext);
            char ptr[128];
            snprintf(ptr, sizeof ptr, "parse->source + %s->pos + (%s)", tok_var, offset_expr);
            emit_bytes_eq(out, ptr, bytes, test->ntext);
        }
        wrote = true;
    }
    if (!wrote) {
        fputs("true", out);
    }
    fputc(')', out);
}


/* ============================================================
 * FIRST SETS AND DISJOINT CHOICE ANALYSIS
 * ============================================================ */

static bool first_bit(const MsfParserTables *tables, const MsfParserFirst *first, uint32_t key) {
    uint32_t word = key >> 5;
    if (word >= tables->first_words) {
        return false;
    }
    return ((tables->first_bits[first->bits + word] >> (key & 31u)) & 1u) != 0;
}


/* Classification of an expression's FIRST filter for switch dispatch. */
typedef enum {
    DISP_NONE = 0,
    DISP_KIND, /* matches only when tok->kind is in keys */
    DISP_AUX,  /* matches only when fast_aux_key(tok) is in keys */
} DispatchMode;

/* Computes whether `expr_id` can only start at a whole token whose `kind` or `aux_key` is in
   `bits[0 .. first_words)` (cleared by caller). Returns DISP_NONE otherwise. */
static DispatchMode expr_dispatch_keys(const MsfParserTables *tables, const MsfLexerTables *lexer,
                                       int32_t expr_id, uint32_t *bits) {
    const MsfParserExpr *expr = &tables->exprs[expr_id];
    uint32_t words = tables->first_words;

    if (words == 0) {
        return DISP_NONE;
    }

    if (expr->first >= 0) {
        const MsfParserFirst *first = &tables->firsts[expr->first];
        if (first->ntests != 0) {
            return DISP_NONE;
        }
        bool has_kind = false;
        bool has_aux = false;
        uint32_t max_key = words * 32u;

        for (uint32_t key = 0; key < max_key; key++) {
            if (!first_bit(tables, first, key)) {
                continue;
            }
            if (key < tables->keyword_key) {
                has_kind = true;
            } else {
                has_aux = true;
            }
            bits[key >> 5] |= 1u << (key & 31u);
        }
        if (has_kind && !has_aux) {
            return DISP_KIND;
        }
        if (has_aux && !has_kind) {
            return DISP_AUX;
        }
        return DISP_NONE;
    }

    if (expr->kind == X_TOKEN) {
        const MsfParserTest *test = &tables->tests[expr->arg];
        if (test->aux_table == MSF_LEXER_TABLE_KEYWORDS && test->aux >= 0) {
            uint32_t key = tables->keyword_key + (uint32_t)test->aux;
            if ((key >> 5) < words) {
                bits[key >> 5] |= 1u << (key & 31u);
                return DISP_AUX;
            }
        } else if (test->aux_table >= 0 && (uint32_t)test->aux_table < lexer->ntables &&
                   test->aux >= 0) {
            uint32_t key = tables->entry_key + lexer->tables[test->aux_table].entries +
                           (uint32_t)test->aux;
            if ((key >> 5) < words) {
                bits[key >> 5] |= 1u << (key & 31u);
                return DISP_AUX;
            }
        } else if (test->kind >= 0) {
            uint32_t key = (uint32_t)test->kind;
            if ((key >> 5) < words) {
                bits[key >> 5] |= 1u << (key & 31u);
                return DISP_KIND;
            }
        }
    }

    return DISP_NONE;
}


/* Finds the longest contiguous disjoint run starting at `lo` in `kids[0 .. nkids)` sharing one
   dispatch mode (DISP_KIND or DISP_AUX). Returns the run length (0 or 1 means no switch). */
static uint32_t find_disjoint_run(const MsfParserTables *tables, const MsfLexerTables *lexer,
                                  const uint32_t *kids, uint32_t nkids, uint32_t lo,
                                  DispatchMode *out_mode) {
    uint32_t words = tables->first_words;
    if (words == 0 || lo + 1 >= nkids) {
        return 0;
    }

    uint32_t *seen = xcalloc(words, sizeof *seen);
    uint32_t *cur = xcalloc(words, sizeof *cur);

    DispatchMode mode = expr_dispatch_keys(tables, lexer, (int32_t)kids[lo], seen);
    if (mode == DISP_NONE) {
        free(seen);
        free(cur);
        return 0;
    }

    uint32_t run = 1;
    for (uint32_t index = lo + 1; index < nkids; index++) {
        memset(cur, 0, words * sizeof *cur);
        DispatchMode next = expr_dispatch_keys(tables, lexer, (int32_t)kids[index], cur);
        if (next != mode) {
            break;
        }
        bool overlap = false;
        for (uint32_t w = 0; w < words; w++) {
            if ((seen[w] & cur[w]) != 0) {
                overlap = true;
                break;
            }
        }
        if (overlap) {
            break;
        }
        for (uint32_t w = 0; w < words; w++) {
            seen[w] |= cur[w];
        }
        run++;
    }

    free(seen);
    free(cur);
    if (run < 2) {
        return 0;
    }
    *out_mode = mode;
    return run;
}


/* Emits a check that `val_expr` (unsigned) is in the set of values in `ids[0 .. count)`. */
static void emit_id_set_check(FILE *out, const char *val_expr, const uint32_t *ids, uint32_t count,
                              int depth) {
    if (count == 0) {
        return;
    }
    if (count <= 3) {
        indent(out, depth);
        fputs("if (", out);
        for (uint32_t index = 0; index < count; index++) {
            if (index > 0) {
                fputs(" || ", out);
            }
            fprintf(out, "%s == %" PRIu32 "u", val_expr, ids[index]);
        }
        fputs(") return true;\n", out);
        return;
    }

    uint32_t max_id = ids[count - 1];
    uint32_t nwords = (max_id >> 6) + 1;

    for (uint32_t word = 0; word < nwords; word++) {
        uint64_t mask = 0;
        for (uint32_t index = 0; index < count; index++) {
            if ((ids[index] >> 6) == word) {
                mask |= 1ULL << (ids[index] & 63u);
            }
        }
        if (mask == 0) {
            continue;
        }
        indent(out, depth);
        if (word == 0) {
            fprintf(out, "if (%s < 64u && ((0x%" PRIx64 "ULL >> %s) & 1ULL)) return true;\n",
                    val_expr, mask, val_expr);
        } else {
            uint32_t lo = word * 64u;
            uint32_t hi = lo + 64u;
            fprintf(out,
                    "if (%s >= %" PRIu32 "u && %s < %" PRIu32 "u && "
                    "((0x%" PRIx64 "ULL >> (%s - %" PRIu32 "u)) & 1ULL)) return true;\n",
                    val_expr, lo, val_expr, hi, mask, val_expr, lo);
        }
    }
}


static void emit_first_functions(const Emit *emit) {
    const MsfParserTables *tables = emit->tables;
    const MsfLexerTables *lexer = emit->lexer;
    FILE *out = emit->out;

    uint32_t max_keys = tables->first_words * 32u;
    uint32_t *scratch = xcalloc(max_keys ? max_keys : 1, sizeof *scratch);

    for (uint32_t id = 0; id < tables->nfirsts; id++) {
        if (!emit->used_first[id]) {
            continue;
        }
        const MsfParserFirst *first = &tables->firsts[id];

        fprintf(out, "static inline bool fast_first_%" PRIu32
                     "(const Parse *parse, const MsfLexerToken *tok) {\n", id);
        if (first->ntests == 0) {
            fputs("  (void)parse;\n", out);
        }

        uint32_t kind_count = 0;
        for (uint32_t key = 0; key < tables->keyword_key; key++) {
            if (first_bit(tables, first, key)) {
                scratch[kind_count++] = key;
            }
        }
        emit_id_set_check(out, "tok->kind", scratch, kind_count, 1);

        uint32_t kw_count = 0;
        for (uint32_t key = tables->keyword_key; key < tables->entry_key; key++) {
            if (first_bit(tables, first, key)) {
                scratch[kw_count++] = key - tables->keyword_key;
            }
        }
        if (kw_count > 0) {
            fputs("  if (tok->aux_table == MSF_LEXER_TABLE_KEYWORDS && tok->aux >= 0) {\n"
                  "    uint32_t a = (uint32_t)tok->aux;\n", out);
            emit_id_set_check(out, "a", scratch, kw_count, 2);
            fputs("  }\n", out);
        }

        for (uint32_t table = 0; table < lexer->ntables; table++) {
            uint32_t base = tables->entry_key + lexer->tables[table].entries;
            uint32_t count = lexer->tables[table].n;
            uint32_t entry_count = 0;

            for (uint32_t entry = 0; entry < count; entry++) {
                if (first_bit(tables, first, base + entry)) {
                    scratch[entry_count++] = entry;
                }
            }
            if (entry_count > 0) {
                fprintf(out, "  if (tok->aux_table == %" PRIu32 " && tok->aux >= 0) {\n"
                             "    uint32_t a = (uint32_t)tok->aux;\n", table);
                emit_id_set_check(out, "a", scratch, entry_count, 2);
                fputs("  }\n", out);
            }
        }

        for (uint32_t index = 0; index < first->ntests; index++) {
            int32_t test_index = tables->first_tests[first->tests + index];

            fputs("  if (", out);
            emit_test_expr(emit, test_index, "tok", NULL, true);
            fputs(") return true;\n", out);
        }

        fputs("  return false;\n}\n\n", out);
    }

    free(scratch);
}


/* ============================================================
 * PURE PREDICATE & INFALLIBILITY HELPERS
 * ============================================================ */

/* True when an expression can never fail normally (only via a fatal parse_stopped). */
static bool is_infallible(const MsfParserTables *tables, int32_t expr_id) {
    const MsfParserExpr *expr = &tables->exprs[expr_id];

    switch ((MsfParserKind)expr->kind) {
    case X_STAR:
    case X_OPT:
    case X_SETTLE:
        return true;

    case X_WITH:
    case X_WITHOUT:
    case X_FIELD:
        return expr->nkids == 1 && is_infallible(tables, (int32_t)tables->kids[expr->kids]);

    default:
        return false;
    }
}


/* True when an expression can be evaluated as a pure C boolean condition with no state
   mutation and no possible resource stop, when used inside `&x` / `!x` or as a leading guard. */
static bool is_pure_condition(const MsfParserTables *tables, int32_t expr_id, bool allow_consume) {
    const MsfParserExpr *expr = &tables->exprs[expr_id];

    switch ((MsfParserKind)expr->kind) {
    case X_NEWLINE:
    case X_WHEN:
    case X_UNLESS:
    case X_CLEAN:
    case X_PREV:
        return true;

    case X_TOKEN:
    case X_SPLIT:
        return allow_consume;

    case X_SAMELINE:
    case X_GLUED:
        return expr->nkids == 1 &&
               is_pure_condition(tables, (int32_t)tables->kids[expr->kids], allow_consume);

    case X_AND:
    case X_NOT:
        return expr->nkids == 1 &&
               is_pure_condition(tables, (int32_t)tables->kids[expr->kids], true);

    default:
        return false;
    }
}


/* Emits a pure C boolean expression for an expression satisfying `is_pure_condition`. */
static void emit_pure_condition(const Emit *emit, int32_t expr_id) {
    const MsfParserTables *tables = emit->tables;
    const MsfParserExpr *expr = &tables->exprs[expr_id];
    FILE *out = emit->out;

    switch ((MsfParserKind)expr->kind) {
    case X_NEWLINE:
        fputs("line_break_before(parse)", out);
        break;

    case X_WHEN:
        fprintf(out, "(((parse->flags >> %" PRId32 ") & 1u) != 0)", expr->arg);
        break;

    case X_UNLESS:
        fprintf(out, "(((parse->flags >> %" PRId32 ") & 1u) == 0)", expr->arg);
        break;

    case X_CLEAN:
        fputs("parse->unsettled == 0", out);
        break;

    case X_PREV:
        fputs("(parse->position.offset == 0 && parse->position.token > 0 && ", out);
        emit_test_expr(emit, expr->arg, "(&parse->tokens[parse->position.token - 1])", NULL, true);
        fputc(')', out);
        break;

    case X_TOKEN:
        fputs("(at_token_start(parse) && ", out);
        emit_test_expr(emit, expr->arg, "current(parse)", NULL, true);
        fputc(')', out);
        break;

    case X_SPLIT:
        fputs("(parse->position.token < parse->token_count && ", out);
        emit_test_expr(emit, expr->arg, "current(parse)", "parse->position.offset", false);
        fputc(')', out);
        break;

    case X_SAMELINE:
        fputs("(!line_break_before(parse) && ", out);
        emit_pure_condition(emit, (int32_t)tables->kids[expr->kids]);
        fputc(')', out);
        break;

    case X_GLUED:
        fputs("(fast_glued(parse) && ", out);
        emit_pure_condition(emit, (int32_t)tables->kids[expr->kids]);
        fputc(')', out);
        break;

    case X_AND:
        emit_pure_condition(emit, (int32_t)tables->kids[expr->kids]);
        break;

    case X_NOT:
        fputs("(!", out);
        emit_pure_condition(emit, (int32_t)tables->kids[expr->kids]);
        fputc(')', out);
        break;

    default:
        fputs("false", out);
        break;
    }
}


/* ============================================================
 * EXPRESSIONS
 * ============================================================ */

static void emit_expr(Emit *emit, int32_t expr_id, const char *out_var, int32_t known_first,
                      int depth);


static bool expr_skips_first(const MsfParserTables *tables, const MsfParserExpr *expr,
                             int32_t known_first) {
    if (expr->first < 0 || expr->first == known_first) {
        return true;
    }
    if (expr->kind == X_SEQ && expr->nkids > 0 &&
        tables->exprs[tables->kids[expr->kids]].kind == X_TOKEN) {
        return true;
    }
    if (expr->kind == X_CHOICE && expr->arg >= 0 && (uint32_t)expr->arg < tables->nchoices) {
        return true;
    }
    return false;
}


/* Resolves the effective leaf policy of an X_TOKEN expression at emit time. */
static uint8_t resolve_token_leaf(const MsfParserTables *tables, const MsfParserExpr *expr) {
    if (expr->leaf_policy != MSF_PARSER_LEAF_FROM_TEST) {
        return expr->leaf_policy;
    }
    const MsfParserTest *test = &tables->tests[expr->arg];
    bool word = test->ntext != 0 || test->aux_table != -1 || test->kind < 0;

    return !test->leaf ? MSF_PARSER_LEAF_NONE
                       : word ? MSF_PARSER_LEAF_WORD : MSF_PARSER_LEAF_KIND;
}


/* Emits consumption of an X_TOKEN whose `at_token_start && test` has already passed. */
static void emit_token_consume(Emit *emit, const MsfParserExpr *expr, const char *out_var,
                               int depth) {
    FILE *out = emit->out;
    uint8_t lp = resolve_token_leaf(emit->tables, expr);

    if (lp == MSF_PARSER_LEAF_NONE) {
        indent(out, depth);
        fprintf(out, "parse->position.token++; %s = true;\n", out_var);
        return;
    }

    uint32_t id = emit->temp_id++;
    indent(out, depth);
    fprintf(out, "uint32_t tok_%" PRIu32 " = parse->position.token++; "
                 "size_t nn_%" PRIu32 " = parse->out->nnodes;\n", id, id);
    indent(out, depth);
    fprintf(out, "make_leaf(parse, tok_%" PRIu32 ", 0, %s);\n",
            id, lp == MSF_PARSER_LEAF_WORD ? "true" : "false");
    indent(out, depth);
    fprintf(out, "if (parse_stopped(parse)) { remember_stop(parse); parse->position.token = tok_%"
                 PRIu32 "; parse->out->nnodes = nn_%" PRIu32 "; %s = false; } else { %s = true; }\n",
            id, id, out_var, out_var);
}


static void emit_token(Emit *emit, const MsfParserExpr *expr, const char *out_var, int depth) {
    FILE *out = emit->out;

    indent(out, depth);
    fputs("if (at_token_start(parse) && ", out);
    emit_test_expr(emit, expr->arg, "current(parse)", NULL, true);
    fputs(") {\n", out);
    emit_token_consume(emit, expr, out_var, depth + 1);
    indent(out, depth);
    fprintf(out, "} else { %s = false; }\n", out_var);
}


static void emit_split(Emit *emit, const MsfParserExpr *expr, const char *out_var, int depth) {
    const MsfParserTest *test = &emit->tables->tests[expr->arg];
    FILE *out = emit->out;
    uint32_t id = emit->temp_id++;

    indent(out, depth);
    fputs("if (parse->position.token < parse->token_count && ", out);
    emit_test_expr(emit, expr->arg, "current(parse)", "parse->position.offset", false);
    fputs(") {\n", out);
    indent(out, depth + 1);
    fprintf(out, "uint32_t off_%" PRIu32 " = parse->position.offset + %" PRIu32 "u;\n",
            id, test->ntext);
    indent(out, depth + 1);
    fprintf(out, "if (off_%" PRIu32 " == current(parse)->len) { parse->position.token++; "
                 "parse->position.offset = 0; } else { parse->position.offset = off_%" PRIu32 "; }\n",
            id, id);
    indent(out, depth + 1);
    fprintf(out, "%s = true;\n", out_var);
    indent(out, depth);
    fprintf(out, "} else { %s = false; }\n", out_var);
}


static void emit_head(Emit *emit, const MsfParserExpr *expr, const char *out_var, int depth) {
    const MsfParserTest *test = &emit->tables->tests[expr->arg];
    const uint8_t *bytes = (const uint8_t *)(emit->tables->text + test->text);
    bool make_head_leaf = expr->leaf_policy == MSF_PARSER_LEAF_FROM_TEST
                          ? test->leaf != 0
                          : expr->leaf_policy != MSF_PARSER_LEAF_NONE;
    FILE *out = emit->out;
    uint32_t id = emit->temp_id++;

    indent(out, depth);
    fprintf(out, "if (at_token_start(parse) && current(parse)->len > %" PRIu32 "u && ", test->ntext);
    char ptr[128];
    snprintf(ptr, sizeof ptr,
             "parse->source + current(parse)->pos + (current(parse)->len - %" PRIu32 "u)",
             test->ntext);
    emit_bytes_eq(out, ptr, bytes, test->ntext);
    fputs(") {\n", out);
    indent(out, depth + 1);
    fprintf(out, "uint32_t head_%" PRIu32 " = current(parse)->len - %" PRIu32 "u;\n",
            id, test->ntext);
    if (make_head_leaf) {
        indent(out, depth + 1);
        fprintf(out, "size_t nn_%" PRIu32 " = parse->out->nnodes;\n", id);
        indent(out, depth + 1);
        fprintf(out, "make_leaf(parse, parse->position.token, head_%" PRIu32 ", false);\n", id);
        indent(out, depth + 1);
        fprintf(out, "if (parse_stopped(parse)) { remember_stop(parse); parse->out->nnodes = nn_%"
                     PRIu32 "; %s = false; } else { parse->position.offset = head_%" PRIu32
                     "; %s = true; }\n", id, out_var, id, out_var);
    } else {
        indent(out, depth + 1);
        fprintf(out, "parse->position.offset = head_%" PRIu32 "; %s = true;\n", id, out_var);
    }
    indent(out, depth);
    fprintf(out, "} else { %s = false; }\n", out_var);
}


static void emit_matched(Emit *emit, const MsfParserExpr *expr, const char *out_var, int depth) {
    FILE *out = emit->out;
    uint32_t id = emit->temp_id++;

    indent(out, depth);
    fputs("if (at_token_start(parse) && ", out);
    emit_test_expr(emit, expr->arg, "current(parse)", NULL, true);
    fputs(") {\n", out);
    indent(out, depth + 1);
    fprintf(out, "if (parse->partners == NULL && !find_partners(parse)) { remember_stop(parse); %s = false; } else {\n",
            out_var);
    indent(out, depth + 2);
    fprintf(out, "int32_t p_%" PRIu32 " = parse->partners[parse->position.token];\n", id);
    indent(out, depth + 2);
    fprintf(out, "if (p_%" PRIu32 " >= 0) { parse->position.token = (uint32_t)p_%" PRIu32
                 " + 1u; %s = true; } else { %s = false; }\n", id, id, out_var, out_var);
    indent(out, depth + 1);
    fputs("}\n", out);
    indent(out, depth);
    fprintf(out, "} else { %s = false; }\n", out_var);
}


static void emit_seq(Emit *emit, const MsfParserExpr *expr, const char *out_var,
                     int32_t known_first, int depth) {
    const MsfParserTables *tables = emit->tables;
    const uint32_t *kids = tables->kids + expr->kids;
    FILE *out = emit->out;

    if (expr->nkids == 0) {
        indent(out, depth);
        fprintf(out, "%s = true;\n", out_var);
        return;
    }
    if (expr->nkids == 1) {
        emit_expr(emit, (int32_t)kids[0], out_var, known_first, depth);
        return;
    }

    uint32_t start = 0;
    while (start < expr->nkids && is_pure_condition(tables, (int32_t)kids[start], false)) {
        start++;
    }

    bool lead_token = start < expr->nkids && tables->exprs[kids[start]].kind == X_TOKEN;
    bool has_guard = start > 0 || lead_token;
    int body_depth = depth;

    if (has_guard) {
        indent(out, depth);
        fputs("if (", out);
        bool wrote = false;
        for (uint32_t index = 0; index < start; index++) {
            if (wrote) {
                fputs(" && ", out);
            }
            emit_pure_condition(emit, (int32_t)kids[index]);
            wrote = true;
        }
        if (lead_token) {
            if (wrote) {
                fputs(" && ", out);
            }
            emit_pure_condition(emit, (int32_t)kids[start]);
        }
        fputs(") {\n", out);
        body_depth = depth + 1;
    }

    if (start == expr->nkids) {
        indent(out, body_depth);
        fprintf(out, "%s = true;\n", out_var);
    } else if (start + 1 == expr->nkids) {
        if (lead_token) {
            emit_token_consume(emit, &tables->exprs[kids[start]], out_var, body_depth);
        } else {
            emit_expr(emit, (int32_t)kids[start], out_var, start == 0 ? known_first : -1, body_depth);
        }
    } else {
        /* If no kid after `start` can fail normally, no Checkpoint is needed: a failure in
           `kids[start]` unwinds itself, and any later failure is a fatal parse_stopped. */
        bool tail_can_fail = false;
        for (uint32_t index = start + 1; index < expr->nkids; index++) {
            if (!is_infallible(tables, (int32_t)kids[index])) {
                tail_can_fail = true;
                break;
            }
        }

        uint32_t id = emit->temp_id++;
        char ok_name[32];
        snprintf(ok_name, sizeof ok_name, "seq_%" PRIu32, id);

        if (tail_can_fail) {
            indent(out, body_depth);
            fprintf(out, "Checkpoint cp_%" PRIu32 " = save(parse);\n", id);
        }
        indent(out, body_depth);
        fprintf(out, "bool %s = true;\n", ok_name);
        indent(out, body_depth);
        fputs("do {\n", out);

        for (uint32_t index = start; index < expr->nkids; index++) {
            if (index == start && lead_token) {
                emit_token_consume(emit, &tables->exprs[kids[index]], ok_name, body_depth + 1);
            } else {
                emit_expr(emit, (int32_t)kids[index], ok_name,
                          index == 0 ? known_first : -1, body_depth + 1);
            }
            if (index + 1 < expr->nkids) {
                indent(out, body_depth + 1);
                fprintf(out, "if (!%s) break;\n", ok_name);
            }
        }

        indent(out, body_depth);
        fputs("} while (0);\n", out);
        if (tail_can_fail) {
            indent(out, body_depth);
            fprintf(out, "if (!%s) fast_restore(parse, cp_%" PRIu32 ");\n", ok_name, id);
        }
        indent(out, body_depth);
        fprintf(out, "%s = %s;\n", out_var, ok_name);
    }

    if (has_guard) {
        indent(out, depth);
        fprintf(out, "} else { %s = false; }\n", out_var);
    }
}


static void emit_choice_body(Emit *emit, int32_t expr_id, const MsfParserExpr *expr,
                             const char *out_var, int depth) {
    const MsfParserTables *tables = emit->tables;
    const uint32_t *kids = tables->kids + expr->kids;
    FILE *out = emit->out;

    if (expr->nkids == 0) {
        indent(out, depth);
        fprintf(out, "%s = false;\n", out_var);
        return;
    }

    if (expr->arg >= 0 && (uint32_t)expr->arg < tables->nchoices) {
        const MsfParserChoice *choice = &tables->choices[expr->arg];
        const MsfParserChoiceEntry *entries = tables->choice_entries + choice->entries;
        uint32_t id = emit->temp_id++;

        indent(out, depth);
        fputs("if (at_token_start(parse)) {\n", out);
        indent(out, depth + 1);
        fprintf(out, "const MsfLexerToken *t_%" PRIu32 " = current(parse);\n", id);
        indent(out, depth + 1);
        if (choice->by_kind) {
            fprintf(out, "switch (t_%" PRIu32 "->kind) {\n", id);
        } else {
            emit->need_aux_key = true;
            fprintf(out, "switch (fast_aux_key(t_%" PRIu32 ")) {\n", id);
        }

        for (uint32_t alt = 0; alt < expr->nkids; alt++) {
            bool any_key = false;
            for (uint32_t entry = 0; entry < choice->nentries; entry++) {
                if (entries[entry].alternative == alt) {
                    indent(out, depth + 1);
                    fprintf(out, "case %" PRIu32 "u:\n", entries[entry].key);
                    any_key = true;
                }
            }
            if (!any_key) {
                continue;
            }
            int32_t kid = (int32_t)kids[alt];
            indent(out, depth + 2);
            fputs("{\n", out);
            emit_expr(emit, kid, out_var, tables->exprs[kid].first, depth + 3);
            indent(out, depth + 2);
            fputs("}\n", out);
            indent(out, depth + 2);
            fputs("break;\n", out);
        }

        indent(out, depth + 1);
        fprintf(out, "default: %s = false; break;\n", out_var);
        indent(out, depth + 1);
        fputs("}\n", out);
        indent(out, depth);
        fprintf(out, "} else if (parse->position.offset != 0) { %s = match(parse, %" PRId32
                     "); } else { %s = false; }\n", out_var, expr_id, out_var);
        return;
    }

    uint32_t words = tables->first_words;
    uint32_t *bits = words ? xcalloc(words, sizeof *bits) : NULL;

    indent(out, depth);
    fprintf(out, "%s = false;\n", out_var);
    indent(out, depth);
    fputs("do {\n", out);

    uint32_t index = 0;
    while (index < expr->nkids) {
        DispatchMode mode = DISP_NONE;
        uint32_t run = find_disjoint_run(tables, emit->lexer, kids, expr->nkids, index, &mode);

        if (run >= 2) {
            uint32_t id = emit->temp_id++;
            if (mode == DISP_AUX) {
                emit->need_aux_key = true;
            }
            indent(out, depth + 1);
            fputs("if (at_token_start(parse)) {\n", out);
            indent(out, depth + 2);
            fprintf(out, "const MsfLexerToken *t_%" PRIu32 " = current(parse);\n", id);
            indent(out, depth + 2);
            if (mode == DISP_KIND) {
                fprintf(out, "switch (t_%" PRIu32 "->kind) {\n", id);
            } else {
                fprintf(out, "switch (fast_aux_key(t_%" PRIu32 ")) {\n", id);
            }

            for (uint32_t alt = index; alt < index + run; alt++) {
                memset(bits, 0, words * sizeof *bits);
                expr_dispatch_keys(tables, emit->lexer, (int32_t)kids[alt], bits);
                uint32_t max_key = words * 32u;
                for (uint32_t key = 0; key < max_key; key++) {
                    if (((bits[key >> 5] >> (key & 31u)) & 1u) != 0) {
                        indent(out, depth + 2);
                        fprintf(out, "case %" PRIu32 "u:\n", key);
                    }
                }
                int32_t kid = (int32_t)kids[alt];
                indent(out, depth + 3);
                fputs("{\n", out);
                emit_expr(emit, kid, out_var, tables->exprs[kid].first, depth + 4);
                indent(out, depth + 3);
                fputs("}\n", out);
                indent(out, depth + 3);
                fputs("break;\n", out);
            }

            indent(out, depth + 2);
            fputs("default: break;\n", out);
            indent(out, depth + 2);
            fputs("}\n", out);
            indent(out, depth + 1);
            fputs("} else if (parse->position.offset != 0) {\n", out);
            for (uint32_t alt = index; alt < index + run; alt++) {
                indent(out, depth + 2);
                fprintf(out, "%s = match(parse, %" PRIu32 ");\n", out_var, kids[alt]);
                if (alt + 1 < index + run) {
                    indent(out, depth + 2);
                    fprintf(out, "if (%s || parse_stopped(parse)) break;\n", out_var);
                }
            }
            indent(out, depth + 1);
            fputs("}\n", out);
            if (index + run < expr->nkids) {
                indent(out, depth + 1);
                fprintf(out, "if (%s || parse_stopped(parse)) break;\n", out_var);
            }
            index += run;
            continue;
        }

        int32_t kid = (int32_t)kids[index];
        const MsfParserExpr *kid_expr = &tables->exprs[kid];
        bool has_next = index + 1 < expr->nkids;

        if (!expr_skips_first(tables, kid_expr, -1)) {
            emit->used_first[kid_expr->first] = true;
            indent(out, depth + 1);
            fprintf(out, "if (parse->position.offset != 0 || (parse->position.token < parse->token_count && "
                         "fast_first_%" PRId32 "(parse, current(parse)))) {\n", kid_expr->first);
            emit_expr(emit, kid, out_var, kid_expr->first, depth + 2);
            if (has_next) {
                indent(out, depth + 2);
                fprintf(out, "if (%s || parse_stopped(parse)) break;\n", out_var);
            }
            indent(out, depth + 1);
            fputs("}\n", out);
        } else if (kid_expr->kind == X_TOKEN) {
            indent(out, depth + 1);
            fputs("if (at_token_start(parse) && ", out);
            emit_test_expr(emit, kid_expr->arg, "current(parse)", NULL, true);
            fputs(") {\n", out);
            emit_token_consume(emit, kid_expr, out_var, depth + 2);
            if (has_next) {
                indent(out, depth + 2);
                fputs("break;\n", out);
            }
            indent(out, depth + 1);
            fputs("}\n", out);
        } else {
            emit_expr(emit, kid, out_var, -1, depth + 1);
            if (has_next) {
                indent(out, depth + 1);
                fprintf(out, "if (%s || parse_stopped(parse)) break;\n", out_var);
            }
        }
        index++;
    }

    indent(out, depth);
    fputs("} while (0);\n", out);
    free(bits);
}


static void emit_repeat(Emit *emit, const MsfParserExpr *expr, const char *out_var, int depth) {
    int32_t kid = (int32_t)emit->tables->kids[expr->kids];
    bool at_least_once = expr->kind == X_PLUS;
    FILE *out = emit->out;
    uint32_t id = emit->temp_id++;
    char step_var[32];
    snprintf(step_var, sizeof step_var, "rep_%" PRIu32, id);

    indent(out, depth);
    fputs("{\n", out);
    if (at_least_once) {
        indent(out, depth + 1);
        fprintf(out, "bool any_%" PRIu32 " = false;\n", id);
    }
    indent(out, depth + 1);
    fputs("for (;;) {\n", out);
    indent(out, depth + 2);
    if (at_least_once) {
        fprintf(out, "if (any_%" PRIu32 " && --parse->steps_left < 0) { remember_stop(parse); break; }\n", id);
    } else {
        fputs("if (--parse->steps_left < 0) { remember_stop(parse); break; }\n", out);
    }

    if (!expr->advances) {
        indent(out, depth + 2);
        fprintf(out, "Checkpoint cp_%" PRIu32 " = save(parse);\n", id);
    }
    indent(out, depth + 2);
    fprintf(out, "bool %s;\n", step_var);
    emit_expr(emit, kid, step_var, -1, depth + 2);
    indent(out, depth + 2);
    fprintf(out, "if (!%s) break;\n", step_var);

    if (!expr->advances) {
        indent(out, depth + 2);
        fprintf(out, "if (parse->position.token == cp_%" PRIu32 ".position.token && "
                     "parse->position.offset == cp_%" PRIu32 ".position.offset) {\n", id, id);
        if (at_least_once) {
            indent(out, depth + 3);
            fprintf(out, "if (any_%" PRIu32 ") restore(parse, cp_%" PRIu32 "); any_%" PRIu32 " = true; break;\n",
                    id, id, id);
        } else {
            indent(out, depth + 3);
            fprintf(out, "restore(parse, cp_%" PRIu32 "); break;\n", id);
        }
        indent(out, depth + 2);
        fputs("}\n", out);
    }
    if (at_least_once) {
        indent(out, depth + 2);
        fprintf(out, "any_%" PRIu32 " = true;\n", id);
    }
    indent(out, depth + 1);
    fputs("}\n", out);
    indent(out, depth + 1);
    if (at_least_once) {
        fprintf(out, "%s = any_%" PRIu32 " && !parse_stopped(parse);\n", out_var, id);
    } else {
        fprintf(out, "%s = !parse_stopped(parse);\n", out_var);
    }
    indent(out, depth);
    fputs("}\n", out);
}


static void emit_expr_body(Emit *emit, int32_t expr_id, const char *out_var, int32_t known_first,
                           int depth) {
    const MsfParserTables *tables = emit->tables;
    const MsfParserExpr *expr = &tables->exprs[expr_id];
    const uint32_t *kids = expr->nkids == 0 ? NULL : tables->kids + expr->kids;
    FILE *out = emit->out;

    switch ((MsfParserKind)expr->kind) {
    case X_SEQ:
        emit_seq(emit, expr, out_var, known_first, depth);
        break;

    case X_CHOICE:
        emit_choice_body(emit, expr_id, expr, out_var, depth);
        break;

    case X_STAR:
    case X_PLUS:
        emit_repeat(emit, expr, out_var, depth);
        break;

    case X_OPT: {
        uint32_t id = emit->temp_id++;
        char opt_var[32];
        snprintf(opt_var, sizeof opt_var, "opt_%" PRIu32, id);

        indent(out, depth);
        fputs("{\n", out);
        indent(out, depth + 1);
        fprintf(out, "bool %s;\n", opt_var);
        emit_expr(emit, (int32_t)kids[0], opt_var, -1, depth + 1);
        indent(out, depth + 1);
        fprintf(out, "(void)%s; %s = !parse_stopped(parse);\n", opt_var, out_var);
        indent(out, depth);
        fputs("}\n", out);
        break;
    }

    case X_TOKEN:
        emit_token(emit, expr, out_var, depth);
        break;

    case X_SPLIT:
        emit_split(emit, expr, out_var, depth);
        break;

    case X_HEAD:
        emit_head(emit, expr, out_var, depth);
        break;

    case X_MATCHED:
        emit_matched(emit, expr, out_var, depth);
        break;

    case X_PREV:
    case X_NEWLINE:
    case X_WHEN:
    case X_UNLESS:
    case X_CLEAN:
        indent(out, depth);
        fprintf(out, "%s = ", out_var);
        emit_pure_condition(emit, expr_id);
        fputs(";\n", out);
        break;

    case X_RULE:
        indent(out, depth);
        fprintf(out, "%s = rule_%" PRId32 "(parse);\n", out_var, expr->arg);
        break;

    case X_AND:
    case X_NOT: {
        bool wanted = expr->kind == X_AND;
        if (is_pure_condition(tables, (int32_t)kids[0], true)) {
            indent(out, depth);
            fprintf(out, "%s = %s", out_var, wanted ? "" : "!");
            emit_pure_condition(emit, (int32_t)kids[0]);
            fputs(";\n", out);
            break;
        }
        uint32_t id = emit->temp_id++;
        char la_var[32];
        snprintf(la_var, sizeof la_var, "la_%" PRIu32, id);

        indent(out, depth);
        fputs("{\n", out);
        indent(out, depth + 1);
        fprintf(out, "Checkpoint cp_%" PRIu32 " = save(parse); bool %s;\n", id, la_var);
        emit_expr(emit, (int32_t)kids[0], la_var, -1, depth + 1);
        indent(out, depth + 1);
        fprintf(out, "fast_restore(parse, cp_%" PRIu32 "); %s = !parse_stopped(parse) && %s%s;\n",
                id, out_var, wanted ? "" : "!", la_var);
        indent(out, depth);
        fputs("}\n", out);
        break;
    }

    case X_SAMELINE:
        indent(out, depth);
        fputs("if (!line_break_before(parse)) {\n", out);
        emit_expr(emit, (int32_t)kids[0], out_var, known_first, depth + 1);
        indent(out, depth);
        fprintf(out, "} else { %s = false; }\n", out_var);
        break;

    case X_GLUED:
        indent(out, depth);
        fputs("if (fast_glued(parse)) {\n", out);
        emit_expr(emit, (int32_t)kids[0], out_var, known_first, depth + 1);
        indent(out, depth);
        fprintf(out, "} else { %s = false; }\n", out_var);
        break;

    case X_WITH:
    case X_WITHOUT: {
        uint32_t id = emit->temp_id++;
        indent(out, depth);
        fputs("{\n", out);
        indent(out, depth + 1);
        if (expr->kind == X_WITH) {
            fprintf(out, "uint32_t fl_%" PRIu32 " = parse->flags; parse->flags |= (1u << %" PRId32 ");\n",
                    id, expr->arg);
        } else {
            fprintf(out, "uint32_t fl_%" PRIu32 " = parse->flags; parse->flags &= ~(1u << %" PRId32 ");\n",
                    id, expr->arg);
        }
        emit_expr(emit, (int32_t)kids[0], out_var, known_first, depth + 1);
        indent(out, depth + 1);
        fprintf(out, "parse->flags = fl_%" PRIu32 ";\n", id);
        indent(out, depth);
        fputs("}\n", out);
        break;
    }

    case X_FIELD: {
        uint32_t id = emit->temp_id++;
        indent(out, depth);
        fputs("{\n", out);
        indent(out, depth + 1);
        fprintf(out, "size_t wb_%" PRIu32 " = parse->waiting_count;\n", id);
        emit_expr(emit, (int32_t)kids[0], out_var, known_first, depth + 1);
        indent(out, depth + 1);
        fprintf(out, "if (%s) set_waiting_field(parse, wb_%" PRIu32 ", %" PRId32 "u);\n",
                out_var, id, expr->arg);
        indent(out, depth);
        fputs("}\n", out);
        break;
    }

    case X_REPORT:
        indent(out, depth);
        fprintf(out, "%s = parser_add_report(parse, %" PRId32 "u); if (!%s) remember_stop(parse);\n",
                out_var, expr->arg, out_var);
        break;

    case X_HINT: {
        uint32_t id = emit->temp_id++;
        char hint_var[32];
        snprintf(hint_var, sizeof hint_var, "h_%" PRIu32, id);

        indent(out, depth);
        fputs("{\n", out);
        indent(out, depth + 1);
        fprintf(out, "Checkpoint cp_%" PRIu32 " = save(parse); bool %s;\n", id, hint_var);
        emit_expr(emit, (int32_t)kids[0], hint_var, -1, depth + 1);
        indent(out, depth + 1);
        fprintf(out, "bool do_%" PRIu32 " = %s && !parse_stopped(parse) && "
                     "parse->position.token < parse->token_count;\n", id, hint_var);
        indent(out, depth + 1);
        fprintf(out, "uint32_t at_%" PRIu32 " = do_%" PRIu32 " ? current(parse)->pos + "
                     "parse->position.offset : 0;\n", id, id);
        indent(out, depth + 1);
        fprintf(out, "fast_restore(parse, cp_%" PRIu32 "); if (do_%" PRIu32 ") add_hint(parse, at_%"
                     PRIu32 "); %s = false;\n", id, id, id, out_var);
        indent(out, depth);
        fputs("}\n", out);
        break;
    }

    case X_SETTLE:
        indent(out, depth);
        fprintf(out, "parse->unsettled = 0; %s = true;\n", out_var);
        break;
    }
}


static void emit_expr(Emit *emit, int32_t expr_id, const char *out_var, int32_t known_first,
                      int depth) {
    const MsfParserTables *tables = emit->tables;
    const MsfParserExpr *expr = &tables->exprs[expr_id];
    FILE *out = emit->out;

    if (expr_skips_first(tables, expr, known_first)) {
        emit_expr_body(emit, expr_id, out_var, known_first, depth);
        return;
    }

    emit->used_first[expr->first] = true;
    indent(out, depth);
    fprintf(out, "if (parse->position.offset == 0 && (parse->position.token >= parse->token_count || "
                 "!fast_first_%" PRId32 "(parse, current(parse)))) { %s = false; } else {\n",
            expr->first, out_var);
    emit_expr_body(emit, expr_id, out_var, expr->first, depth + 1);
    indent(out, depth);
    fputs("}\n", out);
}


/* ============================================================
 * RULES AND ENTRY POINT
 * ============================================================ */

static void compute_rule_guards(Emit *emit) {
    const MsfParserTables *tables = emit->tables;

    emit->rule_first_guarded = xcalloc(tables->nrules ? tables->nrules : 1, sizeof(bool));
    emit->used_first = xcalloc(tables->nfirsts ? tables->nfirsts : 1, sizeof(bool));
    for (uint32_t index = 0; index < tables->nrules; index++) {
        emit->rule_first_guarded[index] = index != tables->start;
    }

    for (uint32_t index = 0; index < tables->nexprs; index++) {
        const MsfParserExpr *expr = &tables->exprs[index];

        if (expr->kind == X_RULE) {
            int32_t rule = expr->arg;
            int32_t body_first = tables->exprs[tables->rules[rule].expr].first;

            if (expr->first != body_first) {
                emit->rule_first_guarded[rule] = false;
            }
        }
    }
}


static void emit_rule(Emit *emit, uint32_t rule_index) {
    const MsfParserTables *tables = emit->tables;
    const MsfParserRule *rule = &tables->rules[rule_index];
    FILE *out = emit->out;
    bool makes_node = rule->node >= 0;

    fprintf(out, "/* rule %" PRIu32 ": %s */\n", rule_index, rule->name ? rule->name : "");
    fprintf(out, "static bool rule_%" PRIu32 "(Parse *parse) {\n", rule_index);
    fputs("  if (parse_stopped(parse) || --parse->steps_left < 0) { remember_stop(parse); return false; }\n"
          "  if (parse->depth == parse->max_depth) { parse->too_deep = true; remember_stop(parse); return false; }\n"
          "  parse->depth++;\n", out);

    if (makes_node) {
        fputs("  size_t base = parse->waiting_count;\n", out);
        if (!rule->fold) {
            fputs("  Position start = parse->position;\n", out);
        }
        fputs("  size_t parent_unsettled = parse->unsettled;\n"
              "  parse->unsettled = 0;\n", out);
    }

    fputs("  bool ok;\n", out);
    int32_t known = emit->rule_first_guarded[rule_index] ? tables->exprs[rule->expr].first : -1;
    emit_expr(emit, rule->expr, "ok", known, 1);

    if (!makes_node) {
        fputs("  parse->depth--;\n"
              "  return ok && !parse_stopped(parse);\n"
              "}\n\n", out);
        return;
    }

    fputs("  if (!ok || parse_stopped(parse)) {\n"
          "    parse->unsettled = parent_unsettled; parse->depth--; return false;\n"
          "  }\n"
          "  parse->unsettled = parent_unsettled + parse->unsettled;\n", out);

    if (rule->fold) {
        if (tables->default_group < 0 || (uint32_t)tables->default_group >= tables->ngroups) {
            fputs("  parse->out->invalid_grammar = true;\n", out);
        } else {
            fprintf(out, "  fold(parse, %d, base);\n", (int)rule->node);
        }
    } else {
        fprintf(out, "  fast_rule_node(parse, %d, %s, base, start);\n",
                (int)rule->node, rule->lift ? "true" : "false");
    }

    fputs("  parse->depth--;\n"
          "  if (parse_stopped(parse)) { remember_stop(parse); return false; }\n"
          "  return true;\n"
          "}\n\n", out);
}


static void emit_aux_key_helper(const Emit *emit) {
    const MsfParserTables *tables = emit->tables;
    const MsfLexerTables *lexer = emit->lexer;
    FILE *out = emit->out;

    fputs("static inline uint32_t fast_aux_key(const MsfLexerToken *tok) {\n"
          "  if (tok->aux < 0) return UINT32_MAX;\n", out);
    fprintf(out, "  if (tok->aux_table == MSF_LEXER_TABLE_KEYWORDS) return %" PRIu32 "u + (uint32_t)tok->aux;\n",
            tables->keyword_key);
    if (lexer->ntables > 0) {
        fputs("  switch (tok->aux_table) {\n", out);
        for (uint32_t table = 0; table < lexer->ntables; table++) {
            fprintf(out, "  case %" PRIu32 ": return %" PRIu32 "u + (uint32_t)tok->aux;\n",
                    table, tables->entry_key + lexer->tables[table].entries);
        }
        fputs("  default: return UINT32_MAX;\n"
              "  }\n", out);
    } else {
        fputs("  return UINT32_MAX;\n", out);
    }
    fputs("}\n\n", out);
}


void syntax_emit_fast(const MsfParserTables *tables, const MsfLexerTables *lexer,
                      const char *name, const char *source, FILE *code) {
    /* Emit rules into a temporary stream first so we know which fast_first_* helpers and
       fast_aux_key are actually referenced, producing zero unused-function warnings. */
    FILE *rules_buf = tmpfile();
    if (rules_buf == NULL) {
        die("cannot open temporary buffer for specialized parser");
    }

    Emit emit = {
        .tables = tables,
        .lexer = lexer,
        .out = rules_buf
    };

    compute_rule_guards(&emit);

    for (uint32_t index = 0; index < tables->nrules; index++) {
        emit_rule(&emit, index);
    }

    emit.out = code;
    write_generated_comment(code, name, "_syntax_fast.gen.c", source);
    fputs("#include \"parser/internal.h\"\n\n"
          "static inline void fast_restore(Parse *parse, Checkpoint cp) {\n"
          "  if (parse_stopped(parse)) remember_stop(parse);\n"
          "  restore(parse, cp);\n"
          "}\n\n"
          "static inline bool fast_glued(const Parse *parse) {\n"
          "  if (parse->position.offset != 0) return true;\n"
          "  uint32_t at = parse->position.token;\n"
          "  if (at == 0 || at >= parse->token_count) return false;\n"
          "  const MsfLexerToken *before = &parse->tokens[at - 1];\n"
          "  return before->pos + before->len == parse->tokens[at].pos;\n"
          "}\n\n"
          "static inline void fast_rule_node(Parse *parse, int32_t kind, bool lift, size_t base, Position start) {\n"
          "  size_t count = parse->waiting_count - base;\n"
          "  if (lift && count == 1) {\n"
          "    set_waiting_field(parse, base, 0);\n"
          "    return;\n"
          "  }\n"
          "  bool empty = start.token == parse->position.token && start.offset == parse->position.offset;\n"
          "  uint32_t end = parse->position.token + (!empty && parse->position.offset != 0);\n"
          "  parse->waiting_count = base;\n"
          "  const uint32_t *children = count == 0 ? NULL : parse->waiting + base;\n"
          "  uint32_t node = make_node(parse, kind, start.token, end, children, count);\n"
          "  if (node != UINT32_MAX && empty) {\n"
          "    parse->out->nodes[node].empty_offset = start.offset;\n"
          "  }\n"
          "  wait_for_parent(parse, node);\n"
          "}\n\n", code);

    if (emit.need_aux_key) {
        emit_aux_key_helper(&emit);
    }

    emit_first_functions(&emit);

    for (uint32_t index = 0; index < tables->nrules; index++) {
        fprintf(code, "static bool rule_%" PRIu32 "(Parse *parse);\n", index);
    }
    fputc('\n', code);

    rewind(rules_buf);
    char chunk[16384];
    size_t nread;
    while ((nread = fread(chunk, 1, sizeof chunk, rules_buf)) > 0) {
        fwrite(chunk, 1, nread, code);
    }
    if (ferror(rules_buf)) {
        die("cannot read temporary buffer for specialized parser");
    }
    fclose(rules_buf);

    fprintf(code, "bool msf_parser_fast_%s(void *state);\n"
                  "bool msf_parser_fast_%s(void *state) {\n"
                  "  Parse *parse = state;\n"
                  "  return rule_%" PRIu32 "(parse);\n"
                  "}\n", name, name, tables->start);

    free(emit.rule_first_guarded);
    free(emit.used_first);
}
