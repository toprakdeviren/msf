/* sema_tables.h — a language's names as tables (lxc -n, from a .scope file):
 * which node kinds open a scope, which declare names and where, how a pattern binds, which
 * leaves are not references, the names a node declares without spelling them. Node kinds
 * and fields are the .syntax's (MsfParserTables), token kinds the .lx's. The engine
 * (src/sema/) knows no language. */
#ifndef MSF_SEMA_TABLES_H
#define MSF_SEMA_TABLES_H

#include "api.h"
#include <stdbool.h>
#include <stdint.h>

/* Where in a node: its kids, its leaf kids, the kids in a field, the kids of a kind; MSF_SEMA_HAVING
   (in an `unless` list, after another): that one's kid only when it has a kid of the kind
   (`unless ClosureHead having ClosureParam`). */
typedef enum { MSF_SEMA_KIDS, MSF_SEMA_LEAVES, MSF_SEMA_FIELD, MSF_SEMA_KIND, MSF_SEMA_HAVING } MsfSemaSelect;

typedef struct {
  uint8_t what; /* MsfSemaSelect */
  uint16_t id;  /* MSF_SEMA_FIELD: a field (1, 2, …); MSF_SEMA_KIND: a node kind */
} MsfSemaSelector;

/* A declaration's facts (`fact`): bit f, fact f. A set of MSF_SEMA_MAX_FACTS bits; the msf_sema_facts_*
   functions are its operations. */
#define MSF_SEMA_MAX_FACTS 256
typedef struct {
  uint64_t w[MSF_SEMA_MAX_FACTS / 64];
} MsfSemaFacts;

/* A fact's index (0 .. MSF_SEMA_MAX_FACTS - 1), or -1 for none. Every table field that names one is of
   this type: indices pass 127 in a long spec, so an int8_t would wrap negative. */
typedef int16_t MsfSemaFactId;
_Static_assert(MSF_SEMA_MAX_FACTS % 64 == 0 && MSF_SEMA_MAX_FACTS <= INT16_MAX + 1,
               "MSF_SEMA_MAX_FACTS fits MsfSemaFacts words and MsfSemaFactId");

/* The set of fact f alone. */
static inline MsfSemaFacts msf_sema_fact(unsigned f) {
  MsfSemaFacts s = {{0}};
  s.w[f / 64] = (uint64_t)1 << (f % 64);
  return s;
}
/* Has the set fact f (f < 0: no)? */
static inline bool msf_sema_facts_has(MsfSemaFacts s, int f) {
  return f >= 0 && (s.w[f / 64] >> (f % 64) & 1);
}
static inline MsfSemaFacts msf_sema_facts_or(MsfSemaFacts a, MsfSemaFacts b) {
  for (unsigned i = 0; i < MSF_SEMA_MAX_FACTS / 64; i++)
    a.w[i] |= b.w[i];
  return a;
}
static inline MsfSemaFacts msf_sema_facts_and(MsfSemaFacts a, MsfSemaFacts b) {
  for (unsigned i = 0; i < MSF_SEMA_MAX_FACTS / 64; i++)
    a.w[i] &= b.w[i];
  return a;
}
static inline MsfSemaFacts msf_sema_facts_not(MsfSemaFacts a) {
  for (unsigned i = 0; i < MSF_SEMA_MAX_FACTS / 64; i++)
    a.w[i] = ~a.w[i];
  return a;
}
/* Is the set not empty? */
static inline bool msf_sema_facts_any(MsfSemaFacts a) {
  uint64_t any = 0;
  for (unsigned i = 0; i < MSF_SEMA_MAX_FACTS / 64; i++)
    any |= a.w[i];
  return any != 0;
}
/* Has a all of b? */
static inline bool msf_sema_facts_all(MsfSemaFacts a, MsfSemaFacts b) {
  for (unsigned i = 0; i < MSF_SEMA_MAX_FACTS / 64; i++)
    if ((a.w[i] & b.w[i]) != b.w[i])
      return false;
  return true;
}
/* Has a one of b? */
static inline bool msf_sema_facts_some(MsfSemaFacts a, MsfSemaFacts b) { return msf_sema_facts_any(msf_sema_facts_and(a, b)); }
static inline bool msf_sema_facts_eq(MsfSemaFacts a, MsfSemaFacts b) {
  for (unsigned i = 0; i < MSF_SEMA_MAX_FACTS / 64; i++)
    if (a.w[i] != b.w[i])
      return false;
  return true;
}
#define MSF_SEMA_MAX_FLAGS 128
typedef struct {
  uint64_t w[MSF_SEMA_MAX_FLAGS / 64];
} MsfSemaFlags; /* a bit per flag (`context`, `holds`): MSF_SEMA_MAX_FLAGS */

_Static_assert(MSF_SEMA_MAX_FLAGS % 64 == 0 && MSF_SEMA_MAX_FLAGS <= INT8_MAX + 1,
               "MSF_SEMA_MAX_FLAGS fits MsfSemaFlags words and int8_t flag indices");

static inline MsfSemaFlags msf_sema_flags_empty(void) {
  MsfSemaFlags s = {{0}};
  return s;
}
static inline MsfSemaFlags msf_sema_flags_all_bits(void) {
  MsfSemaFlags s;
  for (unsigned i = 0; i < MSF_SEMA_MAX_FLAGS / 64; i++)
    s.w[i] = ~(uint64_t)0;
  return s;
}
static inline MsfSemaFlags msf_sema_flag(unsigned f) {
  MsfSemaFlags s = {{0}};
  s.w[f / 64] = (uint64_t)1 << (f % 64);
  return s;
}
static inline bool msf_sema_flags_has(MsfSemaFlags s, int f) {
  return f >= 0 && (unsigned)f < MSF_SEMA_MAX_FLAGS && (s.w[f / 64] >> (f % 64) & 1);
}
static inline MsfSemaFlags msf_sema_flags_or(MsfSemaFlags a, MsfSemaFlags b) {
  for (unsigned i = 0; i < MSF_SEMA_MAX_FLAGS / 64; i++)
    a.w[i] |= b.w[i];
  return a;
}
static inline MsfSemaFlags msf_sema_flags_and(MsfSemaFlags a, MsfSemaFlags b) {
  for (unsigned i = 0; i < MSF_SEMA_MAX_FLAGS / 64; i++)
    a.w[i] &= b.w[i];
  return a;
}
static inline MsfSemaFlags msf_sema_flags_not(MsfSemaFlags a) {
  for (unsigned i = 0; i < MSF_SEMA_MAX_FLAGS / 64; i++)
    a.w[i] = ~a.w[i];
  return a;
}
static inline bool msf_sema_flags_any(MsfSemaFlags a) {
  uint64_t any = 0;
  for (unsigned i = 0; i < MSF_SEMA_MAX_FLAGS / 64; i++)
    any |= a.w[i];
  return any != 0;
}
static inline bool msf_sema_flags_all(MsfSemaFlags a, MsfSemaFlags b) {
  for (unsigned i = 0; i < MSF_SEMA_MAX_FLAGS / 64; i++)
    if ((a.w[i] & b.w[i]) != b.w[i])
      return false;
  return true;
}
static inline bool msf_sema_flags_some(MsfSemaFlags a, MsfSemaFlags b) {
  return msf_sema_flags_any(msf_sema_flags_and(a, b));
}
static inline bool msf_sema_flags_eq(MsfSemaFlags a, MsfSemaFlags b) {
  for (unsigned i = 0; i < MSF_SEMA_MAX_FLAGS / 64; i++)
    if (a.w[i] != b.w[i])
      return false;
  return true;
}

/* A list in MsfSemaTables.selectors: [at, at + n). */
typedef struct {
  uint32_t at, n;
} MsfSemaList;

typedef struct {
  int16_t node;
  bool ordered; /* a name is seen from its declaration's point on; else everywhere */
  MsfSemaList over;  /* MSF_SEMA_FIELD selectors: only the kids in these fields are in it; n 0: all */
} MsfSemaScope;

typedef struct {
  int16_t node;
  MsfSemaList fields;   /* MSF_SEMA_FIELD: the first the node has holds the name; n 0: the node */
  bool pattern;    /* what is there is a pattern: the names it binds (MsfSemaPattern) */
  MsfSemaList after;    /* MSF_SEMA_KIND: seen after the first that is the node or around it */
  uint16_t after_past;  /* … after its kid in this field when it has one (`past`); 0: after it */
  int16_t except_node;   /* not seen in field except_field of the node of this kind around */
  uint16_t except_field; /* it; except_node -1: none */
  bool everywhere; /* seen in the whole scope, ordered or not */
  bool overloads;  /* in the outermost scope: one of a set with what is outside the file */
  bool hides;      /* from where it is seen, the earlier ones of its name are not */
  bool refers;     /* also a reference, looked up from the scope around its own */
  uint16_t refers_without; /* … only when the node has no kid in this field; 0: always */
  int16_t through;         /* bound only past a node of this kind (`through`); -1 any */
  MsfSemaList unless;   /* MSF_SEMA_FIELD, MSF_SEMA_KIND: not when the node has such a kid */
} MsfDeclare;

/* A type: its members are looked up with those of every node of its name (its extensions),
   then with those of the types it inherits. */
typedef struct {
  int16_t node;
  uint16_t name;     /* the field of its name (a name leaf, or the last in a dotted one) */
  uint16_t members;  /* the field of its members: a scope */
  uint16_t inherits; /* the field of the types it inherits; 0 none */
  bool extends;      /* it adds members to a type another node declares */
  bool around;       /* the scope its node opens sees its members too (`around`) */
  uint16_t requires;       /* a field whose kids of kind requires_kind, when their first kid
                              is a leaf spelled requires_text, require their last kid of it:
                              it inherits that too (`where Self: P`); 0 none */
  int16_t requires_kind;
  uint32_t requires_text, requires_ntext;
} MsfSemaMembers;

/* Another name of a type (`typealias A = B`): the type's members are looked up by it too. */
typedef struct {
  int16_t node;
  uint16_t name; /* the field of the name */
  uint16_t type; /* the field of the type it names (named as the `type` rules read it) */
} MsfSemaAlias;

typedef struct {
  int16_t node;
  MsfSemaList select; /* where the node binds names */
  MsfSemaList unless; /* MSF_SEMA_FIELD, MSF_SEMA_KIND: not when it has such a kid */
} MsfSemaPattern;

typedef struct {
  int16_t node;
  MsfSemaList fields; /* MSF_SEMA_FIELD; n 0: every leaf kid */
  bool deep;     /* every leaf under the node */
  MsfSemaList except; /* MSF_SEMA_KIND: a node of these kinds in the fields is no name */
} MsfSemaSkip;

typedef struct {
  int16_t node;      /* a scope's kind */
  uint32_t text, ntext; /* the name (MsfSemaTables.text) */
  bool numbered;     /* every name of the text and digits */
  uint16_t at;       /* a field: placed at its first token; 0: the node's */
  MsfSemaList past;       /* MSF_SEMA_KIND: placed after the node's leading kids of these kinds */
  int16_t within;    /* only when the scope around the node's is opened by this kind; -1 */
  bool enclosing;    /* its type: the type whose members it is among (`self`) */
  int16_t dynamic;   /* … `Self` instead where the declaration (with this fact) has `Self` as its
                        result (`typed enclosing dynamic`); -1 none */
  int16_t metatype;  /* … the type itself where the declaration has this fact (`typed enclosing …
                        type static_func`: `self` of a `static func`); -1 none */
  bool superclass;   /* … that type's superclass (`super`) */
  bool itself;       /* the name the type has for itself in its declaration (`Self`) */
  bool itself_parameter; /* … in a type of the requirements' kind, a type parameter its
                            constraint the type (`typed itself parameter`: a protocol's `Self`) */
  bool declared;     /* of the declaration the node is part of (`typed declared`: an accessor's
                        property's type, `newValue`; a subscript's result) */
  MsfSemaList from_around; /* `typed from Do thrown else "Error"`: nearest node of these kinds */
  uint16_t from_field;     /* its type field; 0 none */
  uint32_t fallback, nfallback; /* fallback type name when field absent; 0 none */
  MsfSemaList when;       /* (text, length) pairs in MsfSemaTables.spellings: it has such a leaf */
  MsfSemaList unless;     /* as MsfSemaPattern.unless */
} MsfSemaImplicit;

/* A name declared twice (`redeclare`): by a node of the kind, in one scope, reported (`diag`) at
   the second; not apart (in different branches of a node of kind `apart`: its own kids, or its
   kids of kinds `branches`), not with and without a word of `words`, not with different `key`s
   (labels, the text of field `param_type` of each parameter, the text of `fields`); `labels`:
   {name} with the labels. */
typedef struct {
  int16_t node, apart;
  uint16_t diag, param_type;
  bool labels;
  MsfSemaList branches, words, fields;
} MsfSemaRedeclare;

/* `builder`: a body a result builder makes (sema.syntax). type -1: no rule */
typedef struct {
  MsfSemaFactId type;          /* the fact of a builder type's declaration */
  MsfSemaList kinds;           /* MSF_SEMA_KIND: the nodes whose attribute makes their body one */
  uint16_t body, result;       /* their fields: the body, the declared result's type */
  int16_t branch, loop, block; /* node kinds: `if`, a loop, a block of statements */
  int16_t attribute;           /* … and their attributes' (`@ListBuilder`) */
  int16_t given;               /* `given P`: a parameter's node kind (its signature's attribute,
                                  MsfSemaParam.attribute), its closure's body made so; -1 none */
  MsfSemaList expression, combine, optional, either, array, final; /* spellings: the members
                                  (either: its name, then its two labels; array: then the array
                                  type's name) */
  MsfSemaList partial, limited; /* … partial: its name, then the labels first, accumulated, next;
                                   limited: its name */
  int16_t availability;        /* `limited "l" K`: an `if` whose condition is a node of kind K */
} MsfSemaBuilder;

/* `conditional …`: conditional compilation, which branch of a node is compiled (msf_sema_conditions).
   Node kinds are -1 and lists empty when the spec says none. */
typedef struct {
  int16_t node;           /* the conditional (`#if`); -1: none */
  int16_t test;           /* the kind of a branch's condition */
  MsfSemaList branches;   /* MSF_SEMA_KIND: its other branches, in order (`#elseif`, `#else`) */
  int16_t infix, prefix, group, call, arguments; /* how a condition is made (node kinds) */
  /* spellings */
  MsfSemaList and_words, or_words, not_words, true_words, false_words, at_least, below;
  MsfSemaList values;     /* calls true when their argument is a value given for their name */
  MsfSemaList versions;   /* calls that compare with the version given for their name */
  MsfSemaList modules;    /* calls true when their argument can be imported */
  MsfSemaList platform;   /* value calls whose value is the target's platform when none is given */
} MsfSemaConditional;

/* What changes a value (`writes`), each write a flag of the subjects it reaches (for `check
   writes`): the first operand of a node of kind `node` with a kid of kind `with` (FIRST: `a = b`);
   an operator's operand its parameter takes inout (INOUT: `a += b`); a member's base, where every
   target of the member has `fact` (BASE: `a.append(1)`); the last kid of a node of kind `node`
   (OPERAND: `&a`, changed in place; only the uses read it, not `check writes`). THROUGH: a written member of a type
   declared with one of the `kinds` words (none with a `but` fact) writes what it is a member of.
   EXPECTED: a declaration with `fact` (or a numbered implicit one: `$0`) has the facts of the
   parameter of the function type its closure expects, by its place (not known with none).
   ENCLOSING: the implicit declaration typed as the enclosing type (`self`) has its node's facts,
   and a write of a bare member of it goes on to it. ARGUMENT: the value of an argument of the
   `node` kind, where every target of its call takes its parameter inout, is written. */
enum { MSF_SEMA_WRITES_FIRST, MSF_SEMA_WRITES_INOUT, MSF_SEMA_WRITES_BASE, MSF_SEMA_WRITES_THROUGH, MSF_SEMA_WRITES_EXPECTED,
       MSF_SEMA_WRITES_ENCLOSING, MSF_SEMA_WRITES_ARGUMENT, MSF_SEMA_WRITES_OPERAND, MSF_SEMA_NWRITES_HOW };
typedef struct {
  uint8_t how, flag;
  int16_t node, with, fact;
  MsfSemaList kinds;
  MsfSemaFacts but;
} MsfSemaWrites;

/* A conformance an expression's place needs (`needs For sequence "Sequence" reports d`): the kid
   in `field` of a node of the kind; the protocol's name (spellings: one); diag when it is not. */
typedef struct {
  int16_t node;
  uint16_t field;
  MsfSemaList protocol;
  int16_t diag;
  MsfSemaList words;  /* `when 'w'` (when_words) / `unless 'w'`: spellings; n 0 any node */
  bool when_words;
} MsfSemaNeeds;

/* A name that must be used (`unused`): declared by a node of the kind in a node of a kind of
   `in`; reported (`diag`) when no reference in that node finds it but in its fields `except`. */
typedef struct {
  int16_t node;
  uint16_t diag;
  MsfSemaList in, except;
  uint16_t determined; /* a field whose reference counts only when it determines it: alone on one
                          side of an `equates` requirement with another first on the other side
                          (`where T.Element == U`); 0 none */
} MsfSemaUnused;

/* A relation between types (`relation`): from a type declaration with the facts to the types its
   members (kids of its kid in field `in`, or their kids) with the `through` facts name in field
   `by`. */
typedef struct {
  MsfSemaFacts facts, but, through, through_but;
  uint16_t in, by;
} MsfSemaRelation;

/* `fixity Prefix prefix_operator`: the operator applied in a node of the kind (an apply, a chain's
   step) is one of its candidates with the fact (`prefix static func ...`). */
typedef struct {
  int16_t node;
  int16_t fact;
  int16_t diag; /* `reports d`: none of its candidates has the fact (`a+`); -1 none */
} MsfSemaFixity;

/* Exhaustiveness (`exhaustive`): a node of kind `node` whose kids of kind `case_` (none with a
   word of `defaults`) have labels (kids of kind `label`) naming the cases of one type (with fact
   `element`), not all of them: `diag`. node -1: none. */
typedef struct {
  int16_t node, case_, label;
  MsfSemaList defaults;
  MsfSemaFactId element;
  int16_t diag;
  MsfSemaList unknown;        /* `unknown 'w' diag e`: a default with an attribute of the word */
  int16_t unknown_diag;  /* … then e; -1 none */
  int16_t redundant_diag;/* `redundant diag r`: a pattern covered by earlier patterns; -1 none */
  MsfSemaList values;         /* `values`: words that cover their type together */
  MsfSemaList optional;       /* `optional 'nil' "Optional" 'none' 'some'`: 4 spellings; n 0 none */
  int16_t tuple;         /* `tuple`: the node kind; -1 none */
  int16_t guard;         /* `guard`: a label's kid of the kind covers nothing; -1 none */
} MsfSemaExhaustive;

/* A key path (`keypath`): a node of kind `node`, its kid the root's type (none: its place's) then each
   part: a member's name, a tuple's element, `self`, an unwrapping step, a subscript; its
   type one of `types` (read-only, writable, writable through a reference: MsfSemaList of 3 spellings) by its
   members: one is writable with the facts `writable` (none of `but`) or any of `also`; one of a type
   whose kind has a word of `reference` and writable makes it one through a reference; a place of a type
   named in `erased` (or a function: `function`) reads it as the first. node -1: none. */
typedef struct {
  int16_t node;
  uint32_t read_only_type, nread_only_type;
  uint32_t writable_type, nwritable_type;
  uint32_t reference_writable_type, nreference_writable_type;
  MsfSemaFacts members, indexed, writable, but, also; /* members: a member of the path has one of them
                                                    (indexed too); indexed: ones that need no `writable` */
  MsfSemaList reference, erased;
  bool function; /* a place that is a function reads it as the first too */
  int16_t function_arity; /* `function d`: … one not of one parameter (`sorted(by: \.x)`): d; -1 none */
  MsfSemaList applied; /* labels of a subscript that applies a key path (`x[keyPath: kp]`): its value */
  int16_t plain;  /* the diag of a `!` or `?` part on a value of no optional type, at the path's start; -1 none */
  int16_t rootless; /* the diag of a path with no root written and no place to take it from, at its start; -1 none */
  int16_t rootless_erased; /* `rootless … erased d in K…`: … where the place is a type named in `erased`
                              that gives no root, at a conversion of a `converts` rule of a kind in
                              `rootless_in` (a written type, a result: `let a: AnyKeyPath = \.x`); -1 none */
  MsfSemaList rootless_in;      /* MSF_SEMA_KIND */
  MsfSemaFacts methods;  /* `method`: a member with one of them (an instance method) is no part of a path */
  int16_t method;   /* … the diag of it, at its name; -1 none */
  int16_t method_dynamic; /* … where the path is a dynamic member's */
  int16_t unsettable_reference; /* `unsettable L G R`: R, a member set where its base is no reference
                                   but a reference is needed; -1 none */
  int16_t unsettable_constant, unsettable_getonly; /* `unsettable`: the diags of a member that does not set
                     in a path made of a writable type: not a variable, a variable that only gets; -1 none */
} MsfSemaKeyPath;

/* Every kid of a node of the kind binds the same names; else `diag` (MsfSemaTables.diags) at each
   declaration of a name a kid does not bind. A later kid's binding of a name is the first one's:
   past that kid, the first one's is seen. */
typedef struct {
  int16_t node;
  uint16_t diag;
  uint16_t field; /* the kids in this field (MSF_SEMA_FIELD); 0: all */
  int16_t typed;  /* `typed d`: d, a later binding of another type than the first one's; -1 none */
} MsfSemaSame;

typedef struct {
  const char *name;
  const char *message; /* {name}: the name */
  bool warning;        /* a warning, not an error */
  bool sil;            /* swiftc's SIL's: said only when the file has no other error */
  int8_t body;         /* a warning said only of a body with no error: the flag of its context
                          (`warning body f`); -1 none */
  bool inner;          /* `inner`: said before the `outer` ones of its line at earlier tokens
                          (swiftc diagnoses a part of an expression before it: `\.method`) */
  bool outer;          /* `outer`: one an `inner` one of its line goes before */
} MsfSemaDiagDef;

/* What a declaration of the node takes (`signature`): the kids of kind `param` of its field
   `params`; each one's label is its leaf in the field `label` (its spelling; none when that is
   no name, `_`); what it is by its facts (MSF_SEMA_PARAM_* bits, sema.h): the fact of each, -1 none. */
enum { MSF_SEMA_SIG_DEFAULT, MSF_SEMA_SIG_VARIADIC, MSF_SEMA_SIG_INOUT, MSF_SEMA_SIG_FUNCTION, MSF_SEMA_SIG_ESCAPING,
       MSF_SEMA_SIG_UNKNOWN, MSF_SEMA_SIG_BYNAME, MSF_SEMA_SIG_COLLECTED, MSF_SEMA_NSIG_FACTS };
typedef struct {
  int16_t node, param;
  uint16_t params, label;
  uint16_t twice; /* `twice name`: labeled only with a kid in this field too (`subscript(i: Int)`
                     takes no label); 0 always */
  bool any;       /* `any`: a kid of another kind is one too, unlabeled, a type (`case a(Int)`) */
  bool opaque;    /* `opaque`: an `opaque`-marked type in a parameter declares an implicit generic
                     type parameter of the signature's own scope (`func f(p: some P)`) */
  MsfSemaFactId facts[MSF_SEMA_NSIG_FACTS];
} MsfSemaSignature;

/* A call's arguments (`call`): its kids of kind `arg`, labeled by their leaf in the field
   `label`; in a chain right under a node of `unlabeled` kinds (a pattern), one with no label
   takes a parameter of any (MSF_SEMA_ANY_LABEL). */
typedef struct {
  int16_t node, arg;
  uint16_t label;
  MsfSemaList unlabeled; /* MSF_SEMA_KIND */
  MsfSemaList within;    /* MSF_SEMA_KIND: nodes between the chain and the `unlabeled` one (`case let
                       .rect(w, h)`: BindingPattern) */
  MsfSemaList hidden;    /* spellings (`hidden`): an argument label that begins with one may name what
                       the declarations at hand leave out */
} MsfSemaCall;

/* A call no callee takes (`mismatch`): when all of `when` holds, `diag` at `at`. */
enum {
  MSF_SEMA_MISMATCH_DIFFER = 1, MSF_SEMA_MISMATCH_LEFT = 2, MSF_SEMA_MISMATCH_DROPPED = 4, MSF_SEMA_MISMATCH_ONE = 8,
  MSF_SEMA_MISMATCH_MISSING = 16, MSF_SEMA_MISMATCH_EXTRA = 32, MSF_SEMA_MISMATCH_LABELED = 64,
  MSF_SEMA_MISMATCH_ALONE = 128, MSF_SEMA_MISMATCH_ORDER = 256, MSF_SEMA_MISMATCH_NOTHING = 512,
  MSF_SEMA_MISMATCH_MANY = 1024,
  MSF_SEMA_MISMATCH_SEVERAL = 2048, /* several callees, none takes them */
  MSF_SEMA_MISMATCH_OUTERMOST = 4096 /* … all of the outermost scope (the file's, the module's, what it
                                  imports): no member, no local */
};
enum { MSF_SEMA_AT_PAREN, MSF_SEMA_AT_CLOSE, MSF_SEMA_AT_ARGUMENT, MSF_SEMA_AT_CALLEE };

/* `witness …`: a type's own parameter of the name, its alias, its nested type, what its members'
   signatures say, its raw type */
enum { MSF_SEMA_WITNESS_PARAMETER, MSF_SEMA_WITNESS_ALIAS, MSF_SEMA_WITNESS_NESTED, MSF_SEMA_WITNESS_INFERRED,
       MSF_SEMA_WITNESS_RAW, MSF_SEMA_WITNESS_DEFAULT, MSF_SEMA_NWITNESS };

/* `when convert …` words (MsfSemaWhen.words) and results */
enum {
  MSF_SEMA_CV_ALIKE = 1u << 0, MSF_SEMA_CV_SAME = 1u << 1, MSF_SEMA_CV_PAIR = 1u << 2, MSF_SEMA_CV_BOUND = 1u << 3,
  MSF_SEMA_CV_HAVE_OPTIONAL = 1u << 4, MSF_SEMA_CV_WANT_OPTIONAL = 1u << 5, MSF_SEMA_CV_HAVE_PARAMETER = 1u << 6,
  MSF_SEMA_CV_WANT_PARAMETER = 1u << 7, MSF_SEMA_CV_HAVE_NOMINAL = 1u << 8, MSF_SEMA_CV_WANT_NOMINAL = 1u << 9,
  MSF_SEMA_CV_HAVE_FUNCTION = 1u << 10, MSF_SEMA_CV_WANT_FUNCTION = 1u << 11, MSF_SEMA_CV_WANT_TOP = 1u << 12,
  MSF_SEMA_CV_WANT_CONCRETE = 1u << 13, MSF_SEMA_CV_LABELS = 1u << 14, MSF_SEMA_CV_WANT_SEALED = 1u << 15,
  MSF_SEMA_CV_HAVE_BOTTOM = 1u << 16, MSF_SEMA_CV_HAVE_TUPLE = 1u << 17, MSF_SEMA_CV_WANT_TUPLE = 1u << 18,
  MSF_SEMA_CV_SPREAD = 1u << 19, MSF_SEMA_CV_HAVE_NONE = 1u << 20, MSF_SEMA_CV_COVARIANT = 1u << 21,
  MSF_SEMA_CV_OPEN = 1u << 22, MSF_SEMA_CV_WANT_ERASING = 1u << 23, MSF_SEMA_CV_REORDERED = 1u << 24
};

/* Disjoint type classes for AOT 2D `when convert` dispatch (`convert_offs[have * N + want]`). */
typedef enum {
  MSF_SEMA_CVCLS_NOMINAL,
  MSF_SEMA_CVCLS_OPTIONAL,
  MSF_SEMA_CVCLS_OPTIONAL_NONE,
  MSF_SEMA_CVCLS_FUNCTION,
  MSF_SEMA_CVCLS_TUPLE,
  MSF_SEMA_CVCLS_EXISTENTIAL,
  MSF_SEMA_CVCLS_ABSTRACT,
  MSF_SEMA_CVCLS_OTHER,
  MSF_SEMA_NCVCLS
} MsfSemaConvertClass;
/* `elements`: two types as long, each element converting to the other's at its place;
   `adopts`: the want's type reaches the protocol the `none` rule names (`as`); `erases`: the have's
   type conforms to the protocol the want erases (`erases`): yes, else not known */
enum { MSF_SEMA_SAYS_YES, MSF_SEMA_SAYS_NO, MSF_SEMA_SAYS_UNKNOWN, MSF_SEMA_SAYS_UNWRAP, MSF_SEMA_SAYS_REACHES, MSF_SEMA_SAYS_PARTS,
       MSF_SEMA_SAYS_ELEMENTS, MSF_SEMA_SAYS_ADOPTS, MSF_SEMA_SAYS_ERASES, MSF_SEMA_SAYS_REORDER };

/* `when TOPIC WORD… -> RESULT (at PLACE)?` (MsfSemaTables.whens, in the spec's order): the engine's
   decision of the topic, by the first line of it whose words all hold. */
enum { MSF_SEMA_WHEN_CONVERT, MSF_SEMA_WHEN_MISMATCH, MSF_SEMA_NWHEN_TOPICS };
typedef struct {
  uint8_t topic;      /* MSF_SEMA_WHEN_* */
  uint32_t words;     /* the topic's word bits (MSF_SEMA_CV_*, MSF_SEMA_MISMATCH_*) */
  int32_t result;     /* MSF_SEMA_SAYS_* (convert), a diag (mismatch) */
  uint8_t at;         /* mismatch: MSF_SEMA_AT_* */
  uint32_t warning;  /* convert: diagnostic index + 1, or 0 */
  bool cheapest;      /* mismatch: a callee this line says is the call's best, of those none of
                         which takes it, over one another line says */
  uint32_t where, nwhere; /* text: `file:line: the line`, for MSF_WHY */
} MsfSemaWhen;

/* Trailing closures (`trailing`): the node's kids, the first with no label, one of kind
   `labeled` labeled by its leaf in the field `label`. */
typedef struct {
  int16_t node, labeled;
  uint16_t label;
  bool forward; /* SE-0286's forward scan */
} MsfSemaTrailing;

/* What an expression expects (`expects`): in a node of the kind, the expression in field
   `where` (kids: any kid) expects the type the type node in field `from` names, of the same
   node or of the nearest node around of a kind in `around` (MSF_SEMA_KIND; empty: the same); `expr`:
   the type of the expression there. operands: an operand expects the others' type. outer: what
   the node expects itself (the node around it when it is no expression). */
/* An expression that must be of the type its place expects (`converts`): in field `field` of a
   node of the kind; diag when it is not. */
typedef struct {
  int16_t node;
  uint16_t field;
  int16_t diag;
  int16_t unwrap; /* a value of the expected type's optional; -1 none */
  bool kids;      /* `kids`: each kid (an element), not a field's */
  bool last;      /* `last`: the last kid */
  bool alone;     /* `alone`: its only kid (not a word); none when it has more */
  bool operands;  /* `operands`: an apply's two operands, against its operator's candidates */
  bool forced;    /* `forced`: what a chain's step of the kind follows (`x!`), not optional */
  bool ambiguous; /* `ambiguous`: a call whose candidates differ only in their result, none
                     expected */
  bool mixed;     /* `mixed`: a collection's elements, none of whose types takes them all,
                     none expected (`["a", 1]`) */
  int16_t with;   /* only a node with a kid of this kind; -1 any */
  MsfSemaList in;      /* MSF_SEMA_KIND: only a node right under one of these; empty: any */
  MsfSemaList values; /* the kind words of the types it says it of (spellings) */
  MsfSemaList except; /* names of types that convert to each other (spellings) */
  MsfSemaList voids;  /* `void "Void" "()"`: types expected that no plain value converts to */
  uint32_t as, nas;          /* `as "Bool"`: the type expected, whatever the place says; 0 none */
  uint32_t but, nbut;        /* `but "BinaryInteger" d`: a value whose type reaches it: … */
  int16_t but_diag;          /* … reported by d instead ({name} its type); -1 none */
  int16_t throwing; /* `throwing d`: a function whose typed throws differ (`throws(E)` where
                       `throws(E2)` is expected); -1 none */
  int16_t pointer;  /* `pointer InOut "UnsafeMutablePointer"`: an argument of the kind (`&x`) for a
                       parameter of one of the types (spellings in pointers) of one argument: of
                       x's type as its argument; -1 none */
  MsfSemaList pointers;
  MsfSemaList elements; /* `pointer … elements "Array"`: an x of one of these types (one argument) as a
                     pointer of its element (`&a` of `a: [Int32]` where `UnsafePointer<Int32>` is) */
  MsfSemaList readonly; /* `pointer … readonly "UnsafePointer"`: such an x not of the kind (`a`, no `&`)
                     where a pointer of these types is: a pointer of its element too */
  MsfSemaList text;     /* `pointer … text "String" "CChar" …`: a value of the first type where a
                     `readonly` pointer of one of the others, or a raw one, is */
  MsfSemaList dynamic; /* `dynamic "Self" 'class'`: the name, then the kinds of a type whose own
                     initializer's call (`C()`) is no value of a place written that name */
  uint32_t coerce, ncoerce; /* `coerce "Any" d`: an optional where the type is expected: d */
  int16_t coerce_diag;
  int16_t unfit;  /* `operands … unfit d`: an operand of a generic type none of the operator's
                     candidates takes, beside a literal: d (to the literal's type); -1 none */
  uint32_t where, nwhere; /* text: `file:line: the line`, for MSF_WHY */
  bool first;     /* `first`: the first kid (not a word) */
  uint32_t keys, nkeys; /* `keys "AnyHashable"`: of a `mixed with` rule, the type the keys of the
                           pairs take where they have no one type */
  bool uninferred; /* `uninferred`: a call (a step of the kind) whose type parameter nothing
                      tells ({name} the parameter) */
  int16_t unmet;   /* `operands … unmet d`: an operator none of whose candidates takes the operands,
                      some only lacking what their extension requires of a type parameter: d
                      ({name} the operator, {other} the type, {third} the protocol); -1 none */
  bool joined;     /* `joined`: the values of a node that passes on what it expects (`expects … outer`)
                      join in one type: a value that does not convert to the type the first one
                      gave is reported at the first ({other} the first's type, {name} its own) */
  bool anchored;  /* `anchored`: a function value's effect diagnostic is at the `with` kid's word
                     (`=` of `v = f`), not at the value */
  bool contested; /* `contested`: of an `uninferred` rule, a call that more than one candidate
                     takes (their ranking aside) says its first parameter only */
  int16_t arguments; /* `arguments d`: a value of the place's type with other arguments (`B<Int>`
                        where `B<String>` is; `Int?` where `String?`): d instead; -1 none */
  int16_t unless;    /* `unless f`: of an `uninferred` rule, a call of a declaration with fact f says
                        nothing: the call itself tells its parameter; -1 none */
  bool parameters;   /* `parameters`: a type parameter where it is declared (rigid: `T`, `func f<T>`)
                        is as sure as the `values` types: no other type is it */
  int16_t of_node, of_diag; /* `of KeyPath d`: a value of a node of the kind: d instead; -1 none */
  MsfSemaList pairs; /* `pairs "From" "To" …`: ordered implicit conversion pairs at this place */
} MsfSemaConverts;

typedef struct {
  int16_t node;
  bool kids, operands, expr, outer;
  bool elementwise; /* a kid: the same kid of the expression the node's place gives */
  uint16_t where, from;
  MsfSemaList around;
  int16_t with, without; /* only with a kid of kind `with`, not with one of kind `without`; -1 */
  bool alone;            /* only a node of one kid, an expression: that kid (`alone`) */
  MsfSemaList in;             /* only right under a node of these kinds (`in Func`); none: any */
  MsfSemaList in_words;       /* `in K when 'w'…`: parent node has a word kid spelled so; none: any */
  uint32_t match, nmatch; /* `match '~='`: a kid that is an apply matched by the operator (it, the
                             type expected), not converted; 0 none (MsfSemaTables.text) */
  int16_t cast, test;     /* `casts K T`: a kid that is an apply of a node of kind K is a checked
                             cast of the value; one of kind T a test of its type; -1 none */
  uint32_t fallback, nfallback; /* `else "Error"`: fallback type name when `from` field absent; 0 none */
  int16_t differs;        /* `differs d`: an opaque place's values of more than one type; -1 none */
} MsfSemaExpects;

/* A type's kind (`kind`): of a node of the kind, the word of `words` it is declared with
   (spellings); final when a token before it is one of `final`. */
typedef struct {
  int16_t node;
  MsfSemaList words, final;
  MsfSemaList sealed; /* `sealed`: kind words no type inherits a type of */
} MsfSemaKind;

/* What a type may not inherit (`inherits`): a type of a kind in `who` (an extension, of a type of
   those kinds, when `extension`; any when who is empty) that inherits a type of a kind in `what`
   (a final one, when `final`; the name (name, nname) when nname) is reported (`diag`) at its
   name, or past its leading kids of kinds in `past`. */
typedef struct {
  bool extension, final;
  MsfSemaList who, what, past;
  uint32_t name, nname;
  uint16_t diag;
} MsfSemaInherits;

/* Names that come with another (`twins`): each name a node of the kind declares has a twin per
   prefix (spellings), when the node has a kid of kind `when` (-1: always). A twin's type is the
   type that kid names; `value` (one spelling, none: n == 0): the member of that type that holds
   the declaration's value, whose type its arguments not written are made to give; `member`: the
   twin is that member of the type, not the type. */
typedef struct {
  int16_t node, when;
  MsfSemaList prefixes, value, member;
} MsfSemaTwins;

/* A name found nowhere (`unfound`): its leaf a kid of a node of the kind (-1: any) is reported
   by the diag (-1: not), but for the spellings `except`. */
typedef struct {
  int16_t node, diag;
  MsfSemaFlags unless;  /* the flags where it is not reported */
  MsfSemaList except;
  bool modules;    /* reported when the modules are all known (MSF_SEMA_KNOWN_MODULES) */
  int16_t own;     /* `own D`: a name that is the file's own module is D; -1 none */
} MsfSemaUnfound;

/* A type that inherits anything, declared with the word (word, nword), inherits the type
   (name, nname) too (`conforms`). */
typedef struct {
  int16_t node;
  uint32_t word, nword, name, nname;
} MsfSemaConforms;

/* What a conformance requires (`requirements`): the kind word of a protocol (text, ntext), the
   modules whose protocols are checked besides the file's own (spellings), the words that make
   a requirement optional (its fact), the diags: not met, a function's labels differ. */
typedef struct {
  uint32_t kind, nkind;
  MsfSemaList modules, raw; /* raw: the kinds whose first inherited type not of the protocol kind is a
                          raw type, not a supertype */
  MsfSemaFactId optional;      /* the fact; -1 none */
  MsfSemaFactId operator_name; /* the fact of a requirement named as an operator (no labels); -1 */
  MsfSemaFacts unchecked;    /* facts of requirements not checked either (`optional f g`) */
  int16_t not_met, labels_differ; /* -1 none */
  int16_t primary; /* `primary NodeKind`: protocol primary associated type list; -1 none */
  int16_t refine;  /* `refine D`: protocol should be declared to refine Q via `Self == ...`; -1 none */
  int16_t near_miss; /* `nearmiss D`: extension member nearly matches defaulted requirement; -1 none */
  MsfSemaFactId near_miss_but; /* `nearmiss D but F`: skip members with fact F; -1 none */
} MsfSemaRequirements;

/* Protocols whose requirements the compiler meets (`synthesizes`) for types of the kinds
   (spellings): always, when raw (the first inherited type is not of the protocol kind), unless
   raw, unless a node of kind `has` in it has a kid of kind `has_kid`. `members`: only when no
   member's type is known not to conform to the protocol (`membertypes`); `implied`: such a type
   conforms to the protocols without writing them. */
enum { MSF_SEMA_SYNTH_ALWAYS, MSF_SEMA_SYNTH_RAW, MSF_SEMA_SYNTH_NOT_RAW, MSF_SEMA_SYNTH_NOT_HAS };
typedef struct {
  MsfSemaList protocols, kinds, only; /* spellings; only: the requirements it makes (n 0: all) */
  uint8_t when;                  /* MSF_SEMA_SYNTH_* */
  int16_t has, has_kid;          /* MSF_SEMA_SYNTH_NOT_HAS: node kinds */
  bool members, implied;
  MsfSemaFactId with;            /* `with F`: only a type of the file declared with the fact; -1 any */
} MsfSemaSynthesizes;

/* A capability a type of the kinds with type parameters has unless it suppresses it
   (`suppression`): a node of kind `node` spelled with the word (`~Copyable`) in the type's field
   `holder_field` takes it away; a parameter whose bound does is one a member cannot be written as.
   diag: reported at such a member (a stored property, a case's argument). */
typedef struct {
  int16_t node;
  MsfSemaList word, kinds; /* spellings */
  uint16_t holder_field;
  int16_t diag;
} MsfSemaSuppression;

/* The types a type's members have (`membertypes`), for a `members` synthesis: of each member
   (a kid of its kid in field `in`, or a kid's kid) with the facts and none of `but`, the type in
   field `by`; of each node of kind `element` (a case, not in a type in it), each element of the
   tuple type in field `params_field`. A function type conforms to no protocol, a tuple type
   too when `tuples_conform_to_none`; but to those of `structural` (spellings) a tuple conforms as
   its elements do, a function type as MsfSemaTy.concurrent says (`@Sendable`). */
typedef struct {
  MsfSemaFacts facts, but;
  uint16_t in, by, params_field;
  int16_t element; /* -1: no rule */
  bool functions_conform_to_none, tuples_conform_to_none;
  MsfSemaList structural;
  MsfSemaList self_conforming;
} MsfSemaMemberTypes;

/* The raw type of a type of a `requirements … raw` kind (`rawtype`): what its cases are (an
   element with arguments in `params_field`), the protocols it conforms to (spellings), the diags:
   not literal, not RawRepresentable, not Equatable, a case with arguments (-1 none). */
typedef struct {
  int16_t element;     /* -1: no rule */
  uint16_t params_field;
  uint16_t value_field; /* raw-value expression field; UINT16_MAX: none */
  MsfSemaList literal;
  uint32_t equatable, nequatable; /* the protocol's name (MsfSemaTables.text) */
  int16_t not_literal, not_raw, not_equatable, arguments;
} MsfSemaRawType;
/* A call's flag by what its arguments hold (`holds`). */
#define MSF_SEMA_MAX_HOLDS 4
typedef struct {
  uint8_t flag;        /* the flag it sets */
  uint8_t has;         /* a node under the arguments with this flag */
  MsfSemaFlags but;         /* … and none of these */
  bool direct;         /* past a node that stops `has` only when it is an argument itself */
} MsfSemaHolds;

/* A node's effect its expected type does not allow (`effect`): a node of the kinds (a closure)
   with a node under it (not under another of the kinds) of a flag of `has` and none of `but`,
   expected (`expects`, an argument's parameter) to be of a function type with none of the
   words: `diag` at it, {name} that type with `word` (`() throws -> Void`), {other} the type. Bit e
   of MsfSemaTy.effects is the e-th of these: a function type written with one of its `words`, or the
   type of a declaration with one of its `declared` facts. */
#define MSF_SEMA_MAX_EFFECTS 4
_Static_assert(MSF_SEMA_MAX_EFFECTS <= 8, "MSF_SEMA_MAX_EFFECTS fits uint8_t effect bitmasks");
typedef struct {
  MsfSemaList kinds;      /* MSF_SEMA_KIND */
  MsfSemaFlags has, but;
  MsfSemaList words;      /* spellings */
  int16_t diag;
  int16_t placed, otherwise; /* a function value in a place whose `converts` rule reports `placed`
                                has `diag`, in any other `otherwise` (-1: always `diag`) */
  uint32_t word, nword;
  MsfSemaFacts declared;  /* a declaration with one of these facts has the effect (`declared`) */
} MsfSemaEffect;

/* A type used as a value (`typevalue`). */
typedef struct {
  MsfSemaFactId fact;          /* every target has it; -1 no rule */
  MsfSemaList within, unless; /* MSF_SEMA_KIND; unless: `in`, the kinds around it where a value goes */
  int16_t diag;
} MsfSemaTypeValue;

/* A stored property (`stored`). */
typedef struct {
  int16_t node;                 /* a stored property's node; -1 none */
  uint16_t type, value, unless; /* its fields */
} MsfSemaStored;
/* What may change (`standing`, `mutation`). */
enum {
  MSF_SEMA_STANDING_FREE = 0xff,    /* `self` in an initializer: anything goes */
  MSF_SEMA_STANDING_EXPECTED = 0xfd /* a closure's parameter: by the type its closure is expected to
                                 have (a constant unless it has an `inout` word; not known when
                                 none is written) */
};
enum { MSF_SEMA_IMPLICIT_ENCLOSING = 1, MSF_SEMA_IMPLICIT_TWIN = 2, MSF_SEMA_IMPLICIT_NUMBERED = 4 };

/* Facts, flags and checks (`fact`, `context`, `reset`, `check`): a declaration's facts are bits
   (MsfDecl.facts) by the order of the facts; a place's flags, bits by the order each is first
   named. */
typedef struct {
  MsfSemaList spellings; /* a kid of one token spelled so */
  MsfSemaList fields;    /* MSF_SEMA_FIELD: a kid in the field */
  MsfSemaList kinds;     /* MSF_SEMA_KIND: the node is of the kind */
  MsfSemaList before;    /* a word before it spelled so */
  MsfSemaList words;     /* a word of it or before it spelled so */
  int16_t attributed_kind;    /* `attributed Attribute f…`: a kid of this kind whose target has one of `attributed_facts`; -1 none */
  MsfSemaFacts attributed_facts;
  uint16_t in;      /* a word of the kid in this field is one of `ends` (in_ends: ends with one);
                       0: none */
  MsfSemaList ends;
  bool in_ends;
  bool in_tail;     /* … its last words are `ends`, in order */
  bool in_own;      /* … a word of the type itself (not of a type in it; an optional's: what it
                       wraps) is one of `ends` */
  bool in_typed;    /* … the type node's own type is a plain type named in `ends` (no function,
                       tuple, arguments, metatype; with in_optional, at most one optional layer) */
  bool in_optional;
  bool has;         /* a kid or a kid's kid (of the kid in field has_in; 0: of it) has facts */
  MsfSemaFacts has_all, has_none; /* all of these, none of those */
  uint16_t has_in;
  bool last;        /* its last kid (of the kid in field last_in; 0: of it) has all of last_all */
  MsfSemaFacts last_all;
  uint16_t last_in;
  bool operator_name; /* a declaration whose name is an operator */
  bool concurrent;    /* a closure where a function type that may run concurrently is (the solver's) */
  MsfSemaFactId concurrent_given; /* … given so by a declaration (a call's callee) that has this
                                     fact (`by`), that has it not (`unless`: none's too); -1 any */
  bool concurrent_unless;
  bool placed;        /* a closure where a function type is (the solver's; `by`, `unless` as above) */
  MsfSemaList without; /* `placed`, `concurrent`: that function type has none of the effects of
                          these words (known) */
  bool names_target;  /* its first word is the compile target's name (MsfSemaTarget.platform) */
  bool newer, reached; /* the version written after its first word is past the target's version
                          (newer); is the target's or before it (reached) */
  bool against;        /* … compared with `against_version` (`newer "6"`) instead of the target's */
  uint32_t against_version[3];
  MsfSemaList conforms;    /* a declaration whose type says it inherits one of these (`check decls`) */
  MsfSemaFactId conforms_unless; /* … not where a declaration of it with this fact says so; -1 none */
  bool conforms_structural; /* … an optional, a tuple, a generic type's arguments: what they hold
                               too (`structural`) */
  MsfSemaList lacks;       /* a declaration whose type is known not to conform to one of these
                              (`check decls`, `check refs`) */
  MsfSemaFactId lacks_unless; /* … a type declared with this fact not known (`unless`); -1 none */
  MsfSemaList of;          /* it declares or extends a type declared with one of these words */
  MsfSemaList alone;       /* MSF_SEMA_KIND: it is the only kid (not a word) of a node of these */
  MsfSemaList alone_but;   /* MSF_SEMA_KIND: … which is not the first kid of a node of these */
  MsfSemaFacts around;     /* the nearest type declaration or extension around it has all of these */
  MsfSemaFacts inherits;   /* a type declaration or extension of a type that has, or inherits one
                              that has, one of these (one not found: as having them) */
  bool inherits_known;     /* … `known`: only one known to (one not found: not) */
  bool inherits_own;       /* … `own`: only one of its own declarations has it */
  bool inherits_super;     /* … `super 'class'…`: a strict ancestor of one of these kinds has it */
  bool inherits_native;    /* … `native`: an ancestor of another language's module does not count */
  MsfSemaList inherits_kinds;
  MsfSemaFacts but;        /* not when it has one of these (`but g`) */
  uint32_t name, nname; /* its name (`fact NAME …`) in text: what an API asks it by */
} MsfSemaFact;
typedef struct {
  uint8_t flag;
  MsfSemaList kinds;      /* MSF_SEMA_KIND: set under a node of these; n 0: any */
  uint16_t field;    /* only in the kid in this field; 0: any */
  int8_t after;      /* only above the node of this flag; -1: anywhere */
  MsfSemaList except; /* MSF_SEMA_KIND: do not enter these child kinds */
  bool when;         /* only when the node has what `spellings`, `when_kinds`, `of` say */
  MsfSemaList spellings;  /* a kid of one token spelled so */
  MsfSemaList when_kinds; /* MSF_SEMA_KIND: a kid of the kind */
  MsfSemaList of;         /* it declares or extends a type declared with one of the words */
  bool of_generic;   /* … a type with type parameters */
  MsfSemaFacts when_facts; /* … has one of the facts */
  bool kept, kept_unknown; /* a closure that escapes; not known where it goes */
  bool preceded;     /* the node `when` holds for is a kid before the place's own (`guard …`
                        before the statements after it), not the node set under */
  uint16_t version_fact; /* 1-based fact of a version child; 0 none */
  uint16_t version_field; /* start at this child field, 0 starts at the matched node */
  int16_t version_via; /* look in children with this fact, -1 checks the start's children */
} MsfSemaContext;
typedef struct {
  MsfSemaList kinds;   /* MSF_SEMA_KIND */
  MsfSemaFlags once;  /* or: once one of these flags is set */
  MsfSemaFlags flags; /* the flags that stop there */
} MsfSemaReset;
typedef struct {
  MsfSemaFlags flags;           /* all set */
  MsfSemaFacts facts;           /* the subject has all of these */
  MsfSemaFacts but;             /* … and none of these */
  MsfSemaFlags inside, outside; /* flags whose node holds the target's declaration; does not */
  MsfSemaFlags first;           /* flags in whose node no reference to the target is before it */
  bool at_target;               /* at the target's declaration, once (`at target`) */
  int16_t diag;            /* -1: none */
  int8_t at;               /* the flag at whose node it is reported; -1: at the name */
  int8_t other;            /* {other}: what the flag's node declares; -1: none; -2: the
                              declaration's own (other_kind); -3: its type (`other type`) */
  bool other_kind;         /* … its type's kind word */
  uint16_t other_text;     /* {other}: the text of the declaration's kid in this field; 0 none */
  uint16_t at_end;         /* at the last token of the declaration's kid in this field; 0 none */
  bool elsewhere;          /* every target in another file of the module */
  uint8_t use;             /* `check decls`: MSF_SEMA_USE_* the declaration's references show */
  bool final;              /* `check calls`: the call is its chain's last step (gives its value) */
  bool unit;               /* `check calls`: the call's solved result type is the empty tuple */
  bool nonunit;            /* `check calls`: solved result is non-unit, non-optional-unit, non-bottom, non-foreign */
  bool unconsumed;         /* `check calls`: call value is not consumed by an enclosing expression, return body, or builder */
  bool member;             /* every target a type's member */
  bool top;                /* every target an outermost (file/module-level) declaration */
  bool other_base;         /* `other`: after a dot, on what is not `self` (`o.n`) */
  bool labels;             /* {name}: a function's with its labels (`f()`) */
  MsfSemaList at_word;          /* at the declaration's first word spelled so (`at word 'public'`) */
  bool together;           /* `check decls`: every declaration its maker makes (`var a, b`) has
                              the `use` too */
  bool alone;              /* `check decls`: its maker makes it only (`let a = 1`, not `let a = 1, b = 2`) */
  uint16_t field;          /* `check levels`: the narrowest is under the kid in this field; 0 any */
  bool written;            /* `check levels`: the node has a level of its own */
  bool inferred;           /* `check levels`: from its declaration's type, none of the fields */
  bool script;              /* the file is a script's (MSF_SEMA_SCRIPT) */
  bool strict;              /* concurrency is checked completely (MSF_SEMA_STRICT) */
  bool enforced;            /* strict checks are enforced as errors (MSF_SEMA_ENFORCED) */
  bool changed, unchanged;  /* `check refs`: a write changes the reference (`n += 1`); surely none does */
  bool enclosing;           /* the type its target is a member of is around it */
  int8_t third_path;        /* {third}: the path (`C.N`) of the type the flag's node declares; -1 */
  bool name_needed, third_level; /* `check levels`: {name} the needed level's word, {third} its own */
  bool name_used; /* `check levels`: {name} the level of what it uses, its own word (`fileprivate`) */
  bool third_said; /* {third}: what the target's declaration says (`said`) */
  bool through;   /* `check writes`: the written value is the subject's through a member of it */
  bool subscripted; /* `check writes`: the written value itself is a subscript (`a[i] = x`) */
  bool implicit;  /* every target an implicit declaration (`self`, `$0`) */
  bool on, whole, reaching; /* `check cycles`: an edge on a cycle; a type on one; one reaching one */
  bool closed;              /* `check decls`: all imports are known (b->closed) */
  uint8_t relates;          /* `check calls`: MSF_SEMA_RELATES_* bits that all hold */
  bool types;               /* {name}, {other}: those two types */
  uint32_t where, nwhere; /* text: `file:line: check … / the clause`, for MSF_WHY */
} MsfSemaClause;
/* MsfSemaClause.relates, of the types of a call's first two arguments whose parameters are a type
   parameter or a metatype (`T`, `U.Type`: the type a `B.self` is): the second is the first
   (`alike`); its declaration inherits the first's, the first's arguments none or type parameters
   (`sub`); the first's inherits the second's, which has no arguments (`super`) */
enum { MSF_SEMA_RELATES_ALIKE = 1, MSF_SEMA_RELATES_SUB = 2, MSF_SEMA_RELATES_SUPER = 4 };
enum { MSF_SEMA_CHECK_CALLS, MSF_SEMA_CHECK_REFS, MSF_SEMA_CHECK_DECLS, MSF_SEMA_CHECK_USES,
       MSF_SEMA_CHECK_NODES, /* every node with the facts (one that declares no name: a subscript) */
       MSF_SEMA_CHECK_LEVELS, /* a node and the levels of the types under its fields (`levels`) */
       MSF_SEMA_CHECK_WRITES, /* what a write changes, each on its way (`writes`) */
       MSF_SEMA_CHECK_CYCLES, /* the types of a relation on a cycle, or reaching one (`relation`) */
       MSF_SEMA_NCHECK_SUBJECTS };
/* Implicit initializers (`memberwise`): of a type of `kinds` with none of its own, one taking its
   stored properties (fact `stored`, none of `but`; not with all of `skip`), with a default
   with all of a `defaults` line's; not known with one of `unless`. `empty` kinds: `init()`.
   `alongside` kinds: `init()` too, beside the one taking the properties, when all have a default. */
#define MSF_SEMA_MAX_DEFAULT_LINES 4
typedef struct {
  MsfSemaList kinds, empty, alongside; /* spellings; kinds.n 0: no rule */
  MsfSemaFactId stored;
  MsfSemaFacts but, unless, skip;
  MsfSemaFacts defaults[MSF_SEMA_MAX_DEFAULT_LINES];
  uint8_t ndefaults;
  int16_t diag;          /* none of several takes the call */
  int16_t redeclared;    /* `redeclared d`: an extension's initializer taking what it takes; -1 none */
  int16_t redeclared_empty; /* `redeclared d e`: e, an extension's `init()` where it has one; -1 */
} MsfSemaMemberwise;

/* {other} of `check`: MsfSemaClause.other */
enum { MSF_SEMA_OTHER_NONE = -1, MSF_SEMA_OTHER_KIND = -2, MSF_SEMA_OTHER_TYPE = -3,
       MSF_SEMA_OTHER_SAID = -4, MSF_SEMA_OTHER_LEVEL = -5, MSF_SEMA_OTHER_NEEDED = -6,
       MSF_SEMA_OTHER_USES = -7, MSF_SEMA_OTHER_OWNER = -8, MSF_SEMA_OTHER_VERSION = -9,
       MSF_SEMA_OTHER_TARGET = -10 };
#define MSF_SEMA_MAX_LEVELS 8
#define MSF_SEMA_MAX_LEVEL_FIELDS 4
typedef struct {
  uint8_t n;                         /* narrowest first; 0: no `levels` rule */
  MsfSemaFactId fact[MSF_SEMA_MAX_LEVELS]; /* past n: -1 */
  uint32_t word[MSF_SEMA_MAX_LEVELS], nword[MSF_SEMA_MAX_LEVELS]; /* text */
  uint32_t uses[MSF_SEMA_MAX_LEVELS], nuses[MSF_SEMA_MAX_LEVELS];
  int8_t like[MSF_SEMA_MAX_LEVELS];        /* each one's, compared (`like`): itself or another;
                                              past n: itself */
  int8_t default_;                   /* the level of a declaration with none */
  MsfSemaFacts but;                       /* with one: its narrowest is its setter's */
  int8_t outer_from, outer_to;       /* `outermost`: -1 none */
  uint32_t outer_word, nouter_word;
  MsfSemaList around;       /* MSF_SEMA_KIND: with no level of its own, the type around it's (`case a(T)`) */
  MsfSemaList around_words; /* … a member of a type declared with one of these (a requirement) */
} MsfSemaLevels;
/* `succeeds Cast 'as' '?' reports d`: a node of the kind whose word kids are all of `words`,
   whose value (the other operand of the apply it is in) surely converts to its type: d */
#define MSF_SEMA_MAX_SUCCEEDS 4
typedef struct {
  int16_t node;
  MsfSemaList words;
  int16_t diag;
  bool unwrap;
} MsfSemaSucceeds;
#define MSF_SEMA_MAX_CHECKS 256
_Static_assert(MSF_SEMA_MAX_CHECKS % 64 == 0, "MSF_SEMA_MAX_CHECKS fits 64-bit bitset words");
typedef struct {
  uint8_t subject;            /* MSF_SEMA_CHECK_* */
  uint8_t relation;           /* `check cycles`: MsfSemaTables.relations */
  MsfSemaFacts facts, but;         /* all of facts, none of but */
  MsfSemaList owner_of;            /* every target a member of a type of one of these kind words */
  int16_t level_kind;         /* `check levels`: the kind of a type named; -1 none */
  uint16_t level_fields[MSF_SEMA_MAX_LEVEL_FIELDS]; /* … under the kids in these fields */
  uint8_t nlevel_fields;
  uint8_t level_each;         /* … bit f: field f's kids each an entity (`params each`): the
                                 narrowest of the first alike of them */
  MsfSemaList named;               /* `named "f"`: every target of one of these names; empty: any */
  MsfSemaList kinds;               /* `kinds 'class'`: its clauses' type relations (`alike`, `sub`,
                                 `super`) hold between types declared with one of these words */
  uint32_t clauses, nclauses; /* MsfSemaTables.clauses */
} MsfSemaCheck;

/* A declaration's type (MsfSemaTables.typeds): how, and from which field. */
enum { MSF_SEMA_TYPED_TYPE, MSF_SEMA_TYPED_EXPR, MSF_SEMA_TYPED_ITSELF, MSF_SEMA_TYPED_ENCLOSING, MSF_SEMA_TYPED_NAMED,
       MSF_SEMA_TYPED_MATCHED, MSF_SEMA_TYPED_SELF, MSF_SEMA_TYPED_DECLARED };
/* `rank`'s words (MsfSemaTables.rank). */
enum { MSF_SEMA_RANK_LABELS = 2, MSF_SEMA_RANK_RESULTS = 16 };
/* `rank by …`'s measures of a candidate (the fewer, the better). */
enum { MSF_SEMA_BY_UNKNOWN, MSF_SEMA_BY_PLAIN, MSF_SEMA_BY_EXACT, MSF_SEMA_BY_LITERAL, MSF_SEMA_BY_UNAPPLIED, MSF_SEMA_BY_SPECIALIZED,
       MSF_SEMA_BY_OMITTED, MSF_SEMA_BY_AVOIDED, MSF_SEMA_BY_UNMET, MSF_SEMA_BY_SHADOWED, MSF_SEMA_BY_EFFECTFUL,
       MSF_SEMA_BY_LEVEL, MSF_SEMA_BY_UNINFERRED, MSF_SEMA_BY_INTERCONVERTED, MSF_SEMA_BY_VARIADIC,
       MSF_SEMA_BY_DIRECT_INIT, MSF_SEMA_BY_UNBOUND, MSF_SEMA_BY_NARROWED, MSF_SEMA_BY_OPTIONAL_RESULT,
       MSF_SEMA_BY_DISFAVORED, MSF_SEMA_NBY };
/* `rank when <measure> …`: solver-state activation gates per measure. */
enum {
  MSF_SEMA_RANK_WHEN_FORCED = 1 << 0,      /* active only when choice is forced */
  MSF_SEMA_RANK_WHEN_SETTLED = 1 << 1,     /* active when forced or neither candidate has `unknown` args */
  MSF_SEMA_RANK_WHEN_INDEPENDENT = 1 << 2, /* deferred when result feeds a pending choice of distinct decls */
  MSF_SEMA_RANK_WHEN_EXCEPT_NONE = 1 << 3  /* `none` sub-count compares immediately even before `forced` */
};
/* `rank specialized …`: sub-criteria order inside `specialized`. */
enum {
  MSF_SEMA_SPEC_NON_DEFAULT,  /* non-extension member / requirement over protocol extension default (unless witnessed) */
  MSF_SEMA_SPEC_OWNER,        /* owner reachability (`Array` over `Collection`, refining protocol over base) */
  MSF_SEMA_SPEC_REQUIREMENTS, /* contextual `where` requirement count on the same owner */
  MSF_SEMA_SPEC_CONDITIONS,   /* own generic parameter bound subsumption (`<T: Comparable>` over `<T>`) */
  MSF_SEMA_SPEC_PARAMETERS,   /* structural parameter signature subsumption (`[Int]` over `[T]`) */
  MSF_SEMA_NSPEC
};
/* `rank shadowed …`: shadowing policy flags. */
enum {
  MSF_SEMA_SHADOW_MODULE = 1 << 0,            /* current module hides imported declaration of alike signature */
  MSF_SEMA_SHADOW_UNLESS_UNWITNESSED = 1 << 1 /* protocol extension default does not hide unwitnessed requirement */
};
/* `force …`: solver forcing phases (`MSF_SEMA_FORCE_*`), in spec order. */
enum {
  MSF_SEMA_FORCE_KNOWN_ELEMENT,
  MSF_SEMA_FORCE_DECLARATION_LITERAL,
  MSF_SEMA_FORCE_INNERMOST_CHOICE,
  MSF_SEMA_FORCE_LITERAL_DEFAULT,
  MSF_SEMA_FORCE_ANY_CHOICE,
  MSF_SEMA_FORCE_NON_WAITING_LITERALS,
  MSF_SEMA_FORCE_WAITING_LITERALS,
  MSF_SEMA_NFORCE
};

typedef struct {
  int16_t node;
  uint8_t how;     /* MSF_SEMA_TYPED_* */
  uint16_t field;  /* TYPE, EXPR: the field */
  bool calls;      /* a function: its call has the type */
  bool unwraps;    /* one optional less */
  bool parameter;  /* a type parameter: a type it names in its scopes is its own type */
  uint16_t bound;  /* ITSELF: the field whose first type is its constraint (`bound`); 0 none */
  uint32_t element, nelement; /* EXPR: what its type has for the parameter of this name (text);
                                 nelement 0: the type itself. NAMED: the type's name */
  MsfSemaFactId optional; /* `optional f`: with fact f, one optional more; -1 none */
  bool referred;     /* EXPR of the name itself (`referred`: what it refers to) */
  uint16_t default_field; /* `default f`: its declared default, the type in that field; 0 none */
  bool share;        /* TYPE: a node lacking its field shares a later sibling's (`var x, y: Int`) */
  uint16_t share_without; /* `share without f`: sharing stops at any node having field f; 0 none */
} MsfSemaTyped;

/* What a type node names: its first or last kid's type, or names[kids - 1]; FUNCTION: a
   function's type, its parameters' and result's (`(Int) throws -> Int`); EACH: each of its kids'
   types, no one type (`A & B`: an alias of it is both; a type inheriting it inherits both). */
enum { MSF_SEMA_TYPE_FIRST, MSF_SEMA_TYPE_LAST, MSF_SEMA_TYPE_NAMED, MSF_SEMA_TYPE_FUNCTION, MSF_SEMA_TYPE_EACH, MSF_SEMA_TYPE_NONE };
typedef struct {
  int16_t node;
  uint8_t how;
  MsfSemaList names; /* MSF_SEMA_TYPE_NAMED: (text, length) pairs in spellings, by number of kids */
  uint32_t unwritten_arrow, nunwritten_arrow;
  uint32_t unwritten_result, nunwritten_result;
  int16_t params; /* FUNCTION: a closure head's, its parameters' kind; -1 */
  MsfSemaList marks;    /* FUNCTION: words written before a parameter's type that are part of its type
                      (`inout`) */
  MsfSemaList words;    /* FUNCTION: words written before a parameter's type kept in its shape
                      (`borrowing`, `consuming`), not compared by `marks` */
  MsfSemaList optional; /* words of it that make it one optional more (`as?`) */
  MsfSemaList coerces;  /* `coerces 'as'`: with only these words, an apply's operand converts to its
                      type (`x as T`; not `as?`, `as!`) */
  MsfSemaList pack;     /* words that make the type node's type a parameter pack (`each`,
                       `repeat`: MsfSemaTy.pack) */
  MsfSemaList opaque;   /* words that make it a type the declaration hides (`some`: MsfSemaTy.opaque) */
  MsfSemaList test;     /* `test 'is' "Bool"`: with this word, a value of the named type (`x is T`) */
  int16_t concurrent;   /* `concurrent Attribute 'Sendable'`: with a kid of this kind spelled one of
                           concurrent_words, a function type whose value may run concurrently
                           (MsfSemaTy.concurrent); -1 none */
  MsfSemaFactId isolated_fact; /* `isolated FACT`: with another kid of that kind whose target has
                                  this fact, isolated to it (MsfSemaTy.isolated); -1 none */
  MsfSemaList concurrent_words;
  MsfSemaList convention_words; /* `convention 'convention' 'c' 'block' 'thin'`: [0]=attr name, [1..]=convention kinds */
  uint32_t test_type, ntest_type; /* text */
  MsfSemaList inert;    /* EACH: names of kids that add nothing to the type (`Sendable`) */
} MsfSemaTypeOf;

/* A tuple (`tuple`): a node of the kind whose kids are its elements; a kid of kind `element` one
   with its label in field `label` and its value (a type) in field `value` (0: its other kid); a
   kid of the node in field `label` the label of the one after it. */
typedef struct {
  int16_t node, element; /* element: -1 none */
  uint16_t label, value;
} MsfSemaTupleOf;

/* A literal: a node kind (token_kind -1) or a token kind (node -1), and its type's name. */
typedef struct {
  int16_t node, token_kind;
  uint32_t text, ntext;
  MsfSemaList fallbacks; /* ordered fallback default types tried when a member is not on the primary */
  int16_t with; /* only a node with a kid of this node kind; -1 any */
  bool contextual; /* the type its place expects, when known */
  bool coerced;    /* `coerced`: a type of `as` called with it alone, unlabeled: of that type */
  bool elements;   /* a collection: its kids' type its arguments; they expect its expected's */
  MsfSemaList element_names; /* `elements "Key" "Value"`: the associated types of an `as` protocol
                               its kids expect, one per argument (spellings); empty none */
  MsfSemaList as;       /* the protocols a type it may be of conforms to, one of them (spellings) */
  MsfSemaList inits;    /* `inits "integerLiteral"`: per protocol of `as`, the label of the
                           initializer it makes the value with (`init(integerLiteral:)`) */
  uint8_t single[4]; /* the protocols after as's first: MSF_SEMA_SINGLE_*, what its text must be one of */
  uint32_t of, nof;  /* `of "Substring"`: its type's one argument (`Regex<Substring>`); 0 none */
  int16_t capture;   /* `captures K`: the node kind whose nodes inside add elements to the argument
                        (a tuple of it and them); -1 none */
  uint16_t capture_label; /* `labeled F`: a capture's kid in the field is its label; 0 none */
  MsfSemaList capture_maybe;   /* `maybe A, B` (MSF_SEMA_KIND): a capture inside one of these may take no part */
  uint16_t capture_closed; /* `closed F`: a capture with no kid in the field makes the type not known;
                              0 none */
  int16_t with_token; /* only a node with a kid of this token kind (`with int_lit`); -1 any */
  int16_t text_kind, text_escape; /* `text K F`: its text's token kind, the form of an escape (one
                                     scalar, the token's value); -1 none */
  MsfSemaList spelled; /* `spelled 'true' 'false'`: only a token spelled one of these; empty any */
  MsfSemaList values;  /* `values "1" "0"`: per spelling of `spelled`, the literal's value, a whole
                          number in decimal (MsfSemaLiteralValue); empty none */
  bool negates;   /* `negates`: its value the negation of its token kid's */
  MsfSemaList digits;  /* `digits "_"`: the separator dropped from a number's text (n 0: not a number) */
  MsfSemaList radix;   /* `radix "0x" "16" …`: pairs of a prefix and its base (spellings) */
  int16_t margin_kind; /* `margin K F "\\"`: a text whose begin token, of kind K, has flag F, */
  uint32_t margin_flags; /* loses its margin; -1 none */
  MsfSemaList continuation;   /* … a line ending in this is joined to the next; a second spelling: as
                            many of it after the first as the begin token's value (a raw text's
                            delimiter: `\#`) */
} MsfSemaLiteral;

/* `literal … as A B C single grapheme scalar`: B only for a text of one grapheme, C of one
   scalar (a text not surely more: as one) */
enum { MSF_SEMA_SINGLE_ANY, MSF_SEMA_SINGLE_GRAPHEME, MSF_SEMA_SINGLE_SCALAR };

/* `write …`: the marks a message writes a type and a name with its labels with (spellings), by
   word: optional; metatype; arguments open, between, close; sugared open, between, close;
   existential; list open, between, close; label; result; unlabeled; compound open, after,
   close; quoted open, close; numbered; items; variadic (the word after a function's parameter
   that takes many); aka open, close (around the type a type written by another name is, after
   the message's quotes: ` (aka 'Int')`). */
enum {
  MSF_SEMA_MARK_OPTIONAL, MSF_SEMA_MARK_METATYPE,
  MSF_SEMA_MARK_ARGUMENTS_OPEN, MSF_SEMA_MARK_ARGUMENTS_BETWEEN, MSF_SEMA_MARK_ARGUMENTS_CLOSE,
  MSF_SEMA_MARK_SUGARED_OPEN, MSF_SEMA_MARK_SUGARED_BETWEEN, MSF_SEMA_MARK_SUGARED_CLOSE,
  MSF_SEMA_MARK_EXISTENTIAL,
  MSF_SEMA_MARK_LIST_OPEN, MSF_SEMA_MARK_LIST_BETWEEN, MSF_SEMA_MARK_LIST_CLOSE,
  MSF_SEMA_MARK_LABEL, MSF_SEMA_MARK_RESULT, MSF_SEMA_MARK_UNLABELED,
  MSF_SEMA_MARK_COMPOUND_OPEN, MSF_SEMA_MARK_COMPOUND_AFTER, MSF_SEMA_MARK_COMPOUND_CLOSE,
  MSF_SEMA_MARK_QUOTED_OPEN, MSF_SEMA_MARK_QUOTED_CLOSE, MSF_SEMA_MARK_NUMBERED, MSF_SEMA_MARK_ITEMS,
  MSF_SEMA_MARK_VARIADIC, MSF_SEMA_MARK_AKA_OPEN, MSF_SEMA_MARK_AKA_CLOSE,
  MSF_SEMA_MARK_OPAQUE, /* before a type a declaration hides (`some `); none: as existential */
  MSF_SEMA_MARK_CONVENTION_ATTR, MSF_SEMA_MARK_CONVENTION_OPEN, MSF_SEMA_MARK_CONVENTION_CLOSE,
  MSF_SEMA_MARK_PACK, MSF_SEMA_MARK_PACK_EXPANSION,
  MSF_SEMA_NMARKS
};

/* A step of a chain: a member (its name in field), a call, an unwrap; trailing closures: a
   call, or, right after a call, part of it. */
enum { MSF_SEMA_STEP_MEMBER, MSF_SEMA_STEP_CALL, MSF_SEMA_STEP_UNWRAP, MSF_SEMA_STEP_OPERATOR, MSF_SEMA_STEP_TRAILING,
       MSF_SEMA_STEP_CHAIN, MSF_SEMA_STEP_SUBSCRIPT, MSF_SEMA_NSTEP_HOW };
typedef struct {
  int16_t node;
  uint8_t how;
  uint16_t field; /* MSF_SEMA_STEP_MEMBER: the field of the name */
  int16_t no_member, type_no_member; /* MSF_SEMA_STEP_MEMBER: the diags of a member no type has, on
                                        a value and on a type; -1 none */
  MsfSemaFactId unless;                   /* MSF_SEMA_STEP_MEMBER: a fact of a type's declaration: not
                                        reported on it; -1 */
  MsfSemaList except;                     /* spellings not reported */
  MsfSemaList itself;                     /* MSF_SEMA_STEP_MEMBER: names that are what is before (`.self`) */
  int16_t unwrap;                    /* MSF_SEMA_STEP_MEMBER: a member of what an optional wraps, on the
                                        optional (`unwrap d`); -1 none */
  int16_t curried;                   /* MSF_SEMA_STEP_MEMBER: a fact of a member's declaration: named
                                        through its type, it is a function of the type's value
                                        (`curried f`); -1 none */
  MsfSemaFactId onvalue;                  /* `onvalue g d`: a member of the fact named on a value … */
  int16_t onvalue_diag;              /* … d at its name; -1 none */
  int16_t curried_unfit;             /* … the diag of that function not converting to its place
                                        (`curried f unfit d`); -1 none */
  uint32_t name, nname;              /* MSF_SEMA_STEP_SUBSCRIPT: the members' name (`subscript`);
                                        MSF_SEMA_STEP_CALL: a value's member called when it is no
                                        function (`callAsFunction`); nname 0 none */
  int16_t dynamic_literal;           /* MSF_SEMA_STEP_MEMBER: `dynamic K "l"`: the node kind of the
                                        literal a member no type has is, as an argument of its
                                        subscript; -1 none */
  uint32_t dynamic_label, ndynamic_label; /* … the argument's label (text) */
  int16_t dynamic_diag;              /* … the diag of a name the key path's root has not; -1 none */
  bool dynamic_paths;                /* … `paths`: a key path one whose root has the name, before
                                        those taking the literal */
} MsfSemaStep;

/* How a declaration is used, by what its references do (`check decls … unused unread
   unwritten`): none refers to it; some write it, none reads it (nor may); some read it, none
   writes it (nor may). A reference that may write (a member assigned, a method not known not to
   change it, `&x`) is neither. */
enum { MSF_SEMA_USE_UNUSED = 1, MSF_SEMA_USE_UNREAD = 2, MSF_SEMA_USE_UNWRITTEN = 4 };

/* Initializers (`initializers`): facts, the kind words of classes, the word they are named by,
   diags. */
typedef struct {
  MsfSemaFactId init, convenience, required, override_; /* facts; init -1: no rule */
  MsfSemaList kinds;                                  /* spellings */
  uint32_t call_member, ncall_member;            /* text: the initializers' name */
  int16_t override_needed, required_missing;
  int16_t required_override; /* `required d`: an override of a required one, not required */
  uint8_t missing_at; /* `at end`, `at next_line`: where a required one missing is (MSF_SEMA_PLACE_*) */
} MsfSemaInitializers;
enum { MSF_SEMA_PLACE_END, MSF_SEMA_PLACE_NEXT_LINE };

/* What a class's initializers call (`init_calls`; the initializers and the classes are those of
   `initializers`): the superclass's initializer, another of its own. */
typedef struct {
  MsfSemaFactId throws;                        /* fact: a superclass's initializer that throws; -1: no rule */
  uint32_t super_base, nsuper_base;       /* text: `super.init` */
  uint32_t delegate_base, ndelegate_base; /* text: `self.init` */
  int16_t super_throws;                   /* an initializer that calls none of a throwing one */
  int16_t delegates;                      /* a designated one of a class that calls its own */
} MsfSemaInitCalls;


/* A member that overrides a superclass's without saying so (`overrides`): a declaration of a type
   of the kind words with fact `overridable` (none of `but`) that matches one of a superclass's
   (the same name, parameters and type; both with each fact of `agree`, or neither) and lacks
   fact `override_`. */
typedef struct {
  MsfSemaList kinds;        /* spellings: the kind words of the classes */
  MsfSemaFactId override_;  /* the fact that says it overrides; -1: no rule */
  MsfSemaFactId overridable; /* the fact of a member that may override or be overridden */
  MsfSemaFacts but, agree, only;
  int16_t diag;        /* reported at the member's name */
  MsfSemaFacts records; /* `records`: the members whose overridden one is kept (MsfSemaResult.overrides) */
  MsfSemaFacts untyped; /* `untyped`: members that match without their type (an initializer) */
  MsfSemaFacts covariant; /* `covariant`: members (both) whose type may be the other's narrowed: a
                             subclass of it, or what its optional wraps (`-> Int` for `-> Int?`) */
} MsfSemaOverrides;

/* A precompiled rule chain index by bounded integer key (AST node kind, token kind, subject
   kind, step/writes how, when topic): first[key] is the first matching rule's index (-1 none),
   next[rule] is the next matching rule's index in declaration order (-1 none). */
typedef struct {
  const int32_t *first;
  uint32_t nfirst;
  const int32_t *next;
  uint32_t nnext;
} MsfSemaChainIndex;

static inline int32_t msf_sema_chain_first(const MsfSemaChainIndex *index, int32_t key) {
  return key >= 0 && (uint32_t)key < index->nfirst ? index->first[key] : -1;
}

/* Precompiled boolean requirement bits for `MsfSemaClause` (`clause_req_bits[i]`). */
enum {
  MSF_SEMA_CLREQ_ALONE       = 1u << 0,
  MSF_SEMA_CLREQ_CLOSED      = 1u << 1,
  MSF_SEMA_CLREQ_SCRIPT      = 1u << 2,
  MSF_SEMA_CLREQ_STRICT      = 1u << 3,
  MSF_SEMA_CLREQ_ENFORCED    = 1u << 4,
  MSF_SEMA_CLREQ_CHANGED     = 1u << 5,
  MSF_SEMA_CLREQ_UNCHANGED   = 1u << 6,
  MSF_SEMA_CLREQ_FINAL       = 1u << 7,
  MSF_SEMA_CLREQ_ELSEWHERE   = 1u << 8,
  MSF_SEMA_CLREQ_MEMBER      = 1u << 9,
  MSF_SEMA_CLREQ_TOP         = 1u << 10,
  MSF_SEMA_CLREQ_OTHER_BASE  = 1u << 11,
  MSF_SEMA_CLREQ_THROUGH     = 1u << 12,
  MSF_SEMA_CLREQ_SUBSCRIPTED = 1u << 13,
  MSF_SEMA_CLREQ_IMPLICIT    = 1u << 14,
  MSF_SEMA_CLREQ_WRITTEN     = 1u << 15,
  MSF_SEMA_CLREQ_INFERRED    = 1u << 16,
  MSF_SEMA_CLREQ_UNIT        = 1u << 17,
  MSF_SEMA_CLREQ_NONUNIT     = 1u << 18,
  MSF_SEMA_CLREQ_UNCONSUMED  = 1u << 19,
};

#define MSF_SEMA_SEL_WORDS 3
#define MSF_SEMA_VOCAB_NONE UINT16_MAX

/* Precompiled active-predicate mask for `MsfSemaFact` (`fact_op_bits[f]`). */
enum {
  MSF_SEMA_FOP_KINDS        = 1u << 0,
  MSF_SEMA_FOP_BLOCKED_TYPE = 1u << 1,
  MSF_SEMA_FOP_TARGET       = 1u << 2,
  MSF_SEMA_FOP_AROUND       = 1u << 3,
  MSF_SEMA_FOP_INHERITS     = 1u << 4,
  MSF_SEMA_FOP_ATTRIBUTED   = 1u << 5,
  MSF_SEMA_FOP_PLACED       = 1u << 6,
  MSF_SEMA_FOP_ALONE        = 1u << 7,
  MSF_SEMA_FOP_OF           = 1u << 8,
  MSF_SEMA_FOP_SPELLINGS    = 1u << 9,
  MSF_SEMA_FOP_FIELDS       = 1u << 10,
  MSF_SEMA_FOP_BEFORE       = 1u << 11,
  MSF_SEMA_FOP_WORDS        = 1u << 12,
  MSF_SEMA_FOP_IN           = 1u << 13,
  MSF_SEMA_FOP_LAST         = 1u << 14,
  MSF_SEMA_FOP_HAS          = 1u << 15,
  MSF_SEMA_FOP_BUT          = 1u << 16,
  MSF_SEMA_FOP_OTHERS_MASK  = MSF_SEMA_FOP_AROUND | MSF_SEMA_FOP_INHERITS |
                              MSF_SEMA_FOP_ATTRIBUTED | MSF_SEMA_FOP_PLACED |
                              MSF_SEMA_FOP_ALONE | MSF_SEMA_FOP_OF |
                              MSF_SEMA_FOP_SPELLINGS | MSF_SEMA_FOP_FIELDS |
                              MSF_SEMA_FOP_BEFORE | MSF_SEMA_FOP_WORDS |
                              MSF_SEMA_FOP_IN | MSF_SEMA_FOP_LAST | MSF_SEMA_FOP_HAS,
};

/* Precompiled AST node-kind membership flags (`node_kind_flags[kind]`). */
enum {
  MSF_SEMA_NK_CHAIN             = 1u << 0,
  MSF_SEMA_NK_APPLY             = 1u << 1,
  MSF_SEMA_NK_APPLY_LITERAL     = 1u << 2,
  MSF_SEMA_NK_CONTEXTUAL        = 1u << 3,
  MSF_SEMA_NK_OPTIONAL          = 1u << 4,
  MSF_SEMA_NK_IMPLICIT_OPT      = 1u << 5,
  MSF_SEMA_NK_METATYPE          = 1u << 6,
  MSF_SEMA_NK_ARGUMENTS         = 1u << 7,
  MSF_SEMA_NK_THROUGH           = 1u << 8,
  MSF_SEMA_NK_THROUGH_EXPR      = 1u << 9,
  MSF_SEMA_NK_THROUGH_OPT       = 1u << 10,
  MSF_SEMA_NK_CLOSURE           = 1u << 11,
  MSF_SEMA_NK_BOUND             = 1u << 12,
  MSF_SEMA_NK_EQUATE            = 1u << 13,
  MSF_SEMA_NK_TYPEDTHROW        = 1u << 14,
  MSF_SEMA_NK_THROUGH_PACK_ELEM = 1u << 15,
  MSF_SEMA_NK_THROUGH_PACK_EXP  = 1u << 16,
  MSF_SEMA_NK_TYPEDTHROW_EXCEPT = 1u << 17,
  MSF_SEMA_NK_TUPLE             = 1u << 18,
  MSF_SEMA_NK_LITERAL           = 1u << 19,
  MSF_SEMA_NK_KEYPATH           = 1u << 20,
  MSF_SEMA_NK_OUTER             = 1u << 21,
  MSF_SEMA_NK_OUTER_ALONE       = 1u << 22,
  MSF_SEMA_NK_OUTER_BRANCH      = 1u << 23,
  MSF_SEMA_NK_BINDING_MATCHED   = 1u << 24,
  MSF_SEMA_NK_SKIP_WHOLE        = 1u << 25,
  MSF_SEMA_NK_THROWS_VALUE      = 1u << 26,
  MSF_SEMA_NK_ATTRIBUTED        = 1u << 27,
  MSF_SEMA_NK_WRITES_ARGUMENT   = 1u << 28,
  MSF_SEMA_NK_SKIP_DEEP         = 1u << 29,
};

static inline bool msf_sema_node_has(const uint32_t *flags, uint32_t nflags, int32_t kind,
                                     uint32_t mask) {
  return kind >= 0 && (uint32_t)kind < nflags && (flags[kind] & mask) != 0;
}

typedef struct {
  const char *name;      /* the generator's label, read by nothing: the .scope file's path, in
                            memory and in the generated tables alike */
  uint16_t names_kind;   /* the token kind that is a name */
  int16_t names_quoted;  /* its form whose first and last byte are quotes; -1 none */
  int16_t names_declared; /* a token kind that is a name where declared, a reference only
                             in the spellings names_refer; -1 none */
  MsfSemaList names_refer;     /* (text, length) pairs in spellings */
  MsfSemaList names_except;    /* spellings of the names' kind that are no name; (text, length) */
  bool names_modules;     /* `names … modules`: a module's name is a name too, found where no
                             declaration is; before a qualified type's name, no part of it */
  MsfSemaList implicit_modules; /* `names … implicit "Swift"`: modules imported without saying so;
                                   (text, length) pairs in spellings */
  const MsfSemaScope *scopes;
  uint32_t nscopes;
  const MsfDeclare *declares;
  uint32_t ndeclares;
  const MsfSemaPattern *patterns;
  uint32_t npatterns;
  const MsfSemaSkip *skips;
  uint32_t nskips;
  const MsfSemaImplicit *implicits;
  uint32_t nimplicits;
  const MsfSemaMembers *members;
  uint32_t nmembers;
  const MsfSemaAlias *aliases;
  uint32_t naliases;
  const MsfSemaSame *sames;
  uint32_t nsames;
  const MsfSemaFixity *fixities;
  uint32_t nfixities;
  const MsfSemaRedeclare *redeclares;
  uint32_t nredeclares;
  MsfSemaConditional conditional;
  MsfSemaBuilder builder;
  /* `interpolation`: a text literal with interpolations, made by its type's associated type `via`
     (text): each interpolation a call of its member `append`, the text its `append_literal`, the
     literal its type's initializer labeled `init`. literal -1: no rule */
  struct {
    int16_t literal, part;
    uint32_t via, nvia, append, nappend, append_literal, nappend_literal, init, ninit;
  } interpolation;
  const MsfSemaWrites *writes;
  uint32_t nwrites;
  const MsfSemaRelation *relations;
  uint32_t nrelations;
  const MsfSemaUnused *unuseds;
  uint32_t nunuseds;
  const MsfSemaNeeds *needs;
  uint32_t nneeds;
  const MsfSemaTyped *typeds;
  uint32_t ntypeds;
  const MsfSemaTypeOf *type_ofs;
  uint32_t ntype_ofs;
  const MsfSemaLiteral *literals;
  uint32_t nliterals;
  const MsfSemaStep *steps;
  uint32_t nsteps;
  MsfSemaList metatype_words;   /* spellings: a member that does where an expression is (`Int.Type`) */
  uint32_t optional_text, optional_ntext; /* the type an optional's members are of */
  MsfSemaList chains;           /* MSF_SEMA_KIND */
  MsfSemaList through_optional; /* `through Try optional '?' flat`: the words (spellings) a word kid of */
  bool through_flat;       /* … an optional's the same, not one deeper */
  int16_t pack_shape_diag;             /* `through … pack expansion reports d`: mismatched pack shapes; -1 none */
  uint8_t rank;            /* `rank`: MSF_SEMA_RANK_* (how a call's candidates are chosen, reported) */
  uint8_t rank_by[MSF_SEMA_NBY]; /* `rank by …`: the measures (MSF_SEMA_BY_*), in order */
  uint8_t nrank_by;
  uint8_t rank_when[MSF_SEMA_NBY]; /* `rank when …`: MSF_SEMA_RANK_WHEN_* per measure */
  uint8_t rank_specialized[MSF_SEMA_NSPEC]; /* `rank specialized …`: MSF_SEMA_SPEC_* in order */
  uint8_t nrank_specialized;
  uint8_t rank_shadowed;   /* `rank shadowed …`: MSF_SEMA_SHADOW_* */
  MsfSemaFacts rank_avoided;    /* `rank by FACT…` / `rank avoided FACT…`: a candidate declared with one is the worse (MSF_SEMA_BY_AVOIDED) */
  MsfSemaFacts rank_disfavored; /* `rank disfavored FACT…`: a candidate declared with one is the worse (MSF_SEMA_BY_DISFAVORED) */
  uint8_t force_phases[MSF_SEMA_NFORCE]; /* `force …`: solver forcing phases in spec order */
  uint8_t nforce_phases;
  uint8_t force_ripen_before;   /* phase index before which `ripen` runs; UINT8_MAX: none */
  uint8_t witness_by[MSF_SEMA_NWITNESS]; /* `witness …`: where an associated type's witness is found
                                      (MSF_SEMA_WITNESS_*), in order */
  uint8_t nwitness_by;
  MsfSemaList arguments;        /* MSF_SEMA_KIND: a node whose kids are its type's arguments */
  int16_t arguments_reports;    /* `arguments … reports d`: d, an argument its parameter's bound
                                   does not take; -1 none */
  const MsfSemaSignature *signatures;
  uint32_t nsignatures;
  const MsfSemaCall *calls;
  uint32_t ncalls;
  const MsfSemaWhen *whens; /* `when` lines, in order */
  uint32_t nwhens;
  const MsfSemaTrailing *trailings;
  uint32_t ntrailings;
  int16_t contextual_reports;   /* `contextual … reports d`: d, a name its type has not; -1 none */
  const MsfSemaKind *kinds;
  uint32_t nkinds;
  const MsfSemaInherits *inherits;
  uint32_t ninherits;
  const MsfSemaTwins *twins;
  uint32_t ntwins;
  const MsfSemaConforms *conforms;
  uint32_t nconforms;
  const MsfSemaUnfound *unfounds;
  uint32_t nunfounds;
  MsfSemaRequirements requirements; /* not_met -1: none */
  const MsfSemaSynthesizes *synthesizes;
  uint32_t nsynthesizes;
  const MsfSemaSuppression *suppressions;
  uint32_t nsuppressions;
  MsfSemaRawType rawtype;           /* element -1: none */
  MsfSemaMemberTypes membertypes;
  MsfSemaStored stored;
  const MsfSemaFact *facts;
  uint32_t nfacts;
  const MsfSemaContext *contexts;
  uint32_t ncontexts;
  const MsfSemaCheck *checks;
  uint32_t nchecks;
  const MsfSemaClause *clauses;
  uint32_t nclauses;
  MsfSemaExhaustive exhaustive;
  MsfSemaKeyPath keypath;
  MsfSemaFacts fileonly, fileonly_but; /* `fileonly`: seen from its own file only */
  bool witnessed;          /* `witnessed`: a requirement a choice finds on a concrete type stands
                              for the type's witness of it (MsfSemaDecision.chosen) */
  MsfSemaFacts witnessed_but;   /* … not one with these facts (an operator) */
  MsfSemaFacts moduleonly; /* `moduleonly`: levels (their facts) not seen from another module */
  MsfSemaFactId moduleonly_unless; /* … but in a file with a node of this fact; -1 none */
  MsfSemaList again_names;             /* `again "P" diag d`: a name inherited again, of these: again_named_diag */
  int16_t again_named_diag, again_diag; /* … of the others: again_diag; -1 none */
  int16_t said_node;              /* `said`: the kind of the node with the text; -1 none */
  uint32_t said_word, nsaid_word; /* … whose first word is this (text) */
  uint32_t renamed_word, nrenamed_word, renamed_before, nrenamed_before, renamed_after,
           nrenamed_after; /* `said … renamed 'w' "b" "a"`: with none, the string of one whose
                              first word is w, between b and a (text; nrenamed_word 0 none) */
  MsfSemaFacts said_version; /* `said … version f g`: a node of the said kind with one of these facts
                           gives the version a declaration is gated by */
  MsfSemaInitializers initializers;
  MsfSemaInitCalls init_calls;
  MsfSemaOverrides overrides;
  MsfSemaMemberwise memberwise;
  MsfSemaTypeValue typevalue;
  MsfSemaHolds holds[MSF_SEMA_MAX_HOLDS];
  uint8_t nholds;
  MsfSemaEffect effects[MSF_SEMA_MAX_EFFECTS];
  uint8_t neffects;
  MsfSemaLevels levels;
  const MsfSemaExpects *expects;
  uint32_t nexpects;
  const MsfSemaTupleOf *tuples;
  uint32_t ntuples;
  const MsfSemaConverts *converts;
  uint32_t nconverts;
  int16_t circular; /* `circular diag d`: d; -1 none */
  int16_t opaque;   /* `opaque K`: MSF_SEMA_KIND; -1 none */
  struct {
    MsfSemaList kinds, except; /* MSF_SEMA_KIND */
    uint16_t field;       /* the thrown type's */
    MsfSemaFactId throws;      /* the fact of one that throws */
    MsfSemaFactId typed;       /* the fact of one that has the field (`throws(E)`); -1: none */
    int16_t diag;         /* -1: no rule */
    uint32_t any, nany;   /* text: what one throws with no type written */
    MsfSemaList infers;        /* spellings: the word of the effect that makes a node (a closure) throw
                             `any` where it names no type */
    MsfSemaFlags under;        /* a call at a place with one of these flags is not reported */
    MsfSemaList but;           /* spellings: types thrown that convert to every one */
  } typedthrow;
  struct {            /* `constrains Func reports d`: a call of one of the outermost functions of
                         the kind, an argument where a parameter of a constrained type parameter is,
                         of a plain type that does not conform: d */
    int16_t node, diag, conflicting; /* -1: no rule */
  } constrains;
  int16_t operators_kind;  /* the token kind of operators; -1 none */
  int16_t operator_unfound; /* `operators … unfound d`: one with no candidate at all; -1 none */
  MsfSemaList unfound_ops;       /* `… '++' e`: spellings, each its own diag (unfound_op_diags) */
  int16_t unfound_op_diags[4];
  MsfSemaList spelled;          /* literals by spelling: (text, length) pairs in spellings */
  MsfSemaList nones;            /* no value (`nil`): of the optional type its place expects; spellings */
  MsfSemaList discards;         /* a value let go (`_ = f()`): of the type of what is assigned to it */
  MsfSemaList tops;             /* `top "Any" …`: the types every value converts to; spellings */
  MsfSemaList bottoms;          /* `bottom "Never"`: the types whose values convert to every type */
  MsfSemaList covariants;       /* `covariant "Array" …`: the types whose arguments convert one by one */
  MsfSemaList erases;           /* `erases "AnyHashable" "Hashable"`: pairs, a type a value of a type
                              conforming to the protocol after it converts to; spellings */
  MsfSemaList bridges;          /* `bridges "Error" "NSError"`: pairs, where a value is cast one of a
                              type reaching the first is the second; spellings */
  MsfSemaList implicit_bridges; /* `bridges implicit "CFBoolean" "NSNumber"`: one-way implicit
                              conversion pairs (toll-free bridges); spellings */
  MsfSemaList interconverts;    /* `interconverts "CGFloat" "Double"`: symmetric implicit conversion pairs */
  MsfSemaSucceeds succeeds[MSF_SEMA_MAX_SUCCEEDS];
  uint32_t nsucceeds;
  MsfSemaList closures;         /* MSF_SEMA_KIND: a node that is a function's value (`closures`) */
  MsfSemaFacts capture_facts, capture_but; /* `closures … captures FACT… [but FACT…]`: captured declarations */
  MsfSemaList all_pointers, pointer_elements, readonly_pointers; /* flattened deduplicated pointer spellings across `converts` */
  MsfSemaList dynamic_self_kinds, all_inert_types, all_pack_words, all_sealed_kinds,
      all_requires_texts, all_conforms_names, enclosing_implicit_names,
      implied_synth_protocols, all_step_itself;
  MsfSemaList bounds;           /* MSF_SEMA_KIND: a requirement giving a type parameter a constraint */
  MsfSemaList bounds_unless;    /* … not one with a token spelled so (`==`); spellings */
  MsfSemaList equates;          /* MSF_SEMA_KIND: a requirement that two types are one (`equates`) */
  MsfSemaList equates_by;       /* … one with a token spelled so (`==`); spellings */
  MsfSemaList explicit_protocols, explicit_kinds; /* `explicit "P"… in 'kind'…`: spellings */
  MsfSemaList marks[MSF_SEMA_NMARKS]; /* `write …`: one spelling each (MSF_SEMA_MARK_*); n 0: none */
  /* AOT precompiled indices, dependencies, masks and singleton roles (tools/lxc/sema) */
  MsfSemaChainIndex by_scope, by_declare, by_pattern, by_skip, by_implicit, by_members, by_alias,
      by_same, by_typed, by_type_of, by_step, by_tuple, by_call, by_call_arg, by_trailing,
      by_signature, by_signature_param, by_expects, by_converts, by_needs, by_fixity,
      by_kind_rule, by_conforms_rule, by_twins, by_redeclare, by_unused, by_writes_node,
      by_literal_node, by_succeeds;
  MsfSemaChainIndex by_literal_token, by_writes_how, by_check_subject, by_when_topic;
  MsfSemaChainIndex by_trailing_labeled, by_place_converts, by_as_converts, by_joined_converts,
      by_mixed_converts;
  const uint32_t *unfound_offs;
  uint32_t nunfound_offs;
  const int32_t *unfound_rules;
  uint32_t nunfound_rules;
  const int32_t *alone_converts_by_kind;
  uint32_t nalone_converts_by_kind;
  const int32_t *as_converts_rules;
  uint32_t nas_converts_rules;
  const int32_t *as_but_converts;
  uint32_t nas_but_converts;
  const int32_t *named_type_ofs;
  uint32_t nnamed_type_ofs;
  const int32_t *value_twins;
  uint32_t nvalue_twins;
  const int32_t *implied_synthesizes;
  uint32_t nimplied_synthesizes;
  const int32_t *plain_implied_synthesizes;
  uint32_t nplain_implied_synthesizes;
  const uint16_t *synth_proto_vocab;
  const uint32_t *synth_proto_mask;
  uint32_t nsynth_proto;
  uint32_t synth_proto_wildcard_mask;
  uint32_t synth_members_mask;
  const uint32_t *context_offs;
  uint32_t ncontext_offs;
  const int32_t *context_rules;
  uint32_t ncontext_rules;
  const uint32_t *convert_offs;
  uint32_t nconvert_offs;
  const int32_t *convert_rules;
  uint32_t nconvert_rules;
  const MsfSemaFlags *context_flag_mask_by_kind;
  uint32_t ncontext_flag_mask_by_kind;
  const uint32_t *node_kind_flags;
  uint32_t nnode_kind_flags;
  const MsfSemaFlags *reset_flags_by_kind;
  uint32_t nreset_flags_by_kind;
  MsfSemaFlags reset_once_hold[MSF_SEMA_MAX_FLAGS];
  MsfSemaFlags reset_once_mask;
  MsfSemaFlags reset_close_by_flag[MSF_SEMA_MAX_FLAGS];
  const MsfSemaFlags *check_needed_flags;
  uint32_t ncheck_needed_flags;
  const MsfSemaFacts *fact_mask_by_kind;
  uint32_t nfact_mask_by_kind;
  const uint32_t *clause_req_bits;
  uint32_t nclause_req_bits;
  const uint64_t *selector_bits;
  uint32_t nselector_bits;
  const uint16_t *selector_bit_row; /* indexed by MsfSemaList.at; UINT16_MAX = unregistered */
  uint32_t nselector_bit_row;
  const uint16_t *fact_name_order; /* fact indices sorted by fact name for binary search */
  uint32_t nfact_name_order;
  const uint32_t *fact_op_bits;
  uint32_t nfact_op_bits;
  const uint8_t *fact_without_effects;
  uint32_t nfact_without_effects;
  const uint16_t *lacks_fact_ids;
  uint32_t nlacks_fact_ids;
  const uint16_t *conforms_fact_ids;
  uint32_t nconforms_fact_ids;
  const uint32_t *literal_radix_offs;
  uint32_t nliteral_radix_offs;
  const uint8_t *literal_radix_bases;
  uint32_t nliteral_radix_bases;
  const uint32_t *literal_value_offs;
  uint32_t nliteral_value_offs;
  const uint64_t *literal_spelled_values;
  uint32_t nliteral_spelled_values;
  const uint32_t *vocab_text; /* (offset, length) into text, 2 * nvocab entries */
  const uint16_t *spelling_vocab;
  uint32_t nspelling_vocab;
  const uint8_t *spelling_prefix;
  uint32_t nspelling_prefix;
  const uint16_t *literal_text_vocab;
  uint32_t nliteral_text_vocab;
  const uint16_t *literal_of_vocab;
  uint32_t nliteral_of_vocab;
  const uint16_t *type_of_test_vocab;
  uint32_t ntype_of_test_vocab;
  const uint16_t *implicit_text_vocab;
  uint32_t nimplicit_text_vocab;
  const uint16_t *implicit_fallback_vocab;
  uint32_t nimplicit_fallback_vocab;
  const uint16_t *converts_as_vocab;
  uint32_t nconverts_as_vocab;
  const uint16_t *converts_but_vocab;
  uint32_t nconverts_but_vocab;
  const uint16_t *converts_coerce_vocab;
  uint32_t nconverts_coerce_vocab;
  const uint16_t *converts_keys_vocab;
  uint32_t nconverts_keys_vocab;
  const uint16_t *expects_match_vocab;
  uint32_t nexpects_match_vocab;
  const uint16_t *expects_fallback_vocab;
  uint32_t nexpects_fallback_vocab;
  const uint16_t *typed_element_vocab;
  uint32_t ntyped_element_vocab;
  const uint16_t *step_name_vocab;
  uint32_t nstep_name_vocab;
  const uint16_t *step_dynamic_label_vocab;
  uint32_t nstep_dynamic_label_vocab;
  const uint16_t *inherits_name_vocab;
  uint32_t ninherits_name_vocab;
  const uint16_t *conforms_name_vocab;
  uint32_t nconforms_name_vocab;
  MsfSemaFacts all_facts, solver_late_facts, inherited_facts,
      operator_name_facts, check_nodes_facts, check_writes_facts, attributed_facts_mask,
      levels_facts_mask;
  MsfSemaFlags all_holds_flags_mask;
  uint64_t table_fingerprint;
  uint32_t nvocab;
  uint32_t rank_by_mask;
  uint32_t existential_mark_trimmed_len;
  uint32_t tops_existential_mask;
  uint16_t vocab_optional, vocab_protocol_kind, vocab_none_protocol, vocab_metatyped,
      vocab_typedthrow_any, vocab_init_member,
      vocab_keypath_readonly, vocab_keypath_writable,
      vocab_keypath_ref_writable, vocab_empty_tuple, vocab_subscript_member,
      vocab_callable_member, vocab_spelled_text, vocab_unwritten_result, vocab_interp_via,
      vocab_interp_append, vocab_interp_init, vocab_interp_append_literal, vocab_levels_outer_word;
  uint16_t levels_word_vocab[MSF_SEMA_MAX_LEVELS];
  uint16_t levels_uses_vocab[MSF_SEMA_MAX_LEVELS];
  uint8_t throwing_effects_mask;
  uint8_t subject_lacks_modes[MSF_SEMA_NCHECK_SUBJECTS];
  uint8_t subject_conforms_modes[MSF_SEMA_NCHECK_SUBJECTS];
  uint8_t ref_changes_modes;
  bool optional_place_unwraps;
  bool dynamic_self_matches_itself;
  bool levels_asks_inferred;
  int32_t numbered_implicit, closure_head_type_of, param_words_type_of, member_step_rule;
  int32_t curried_step_rule, onvalue_step_rule, values_converts_rule;
  int32_t convention_type_of, itself_implicit;
  MsfSemaFactId isolated_type_fact, mutating_base_fact;
  bool has_itself_parameter;
  bool clauses_ask_uses;
  const MsfSemaDiagDef *diags;
  uint32_t ndiags;
  const MsfSemaSelector *selectors;
  uint32_t nselectors;
  const uint32_t *spellings; /* (offset, length) into text */
  uint32_t nspellings;
  const char *text;
  uint32_t ntext;
} MsfSemaTables;

#endif
