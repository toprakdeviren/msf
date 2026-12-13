/*
 * parser/internal.h
 *
 * tools/lxc/parser/: a .syntax file compiled to parser tables (parser.h,
 * src/internal/msf/parser_tables.h), and the tables as C (syntax_emit). An error in the file ends the
 * program (die).
 *
 * No hand-written lexer or parser: the text is cut by the engine with lx.lx's tables and parsed by
 * the parser with syntax.syntax's (tools/lxc/boot/syntax_syntax.gen.c, made by lxc itself); read.c
 * walks the tree. A token a rule names is resolved against the lexer's tables, the one source of
 * the vocabulary: a kind (`identifier`), a kind's form or table entry (`operator.prefix`,
 * `punct.question_postfix`), or a spelling (`'let'`, `'('`, `'get'`).
 *
 * The files, in the order to read them:
 *
 *   internal.h  the Grammar and what it holds; what the files share, under the file that defines it
 *   load.c      syntax_load: the steps in their order; lowering to the tables
 *   read.c      the file read into the Grammar
 *   names.c     names, tests and the text pool, each added once
 *   resolve.c   names and spellings made indices
 *   first.c     first sets
 *   emit.c      syntax_emit: the tables as C
 *
 * Only the files of this folder include this header; main.c sees parser.h. The functions declared
 * below are shared by the folder's files, so they are not static; each is under the file that
 * defines it, with its comment.
 */

#ifndef LX_PARSER_INTERNAL_H
#define LX_PARSER_INTERNAL_H

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "lx.gen.h"            /* lx.lx's tables: a .syntax file is lexed like a .lx file */
#include "msf/lexer.h"
#include "common/util.h"
#include "msf/parser.h"
#include "parser.h"
#include "syntax_syntax.gen.h" /* syntax.syntax's tables: boot/, made by lxc itself */


/* ============================================================
 * THE GRAMMAR
 * ============================================================ */

/* A list of heap strings: names, or spellings. */
typedef VEC(char *) StringList;


/* The tokens a match can start with: bits over the keys (MsfParserTables.keyword_key …) and
   the tests that need a spelling. */
typedef struct {
    bool nullable;          /* the match can be empty */
    bool starts_partial;    /* the first consumer can take part of a token */
    bool unknown;           /* not known: any token, a rule met again
                               while its own set is being computed (rule_first) */
    uint32_t *bits;         /* Grammar.first_words words */
    VEC(int32_t) tests;
} FirstSet;


/* An expression (MsfParserKind) as read, then resolved, then lowered. */
typedef struct Expression Expression;

struct Expression {
    MsfParserKind kind;
    int line;
    unsigned height;
    VEC(Expression *) kids;
    char *name;             /* RULE as read: a rule or a token kind; WITH … UNLESS: a flag;
                               FIELD: its name; REPORT: a diagnostic */
    char *spelling;         /* TOKEN, SPLIT, HEAD, MATCHED as read: a token by its spelling */
    int32_t arg;            /* resolved (MsfParserExpr.arg): TOKEN, SPLIT, HEAD, MATCHED a test;
                               RULE a rule; WITH … UNLESS a flag; REPORT a diagnostic; FIELD a
                               field */
    bool keep;              /* `^`: the token becomes a leaf whatever its kind */
    uint8_t leaf_policy;
    int32_t lowered;        /* its index in the tables; -1: not yet */
    FirstSet *first;        /* computed: the tokens a match can start with */
    bool may_hint;          /* some evaluation can publish a hint */
    bool advances;          /* a repeat's child cannot succeed without consuming input */
};


/* How far a rule's first set is: not computed, being computed (met again: a cycle), done. */
typedef enum {
    FIRST_NOT_COMPUTED,
    FIRST_COMPUTING,
    FIRST_COMPUTED,
} FirstState;


/* `rule NAME [-> node[?] KIND | -> fold KIND] = BODY` */
typedef struct {
    char *name;
    char *node;             /* the node KIND; NULL: none */
    bool fold;              /* `-> fold KIND` */
    bool lift;              /* `-> node? KIND` */
    Expression *body;
    int line;
    FirstSet *first;        /* computed */
    FirstState first_state;
    FirstState leading_state;
    bool may_stay;          /* the rule can succeed without consumption */
} GrammarRule;


/* An operator of a precedence group: a token's spelling, or else a node kind. */
typedef struct {
    char *spelling;
    char *node;
    bool closed;            /* `closed`: it takes no right operand */
} GrammarOperator;


/* `group NAME (left|right|none) item…` */
typedef struct {
    char *name;
    int assoc;              /* MSF_PARSER_LEFT, MSF_PARSER_RIGHT, MSF_PARSER_NONE */
    bool takes_the_rest;    /* `else`: the operators no group names */
    VEC(GrammarOperator) operators;
} GrammarGroup;


/* A .syntax file as read, and the arrays it becomes; these keep the tables' names
   (MsfParserTables). */
typedef struct {
    const char *file;
    const MsfLexerTables *lexer;

    /* as read */
    VEC(GrammarRule) rules;
    VEC(GrammarGroup) groups;           /* `precedence`, loosest first */
    StringList leaves;                  /* `leaves`: token kinds whose tokens are leaves */
    StringList nodes;                   /* the node kinds, in the order first named */
    StringList flags;                   /* `with`, `without`, `when`, `unless` */
    StringList fields;                  /* `name:x`: field f + 1 is fields.v[f] */
    StringList pair_spellings;          /* `pairs`: opener, closer, opener, … as read */
    VEC(int) pair_lines;
    VEC(MsfParserDiagDef) diags;        /* `diag name "message"` */
    char *start;
    int start_line;

    /* resolved */
    VEC(int32_t) pairs;                 /* the pairs' tests */
    VEC(MsfParserTest) tests;           /* also `any`, as read */
    VEC(char) text;                     /* the spellings the tests and operators need */
    uint32_t first_words;               /* the words of a first set's bits */

    /* lowered */
    VEC(MsfParserFirst) firsts;
    VEC(uint32_t) first_bits;
    VEC(int32_t) first_tests;
    VEC(MsfParserExpr) exprs;
    VEC(uint32_t) kids;
    VEC(MsfParserMessagePart) message_parts;
    VEC(MsfParserChoice) choices;
    VEC(MsfParserChoiceEntry) choice_entries;
} Grammar;


/* ============================================================
 * names.c
 * ============================================================ */

/* The index of the name in the list; a copy of it added when new. */
int add_name(StringList *names, const char *name);

/* The test's index; added when new. */
int32_t add_test(Grammar *grammar, MsfParserTest test);

/* The test every token passes: no kind, form, table or entry (-1), no spelling, no flags. */
MsfParserTest any_token(void);

/* The index of the diagnostic of that name; -1: none. */
int32_t find_diag(const Grammar *grammar, const char *name);

/* The index of the name in the list; -1: none. */
int find_name(const StringList *names, const char *name);

/* The index of the node kind of that name; -1: none. */
int find_node_kind(const Grammar *grammar, const char *name);

/* The index of the rule of that name (the first, when it is written twice); -1: none. */
int find_rule(const Grammar *grammar, const char *name);

/* The spelling's offset in the text pool: where it already is (as any part of the pool),
   else appended. */
uint32_t text_offset(Grammar *grammar, const char *spelling, size_t length);


/* ============================================================
 * read.c
 * ============================================================ */

/* The file through lx.lx's tables (the engine) and syntax.syntax's (the parser), each of its
   declarations read into the grammar. */
void read_grammar(Grammar *grammar, const char *file, const char *text);


/* ============================================================
 * resolve.c
 * ============================================================ */

/* Exits with `FILE:LINE: MESSAGE` (the message cut at 511 bytes). */
__attribute__((noreturn, format(printf, 3, 4)))
void fail_at_line(const Grammar *grammar, int line, const char *format, ...);

/* The index of the lexer's token kind named name[0 .. length); -1: none. */
int find_lexer_kind(const MsfLexerTables *lexer, const char *name, size_t length);

/* Names to indices, the kids first: a RULE name is a rule, else a token kind (then it is a
   TOKEN); a spelling is a test; a flag, a diagnostic, a field their index. */
void resolve(Grammar *grammar, Expression *expression);

/* A token by its spelling: a keyword, then the entries of the lexer's tables (one table:
   that table; several: the spelling alone), else the spelling alone (a contextual word).
   `split`: the first characters of a token, the spelling alone. Exits on an empty spelling. */
int32_t spelling_test(Grammar *grammar, const char *spelling, int line, bool split);


/* ============================================================
 * first.c
 * ============================================================ */

/* Compute zero-width and hint properties, then reject cycles of leading rule calls. */
void check_leading_calls(Grammar *grammar);
void check_fold_inputs(Grammar *grammar, const MsfParserTables *tables);

/* A rule's first set, computed once. Consuming cycles may still make it unknown. */
FirstSet *rule_first(Grammar *grammar, int rule_index);
int32_t lower_choice_dispatch(Grammar *grammar, const Expression *expression);

#endif
