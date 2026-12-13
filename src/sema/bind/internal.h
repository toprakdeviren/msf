/*
 * internal.h
 *
 * Internal interfaces shared among `bind/walk.c`, `bind/signatures.c`, `bind/universe.c`,
 * `bind/type_walk.c`, `bind/lookup.c`, and `bind/identity.c`.
 *
 * Only the files in src/sema/bind/ include this header.
 */

#ifndef MSF_SEMA_BIND_INTERNAL_H
#define MSF_SEMA_BIND_INTERNAL_H

#include "../internal.h"
#include "../typing.h"


/* ============================================================
 * PASS-1 TYPE, ALIAS, AND TREE HELPERS (walk.c, signatures.c)
 * ============================================================ */

uint32_t bind_kid_in_optional(
    const Bind *bind,
    const MsfParserNode *parent_node,
    uint16_t field
);
bool bind_add_type(
    Bind *bind,
    const MsfParserNode *type_node,
    const MsfSemaMembers *rule,
    uint32_t scope
);
bool bind_add_alias(
    Bind *bind,
    const MsfParserNode *alias_node,
    const MsfSemaAlias *rule
);


/* ============================================================
 * PASS-2 UNIVERSE, TYPE GRAPH, AND TARGET HELPERS
 * (universe.c, type_walk.c, lookup.c)
 * ============================================================ */

bool bind_add_target(MsfSemaResult *out, uint32_t target, MsfSemaRef *ref);
bool bind_add_place_from(
    Bind *bind,
    MsfSemaPlace place,
    size_t module_index,
    uint32_t from,
    uint32_t index,
    MsfSemaRef *ref
);
bool bind_hidden_outside(const Bind *bind, size_t module_index, const ModuleDecl *decl);
void bind_queue_name(
    Bind *bind,
    const uint8_t *text,
    uint32_t length,
    size_t *tail,
    bool *found
);

bool bind_associated_target(const Bind *bind, uint32_t target);
void bind_drop_twins(const Bind *bind, MsfSemaRef *ref);
void bind_drop_hidden_by_generic(const Bind *bind, MsfSemaRef *ref);
void bind_drop_hidden_nested_types(
    Bind *bind,
    MsfSemaRef *ref,
    uint32_t type_name,
    uint32_t before
);
void bind_drop_witnessed_associated(const Bind *bind, MsfSemaRef *ref);
void bind_keep_only_generics(const Bind *bind, MsfSemaRef *ref, uint32_t before);

bool bind_look_in_outer_generics(
    Bind *bind,
    const Chains *decl_chains,
    uint32_t type_name,
    MsfSemaRef *ref
);
bool bind_look_in_types_at(
    Bind *bind,
    const Chains *decl_chains,
    uint32_t type_name,
    MsfSemaRef *ref,
    bool *open,
    bool *known,
    bool within_self,
    int depth
);

#endif
