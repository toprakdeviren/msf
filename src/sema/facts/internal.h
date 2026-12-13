/*
 * internal.h
 *
 * Shared internal types and helpers across `src/sema/facts/`.
 *
 * Only files inside `src/sema/facts/` include this header; cross-subsystem entry points live in
 * `src/sema/internal.h` and `src/sema/facts.h`.
 *
 * File map:
 *   nodes.c                AST child/token inspection, declaration maker memoization, and
 *                          platform version parsing (`has_kid`, `maker_of`, `meets_target`)
 *   said.c                 `@available` custom diagnostic text and version extraction
 *                          (`said_text`, `version_requirement`, `version_text`)
 *   facts.c                lazy per-node `.scope` `fact` predicate evaluation and caching
 *   mark.c                 declaration/type fact materialization and late-fact cache refresh
 *   flags.c                upward `.scope` `context`/`reset` flag walk and placeholder lookup
 *   levels.c               access-level rank computation and `check levels` visibility pass
 *   relates.c              type-parameter argument relation queries (`call_relations`)
 *   decide.c               `.scope` `check` table clause evaluator (`decide`, `decide_said`)
 *   subjects.c             post-solve check subject enumeration and `check_calls` dispatcher
 *   closures.c             token-sorted `RefIndex`, escaping closure query (`closure_kept`),
 *                          and post-solve check entry (`check_closures_and_effects`)
 *   captures.c             closure and local-function capture recording (`keep_captures`)
 *   writes.c               mutation l-value traversal (`each_write`, `check_write_subjects`)
 *                          and access-path decision recording (`keep_accesses`)
 *   uses.c                 reference mutation claims (`ref_claims`) and declaration use masks
 *                          (`decl_uses`)
 *   conforms.c             bind-time conformance entry points, compiler synthesis eligibility,
 *                          protocol name resolution, and enum raw-type diagnostics
 *   witnesses.c            protocol requirement-vs-witness matching and extension default
 *                          specialization ranking
 *   conformance_records.c  conformance/witness/associated-type decision materialization,
 *                          cross-conformance binding sharing, and type-argument bound checks
 *   inits.c                class designated/convenience initializer inheritance, delegation,
 *                          and synthesized memberwise initializer rules
 *   overrides.c            class member override verification and `MsfSemaOverride` recording
 *   exhaustive.c           Maranget pattern-matrix exhaustiveness checker for `switch`
 *   cycles.c               value-type recursive containment cycle checker (`check cycles`)
 *   effects.c              closure unhandled effect diagnostics (`throws` / `async`)
 *   thrown.c               typed-throws call propagation checks (`check_typed_throws`)
 *   inherits.c             invalid supertype and duplicate conformance checks (`inherits`,
 *                          `again`)
 *   redeclare.c            same-scope duplicate declaration checks across `#if` branches
 *   unfound.c              unresolved reference and self-import diagnostics (`unfound`)
 *   unused.c               unused generic parameter and local declaration checks (`unused`)
 *   suppressed.c           suppressed protocol capability checks (`~Copyable` stored/case members)
 *   bodies.c               suppression of body-scoped warnings inside bodies that have errors
 */

#ifndef MSF_SEMA_FACTS_INTERNAL_H
#define MSF_SEMA_FACTS_INTERNAL_H

#include "../facts.h"
#include "../internal.h"
#include "../typing.h"


/* ============================================================================
 * AST TOKEN, CHILD, AND AVAILABILITY HELPERS (nodes.c, said.c, flags.c)
 * ============================================================================ */

bool words_are(const Bind *bind, uint32_t first, uint32_t end, MsfSemaList list);
bool words_end_with(const Bind *bind, uint32_t first, uint32_t end, MsfSemaList list);
bool kid_has(Bind *bind, uint32_t node_id, MsfSemaFacts all, MsfSemaFacts none);
uint32_t member_holders(
    Bind *bind,
    uint32_t declaration_node,
    uint16_t in_field,
    MsfSemaFacts facts,
    MsfSemaFacts excluded,
    U32Buf *holders
);
uint32_t type_with_params_name(Bind *bind, size_t type_idx);

uint32_t version_after_word(const Bind *bind, uint32_t node_id, uint32_t version_parts[3]);
int version_compare(const uint32_t left[3], const uint32_t right[3]);
bool meets_target(const Bind *bind, uint32_t node_id, const MsfSemaFact *fact);

uint32_t said_text(Bind *bind, uint32_t node_id);
bool version_requirement(Bind *bind, uint32_t node_id, MsfSemaVersion *out_version);
uint32_t version_text(Bind *bind, uint32_t node_id);

MsfSemaFlags flags_at_for(
    Bind *bind,
    uint32_t node_id,
    MsfSemaFlags needed,
    uint32_t *at_nodes,
    const MsfSemaRef *ref
);
uint32_t other_of(Bind *bind, uint32_t node_id, bool as_kind);
uint32_t text_of_field(Bind *bind, uint32_t node_id, uint16_t field);
void where_targets(
    const Bind *bind,
    const MsfSemaRef *ref,
    bool *elsewhere_out,
    bool *member_out
);
bool targets_at_top(const Bind *bind, const MsfSemaRef *ref);
bool on_other_base(const Bind *bind, uint32_t leaf_node);
uint32_t said_of(Bind *bind, const MsfSemaRef *ref);
uint32_t version_of(Bind *bind, const MsfSemaRef *ref);
uint32_t target_name(Bind *bind);

bool inits_of_type(Bind *bind, const MsfSemaRef *ref, uint32_t type_name);

/* Evaluates `MSF_SEMA_RELATES_*` between a call's first two type-parameter arguments (relates.c). */
uint8_t call_relations(
    Bind *bind,
    const Subject *subject,
    MsfSemaList kinds,
    uint32_t spelled_out[2]
);


/* ============================================================================
 * MUTATION WALK AND DECLARATION USE CLAIMS (writes.c, uses.c)
 * ============================================================================ */

/*
 * A mutated l-value: either a syntax chain prefix `node` up to child `upto` (`UINT32_MAX` = whole
 * node), or an implicit receiver declaration `decl` (`self`) referenced through a bare member at
 * `place`.
 */
typedef struct {
    uint32_t node;
    uint32_t upto;
    uint32_t decl;
    uint32_t place;
} Written;

/* One write site discovered in the tree together with its matching `.scope` `writes` rule. */
typedef struct {
    const MsfSemaWrites *rule;
    Written value;
    uint32_t at;
} Write;

typedef bool (*WriteVisit)(Bind *bind, void *ctx, const Write *write);
bool each_write(Bind *bind, WriteVisit visit, void *ctx);

/* Whether writing a member propagates mutation to its base (`writes through`). */
enum {
    THROUGH_NO,
    THROUGH_YES,
    THROUGH_UNKNOWN
};

int writes_through(Bind *bind, const MsfSemaRef *ref);

/* How writes classify each reference in `out->refs` (`uses.c`). */
enum {
    CLAIM_READ,
    CLAIM_STORE,
    CLAIM_MAYBE,
    CLAIM_MODIFY
};

const uint8_t *ref_claims(Bind *bind);
uint8_t *decl_uses(Bind *bind);


/* ============================================================================
 * PROTOCOL CONFORMANCE, SYNTHESIS, AND WITNESS MATCHING
 * (conforms.c, witnesses.c, conformance_records.c)
 * ============================================================================ */

enum {
    MAX_PROTOCOLS = 8,
    MAX_MEANT     = 32,
    MAX_WITNESSES = 64,
    MAX_NAME      = 256
};

typedef struct {
    uint32_t names[MAX_PROTOCOLS];
    uint32_t n;
    uint16_t unknown;
    uint16_t skip_fact;
    bool force_structural;
    ConformsSeenRef *seen;
} ProtocolSet;

typedef struct {
    const MsfModule *module;
    const ModuleType *type;
} Protocol;

/* State for checking or recording one `(type_name, protocol)` conformance pair. */
typedef struct {
    Bind *bind;
    uint32_t type_name;
    uint32_t protocol_name;
    Protocol protocol;
    bool unmet;          /* at least one checked requirement lacked a valid witness */
    bool unmet_operator; /* first unmet requirement was an operator (`operator` fact) */
    bool open;           /* witness lookup encountered an open/incomplete import universe */
} Conformance;

typedef bool (*ElementVisit)(Bind *bind, const MsfParserNode *element, void *ctx);
void each_element(
    Bind *bind,
    size_t type_idx,
    int16_t element_kind,
    ElementVisit visit,
    void *ctx
);
bool bound_by(Bind *bind, uint32_t holder_node, uint32_t declared_node);
bool decl_lacks(Bind *bind, uint32_t decl_idx, const MsfSemaFact *rule, uint32_t *type_spelled);

bool is_protocol_kind(const Bind *bind, const MsfModule *module, uint32_t kind);
bool protocol_named(Bind *bind, uint32_t name, Protocol *found);
uint32_t protocols_meant(Bind *bind, uint32_t name, uint32_t *out_parts, uint32_t room);
uint32_t add_refined(Bind *bind, uint32_t *protocols, uint32_t count, uint32_t room);
int declared_parameter_bounds(
    Bind *bind,
    const MsfSemaType *owner,
    uint32_t param_name,
    uint32_t *bounds_out
);
int type_conforms(
    Bind *bind,
    const MsfSemaType *owner,
    MsfSemaTy ty,
    const ProtocolSet *wanted,
    int depth
);
bool synthesized(Bind *bind, uint32_t type_name, uint32_t protocol, uint32_t requirement);
bool synthesis_blocked_by_member(Bind *bind, uint32_t type_name, uint32_t protocol);
void check_raw_types(Bind *bind);

bool facts_is_plain_type(Bind *bind, const uint8_t *text, uint32_t length);
bool facts_of_protocol_extension(Bind *bind, const MsfModule *module, uint32_t member_index);
uint32_t facts_requirement_name(Conformance *conformance, const ModuleDecl *requirement);
void facts_check_requirement(Conformance *conformance, const ModuleDecl *requirement);
MsfSemaWitness facts_witness_record(
    Conformance *conformance,
    uint32_t member_index,
    const ModuleDecl *requirement,
    uint32_t req_name,
    Witness *first_out,
    bool *met_out
);

/* ============================================================================
 * SPARSE NODE-INDEXED MAP (levels.c, mark.c, subjects.c)
 * ============================================================================ */

typedef struct {
    uint32_t key;
    uint32_t val;
} NodeU32Entry;

typedef struct {
    NodeU32Entry *entries;
    uint32_t cap;
} NodeU32Map;

static inline bool node_u32_map_init(NodeU32Map *map, size_t max_entries) {
    map->entries = NULL;
    map->cap = 0;
    if (max_entries == 0) {
        return true;
    }
    if (max_entries > SIZE_MAX / 2) {
        return false;
    }
    size_t target = max_entries * 2;
    size_t cap = 16;
    while (cap < target && cap <= (SIZE_MAX >> 1)) {
        cap <<= 1;
    }
    if (cap < target || cap > UINT32_MAX || cap > SIZE_MAX / sizeof *map->entries) {
        return false;
    }
    map->entries = new_array(cap, sizeof *map->entries);
    if (map->entries == NULL) {
        return false;
    }
    for (size_t i = 0; i < cap; i++) {
        map->entries[i].key = UINT32_MAX;
    }
    map->cap = (uint32_t)cap;
    return true;
}

static inline void node_u32_map_free(NodeU32Map *map) {
    free(map->entries);
    map->entries = NULL;
    map->cap = 0;
}

static inline uint32_t node_u32_hash(uint32_t key) {
    key ^= key >> 16;
    key *= 0x7feb352du;
    key ^= key >> 15;
    key *= 0x846ca68bu;
    key ^= key >> 16;
    return key;
}

static inline uint32_t node_u32_map_get(const NodeU32Map *map, uint32_t key) {
    if (map == NULL || map->cap == 0 || key == UINT32_MAX) {
        return 0;
    }
    uint32_t mask = map->cap - 1;
    uint32_t slot = node_u32_hash(key) & mask;
    for (;;) {
        uint32_t cur = map->entries[slot].key;
        if (cur == key) {
            return map->entries[slot].val;
        }
        if (cur == UINT32_MAX) {
            return 0;
        }
        slot = (slot + 1) & mask;
    }
}

static inline uint32_t *node_u32_map_slot(NodeU32Map *map, uint32_t key) {
    uint32_t mask = map->cap - 1;
    uint32_t slot = node_u32_hash(key) & mask;
    for (;;) {
        uint32_t cur = map->entries[slot].key;
        if (cur == key) {
            return &map->entries[slot].val;
        }
        if (cur == UINT32_MAX) {
            map->entries[slot].key = key;
            map->entries[slot].val = 0;
            return &map->entries[slot].val;
        }
        slot = (slot + 1) & mask;
    }
}

int declared_level(
    Bind *bind,
    const NodeU32Map *type_at,
    const NodeU32Map *decl_at,
    uint32_t node_id,
    bool *outermost,
    bool *known,
    int *last
);

MsfSemaFacts facts_of_node_uncached(Bind *bind, uint32_t node_id, MsfSemaFacts wanted);

#endif /* MSF_SEMA_FACTS_INTERNAL_H */
