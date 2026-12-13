/* sema.h — a tree's names bound: every reference to the declarations a
 * lookup finds, innermost scope first, with a language's rules (sema_tables.h). Knows no
 * language.
 *
 * One file at a time; a module's files together in two passes: each file bound alone and
 * added to the module (msf_module_add: its outermost declarations and its types), then each
 * bound again with the module (msf_sema_bind's module): the outermost scope and a type's members
 * then also have what the module's other files declare (msf_module_seal between). */
#ifndef MSF_SEMA_H
#define MSF_SEMA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lexer.h"
#include "lexer_tables.h"
#include "names.h"
#include "parser.h"
#include "parser_tables.h"
#include "sema_tables.h"

typedef struct {
  uint32_t node;   /* the node that opens it */
  int32_t parent;  /* the scope around; -1 none */
  bool ordered;
} MsfSemaScopeOf;

/* Unified structural type node (`MsfSemaTy`): every compound layer (`OPTIONAL`, `METATYPE`,
   `TUPLE`, `FUNCTION`, `EXISTENTIAL`, `OPAQUE`, `DEPENDENT_MEMBER`, `PACK_EXPANSION`) is an
   explicit node in the arena (`MsfSemaResult.tyargs` or `MsfModule.tyargs`) rather than a flat
   kind + optional count or dotted string. */
typedef enum {
  MSF_SEMA_TY_NONE = 0,
  MSF_SEMA_TY_NOMINAL,          /* Nominal type (`Int`, `Array<T>`, `Outer<T>.Inner<U>`) */
  MSF_SEMA_TY_OPTIONAL,         /* Optional layer (`T?`, `T!` when `iuo`): wraps `tyargs[args]` */
  MSF_SEMA_TY_METATYPE,         /* Metatype layer (`T.Type`, `P.Protocol`): wraps `tyargs[args]` */
  MSF_SEMA_TY_TUPLE,            /* Tuple (`(Int, b: String)`, `()`): `name` = label shape */
  MSF_SEMA_TY_FUNCTION,         /* Function (`(inout Int) throws(E) -> R`): `name` = modifier shape */
  MSF_SEMA_TY_EXISTENTIAL,      /* Existential (`Any`, `AnyObject`, `any P`, `any P & Q`) */
  MSF_SEMA_TY_OPAQUE,           /* Opaque (`some P`, `some P & Q`): wraps constraint `tyargs[args]` */
  MSF_SEMA_TY_GENERIC_PARAM,    /* Generic parameter (`T`, protocol `Self`) */
  MSF_SEMA_TY_DYNAMIC_SELF,     /* Dynamic `Self` in a class (`-> Self`, `Self.make()`) */
  MSF_SEMA_TY_DEPENDENT_MEMBER, /* Dependent member (`Self.Index`, `T.Iterator.Element`) */
  MSF_SEMA_TY_PACK_EXPANSION,   /* Parameter pack expansion (`repeat each T`): wraps `tyargs[args]` */
  MSF_SEMA_TY_UNRESOLVED_REF,   /* Pass-1 pre-lookup expression reference summary */
  MSF_SEMA_TY_UNRESOLVED_CALL   /* Pass-1 pre-lookup call expression summary */
} MsfSemaTyKind;

enum {
  MSF_SEMA_TY_PARAM_MARKED = 1, /* function parameter has a `marks` word before its type (`inout`) */
  MSF_SEMA_TY_PARAM_TAIL = 2    /* function parameter has words after its type (`...`) */
};

enum {
  MSF_SEMA_METATYPE_TYPE = 0,     /* `T.Type`, `(any P).Type` */
  MSF_SEMA_METATYPE_PROTOCOL = 1  /* `P.Protocol` */
};

typedef enum {
  MSF_SEMA_CONVENTION_DEFAULT = 0, /* Swift thick function (default / `@convention(swift)`) */
  MSF_SEMA_CONVENTION_C       = 1, /* `@convention(c)` */
  MSF_SEMA_CONVENTION_BLOCK   = 2, /* `@convention(block)` */
  MSF_SEMA_CONVENTION_THIN    = 3  /* `@convention(thin)` */
} MsfSemaConvention;

typedef struct {
  uint8_t kind : 4;        /* MsfSemaTyKind */
  uint8_t param_flags : 2; /* on a function's parameter entry in tyargs: MSF_SEMA_TY_PARAM_* */
  uint8_t convention : 2;  /* MSF_SEMA_TY_FUNCTION: MsfSemaConvention (0=default, 1=c, 2=block, 3=thin) */
  uint8_t effects;         /* MSF_SEMA_TY_FUNCTION: bit e set when it has effect e (MsfSemaEffect) */
  bool metatype_kind : 1;  /* MSF_SEMA_TY_METATYPE: MSF_SEMA_METATYPE_* */
  bool calls : 1;          /* declaration summary: callable whose call produces this result type */
  bool guess : 1;          /* unmodeled or open-lookup guess */
  bool iuo : 1;            /* MSF_SEMA_TY_OPTIONAL: this optional layer is implicitly unwrapped (`T!`) */
  bool explicit_optional : 1; /* MSF_SEMA_TY_OPTIONAL: written `Optional<T>` rather than `T?` */
  bool thrown : 1;         /* MSF_SEMA_TY_FUNCTION: last arg in tyargs is typed-throws error type */
  bool effects_known : 1;  /* MSF_SEMA_TY_FUNCTION: effects were written or declared */
  bool concurrent : 1;     /* MSF_SEMA_TY_FUNCTION: `@Sendable` */
  bool isolated : 1;       /* MSF_SEMA_TY_FUNCTION: actor-isolated (`@MainActor`) */
  bool non_escaping : 1;   /* MSF_SEMA_TY_FUNCTION: non-escaping parameter function type (false = escaping) */
  bool top : 1;            /* module-qualified outermost type (`Swift.Range`) */
  bool protocol_self : 1;  /* MSF_SEMA_TY_GENERIC_PARAM: protocol `Self` parameter */
  bool implicit_some : 1;  /* MSF_SEMA_TY_GENERIC_PARAM: parameter-position `some P` (SE-0341) */
  bool pack : 1;           /* MSF_SEMA_TY_GENERIC_PARAM (`each T`) or MSF_SEMA_TY_TUPLE (pack elements) */
  uint32_t nargs;          /* child count in `tyargs[args .. args + nargs)` */
  uint32_t args;           /* child start in `MsfSemaResult.tyargs` or `MsfModule.tyargs` */
  uint32_t name;           /* NOMINAL/GENERIC_PARAM/DEPENDENT_MEMBER/EXISTENTIAL(0..1)/shape name */
  uint32_t bound;          /* GENERIC_PARAM / DYNAMIC_SELF / DEPENDENT_MEMBER constraint; NO_NAME none */
  uint32_t written;        /* alias/sugar name + 1 where written differently; 0 none */
  union {
    uint32_t outer;        /* MSF_SEMA_TY_NOMINAL: leading outer-type generic arguments */
    uint32_t hidden_by;    /* MSF_SEMA_TY_OPAQUE: hiding declaration target + 1; 0 none */
    uint32_t isolated_attr;/* MSF_SEMA_TY_FUNCTION: unresolved isolation attribute name + 1; 0 none */
    uint32_t param_scope;  /* MSF_SEMA_TY_GENERIC_PARAM: declaring scope + 1 in file; 0 module/none */
    uint32_t assoc_decl;   /* MSF_SEMA_TY_DEPENDENT_MEMBER: resolved associatedtype target + 1; 0 none */
  };
  union {
    uint32_t assoc_protocol; /* MSF_SEMA_TY_DEPENDENT_MEMBER: declaring protocol name; MSF_SEMA_NO_NAME none */
    struct {
      uint16_t param_depth;  /* MSF_SEMA_TY_GENERIC_PARAM: generic nesting depth */
      uint16_t param_index;  /* MSF_SEMA_TY_GENERIC_PARAM: ordinal in declaring parameter list */
    };
  };
} MsfSemaTy;
_Static_assert(sizeof(MsfSemaTy) == 32, "MsfSemaTy stays 32 bytes");

#define MSF_SEMA_NO_NAME UINT32_MAX
#define MSF_SEMA_NO_TOKEN UINT32_MAX

/* Structured availability version gate (`said … version`: `@available(macOS 15.0, *)`). */
typedef struct {
  uint32_t platform; /* platform name in `names` (`MSF_SEMA_NO_NAME` when none) */
  uint32_t parts[3];
  uint8_t nparts;
} MsfSemaVersion;

static inline bool msf_sema_ty_is_optional(MsfSemaTy t) {
  return t.kind == MSF_SEMA_TY_OPTIONAL && t.nargs == 1;
}
static inline bool msf_sema_ty_is_metatype(MsfSemaTy t) {
  return t.kind == MSF_SEMA_TY_METATYPE && t.nargs == 1;
}
static inline bool msf_sema_ty_is_tuple(MsfSemaTy t) {
  return t.kind == MSF_SEMA_TY_TUPLE;
}
static inline bool msf_sema_ty_is_function(MsfSemaTy t) {
  return t.kind == MSF_SEMA_TY_FUNCTION;
}
static inline bool msf_sema_ty_is_existential(MsfSemaTy t) {
  return t.kind == MSF_SEMA_TY_EXISTENTIAL;
}
static inline bool msf_sema_ty_is_opaque(MsfSemaTy t) {
  return t.kind == MSF_SEMA_TY_OPAQUE && t.nargs == 1;
}
static inline bool msf_sema_ty_is_generic_param(MsfSemaTy t) {
  return t.kind == MSF_SEMA_TY_GENERIC_PARAM;
}
static inline bool msf_sema_ty_is_dynamic_self(MsfSemaTy t) {
  return t.kind == MSF_SEMA_TY_DYNAMIC_SELF;
}
static inline bool msf_sema_ty_is_dependent_member(MsfSemaTy t) {
  return t.kind == MSF_SEMA_TY_DEPENDENT_MEMBER && t.nargs == 1;
}
static inline bool msf_sema_ty_is_pack_expansion(MsfSemaTy t) {
  return t.kind == MSF_SEMA_TY_PACK_EXPANSION && t.nargs == 1;
}
static inline MsfSemaTy msf_sema_ty_inner(const MsfSemaTy *tyargs, MsfSemaTy t) {
  return tyargs && t.nargs ? tyargs[t.args]
                           : (MsfSemaTy){.kind = MSF_SEMA_TY_NONE,
                                         .name = MSF_SEMA_NO_NAME,
                                         .bound = MSF_SEMA_NO_NAME};
}
static inline MsfSemaTy msf_sema_ty_peel_optionals(const MsfSemaTy *tyargs, MsfSemaTy t,
                                                   uint32_t *depth, bool *outer_iuo) {
  uint32_t count = 0;
  if (outer_iuo)
    *outer_iuo = t.kind == MSF_SEMA_TY_OPTIONAL && t.iuo;
  while (tyargs && t.kind == MSF_SEMA_TY_OPTIONAL && t.nargs == 1 && count < 64) {
    t = tyargs[t.args];
    count++;
  }
  if (depth)
    *depth = count;
  return t;
}
#define MSF_SEMA_ANY_LABEL (UINT32_MAX - 1) /* an argument's label that takes a parameter of any (a
                                       pattern's `case .u(let r)`): as none in a message */

/* A parameter of a signature (sema_tables.h MsfSemaSignature): its label (MSF_SEMA_NO_NAME none), whether it
   has a default, takes many. */
enum {
  MSF_SEMA_PARAM_DEFAULT = 1, MSF_SEMA_PARAM_VARIADIC = 2, MSF_SEMA_PARAM_INOUT = 4,
  MSF_SEMA_PARAM_FUNCTION = 8,  /* takes a closure (`signature … closure`) */
  MSF_SEMA_PARAM_ESCAPING = 16, /* keeps it */
  MSF_SEMA_PARAM_SELF_UNKNOWN = 32, /* not known what it does with `self` */
  MSF_SEMA_PARAM_BYNAME = 64,       /* passed by name (`signature … byname`): its argument a value of
                                 its function's result (Swift's `@autoclosure () -> Bool`: a
                                 Bool) */
  MSF_SEMA_PARAM_COLLECTED = 128    /* takes many and its type as written is one of them (`signature …
                                 collected`: `Int...`, not a pack's `repeat each T`) */
};
typedef struct {
  uint32_t label;
  uint8_t flags;
  uint8_t word; /* 1 + index into `type … function` marks then words when written before its type; 0 none */
  MsfSemaTy type; /* what it takes, as its declaration says it (MsfDecl.type's summary); MSF_SEMA_TY_NONE not
                known */
  uint32_t attribute; /* the name an attribute of it (the `builder` rule's attribute kind) names, + 1
                         (`@ViewBuilder content: () -> Content`: ViewBuilder); 0 none */
} MsfSemaParam;

typedef struct MsfSemaDecl {
  uint32_t name;         /* in the names table */
  uint32_t token;        /* its name's token; an implicit name: the token it is placed at */
  uint32_t node;         /* its name's leaf; an implicit name: the node of its scope */
  int32_t typed;         /* its `typed` rule; -1 none */
  uint32_t typed_node;   /* the rule's field's kid (or the declaring node) */
  MsfSemaTy type;             /* what its declaration says, read without lookups */
  uint32_t scope;
  uint32_t seen_from;    /* in an ordered scope: the first token that sees it */
  uint32_t hidden_first, hidden_end; /* tokens that do not see it (`except`); empty: none */
  uint32_t sig, nsig;    /* what it takes (`signature`): MsfSemaResult.sigs; sig MSF_SEMA_NO_NAME none */
  bool implicit;
  bool twin;             /* implicit, a twin of another (`$x`): in the module's tables too */
  uint32_t twin_rule;    /* a twin: the `twins` rule + 1 that made it; 0 none */
  uint32_t twin_of;      /* a twin: the declaration it is a twin of */
  uint32_t held_rule;    /* a declaration (not a twin) a `twins` rule with a `value` applies to: that
                            rule + 1; 0 none */
  MsfSemaTy attributes;       /* it and its twins, for a use from another file: a type of no meaning
                            whose arguments are the types its attribute kids (the rule's `when`
                            kind) name, in the order written; none: not known */
  bool parameter;        /* a type parameter (`typed … parameter`: `<T>`, `associatedtype`) */
  bool overloads;        /* in the outermost scope: one of a set with the outside's */
  bool hides;            /* from seen_from on, the earlier ones of its name are not (`hides`) */
  MsfSemaFacts facts;        /* bit f: the `fact` rule f says it of it */
  uint32_t said;         /* the text it says (`said`: a deprecation's message), a name + 1; 0 none */
  uint32_t version;      /* formatted display string (`"macOS 99"`) for diagnostics, a name + 1; 0 none */
  MsfSemaVersion avail_version; /* structured version gate (`nparts > 0` when gated) */
  uint32_t attrs, nattrs; /* attribute target names in MsfSemaResult.params[attrs .. attrs + nattrs) */
  int16_t node_kind;     /* declaring AST node kind (-1 when implicit) */
  bool outside;          /* seen from another module: its level (`levels`), as written or as the
                            declaration around it makes it, wider than the default */
  int8_t level, level_last; /* that level (levels.c declared_level: its rank, the outermost
                               type's around it); level_known: known (not an extension's
                               member's, not with no `levels`) */
  bool level_known;
  uint32_t same_as;      /* a name a sibling pattern binds too (`same`): the first one's declaration
                            + 1, one binding with it; 0 none */
  int32_t next;          /* the next declaration of the same scope and name; -1 none */
  int32_t own;           /* the scope its declaration opens (`func f<S>(…) where …`: its own
                            requirements', MsfSemaResult.equates); -1 none (summarize) */
  uint32_t conditions, nconditions; /* its requirements on its own type parameters, each
                            constraint of each (`func f<T: A>(…) where T: B`: T: A, T: B):
                            MsfSemaResult.conditions */
  uint8_t entry_where;   /* bound with its module: the module's own declaration it is
                            (MSF_DECL_TOP, MSF_DECL_MEMBER, `entry` its index there: msf_sema_file_decl);
                            MSF_DECL_NONE none (a local, a type's in a body; bound alone) */
  uint32_t entry;
} MsfSemaDecl;
#ifndef MSF_H
typedef MsfSemaDecl MsfDecl;
#endif

typedef struct {
  uint32_t token;         /* the name's token */
  uint32_t name;          /* name in MsfSemaResult.names; MSF_SEMA_NO_NAME only for positional
                             tuple elements (`t.0`) */
  uint32_t scope;         /* the scope it is in */
  uint32_t first, count;  /* its declarations: MsfSemaResult.targets[first .. first + count); 0:
                             none found (tuple elements always have first = 0, count = 0). A target
                             is a declaration of the file (an index of decls), MSF_SEMA_PLACE | i
                             (places[i]: in another file of the module), or MSF_SEMA_OUTSIDE (what
                             is outside: one of the set may be there) */
  uint32_t leaf;          /* its name's leaf, for a name the walk takes as a reference (not one
                             after a dot, an operator, an implicit member); UINT32_MAX none */
  uint32_t element_index; /* 0-based tuple element index when `element` is true; 0 otherwise */
  bool guess;             /* after a dot: found on a type that is a guess (MsfSemaTy.guess) */
  bool open;              /* looked up in a type whose members are not all known */
  bool recovered;         /* chosen (guess too) as the one candidate whose labels take the call,
                             none taking its arguments' types: not one of several alike */
  bool element;           /* after a dot: an element of a tuple (`t.0`, `t.x`), a part of the
                             value itself, with no declaration (first = 0, count = 0); `element_index`
                             gives its 0-based position and `name` holds the label (`x`) or
                             MSF_SEMA_NO_NAME for positional access (`0`) */
  bool builtin;           /* found nowhere, a name of one of the types every value converts to
                             (`top`: `Any`, `AnyObject`): the compiler's own, no declaration */
} MsfSemaRef;

#define MSF_SEMA_OUTSIDE UINT32_MAX
#define MSF_SEMA_PLACE 0x80000000u

/* A target in another file of the module (MSF_SEMA_PLACE | i); MSF_SEMA_OUTSIDE has the bit too but is not
   one. */
static inline bool msf_sema_is_place(uint32_t target) {
  return target != MSF_SEMA_OUTSIDE && (target & MSF_SEMA_PLACE);
}

/* A place target's index in MsfSemaResult.places. */
static inline uint32_t msf_sema_place_index(uint32_t target) {
  return target & ~MSF_SEMA_PLACE;
}

typedef struct MsfModule MsfModule;

/* A declaration's handle: which declaration, not its name (two of one name and labels are two
   handles). Where it is kept: */
enum {
  MSF_DECL_NONE,   /* no declaration (MSF_SEMA_OUTSIDE: one of what is outside, not known which) */
  MSF_DECL_FILE,   /* a declaration of a file that no module's table has (a local, a parameter, a
                     type in a body; any of a file bound alone): `index` of that file's
                     MsfSemaResult.decls, `file` its number */
  MSF_DECL_TOP,    /* an outermost declaration of `module`: `index` of its outermost ones */
  MSF_DECL_MEMBER, /* a member of a type of `module` (a type's own type parameter too): `index` of
                     its members */
  MSF_DECL_MODULE  /* `module` itself (`Swift` of `Swift.min`) */
};
/* Valid while what it is of lives: a module's (TOP, MEMBER, MODULE) until msf_module_free (a file
   added after does not move it: a module's tables only grow); a file's (FILE) while its result
   does (msf_sema_free). Of one process only: a module loaded again is another. Two handles are the same
   declaration when every field is the same (msf_decl_same). (Struct defined in records.h.) */

static inline bool msf_decl_same(MsfDeclId one, MsfDeclId other) {
  return one.where == other.where && one.module == other.module && one.file == other.file &&
         one.index == other.index;
}

/* A type (sema_tables.h MsfSemaMembers): its name, whether it extends one declared by another, the
   scope of its members, the names of the types it inherits (MsfSemaResult.inherits). */
typedef struct {
  uint32_t name;
  bool extends;
  int32_t scope;
  int32_t own;   /* the scope its declaration opens (the type parameters are declared there; the
                    members' scope is below it); -1 none */
  uint32_t inherits, ninherits;
  uint16_t required_first, nrequired; /* of those, the ones its requirements say (`where Self:
                                         P`): of its own Self only, at inherits + required_first */
  uint32_t params, nparams; /* its type parameters' names, in order: MsfSemaResult.params */
  uint32_t conditions, nconditions; /* its requirements on its parameters (`extension Box: Sendable
                                       where T: Sendable`): MsfSemaResult.conditions */
  uint32_t member_conditions, nmember_conditions; /* … on a member of its own Self (`protocol
                       BidirectionalCollection: Collection where Self.SubSequence:
                       BidirectionalCollection`): the member's name, its bound; MsfSemaResult.conditions */
  uint32_t kind;            /* the word it is declared with (`kind`): a name; MSF_SEMA_NO_NAME none */
  bool final;
  bool is_protocol;
  bool nested;              /* declared in another type or a body, not at the file's top */
  bool overloads;           /* its declaration's (`declare … overloads`): one of a set with
                               those of its name outside the module, not hiding them */
  MsfSemaFacts facts;            /* its node's facts (an extension's too: `extension Q: @unchecked
                               Sendable`) */
  uint32_t implied;         /* bit r: syntactic `synthesizes … implied` rule r holds on this type */
  uint32_t attrs, nattrs;   /* attribute target names in MsfSemaResult.params[attrs .. attrs + nattrs) */
  int16_t node_kind;        /* declaring/extending AST node kind (-1 none) */
  uint32_t decl;            /* its declaration (decls: `struct S`); UINT32_MAX none (an extension) */
  MsfDeclId target;         /* an extension's resolved target type declaration (same-file,
                               cross-file, nested, or imported; follows typealiases); MSF_DECL_NONE
                               if not an extension or unresolved */
} MsfSemaType;

/* A requirement of a type's declaration on one of its parameters (`where T: Sendable`): the
   parameter's name, the constraint's. */
typedef struct {
  uint32_t name, bound;
} MsfSemaCondition;

/* A declaration in a file of the module: the file's number (msf_module_add's), its name's
   line and column. */
typedef struct {
  uint32_t file, line, col;
} MsfSemaPlace;

/* ── What the solution decided (MSF_SEMA_DECISIONS) ─────────────────────────────
 * Each choice among a name's candidates (a call's, a member's, an operator's, an initializer's)
 * as the solution made it: only the final one (a candidate tried and let go leaves nothing).
 * What a choice could not tell is said so (`how`, `known`), never given as sure. */
enum {
  MSF_SEMA_DECIDED_ONE,       /* the best candidate */
  MSF_SEMA_DECIDED_TIE,       /* forced, several alike the ranking cannot tell apart: the first, a guess */
  MSF_SEMA_DECIDED_RECOVERY,  /* forced, none takes the arguments' types: the one whose labels do, for its
                           diagnostics */
  MSF_SEMA_DECIDED_AMBIGUOUS, /* forced, several alike that a rule says are ambiguous: none chosen */
  MSF_SEMA_DECIDED_NONE,      /* forced, none takes the arguments: none chosen */
  MSF_SEMA_UNDECIDED          /* never forced (left when the solving ended): none chosen */
};
enum {
  MSF_SEMA_TARGET_NONE,   /* no target selected */
  MSF_SEMA_TARGET_DECL,   /* index into MsfSemaResult.decls */
  MSF_SEMA_TARGET_PLACE,  /* index into MsfSemaResult.places (via msf_sema_place_index) */
  MSF_SEMA_TARGET_OUTSIDE /* outside / open external target (no local or place index) */
};
typedef struct {
  uint32_t node;      /* the choice's: a name's leaf, an operator's, a subscript's step */
  uint32_t token;     /* its token (its reference's: MsfSemaResult.refs) */
  uint8_t how;        /* MSF_SEMA_DECIDED_… */
  bool several;       /* more than one candidate took it: the ranking chose */
  bool on_guess;      /* a member of a value whose type is a guess (not sure either) */
  bool unsure;        /* chosen with an argument not known yet */
  bool call;          /* called: the arguments and parameters below */
  bool initializer;   /* chosen: a type's declaration standing for its implicit initializer (a
                         struct's memberwise one: no declaration of its own) */
  bool cut;           /* more than the room the solver keeps (type parameters, arguments): not all
                         of it below */
  MsfDeclId chosen;    /* MSF_DECL_NONE: none chosen. A protocol's requirement found on a concrete
                         type (`witnessed`: `Int.max`): the type's witness of it (SignedInteger's
                         `max`), when `witness` is MSF_SEMA_WITNESS_FOUND; else the requirement */
  MsfDeclId requirement; /* … that requirement (FixedWidthInteger's `max`); MSF_DECL_NONE none */
  uint8_t witness;    /* … what the type has for it (MSF_SEMA_WITNESS_*): FOUND, its declaration chosen;
                         SYNTHESIZED, the compiler's (an enum's `rawValue`: none declared); SEVERAL,
                         OPEN, NONE, UNCHECKED: not one known */
  uint8_t target_kind; /* MSF_SEMA_TARGET_*: classifies `target`, distinguishing NONE from OUTSIDE */
  uint32_t target;    /* the choice's candidate as its reference's target (MsfSemaResult.targets' kind:
                         the requirement, not its witness); meaningful when target_kind is DECL or
                         PLACE; UINT32_MAX when target_kind is NONE or OUTSIDE */
  MsfSemaTy type;          /* the chosen one's type as used here: a function's, its parameters then its
                         result; MSF_SEMA_TY_NONE not known */
  uint32_t subs, nsubs;     /* MsfSemaResult.substitutions */
  uint32_t args, nargs;     /* MsfSemaResult.arguments, as written */
  uint32_t params, nparams; /* MsfSemaResult.call_params: the chosen one's */
} MsfSemaDecision;

/* A type parameter of the chosen declaration as the use puts it (`Element` of `Array.append`: Int):
   its name (the result's table), and the type. */
typedef struct {
  uint32_t name;
  bool own;     /* the declaration's own (`func f<T>`), not the type's it is a member of */
  bool known;   /* type is the solution's; false: left not known (a variable: not inferred) */
  MsfSemaTy type;
} MsfSemaSubstitution;

/* An argument of a call: the parameter it goes to (an index of the decision's params). */
typedef struct {
  uint32_t node;     /* its value's node */
  uint32_t label;    /* as written; MSF_SEMA_NO_NAME none */
  uint32_t param;    /* UINT32_MAX none (one no parameter takes: a recovery's) */
  bool trailing;     /* a trailing closure */
} MsfSemaArgument;

/* A parameter of the chosen declaration as the call uses it: its label and flags as declared
   (MSF_SEMA_PARAM_*: a default, variadic, inout, byname, escaping), how many arguments go to it (none
   and MSF_SEMA_PARAM_DEFAULT: its default; a variadic one: any), its type as the call puts it. */
typedef struct {
  uint32_t label;
  uint8_t flags;
  uint32_t nargs;
  bool known;   /* type is the solution's */
  MsfSemaTy type;
} MsfSemaCallParam;

/* A conversion the solution applies to a value (MSF_SEMA_DECISIONS): where a value of `have` goes where
   `want` is. Its kind is what decided it: a `when convert` line of the rules (`says` its result,
   sema_tables.h MSF_SEMA_SAYS_*: unwrap — into an optional; parts — a function's, part by part; elements
   — a tuple's or a covariant collection's, each; reaches — to a type it inherits or conforms to;
   erases; adopts; yes — `want top`, `pair`, …: the line's words tell), or one the solver makes
   itself (an implicitly unwrapped optional's value used as what it wraps; a pointer of `&x`; a key
   path where a function is). A part of another (`parent`): a function's parameter or result, a
   tuple's element, what an optional wraps. None where the value is of the place's type. */
enum {
  MSF_SEMA_CONVERTED_BY_LINE,    /* `line`: the rules' when line (rules->whens) */
  MSF_SEMA_CONVERTED_BY_IUO,     /* `T!` where a T is: what it wraps (MsfSemaTy.iuo) */
  MSF_SEMA_CONVERTED_BY_POINTER, /* `&x`, or an array, where a pointer is (`converts … pointer`) */
  MSF_SEMA_CONVERTED_BY_KEYPATH  /* a key path where a function of its root is (`xs.map(\.x)`) */
};
typedef struct {
  uint32_t node;     /* the value's node; UINT32_MAX none (a part's: of its parent's value). A
                        base's (`base`): the member's (its decision's) */
  bool base;         /* the value is a member's base (`sub.f()` of Base's f: sub; `f()` in a method
                        of a subclass: its implicit self) converted to the class the member is of */
  uint32_t first;    /* the value's first token (a base's: where it starts, the member's when it
                        is implicit); UINT32_MAX none */
  uint32_t parent;   /* the conversion it is a part of + 1 (MsfSemaResult.conversions); 0 none */
  uint32_t part;     /* … which: a function's part i (its parameters, then its result), a tuple's
                        element i; UINT32_MAX what an optional wraps */
  uint8_t by;        /* MSF_SEMA_CONVERTED_BY_… */
  uint8_t says;      /* MSF_SEMA_CONVERTED_BY_LINE: the line's result (MSF_SEMA_SAYS_*) */
  uint32_t line;     /* … the line (rules->whens); UINT32_MAX none */
  int32_t rule;      /* the place's `converts` rule; -1 none */
  int8_t converts;   /* 1 it converts; -1 not known (a type not known through, an open
                        conformance); 0 it does not (a diagnostic is made there) */
  bool known;        /* have and want are the solution's, through */
  MsfSemaTy have, want;
  uint32_t sources, nsources; /* For reorder: source index per destination element, in conversion_sources. */
} MsfSemaConversion;

/* A conformance of a type of the file (MSF_SEMA_DECISIONS): to a protocol it inherits, as written or
   through one it refines, each of the protocol's requirements against its witness, each
   associated type against what the type gives it. */
enum {
  MSF_SEMA_WITNESS_FOUND,       /* the type's member, an extension's, or a protocol extension's (a
                             default: `from_extension`) */
  MSF_SEMA_WITNESS_SEVERAL,     /* more than one meets it, not told apart: `witness` the first */
  MSF_SEMA_WITNESS_SYNTHESIZED, /* the compiler makes it (`synthesizes`: Equatable's `==` of an enum) */
  MSF_SEMA_WITNESS_OPERATOR,    /* an operator: a function of the module's top level meets it (which
                             one, its call's choice says) */
  MSF_SEMA_WITNESS_NONE,        /* none meets it (the conformance is reported) */
  MSF_SEMA_WITNESS_OPEN,        /* not all members known: not known */
  MSF_SEMA_WITNESS_UNCHECKED    /* a requirement the rules leave (an optional one, a twin, one the
                             compiler makes but for a member that does not conform): no witness
                             looked for */
};
typedef MsfWitness MsfSemaWitness;
typedef struct {
  uint32_t name;  /* the associated type's (the result's table) */
  bool known;     /* type is what the type gives it; false not known (inferred from nothing) */
  MsfSemaTy type;
} MsfSemaAssocBinding;
typedef struct {
  uint32_t type;        /* the file's type (MsfSemaResult.types: a declaration or an extension) */
  uint32_t protocol;    /* the protocol's name (the result's table) */
  MsfDeclId protocol_decl;
  bool refined;         /* through a protocol it inherits (`Collection`'s `Sequence`), not written */
  bool open;            /* a witness lookup did not see all */
  uint32_t witnesses, nwitnesses;   /* MsfSemaResult.witnesses */
  uint32_t bindings, nbindings;     /* MsfSemaResult.assoc_bindings */
} MsfSemaConformance;

/* A literal's value (MSF_SEMA_DECISIONS), as its `literal` rule says to read it: a number's (an integer:
   its magnitude, a float: its value; `negative` its sign), a spelled one's (`spelled … values`:
   `true` 1, `false` 0: an integer, MSF_SEMA_LITERAL_NUMBER), a text's parts in order (its text,
   each escape as its scalar's UTF-8, a multiline one's margin and last line break gone, a
   continued line joined; between them each interpolation's node: its kids the expression and its
   labels, `\(x, radix: 2)`). */
enum { MSF_SEMA_LITERAL_NUMBER, MSF_SEMA_LITERAL_TEXT, MSF_SEMA_LITERAL_OTHER };
typedef struct {
  uint32_t node;
  int32_t rule;        /* its rule (rules->literals) */
  uint8_t kind;        /* MSF_SEMA_LITERAL_… */
  bool known;          /* read through (a text too long, digits no base takes: not) */
  bool integer;        /* a number of digits in a base (`radix`): magnitude */
  bool negative;       /* `negates` */
  bool overflow;       /* more than 64 bits (an integer), out of a double's range (a float) */
  bool multiline;      /* a text whose lines lost their margin */
  uint64_t magnitude;
  double value;        /* a float's; an integer's as a double too */
  uint32_t parts, nparts; /* MSF_SEMA_LITERAL_TEXT: MsfSemaResult.string_parts */
  /* the initializer its type makes the value with (`literal … inits`: `let p: Para = 5` is
     `Para.init(integerLiteral:)`, `let d: Double = 3` Double's): a target (msf_sema_target_decl);
     UINT32_MAX not known (its type not known, none such, or several). A text with an
     interpolation: `init(stringInterpolation:)` (`interpolation … init`) */
  uint32_t init_target;
  /* a text with interpolations (`interpolation`): the type that makes it (its type's
     `StringInterpolation`: DefaultStringInterpolation of a String), and that type's member its text
     parts are appended with (`appendLiteral`, a target; UINT32_MAX not known). Each interpolation
     is a call of that type's `appendInterpolation`: a decision at its node */
  MsfSemaTy interpolation;
  uint32_t append_literal;
} MsfSemaLiteralValue;
typedef struct {
  bool interpolation;  /* an interpolation (node), else text */
  uint32_t text, length; /* text: in MsfSemaResult.literal_text (UTF-8) */
  uint32_t node;       /* the part's node (an interpolation's: its expression and labels) */
} MsfSemaStringPart;

/* A write's access path (MSF_SEMA_DECISIONS): each write (an assignment's left side, an operator's inout
   operand, a mutating member's base, an `&x` argument: sema_tables.h MSF_SEMA_WRITES_*), from the
   declaration it starts at to what it writes, each step's declaration (a stored or computed
   property, a subscript chosen: whether it writes back through accessors, its facts say:
   msf_sema_fact_named). A step the walk does not know (an optional's `?`) ends it as MSF_SEMA_STEP_UNKNOWN:
   the path is not all known. */
enum {
  MSF_SEMA_ACCESS_ROOT,      /* the variable it starts at (a local, a global, a parameter) */
  MSF_SEMA_ACCESS_SELF,      /* the implicit `self` a bare member is on */
  MSF_SEMA_ACCESS_MEMBER,    /* a member (`.b`) */
  MSF_SEMA_ACCESS_SUBSCRIPT, /* a subscript (`[i]`): the one chosen */
  MSF_SEMA_ACCESS_ELEMENT,   /* a tuple's element (`.0`): no declaration */
  MSF_SEMA_ACCESS_UNKNOWN    /* a step of no kind the walk knows: the path from here not known */
};
typedef MsfAccessStep MsfSemaAccessStep;
typedef struct {
  uint8_t how;    /* the `writes` rule's kind (MSF_SEMA_WRITES_*) */
  uint32_t node;  /* the value written */
  uint32_t at;    /* the write's token */
  uint32_t steps, nsteps; /* MsfSemaResult.access_steps, root first */
} MsfSemaAccess;

/* What a closure or a local function captures (MSF_SEMA_DECISIONS): a declaration of a body outside it
   that it names (a local, a parameter: let or var, its own facts say), the `self` a member named
   bare goes through, each once; a capture list's item with what it captures (its facts:
   `weak_capture` …, msf_sema_fact_named). */
typedef struct {
  uint32_t closure;   /* the closure's node, or the node a local function's own scope is of */
  MsfDeclId decl;      /* what it captures (MSF_DECL_FILE) */
  uint32_t item;      /* the capture list's item that captures it (its name's node); UINT32_MAX
                         none: implicitly */
  MsfSemaFacts facts;      /* the item's facts (none: implicitly) */
  uint32_t first_use; /* the first token inside that names it */
} MsfSemaCapture;

/* A type parameter a file declares (`<T>`, `associatedtype`): the scope it is in, its name, its
   declaration (MsfSemaResult.decls). */
typedef struct {
  uint32_t scope, name, decl;
} MsfSemaParamDecl;

/* What declares a nominal type a result's types name (msf_sema_ty_decl): its declaration, as the file's
   lookups found it. A type of another module that the file's module hides by one of its own of
   the same name (`Foundation.Data`, `M.Data`) has a name of its own (identity.c): two types,
   never one. */
enum {
  MSF_SEMA_TYPE_DECLARED, /* one declaration: decl, and the type (module, type) */
  MSF_SEMA_TYPE_SEVERAL,  /* more than one of the name, none told apart (two imported modules' of the
                       name): not known which */
  MSF_SEMA_TYPE_UNKNOWN,  /* none found (what is outside not all known; a name no declaration has) */
  MSF_SEMA_TYPE_BUILTIN,  /* the compiler's own, no declaration's (the rules' `top`: `Any`,
                             `AnyObject`) */
  MSF_SEMA_TYPE_ALIAS     /* another name of a type (`typealias Handler = (Int) -> Void`, `Void`,
                             `AnyClass`), not a member's: decl its declaration, aliased what it
                             names (one plain name names that type: MSF_SEMA_TYPE_DECLARED) */
};
typedef struct {
  uint32_t name;          /* the type's name, of the result's table */
  uint8_t status;         /* MSF_SEMA_TYPE_… */
  uint32_t count;         /* MSF_SEMA_TYPE_SEVERAL: how many */
  MsfDeclId decl;          /* MSF_SEMA_TYPE_DECLARED: its declaration (`struct S`); MSF_DECL_NONE: of none
                             (an imported type known by its table alone) */
  const MsfModule *module; /* … the table of its module that has it (msf_module_type: type); NULL:
                             the file's own, MsfSemaResult.types[type] */
  uint32_t type;
  /* MSF_SEMA_TYPE_ALIAS: the type it names, the result's (its names msf_sema_ty_decl's too: an alias
     in it, again); MSF_SEMA_TY_NONE not known (an alias of type parameters, `typealias Pair<T> =
     (T, T)`, of more than one type, `A & B`) */
  MsfSemaTy aliased;
} MsfSemaTypeDecl;

/* The entries of a module's table of one kind (its outermost declarations, its types' members)
   that are a file's own: [first, first + count), each one's declaration of the file (decls[i]). */
typedef struct {
  uint32_t first, count;
  uint32_t *decls;
} MsfSemaEntries;

/* Another name of a type (sema_tables.h MsfSemaAlias): `name` names the type `type`; `token`: its name's
   (UINT32_MAX none), `plain`: the type written one name alone (`typealias Stride = Int`).
   `node`: the written type's node (UINT32_MAX none); `written`: that type as summarized, its
   parts too (`(key: Key, value: Value)`; `Base.Element`, `Outer<Base>.Iterator.Element`: a
   parameter of the dotted name), MSF_SEMA_TY_NONE in a module's list; `nested`: see below. */
typedef struct {
  uint32_t name, type;
  uint32_t token;
  bool plain;
  uint32_t node;
  MsfSemaTy written;
  bool nested; /* declared among a type's members (`typealias Digest = A1` in H1): not found by
                  its name alone, by its owner's and its (`H1.Digest`) */
  uint32_t owner; /* nested: the name of the type it is a member of; MSF_SEMA_NO_NAME none */
} MsfSemaTypeAlias;

/* An associated type's declared default: its declaration (MsfSemaResult.decls), the type. */
typedef struct {
  uint32_t decl;
  MsfSemaTy type;
} MsfSemaAssocDefault;

/* A diagnostic of the names (sema_tables.h MsfSemaDiagDef): which, at which token, about which
   name. */
typedef struct {
  uint32_t diag;
  uint32_t token;
  uint32_t name;
  uint32_t other; /* a second name the message says ({other}); MSF_SEMA_NO_NAME none */
  uint32_t third; /* a third ({third}); read only by a message that says it */
} MsfSemaDiag;

/* A name a message says of a type written by another name (`IntStyle<Int>.Input`), and the type it
   is (`Int`, ty_shown): said after the name's quote, in the `aka` marks. */
typedef struct {
  uint32_t name, aka;
} MsfSemaAka;

/* What the names could not say (not a diagnostic: where a check kept still for not knowing),
   msf_sema_bind's: why, at which token (MSF_SEMA_NO_TOKEN when no source token applies),
   about which name (MSF_SEMA_NO_NAME none). */
enum {
  MSF_SEMA_UNKNOWN_OPEN,     /* the file: not all it imports is known; names, calls, members not checked */
  MSF_SEMA_UNKNOWN_UNFOUND,  /* a name found nowhere, with what is outside not all known */
  MSF_SEMA_UNKNOWN_OUTSIDE,  /* a name whose candidates may be more, outside (a type's members not known) */
  MSF_SEMA_UNKNOWN_GUESS,    /* a member found on a type that is a guess */
  MSF_SEMA_UNKNOWN_MEMBER,   /* a member of what has a type not known: not looked up */
  MSF_SEMA_UNKNOWN_OPERATOR, /* an operator found nowhere, with what is outside not all known */
  MSF_SEMA_UNKNOWN_LIMIT,    /* a limit of the engine reached, not of the program (a tuple, a function
                                type, a type's own arguments of more than it holds; an implicit
                                initializer of more parameters than a call takes): not resolved */
  MSF_SEMA_NUNKNOWNS
};
typedef struct {
  uint8_t why;
  uint32_t token;
  uint32_t name;
} MsfSemaUnknown;

/* A requirement that two types are one (`equates`: `where L.Output == Bool`), in a scope. */
typedef struct {
  uint32_t scope;
  MsfSemaTy left, right;
} MsfSemaEquate;

/* A declaration whose type is one it hides (`func f() -> some P`: MsfSemaTy.opaque), and the
   type it is: what its returns (its body's one expression) are of, all one. Not known: none, one
   not known, or two that differ. */
typedef struct {
  uint32_t decl;          /* MsfSemaResult.decls */
  MsfSemaTy underlying;   /* MSF_SEMA_TY_NONE when not known */
  bool known;
} MsfSemaOpaque;

/* A declaration with a property wrapper (`twins … value "m" … member "p"`: `@Clamped var v: Int =
   3`): its twins and what its wrapper does with it. A read of the declaration is the getter of
   the wrapper's `wrapped_value` member on its storage, a write its setter; a read of the
   projection is `projected_value`'s. */
typedef struct {
  uint32_t decl;            /* the declaration wrapped (`v`): MsfSemaResult.decls */
  uint32_t storage;         /* its twin that is the wrapper (`_v`); UINT32_MAX none */
  uint32_t projection;      /* its twin that is a member of the wrapper (`$v`); UINT32_MAX none (the
                               wrapper has no such member) */
  MsfSemaTy wrapper;        /* the storage's type (`Clamped`); MSF_SEMA_TY_NONE not known */
  MsfSemaTy projected;      /* the projection's type; MSF_SEMA_TY_NONE not known */
  uint32_t wrapped_value;   /* target (msf_sema_target_decl): the wrapper's member that holds the
                               value (`wrappedValue`); UINT32_MAX none (an initializer's parameter
                               holds it), or not known */
  uint32_t projected_value; /* target: the member the projection is (`projectedValue`); UINT32_MAX */
  uint32_t init;            /* target: the wrapper's initializer that the value written makes the
                               storage with (`= 3`: `init(wrappedValue:)`); UINT32_MAX: no value
                               written, or not known */
  bool memberwise;          /* … made by its memberwise initializer (the wrapper declares none) */
} MsfSemaWrapper;

/* A pattern that tests the value it is matched against without `~=` (`expects … casts`):
   `case let i as Int` a checked cast to the type (its names of it), `case is String` a test of
   the type. */
enum { MSF_SEMA_TEST_CAST, MSF_SEMA_TEST_IS };
typedef struct {
  uint32_t node;      /* the pattern's */
  uint8_t how;        /* MSF_SEMA_TEST_… */
  MsfSemaTy subject;  /* the value's type (the switch's subject); MSF_SEMA_TY_NONE not known */
  MsfSemaTy type;     /* the type cast to, or tested; MSF_SEMA_TY_NONE not known */
} MsfSemaPatternTest;

/* A member of a class of the file (`overrides … records`), and the member of a superclass it
   overrides: the same name, parameters and type (an initializer: but its type), of the file's, of
   its module's other files or of an import (MSF_DECL_MEMBER). Kept for each such member found so;
   one that says it overrides (`override`) and is not found (a generic superclass, a result of
   another type: not compared): `known` false. */
typedef struct {
  uint32_t decl;         /* the member: MsfSemaResult.decls */
  MsfDeclId overridden;  /* MSF_DECL_FILE: the file's; MSF_DECL_NONE when not known */
  bool known;
} MsfSemaOverride;

typedef struct {
  MsfSemaScopeOf *scopes;
  size_t nscopes, scopes_cap;
  MsfSemaDecl *decls;
  size_t ndecls, decls_cap;
  MsfSemaRef *refs;
  size_t nrefs, refs_cap;
  uint32_t *targets;
  size_t ntargets, targets_cap;
  MsfSemaPlace *places;       /* the targets in other files */
  size_t nplaces, places_cap;
  MsfDeclId *place_decls; /* per place: the declaration it is (msf_sema_target_decl) */
  const MsfModule *module; /* what it was bound with (msf_sema_bind's module, file): what its handles of */
  uint32_t file;          /* its own declarations are of (MSF_DECL_FILE) */
  const MsfModule **imported; /* msf_sema_bind's `outside` (what the file imports; the caller's, kept
                                alive as the module is): a type spelled is looked up there too
                                (msf_decl_spelled: a protocol's value written `any P`) */
  uint8_t *imported_flags;    /* per imported module flags (MSF_SEMA_OUTSIDE_*); NULL none */
  size_t nimported;
  bool members_closed;        /* bound with MSF_SEMA_KNOWN_IMPORTS | MSF_SEMA_KNOWN_MEMBERS and a module */
  const MsfNames *names;   /* the table its names are of (msf_sema_bind's names: the caller's) */
  bool own_unmatched;    /* its module's table was made of another text of the file than the one
                            bound (its declarations not found there in order): its own
                            declarations' handles are the file's (MSF_DECL_FILE), not the module's */
  MsfSemaEntries own_tops, own_members; /* the entries of its module's table that are its own
                                      (msf_sema_entry_decl) */
  MsfSemaTypeDecl *type_decls; /* each nominal type its types name, by name (msf_sema_ty_decl) */
  size_t ntype_decls;
  MsfSemaParamDecl *param_decls; /* the type parameters it declares, by scope and name (msf_sema_param_decl) */
  size_t nparam_decls;
  MsfSemaDecision *decisions;  /* MSF_SEMA_DECISIONS: each choice made, by node (msf_sema_decision_at) */
  size_t ndecisions;
  MsfSemaSubstitution *substitutions;
  size_t nsubstitutions;
  MsfSemaArgument *arguments;
  size_t narguments;
  MsfSemaCallParam *call_params;
  size_t ncall_params;
  MsfSemaConversion *conversions; /* MSF_SEMA_DECISIONS: each one applied, by value node (msf_sema_conversions_at) */
  size_t nconversions;
  uint32_t *conversion_sources; /* Source indices of reordered tuples, in destination order. */
  size_t nconversion_sources;
  MsfSemaConformance *conformances; /* MSF_SEMA_DECISIONS: the file's types' conformances */
  size_t nconformances;
  MsfSemaWitness *witnesses;
  size_t nwitnesses;
  MsfSemaAssocBinding *assoc_bindings;
  size_t nassoc_bindings;
  MsfSemaCapture *captures;    /* MSF_SEMA_DECISIONS: sorted by closure, then in the order met (msf_sema_captures_of) */
  size_t ncaptures;
  MsfSemaLiteralValue *literals; /* MSF_SEMA_DECISIONS: each literal's value, by node */
  size_t nliterals;
  MsfSemaStringPart *string_parts;
  size_t nstring_parts;
  char *literal_text;     /* the texts' parts, UTF-8 */
  size_t nliteral_text;
  MsfSemaAccess *accesses;     /* MSF_SEMA_DECISIONS: each write, sorted by node (msf_sema_access_at) */
  size_t naccesses;
  MsfSemaAccessStep *access_steps;
  size_t naccess_steps;
  uint32_t *hidden_by;      /* MSF_SEMA_DECISIONS: per node of the tree (NULL none): the declaration
                               whose hidden type (`some P`) the expression's type is, a target + 1;
                               0 none (msf_sema_hidden_by) */
  uint32_t *decl_hidden_by; /* … per declaration (decls), its type's (decl_tys) */
  MsfSemaTy *decl_tys;         /* MSF_SEMA_DECISIONS: per declaration (decls), its type as solved (a function's
                             its whole function type; `let x = f()` what f returns); MSF_SEMA_TY_NONE
                             not known. A place's type: its value's conversion's `want`, else the
                             value's own (none converts) */
  uint32_t *node_scopes;  /* MSF_SEMA_DECISIONS: per node of the tree, the innermost scope it is in */
  size_t tree_nodes;      /* … how many nodes (the tree's) */
  MsfSemaType *types;
  size_t ntypes, types_cap;
  uint32_t *inherits;    /* names */
  size_t ninherits, inherits_cap;
  MsfSemaTypeAlias *aliases;
  size_t naliases, aliases_cap;
  MsfSemaAssocDefault *assoc_defaults; /* each associated type's declared default (`typed … default`:
                                     `associatedtype Indices = DefaultIndices<Self>`), by its
                                     declaration: what msf_module_add keeps of it */
  size_t nassoc_defaults;
  MsfSemaCondition *conditions; /* the types' requirements on their parameters (MsfSemaType.conditions) */
  size_t nconditions, conditions_cap;
  MsfSemaDiag *diags;         /* in the source's order */
  size_t ndiags, diags_cap;
  MsfSemaAka *akas;           /* the diagnostics' names of types written by another name: each once */
  size_t nakas, akas_cap;
  MsfSemaTy *tyargs;          /* the types' arguments (MsfSemaTy.args) */
  size_t ntyargs, tyargs_cap;
  uint32_t *params;      /* the types' parameters (MsfSemaType.params): names */
  size_t nparams, params_cap;
  MsfSemaParam *sigs;         /* the declarations' signatures (MsfDecl.sig) */
  size_t nsigs, sigs_cap;
  MsfSemaEquate *equates;     /* the requirements that two types are one (`equates`), the file's */
  size_t nequates, equates_cap;
  MsfSemaUnknown *unknowns;   /* where it kept still for not knowing */
  size_t nunknowns, unknowns_cap;
  MsfSemaTy *expr_tys;        /* MSF_SEMA_EXPR_TYPES: per node of the tree, the one type known of it as an
                            expression (MSF_SEMA_TY_NONE: none, or more than one) */
  size_t nexpr_tys;
  struct {
    uint32_t node;
    MsfSemaTy type;
  } *thrown_tys;              /* sorted by `node`: error types thrown by called names (`typedthrow`) */
  size_t nthrown_tys, thrown_tys_cap;
  uint32_t *expr_from;   /* … a chain's step: of the chain up to it, from this token (+1; 0: the
                            node's own range) */
  MsfSemaOverride *overrides; /* `overrides … records`: each member of a class and what it overrides, sorted by decl (msf_sema_override_of) */
  size_t noverrides, overrides_cap;
  MsfSemaOpaque *opaques;   /* MSF_SEMA_DECISIONS: each declaration of a type it hides, sorted by decl (msf_sema_opaque_of) */
  size_t nopaques, opaques_cap;
  MsfSemaWrapper *wrappers; /* MSF_SEMA_DECISIONS: each declaration with a property wrapper */
  size_t nwrappers, wrappers_cap;
  MsfSemaPatternTest *tests; /* MSF_SEMA_DECISIONS: the cast and type-test patterns */
  size_t ntests, tests_cap;
  bool out_of_memory;
  bool too_deep; /* the tree is deeper than MSF_SEMA_MAX_DEPTH: not bound, no report */
} MsfSemaResult;

/* How deep a tree msf_sema_bind binds: its walk and typings recurse a level a tree level; this fits
   a 512 KB thread's stack. */
#define MSF_SEMA_MAX_DEPTH 1000

/* The tree's names bound. src, tokens: what the tree was parsed from; names: the table the
   names go into. module: NULL (the file alone: looked up as a module of its one file, number
   `file`), or the module the file is number `file` of (msf_module_add). outside: with a module,
   the modules the file imports (each one a module of its own files, interfaces); what is not
   found in the file or its module is looked up there, and a set is open to what is outside only where a type is not known. The modules
   are sealed and only read: threads may share them. known: what of the outside is all there is
   (MSF_SEMA_KNOWN_*): a name, a call, a member reported (`unfound`, `call … reports`, `step … reports`)
   only where it is. */
/* What a declaration's availability in the language says (`availability … language`). */
enum {
  MSF_SEMA_KNOWN_IMPORTS = 1, /* outside is all the file imports (no import is missing): its names */
  MSF_SEMA_ONE_SOURCE = 4,     /* the module's files are compiled as one: what is seen in one file only
                            (`fileonly`) is seen in all */
  MSF_SEMA_KNOWN_MEMBERS = 2, /* and all its module's files import (a member may come from any of
                           them: swiftc without MemberImportVisibility): the types' members */
  MSF_SEMA_EXPR_TYPES = 8,    /* keep each expression's type (MsfSemaResult.expr_tys) */
  MSF_SEMA_DECISIONS = 64,    /* keep what the solution decided, for a compiler's back end: each
                           expression's type (as MSF_SEMA_EXPR_TYPES), each node's scope
                           (MsfSemaResult.node_scopes) and the records of the choices made */
  MSF_SEMA_SCRIPT = 32,       /* the file is its module's main one, of top-level code (swiftc: one file
                           compiled alone, without -parse-as-library) */
  MSF_SEMA_KNOWN_MODULES = 16, /* the modules there are are all known (the SDK's, the list's): an import
                           of a name none has is of none (`unfound … modules`) */
  MSF_SEMA_STRICT = 128,     /* concurrency checked completely (swiftc's -strict-concurrency=complete):
                           a check line's `strict` applies */
  MSF_SEMA_ENFORCED = 256    /* strict checks enforced as errors: a check line's `enforced` applies */
};
/* What the file is compiled for (`availability`): the platform's name as `@available` says it
   ("macOS") and its deployment target. */
typedef struct {
  const char *platform;
  uint32_t version[3];
} MsfSemaTarget;
/* Per outside module flags for msf_sema_bind (NULL: none set). */
enum {
  /* loaded without its Swift overlay (a Clang module another module re-exports in C only: its
     declarations are seen, the extensions its overlay makes are not) */
  MSF_SEMA_OUTSIDE_BARE = 1u << 0,
  /* compiled with this file (`with:`): module-only (`internal`) declarations are seen */
  MSF_SEMA_OUTSIDE_INTERNAL = 1u << 1,
};
MSF_API bool msf_sema_bind(const MsfSemaTables *rules, const MsfParserTables *syntax, const uint8_t *src,
             const MsfLexerToken *tokens, const MsfParserResult *tree, MsfNames *names, const MsfModule *module,
             uint32_t file, const MsfModule *const *outside, const uint8_t *outside_flags, size_t noutside,
             unsigned known, const MsfSemaTarget *target, MsfSemaResult *out);
/* As msf_sema_bind, the walk only: the scopes, the declarations, the types, the references not
   looked up (no targets). What msf_module_add needs. */
/* target: what it is compiled for (each declaration's `@available` read for it: MsfDecl.avail);
   NULL not known.
   spelled: the names of the modules a qualified name may begin with in this file (its own and
   those it imports), so a qualified name that begins with none of them is a nested type's
   (`String.Index`), not a module's; NULL: not known (the file is read as an interface: a
   leading module name is dropped). */
MSF_API bool msf_sema_declare(const MsfSemaTables *rules, const MsfParserTables *syntax, const uint8_t *src,
                const MsfLexerToken *tokens, const MsfParserResult *tree, MsfNames *names,
                const MsfSemaTarget *target, const char *const *spelled, size_t nspelled,
                MsfSemaResult *out);
MSF_API void msf_sema_free(MsfSemaResult *result);

/* ── Conditional compilation (the rules' `conditional`: `#if`) ── */

/* A value a condition asks for: `os(macOS)` asks for name "os"; `swift(>=5.9)` for "swift",
   compared with a value such as "6.0". */
typedef struct {
  const char *name;
  const char *value;
} MsfSemaConfigValue;

/* What the conditions are evaluated with. Anything not given is not known (but a flag: one not
   given is false, as swiftc's `-D`; `complete`: every name none is given for is false). */
typedef struct {
  const MsfSemaConfigValue *values;
  size_t nvalues;
  const char *const *flags; /* the names that are true (`-D DEBUG`: "DEBUG") */
  size_t nflags;
  const MsfSemaTarget *target; /* gives the rules' `platform` calls their value; NULL: none */
  /* a `module` call (canImport): 1 the module can be imported, 0 it cannot, -1 not known; NULL:
     never known */
  int (*can_import)(void *context, const uint8_t *name, uint32_t length);
  void *context;
  bool complete; /* the values given are all there are: a call of a name none is given for is false */
} MsfSemaConditions;

enum {
  MSF_SEMA_BRANCH_NONE = MSF_BRANCH_NONE,
  MSF_SEMA_BRANCH_UNKNOWN = MSF_BRANCH_UNKNOWN,
};

typedef MsfBranch MsfSemaBranch;

typedef struct {
  uint32_t start, end; /* source bytes [start, end) */
} MsfSemaSourceRange;

typedef struct {
  bool *dropped;          /* per node: the root of what a branch not compiled holds */
  MsfSemaBranch *branches; /* every conditional not inside a dropped branch, in tree order */
  size_t nbranches, branches_cap;
  MsfSemaSourceRange *quiet_syntax; /* dropped, version-gated branch bodies */
  size_t nquiet_syntax, quiet_syntax_cap;
  bool out_of_memory;
} MsfSemaCompiled;

/* Which branch of each conditional node of the tree is compiled. What the others hold is marked
   in out->dropped (msf_parser_prune removes it). False when memory ran out. */
MSF_API bool msf_sema_conditions(const MsfSemaTables *rules, const uint8_t *src,
                                 const MsfLexerToken *tokens, const MsfParserResult *tree,
                                 const MsfSemaConditions *given, MsfSemaCompiled *out);
MSF_API void msf_sema_compiled_free(MsfSemaCompiled *compiled);
MSF_API bool msf_sema_bind_branched(const MsfSemaTables *rules, const MsfParserTables *syntax,
             const uint8_t *src, const MsfLexerToken *tokens, const MsfParserResult *tree,
             MsfNames *names, const MsfModule *module, uint32_t file,
             const MsfModule *const *outside, const uint8_t *outside_flags, size_t noutside,
             unsigned known, const MsfSemaTarget *target, const MsfSemaBranch *branches,
             size_t nbranches, MsfSemaResult *out);

MSF_API MsfModule *msf_module_new(void);
/* A file bound alone or declared (msf_sema_bind with no module, msf_sema_declare) added as number `file`: its outermost
   declarations, its types and their members. False when memory ran out. */
MSF_API bool msf_module_add(MsfModule *module, uint32_t file, const MsfSemaResult *bound, const MsfNames *names,
                   const MsfLexerToken *tokens);
/* The module complete: its lookup tables made. msf_sema_bind takes a module only once sealed (and
   then only reads it); an add after unseals it. */
MSF_API bool msf_module_seal(MsfModule *module);
/* The module's name, and the number of the file that stands for it (an interface): a
   reference to the name that nothing else declares is to the module (`Swift.min`), a place
   of that file with line and column 0. */
MSF_API bool msf_module_named(MsfModule *module, const char *name, uint32_t file);
/* The module's declarations are another language's, imported (a Clang module's interface); a
   rule may count only those of the language's own (`fact … inherits … native`). */
MSF_API void msf_module_foreign(MsfModule *module);
/* The module re-exports another (`@_exported import`): a name the other declares is also
   the module's (`Darwin.cos`, qualified). Not the file's `outside`: that is what a file sees,
   not who it came through. False when memory ran out. */
MSF_API bool msf_module_export(MsfModule *module, const MsfModule *other);
/* The module is made of source files (not an interface): what it does not make wider than the
   default level (MsfDecl.outside) another module does not see. */
MSF_API void msf_module_source(MsfModule *module);
MSF_API void msf_module_free(MsfModule *module);

/* A module another one imports, by its name (in the module's table): a plain import, an
   `@_exported` one (its names the importer's too), or a module it gives that no import says (a
   re-export the driver knows of another way). What the module says of itself, kept with it (a
   driver reads it back: msf_module_load). */
enum { MSF_SEMA_IMPORT_PLAIN, MSF_SEMA_IMPORT_EXPORTED, MSF_SEMA_IMPORT_GIVEN };
typedef struct {
  uint32_t name;
  uint8_t how; /* MSF_SEMA_IMPORT_* */
} MsfModuleImport;
MSF_API bool msf_module_import(MsfModule *module, const char *name, uint8_t how);
MSF_API uint32_t msf_module_nimports(const MsfModule *module);
MSF_API MsfModuleImport msf_module_import_at(const MsfModule *module, uint32_t i);

/* ── A module's tables as a file (index.c): made once (a build's step), loaded instead of
 * parsing its interface again ───────────────────────────────────────────────
 * The file is this lx build's and these rules' only: its header has a key of the tables' layout
 * and of the rules (the facts' bits are the spec's numbering); a file of another key does not
 * load (NULL), it is never read as something else. What it is made of (`source`: its interface's
 * size and time, the driver's to say) is kept: a load that asks for other ones fails too. Its
 * own declarations' handles (MsfDeclId) of a loaded module are of that module object: a key that
 * outlives the process is (msf_module_name, msf_module_fingerprint, where, index), and a
 * fingerprint not the same means another table. */
/* The module's tables as bytes (malloc'd, *bytes; the caller frees them): their length, 0 when
   memory ran out. */
MSF_API size_t msf_module_save(const MsfModule *module, const MsfSemaTables *rules, uint64_t source,
                      uint8_t **bytes);
/* The module of such bytes (a file read or mapped: the caller's), its places' files numbered
   `file` on (its own first is `file`); sealed. NULL: not one of this build and rules, another
   source, cut short (its fingerprint), or memory ran out. `source` 0: whatever it was made of
   (an index loaded with no interface beside it). */
MSF_API MsfModule *msf_module_load(const MsfSemaTables *rules, uint64_t source, uint32_t file,
                         const uint8_t *bytes, size_t length);
/* A hash of what the module's tables hold (its declarations, types, names …): two modules of one
   fingerprint are the same tables. */
MSF_API uint64_t msf_module_fingerprint(const MsfModule *module);

/* ── Declarations by handle, modules by their tables (query.c) ─────────────
 * Read only; a module's name ids are of its own table (msf_module_names), a result's of the table
 * it was bound with. A module's types (MsfSemaTy) have their arguments in its own arena
 * (msf_module_tyarg). */

/* A reference's target (an index of decls, MSF_SEMA_PLACE | i, MSF_SEMA_OUTSIDE) as a handle. A file's own
   declaration that its module's table has is the module's (MSF_DECL_TOP, MSF_DECL_MEMBER): the
   handle the module's other files see it by. */
MSF_API MsfDeclId msf_sema_target_decl(const MsfSemaResult *result, uint32_t target);
/* The handle of the file's declaration d (msf_sema_target_decl of d). */
MSF_API MsfDeclId msf_sema_file_decl(const MsfSemaResult *result, uint32_t d);
/* The way back: the file's declaration a handle is (one of its own, or of its module's table that
   it declares: MsfSemaResult.own_tops, own_members); UINT32_MAX another's. */
MSF_API uint32_t msf_sema_entry_decl(const MsfSemaResult *result, MsfDeclId id);

MSF_API const char *msf_module_name(const MsfModule *module);     /* NULL none */
MSF_API const MsfNames *msf_module_names(const MsfModule *module);
MSF_API bool msf_module_is_foreign(const MsfModule *module);     /* msf_module_foreign */
MSF_API uint32_t msf_module_count(const MsfModule *module, uint8_t where); /* MSF_DECL_TOP, MSF_DECL_MEMBER */
MSF_API uint32_t msf_module_ntypes(const MsfModule *module);
MSF_API uint32_t msf_module_nexports(const MsfModule *module);
MSF_API const MsfModule *msf_module_export_at(const MsfModule *module, uint32_t i);
MSF_API MsfSemaTy msf_module_tyarg(const MsfModule *module, uint32_t at);

/* A module's declaration (MSF_DECL_TOP, MSF_DECL_MEMBER), its names the module's. */
typedef struct {
  uint32_t name;
  MsfSemaPlace place;        /* its file (msf_module_add's number) and its name's line, column */
  MsfSemaTy type;            /* what its declaration says, read without lookups (MsfDecl.type) */
  MsfSemaFacts facts;        /* bit f: the spec's `fact` f (msf_sema_fact_named) */
  uint32_t owner;       /* MSF_DECL_MEMBER: its type (msf_module_type); UINT32_MAX none */
  uint32_t nsig;        /* its signature's parameters (msf_decl_param); MSF_SEMA_NO_NAME none */
  uint32_t nparams;     /* its own type parameters (`func f<T>`: msf_decl_type_param) */
  uint32_t nconditions; /* their constraints (`T: P`: msf_decl_condition) */
  uint32_t nequates;    /* its requirements that two types are one (msf_decl_equate) */
  uint32_t aliased;     /* a type alias of one plain name: that name; MSF_SEMA_NO_NAME none */
  MsfSemaTy alias_written;   /* a type alias of more: what it writes; MSF_SEMA_TY_NONE none */
  bool overloads;       /* one of a set with what is outside its module */
  bool twin;            /* implicit, a twin of another (`$x`) */
  bool parameter;       /* a type parameter (`associatedtype`, a type's `<T>`) */
  bool generic;         /* a type's own type parameter: not a member of a value of it */
  bool outside;         /* another module sees it (MsfDecl.outside) */
  int8_t level, level_last; /* MsfDecl.level, level_last (level_known) */
  bool level_known;
  MsfSemaVersion avail_version; /* structured availability version gate (`nparts > 0` when gated) */
} MsfDeclInfo;
MSF_API bool msf_decl_info(MsfDeclId id, MsfDeclInfo *out);         /* false: not a module's declaration */
MSF_API bool msf_sema_decl_param(MsfDeclId id, uint32_t i, MsfSemaParam *out);       /* i < nsig */
MSF_API uint32_t msf_sema_decl_type_param(MsfDeclId id, uint32_t i);           /* i < nparams: a name */
MSF_API bool msf_sema_decl_condition(MsfDeclId id, uint32_t i, MsfSemaCondition *out); /* i < nconditions */
MSF_API bool msf_sema_decl_equate(MsfDeclId id, uint32_t i, MsfSemaEquate *out);    /* i < nequates */

/* A module's type (a declaration or an extension of one), its names the module's. */
typedef struct {
  uint32_t name;          /* a nested one's whole (`Outer.Inner`) */
  uint32_t file;
  uint32_t kind;          /* the word it is declared with; MSF_SEMA_NO_NAME none */
  bool extends, final, nested, overloads;
  MsfSemaFacts facts;
  uint32_t nmembers;      /* its members (msf_sema_type_member i < nmembers) */
  uint32_t ngenerics;     /* then its own type parameters (nmembers <= i < nmembers + ngenerics) */
  uint32_t ninherits;     /* the names of what it inherits (msf_sema_type_inherit) */
  uint32_t required_first, nrequired; /* of those, what its `where Self: P` says */
  uint32_t nparams;       /* its type parameters' names (msf_sema_type_param) */
  uint32_t nconditions, nmember_conditions; /* `where T: P`; `where Self.A: P` (msf_sema_type_condition) */
  uint32_t nequates;      /* `where A == B` (msf_sema_type_equate) */
  MsfDeclId decl;          /* its declaration (`struct S`); MSF_DECL_NONE: an extension, or one in a
                             body (no entry of the table) */
} MsfSemaTypeInfo;
MSF_API bool msf_module_type(const MsfModule *module, uint32_t type, MsfSemaTypeInfo *out);
MSF_API MsfDeclId msf_sema_type_member(const MsfModule *module, uint32_t type, uint32_t i);
MSF_API uint32_t msf_sema_type_inherit(const MsfModule *module, uint32_t type, uint32_t i);
MSF_API uint32_t msf_sema_type_param(const MsfModule *module, uint32_t type, uint32_t i);
MSF_API bool msf_sema_type_condition(const MsfModule *module, uint32_t type, uint32_t i, bool member,
                       MsfSemaCondition *out);
MSF_API bool msf_sema_type_equate(const MsfModule *module, uint32_t type, uint32_t i, MsfSemaEquate *out);
MSF_API uint32_t msf_module_naliases(const MsfModule *module);
MSF_API bool msf_module_alias(const MsfModule *module, uint32_t i, MsfSemaTypeAlias *out);

/* By a name's text, the module sealed: into out, up to room; how many there are. Its types of
   the name (declared and extended); its outermost declarations; a type's members. */
MSF_API uint32_t msf_module_types_named(const MsfModule *module, const char *text, uint32_t length,
                               uint32_t *types, uint32_t room);
MSF_API uint32_t msf_module_tops_named(const MsfModule *module, const char *text, uint32_t length,
                              MsfDeclId *out, uint32_t room);
MSF_API uint32_t msf_sema_type_members_named(const MsfModule *module, uint32_t type, const char *text,
                               uint32_t length, MsfDeclId *out, uint32_t room);

/* What declares the nominal type t of the result (an expression's, a declaration's, an argument of
   one: its name): status MSF_SEMA_TYPE_BUILTIN when the compiler's own (`Any`), MSF_SEMA_TYPE_UNKNOWN
   when it is none of the result's, or not nominal (a tuple, a function, a type parameter:
   msf_sema_param_decl). */
MSF_API MsfSemaTypeDecl msf_sema_ty_decl(const MsfSemaResult *result, MsfSemaTy t);

/* Whether a result's type `type` conforms to `protocol` (a protocol's declaration handle, e.g.
   from msf_module_types_named -> msf_module_type.decl or msf_sema_ty_decl): 1 yes, 0 no, -1 not
   known (open imports, unresolved type/protocol, or depth/engine limit). Includes declarations
   and extensions in the file, its module and imported modules, refined protocols (`Hashable` =>
   `Equatable`), synthesized/implied conformances, and conditional conformances (`[T]: Equatable`
   when `T: Equatable`). Read-only: does not mutate `result` or `result->names`. */
enum {
  MSF_SEMA_CONFORMS_UNKNOWN = -1,
  MSF_SEMA_CONFORMS_NO = 0,
  MSF_SEMA_CONFORMS_YES = 1,
};
MSF_API int msf_sema_conforms(const MsfSemaTables *rules, const MsfSemaResult *result,
                              MsfSemaTy type, MsfDeclId protocol);
/* Scope-aware variant of msf_sema_conforms for generic parameters that share a spelling across
   scopes (`scope` is a scope id in `result->scopes`, or -1 when unknown). */
MSF_API int msf_sema_conforms_in_scope(const MsfSemaTables *rules, const MsfSemaResult *result,
                                       int32_t scope, MsfSemaTy type, MsfDeclId protocol);

/* The declaration whose hidden type (`some P`: MsfSemaTy.opaque; an optional of one) the type of an
   expression (its node: msf_sema_hidden_by) or of a declaration (msf_sema_decl_hidden_by, decl_tys')
   is: `f()` of `func f() -> some P`, `x` of `let x = f()`, `let y: some P = …` itself
   (MsfSemaResult.opaques has what a declaration of the file's is); MSF_DECL_NONE: none, not known
   (MSF_SEMA_DECISIONS). */
MSF_API MsfDeclId msf_sema_hidden_by(const MsfSemaResult *result, uint32_t node);
MSF_API MsfDeclId msf_sema_decl_hidden_by(const MsfSemaResult *result, uint32_t decl);

/* What declares the type parameter `name` seen in scope `scope` (a result's type of kind
   MSF_SEMA_TY_GENERIC_PARAM, at a node: msf_sema_node_scope): the nearest scope out that declares
   it, or, in an extension, the type it extends' (a module's: MSF_DECL_MEMBER); MSF_DECL_NONE not found. */
MSF_API MsfDeclId msf_sema_param_decl(const MsfSemaResult *result, uint32_t scope, uint32_t name);
/* The choice made at a node (MSF_SEMA_DECISIONS; a node of several, `S(x:)`'s type and initializer:
   the last); NULL none. */
MSF_API const MsfSemaDecision *msf_sema_decision_at(const MsfSemaResult *result, uint32_t node);

/* The conversions of a node's value (MSF_SEMA_DECISIONS): how many, the first at *first (its parts follow
   their parent, by `parent`). */
MSF_API uint32_t msf_sema_conversions_at(const MsfSemaResult *result, uint32_t node, uint32_t *first);

/* The literal value recorded for a node (MSF_SEMA_DECISIONS); NULL none. */
MSF_API const MsfSemaLiteralValue *msf_sema_literal_at(const MsfSemaResult *result, uint32_t node);

/* The opaque underlying-type record for a file declaration (MSF_SEMA_DECISIONS); NULL none. */
MSF_API const MsfSemaOpaque *msf_sema_opaque_of(const MsfSemaResult *result, uint32_t decl);

/* The superclass override record for a file member declaration (`overrides … records`); NULL none. */
MSF_API const MsfSemaOverride *msf_sema_override_of(const MsfSemaResult *result, uint32_t decl);

/* The captures of a closure or local-function body node (MSF_SEMA_DECISIONS): how many, contiguous
   starting at *first (0 when none). */
MSF_API uint32_t msf_sema_captures_of(const MsfSemaResult *result, uint32_t closure, uint32_t *first);

/* The write access path recorded for a written expression node (MSF_SEMA_DECISIONS); NULL none. */
MSF_API const MsfSemaAccess *msf_sema_access_at(const MsfSemaResult *result, uint32_t node);

/* The innermost scope a node is in (MSF_SEMA_DECISIONS); UINT32_MAX not known. */
MSF_API uint32_t msf_sema_node_scope(const MsfSemaResult *result, uint32_t node);

/* The text a message shows of a name of a result's table (a type's told apart by its module, an
   identity name: its type's own text, `Data`); NULL none. */
MSF_API const uint8_t *msf_sema_name_shown(const MsfNames *names, uint32_t name, uint32_t *length);

/* The result's diagnostic k as its message writes it (the spec's message, {name}, {other}, {third}:
   the names it says, a type written by another name with what it is: `'X.Input' (aka 'Int')`;
   {file}: the file's name, without its directories), into text: its length (more than room:
   cut). Whether it is an error: rules->diags[result->diags[k].diag].warning. */
MSF_API size_t msf_sema_diag_message(const MsfSemaTables *rules, const MsfSemaResult *result, size_t k, const char *file,
                       char *text, size_t room);

/* A fact by its name in the spec (`fact defaulted …`); -1 none. */
MSF_API int32_t msf_sema_fact_named(const MsfSemaTables *rules, const char *name);

/* Texts, into a caller's room (cut to room - 1, ended by a 0): the length it has (more than room:
   cut; 0: not known). A type as a message writes it, its names of `names`, its arguments of
   `tyargs` (a result's, msf_module_tyarg's), `module` telling a protocol's value (`any P`; NULL
   none). A declaration by its handle (a file's: result's), qualified by its module and its owner
   type, with its labels (`Swift.Array.append(_:)`); MSF_SEMA_SPELL_TYPE: and its type after (` : (Int)
   -> ()`, as its declaration says it). The name is no handle: two declarations may write one. */
enum { MSF_SEMA_SPELL_TYPE = 1 };
MSF_API size_t msf_sema_ty_spelled(const MsfSemaTables *rules, const MsfNames *names, const MsfSemaTy *tyargs,
                     const MsfModule *module, MsfSemaTy t, char *text, size_t room);
MSF_API size_t msf_decl_spelled(const MsfSemaTables *rules, const MsfSemaResult *result, MsfDeclId id, unsigned how,
                       char *text, size_t room);

/* A tuple type's or a function type's shape (types/shape.c): the label of element i of a tuple
   (NULL none), the words written before (after: after) the type of parameter i of a function
   (NULL none), the arrow a function's rules write it with (NULL: no rule says). *length is the
   text's. */
MSF_API const uint8_t *msf_sema_tuple_label(const MsfNames *names, MsfSemaTy tuple, uint32_t i, uint32_t *length);
MSF_API const uint8_t *msf_sema_param_words(const MsfNames *names, MsfSemaTy function, uint32_t i, bool after,
                              uint32_t *length);
MSF_API const uint8_t *msf_sema_function_arrow(const MsfSemaTables *rules, uint32_t *length);
MSF_API bool msf_sema_param_has_tail(const MsfNames *names, MsfSemaTy function, uint32_t i);

#endif
