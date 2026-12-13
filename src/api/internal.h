/* src/api/internal.h — internal storage and helpers for the public msf.h API. */
#ifndef MSF_API_INTERNAL_H
#define MSF_API_INTERNAL_H

#include "msf.h"

#include <string.h>

#include "driver/internal.h"
#include "msf/swift_scope.gen.h"

extern const MsfLexerTables msf_lexer_tables_swift;
extern const MsfParserTables msf_parser_tables_swift;

_Static_assert(sizeof(MsfSemaTy) == sizeof(((MsfType *)0)->_words),
               "MsfType._words must match sizeof(MsfSemaTy)");

struct MsfTypeContext {
    const struct MsfResultStorage *storage;
    const MsfNames *names;
    const MsfSemaTy *tyargs;       /* non-NULL for file contexts; NULL for module contexts */
    const MsfModule *module;       /* owning module (for module contexts or file's module) */
    const MsfSemaResult *sema;     /* non-NULL for file contexts; NULL for module contexts */
};

struct MsfFileContext {
    const struct MsfResultStorage *storage;
    const FileJob *job;
    MsfTypeContext type_ctx;
    uint32_t file_index;
};

typedef struct MsfResultStorage {
    MsfResult pub;
    MsfSession *session;

    MsfFile *files;
    MsfSemantic *semantics;
    MsfFileContext *file_contexts;

    /* One MsfTypeContext per loaded module (session modules + loaded interfaces). */
    MsfTypeContext *module_contexts;
    size_t module_context_count;

    /* Cached spec fact indices (resolved once when building the result). */
    int32_t fact_static;
    int32_t fact_class_member;
    int32_t fact_final;
    int32_t fact_mutating;
    int32_t fact_nonmutating;
    int32_t fact_override;
    int32_t fact_optional;
    int32_t fact_computed;
    int32_t fact_observed;
    int32_t fact_protocol;
    int32_t fact_instance_func;
    int32_t fact_binding;
    int32_t fact_weak_capture;
    int32_t fact_unowned_capture;
    int32_t fact_unowned_safe;
    int32_t fact_unowned_unsafe;
    int32_t effect_async;
    int32_t effect_throws;
} MsfResultStorage;

static inline const MsfResultStorage *msf_storage_of(const MsfResult *result) {
    return (const MsfResultStorage *)result;
}

static inline MsfType msf_type_wrap(MsfSemaTy raw, const MsfTypeContext *ctx) {
    MsfType out;
    memset(&out, 0, sizeof out);
    memcpy(out._words, &raw, sizeof raw);
    out._context = ctx;
    return out;
}

static inline MsfSemaTy msf_type_unwrap(MsfType type) {
    MsfSemaTy raw;
    memcpy(&raw, type._words, sizeof raw);
    return raw;
}

static inline MsfString msf_string_empty(void) {
    MsfString s = { NULL, 0 };
    return s;
}

static inline MsfString msf_string_from_name(const MsfNames *names, uint32_t id) {
    if (names == NULL || id == MSF_SEMA_NO_NAME) {
        return msf_string_empty();
    }
    uint32_t len = 0;
    const uint8_t *bytes = msf_names_text(names, id, &len);
    if (bytes == NULL) {
        return msf_string_empty();
    }
    MsfString s = { (const char *)bytes, (size_t)len };
    return s;
}

static inline MsfString msf_string_from_shown(const MsfNames *names, uint32_t id) {
    if (names == NULL || id == MSF_SEMA_NO_NAME) {
        return msf_string_empty();
    }
    uint32_t len = 0;
    const uint8_t *bytes = msf_sema_name_shown(names, id, &len);
    if (bytes == NULL) {
        return msf_string_from_name(names, id);
    }
    MsfString s = { (const char *)bytes, (size_t)len };
    return s;
}

/* Finds or returns the MsfTypeContext for a module within `storage`. */
const MsfTypeContext *msf_storage_module_context(const MsfResultStorage *storage,
                                                 const MsfModule *module);

#endif /* MSF_API_INTERNAL_H */
