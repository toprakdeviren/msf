/* parser_tables.h — what a .syntax spec compiles to (tools/lxc), and all the parser reads.
 *
 * Plain data, like lexer_tables.h: arrays and indices. The tokens a rule names are the
 * lexer's (an MsfLexerTables): kinds, forms, table entries and spellings, resolved by the
 * compiler. Nothing here knows a language. The .syntax format is defined in spec/formats/syntax.syntax. */
#ifndef MSF_PARSER_TABLES_H
#define MSF_PARSER_TABLES_H

#include "api.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
  X_SEQ,      /* kids in order */
  X_CHOICE,   /* the first kid that matches; arg: into choices or -1 */
  X_STAR,     /* kid, as often as it matches */
  X_PLUS,
  X_OPT,
  X_TOKEN,    /* one token passing test `arg` */
  X_SPLIT,    /* the first characters of a token passing test `arg` (`>` of `>>`) */
  X_HEAD,     /* a token ending with test `arg`'s spelling, without it (`~=` of `~=<`); the
                 spelling is read next */
  X_RULE,     /* rule `arg` */
  X_AND,      /* kid matches here; nothing is consumed */
  X_NOT,      /* kid does not match here */
  X_SAMELINE, /* kid, whose first token has no line break before it */
  X_GLUED,    /* kid, whose first token touches the one before (no space between) */
  X_NEWLINE,  /* zero width: the next token has a line break before it */
  X_WITH,     /* kid with flag `arg` set */
  X_WITHOUT,  /* kid with flag `arg` clear */
  X_WHEN,     /* zero width: flag `arg` is set */
  X_UNLESS,   /* zero width: flag `arg` is clear */
  X_HINT,     /* when kid matches here, the byte where its match ends is reported to the
                 caller (it asks the lexer for another reading there: msf_parser_run); it never
                 matches */
  X_FIELD,    /* kid; the nodes it leaves are in field `arg` of their parent (`name:x`) */
  X_MATCHED,  /* a token passing test `arg` that opens a pair (`pairs`), and every token up to
                 and with its partner (`matched '{'`) */
  X_REPORT,   /* zero width: diagnostic `arg` at the token here (`report name`); a match
                 that is put back takes it back */
  X_PREV,     /* zero width: the previous token passes arg's test (`prev x`) */
  X_CLEAN,    /* zero width: nothing reported in the node being made (its kids' included) since
                 its last `settle` (`clean`: swiftc says nothing of a list's closer after an
                 element in error) */
  X_SETTLE,   /* zero width: what the node being made has reported so far is settled: `clean`
                 here and in its parent pass it (a list whose closer is found after an error is
                 recovered: swiftc's parseList) */
} MsfParserKind;

/* A diagnostic the syntax reports (`diag name [expected | after] "message"`). In the message,
   {token} is the text of the token it is reported at, {next} of the one after it (the caller
   writes them out). */
typedef enum {
  MSF_PARSER_AT_TOKEN,    /* at the token */
  MSF_PARSER_AT_EXPECTED, /* `expected`: after the token before, when the token starts a line */
  MSF_PARSER_AT_AFTER,    /* `after`: after the token before */
} MsfParserDiagPlace;

typedef struct {
  const char *name, *message;
  uint32_t parts, nparts; /* into MsfParserTables.message_parts */
  uint8_t place;   /* MsfParserDiagPlace */
  uint8_t warning; /* a warning, not an error */
} MsfParserDiagDef;

enum { MSF_PARSER_MESSAGE_LITERAL, MSF_PARSER_MESSAGE_TOKEN, MSF_PARSER_MESSAGE_NEXT };

typedef struct {
  uint32_t offset, length; /* literal bytes relative to the diagnostic's message */
  uint8_t kind;
} MsfParserMessagePart;

enum { MSF_PARSER_LEAF_FROM_TEST, MSF_PARSER_LEAF_NONE, MSF_PARSER_LEAF_KIND, MSF_PARSER_LEAF_WORD };

typedef struct {
  uint8_t kind;          /* MsfParserKind */
  uint8_t advances;      /* for PLUS and STAR: every successful child match advances */
  uint8_t leaf_policy;   /* TOKEN and HEAD: one of MSF_PARSER_LEAF_* */
  uint8_t no_checkpoint; /* failed evaluation leaves no rollback work for this frame */
  int32_t arg;           /* TOKEN, SPLIT, HEAD, MATCHED, PREV: a test; RULE: a rule;
                            WITH … UNLESS: a flag; FIELD: a field; REPORT: a diagnostic */
  uint32_t kids, nkids;  /* into kids */
  int32_t first;         /* into firsts: the tokens a match can start with; -1: not known
                            (it may match nothing, or starts with a part of a token) */
} MsfParserExpr;

/* The tokens a match can start with, from the rules (like the lexer's stop sets): a token
   is in it when a bit of one of its keys is set (its kind; its keyword; its table entry)
   or it passes one of the tests (a spelling: `'get'`). */
typedef struct {
  uint32_t bits;         /* into first_bits: first_words words */
  uint32_t tests, ntests; /* into first_tests */
} MsfParserFirst;

typedef struct {
  uint32_t entries, nentries; /* sorted slice into choice_entries */
  uint8_t by_kind;            /* key is a kind; otherwise a keyword or lexer table entry */
} MsfParserChoice;

typedef struct {
  uint32_t key, alternative; /* FIRST key and its only possible child ordinal */
} MsfParserChoiceEntry;

/* A token test: every field that is not -1 (or 0 for ntext) must hold. */
typedef struct {
  int16_t kind;          /* the lexer's token kind */
  int16_t form;
  int16_t aux_table;     /* MSF_LEXER_TABLE_KEYWORDS or a lexer table */
  int32_t aux;           /* the entry or keyword */
  uint32_t text, ntext;  /* into text: the token's spelling (`'get'`) */
  uint32_t flags;        /* flags the token must have (`string_end.unterminated`: bit i is the
                            kind's flags[i]); 0 none */
  uint8_t leaf;          /* leaf bit for callers using MSF_PARSER_LEAF_FROM_TEST */
} MsfParserTest;

typedef struct {
  const char *name;
  int32_t expr;
  int16_t node;          /* the node kind its match becomes; -1 none */
  uint8_t fold;          /* the node is made by folding the children (operands and
                            operators) with the precedence table */
  uint8_t lift;          /* `node?`: no node when the match made exactly one child (it is
                            the match: `a` alone is no Postfix) */
} MsfParserRule;

/* Precedence groups, from the loosest to the tightest. */
enum { MSF_PARSER_LEFT, MSF_PARSER_RIGHT, MSF_PARSER_NONE };

typedef struct {
  const char *name;
  uint8_t assoc;         /* MSF_PARSER_LEFT, MSF_PARSER_RIGHT, MSF_PARSER_NONE */
} MsfParserGroup;

/* An operator of a group: a token spelling, or a node kind (`Ternary`, `Cast`). A closed
   operator takes no right operand (`x as T`: the type is inside the node). */
typedef struct {
  uint32_t text, ntext;  /* into text; ntext 0: a node kind */
  int16_t node;
  int16_t group;
  uint8_t closed;
  uint8_t assoc;        /* for tables whose operators are sorted */
  int32_t level;
} MsfParserOperator;

typedef bool (*MsfParserRunFn)(void *state);

typedef struct MsfParserTables {
  const char *name;          /* table label for lxc diagnostics; the .syntax path in memory,
                                the generator's NAME in emitted tables */
  const char *const *nodes;  /* node kind → name */
  uint32_t nnodes;
  const MsfParserRule *rules;
  uint32_t nrules, start;
  const MsfParserExpr *exprs;
  const uint32_t *kids;
  const MsfParserTest *tests;
  const uint32_t *test_descriptions; /* test ID → NUL-terminated description in text, or NULL */
  const char *text;          /* spellings, not NUL-separated: (offset, length) pairs */
  const char *const *flags;
  uint32_t nflags;
  const char *const *fields; /* field f (1, 2, …) is fields[f - 1]; 0 is no field */
  uint32_t nfields;
  const int32_t *pairs;      /* `pairs`: tests, an opener's then its closer's, for each pair */
  uint32_t npairs;
  uint16_t pair_table_key;   /* common lexer table index plus one; zero means no table filter */
  const int32_t *pair_codes; /* exact aux entry → signed pair index plus one; negative: closer */
  uint32_t npair_codes;     /* zero uses the ordered predicate tests above */
  const MsfParserDiagDef *diags;
  uint32_t ndiags;
  const MsfParserMessagePart *message_parts;
  uint32_t nmessage_parts;
  const MsfParserGroup *groups;     /* by precedence, loosest first */
  uint32_t ngroups;
  int16_t default_group;     /* an operator spelling not in `operators` */
  const MsfParserOperator *operators;
  uint32_t noperators;
  uint8_t operators_sorted; /* node operators first by kind, then spellings by length and bytes */
  const MsfParserFirst *firsts;
  const uint32_t *first_bits;
  uint32_t first_words;      /* words per set */
  const int32_t *first_tests;
  const MsfParserChoice *choices;
  uint32_t nchoices;
  const MsfParserChoiceEntry *choice_entries;
  uint32_t nchoice_entries;
  uint32_t keyword_key;      /* the keys: a kind k is k, a keyword w keyword_key + w, a */
  uint32_t entry_key;        /* lexer table entry e (over all tables) entry_key + e */
  /* Array lengths used by the emitter. */
  uint32_t nexprs, nkids, ntests, ntext, nfirsts, nfirst_bits, nfirst_tests;
  /* Optional specialized matcher emitted alongside the tables (`lxc -p -O`); NULL for plain tables. */
  MsfParserRunFn fast_run;
} MsfParserTables;

#endif
