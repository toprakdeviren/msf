/*
 * identity.c
 *
 * Module-qualified and function-local type identity names.
 *
 * Lookups and the type solver key nominal types by their interned name id. Unqualified lookup in
 * a file prefers types declared in the file's own module over imported ones of the same spelling
 * (`Data` in the current module shadows `Foundation.Data`). When an imported type is referenced
 * unambiguously (through an imported signature via `import_ty` or an explicit module prefix such
 * as `Foundation.Data`), it receives a distinct identity name in `bind->names` encoding both the
 * type spelling and its defining module so member lookup, conformance checks, and conversions
 * distinguish the two types.
 *
 * Similarly, types declared inside a function or closure body (`func f() { struct S {} }`)
 * receive a token-tagged local identity name (`local_identity`) so sibling bodies declaring `S`
 * do not collide in nominal type tables.
 *
 * Control bytes (`1`, `2`, `3`) never appear in source identifiers:
 *   - Module identity: `IDENTITY_OPEN <type_text> IDENTITY_MODULE <module_name>`
 *   - Local identity:  `IDENTITY_OPEN <first_token_decimal> IDENTITY_LOCAL <type_text>`
 *
 * `msf_sema_name_shown` strips either identity wrapper when rendering user-facing diagnostics.
 */

#include "../internal.h"


enum {
    IDENTITY_OPEN = 1,
    IDENTITY_MODULE = 2,
    IDENTITY_LOCAL = 3
};


/* ============================================================
 * IDENTITY ENCODING AND DECODING
 * ============================================================ */

uint32_t local_identity(Bind *bind, uint32_t name, uint32_t token) {
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &length);

    uint8_t encoded[512];
    if (text == NULL || length + 13 > sizeof encoded) {
        return MSF_SEMA_NO_NAME;
    }

    encoded[0] = IDENTITY_OPEN;
    int digits = snprintf((char *)encoded + 1, sizeof encoded - 1, "%u", token);
    encoded[digits + 1] = IDENTITY_LOCAL;
    memcpy(encoded + digits + 2, text, length);

    uint32_t id = msf_names_add(bind->names, encoded, (uint32_t)digits + 2 + length);
    if (id == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return MSF_SEMA_NO_NAME;
    }

    return id;
}


/* Returns the byte offset where the written type spelling begins in a local identity, or 0. */
static uint32_t local_name_offset(const uint8_t *text, uint32_t length) {
    if (text == NULL || length < 3 || text[0] != IDENTITY_OPEN) {
        return 0;
    }

    const uint8_t *split = memchr(text + 1, IDENTITY_LOCAL, length - 1);
    return split != NULL ? (uint32_t)(split - text + 1) : 0;
}


bool identity_parts(
    const uint8_t *text,
    uint32_t length,
    const uint8_t **type,
    uint32_t *type_length,
    const uint8_t **module,
    uint32_t *module_length
) {
    if (text == NULL || length < 3 || text[0] != IDENTITY_OPEN) {
        return false;
    }

    const uint8_t *split = memchr(text + 1, IDENTITY_MODULE, length - 1);
    if (split == NULL) {
        return false;
    }

    *type = text + 1;
    *type_length = (uint32_t)(split - text - 1);
    *module = split + 1;
    *module_length = (uint32_t)(text + length - split - 1);
    return true;
}


const uint8_t *msf_sema_name_shown(const MsfNames *names, uint32_t name, uint32_t *length) {
    const uint8_t *text = msf_names_text(names, name, length);
    uint32_t raw_length = text != NULL ? *length : 0;

    const uint8_t *type_text = NULL;
    const uint8_t *module_text = NULL;
    uint32_t type_length = 0;
    uint32_t module_length = 0;

    if (identity_parts(text, raw_length, &type_text, &type_length, &module_text, &module_length)) {
        *length = type_length;
        return type_text;
    }

    uint32_t local_offset = local_name_offset(text, raw_length);
    if (local_offset != 0) {
        *length -= local_offset;
        return text + local_offset;
    }

    return text;
}


bool type_text_is(
    const uint8_t *own,
    uint32_t own_length,
    const uint8_t *name,
    uint32_t length
) {
    const uint8_t *type_text = NULL;
    const uint8_t *module_text = NULL;
    uint32_t type_length = 0;
    uint32_t module_length = 0;

    if (identity_parts(name, length, &type_text, &type_length, &module_text, &module_length)) {
        name = type_text;
        length = type_length;
    } else {
        uint32_t local_offset = local_name_offset(name, length);
        if (local_offset != 0) {
            name += local_offset;
            length -= local_offset;
        }
    }

    return same_bytes(own, own_length, name, length);
}


/* ============================================================
 * MODULE SHADOWING AND QUALIFICATION
 * ============================================================ */

/*
 * Checks whether the current module declares a top-level non-extension, non-overloading type of
 * spelling `(text, length)`, causing unqualified lookup to shadow imported types of that name.
 * Cached per interned file name in `bind->own_hides` (`0` = unqueried, `1` = no, `2` = yes).
 */
static bool own_module_hides_name(Bind *bind, const uint8_t *text, uint32_t length) {
    uint32_t file_name = msf_names_find(bind->names, text, length);
    uint8_t *cached = file_name != UINT32_MAX && file_name < bind->nown_hides
        ? &bind->own_hides[file_name]
        : NULL;

    if (cached != NULL && *cached != 0) {
        return *cached == 2;
    }

    bool hides = false;
    const MsfModule *own_module = bind->module != NULL ? bind->module : bind->alone;
    uint32_t own_name = own_module != NULL
        ? msf_names_find(&own_module->names, text, length)
        : UINT32_MAX;

    for (int32_t idx = own_name == UINT32_MAX ? -1 : chain(&own_module->types_by_name, own_name);
         idx >= 0 && !hides;
         idx = own_module->types_by_name.next[idx]) {
        const ModuleType *type = &own_module->types.v[idx];
        hides = !type->extends && !type->nested && !type->overloads;
    }

    const FileTypes *local_types = (file_name == UINT32_MAX || hides) ? NULL : file_types(bind);
    for (int32_t idx = local_types != NULL ? chain(&local_types->by_name, file_name) : -1;
         idx >= 0 && !hides;
         idx = local_types->by_name.next[idx]) {
        const MsfSemaType *type = &bind->out->types[idx];
        hides = !type->extends && !type->nested && !type->overloads;
    }

    if (cached != NULL) {
        *cached = hides ? 2 : 1;
    }
    return hides;
}


uint32_t identity_named(
    Bind *bind,
    const uint8_t *module,
    uint32_t module_length,
    const uint8_t *text,
    uint32_t length
) {
    const MsfModule *own_module = bind->module != NULL ? bind->module : bind->alone;
    bool is_own_module = own_module != NULL &&
                         own_module->name != NULL &&
                         same_bytes(own_module->name, strlen(own_module->name), module, module_length);

    uint8_t encoded[512];
    if (is_own_module ||
        module_length == 0 ||
        length + module_length + 2 > sizeof encoded ||
        !own_module_hides_name(bind, text, length)) {
        return msf_names_add(bind->names, text, length);
    }

    encoded[0] = IDENTITY_OPEN;
    memcpy(encoded + 1, text, length);
    encoded[1 + length] = IDENTITY_MODULE;
    memcpy(encoded + 2 + length, module, module_length);
    return msf_names_add(bind->names, encoded, length + module_length + 2);
}


uint32_t identity_name(
    Bind *bind,
    const MsfModule *module,
    const uint8_t *text,
    uint32_t length
) {
    const MsfModule *own_module = bind->module != NULL ? bind->module : bind->alone;
    if (module == own_module || module->name == NULL) {
        return msf_names_add(bind->names, text, length);
    }

    return identity_named(
        bind,
        (const uint8_t *)module->name,
        (uint32_t)strlen(module->name),
        text,
        length
    );
}


int32_t universe_named(const Bind *bind, const uint8_t *name, uint32_t length) {
    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        const char *module_name = bind->universe[mod_idx]->name;
        if (module_name != NULL && same_bytes(module_name, strlen(module_name), name, length)) {
            return (int32_t)mod_idx;
        }
    }
    return -1;
}


/* Finds the defining module name for `name` when unique (or owned by the current module). */
static const char *defining_module_of_type(Bind *bind, uint32_t name) {
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &length);

    const uint8_t *type_text = NULL;
    const uint8_t *module_text = NULL;
    uint32_t type_length = 0;
    uint32_t module_length = 0;

    if (identity_parts(text, length, &type_text, &type_length, &module_text, &module_length)) {
        int32_t mod_idx = universe_named(bind, module_text, module_length);
        return mod_idx >= 0 ? bind->universe[mod_idx]->name : NULL;
    }

    const char *found = NULL;
    for (size_t mod_idx = 0; text != NULL && mod_idx < bind->nuniverse; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        uint32_t mod_name = msf_names_find(&module->names, text, length);

        for (int32_t idx = mod_name == UINT32_MAX ? -1 : chain(&module->types_by_name, mod_name);
             idx >= 0;
             idx = module->types_by_name.next[idx]) {
            if (!module->types.v[idx].extends) {
                if (mod_idx == 0) {
                    return module->name;
                }
                if (found != NULL && found != module->name) {
                    return NULL;
                }
                found = module->name;
            }
        }
    }

    return found;
}


static uint32_t prepend_module_prefix(Bind *bind, uint32_t spelled, const char *module_name) {
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(bind->names, spelled, &length);

    Writer writer = { 0 };
    write_bytes(&writer, module_name, strlen(module_name));
    write_bytes(&writer, ".", 1);
    write_bytes(&writer, text, length);
    return written_name(bind, &writer);
}


static uint32_t primary_nominal_name(const Bind *bind, MsfSemaTy type) {
    for (int depth = 0; depth < TYPE_DEPTH; depth++) {
        if (type.kind == MSF_SEMA_TY_NOMINAL) {
            return type.name;
        }
        if (type.kind == MSF_SEMA_TY_EXISTENTIAL && type.nargs == 1) {
            return bind->out->tyargs[type.args].name;
        }
        if (msf_sema_ty_is_optional(type) ||
            msf_sema_ty_is_metatype(type) ||
            msf_sema_ty_is_opaque(type)) {
            type = msf_sema_ty_inner(bind->out->tyargs, type);
            continue;
        }
        break;
    }
    return MSF_SEMA_NO_NAME;
}


void qualify_alike(
    Bind *bind,
    MsfSemaTy one,
    MsfSemaTy other,
    uint32_t *one_spelled,
    uint32_t *other_spelled
) {
    uint32_t one_name = primary_nominal_name(bind, one);
    uint32_t other_name = primary_nominal_name(bind, other);

    if (*one_spelled != *other_spelled ||
        one_name == MSF_SEMA_NO_NAME ||
        other_name == MSF_SEMA_NO_NAME ||
        one_name == other_name) {
        return;
    }

    const char *one_module = defining_module_of_type(bind, one_name);
    const char *other_module = defining_module_of_type(bind, other_name);
    if (one_module == NULL || other_module == NULL || one_module == other_module) {
        return;
    }

    *one_spelled = prepend_module_prefix(bind, *one_spelled, one_module);
    *other_spelled = prepend_module_prefix(bind, *other_spelled, other_module);
}
