/*
 * write.c — Structural `MsfSemaTy` / `MsfDeclId` formatting and `same_ty`.
 *
 * Driven exclusively by `.scope` `write` punctuation marks, formats `MsfSemaTy`
 * trees (`ty_spelled`, `ty_shown`, `msf_sema_ty_spelled`) and declaration
 * handles (`msf_decl_spelled`) into surface or canonical text, and compares
 * resolved types for structural equivalence (`same_ty`).
 */

#include "internal.h"

/* ============================================================================
 * GROWING TEXT WRITER
 * ============================================================================ */

void write_bytes(Writer *writer, const void *bytes, size_t length) {
    if (writer->fixed) {
        append_fixed_text(writer->text, writer->room, &writer->length, bytes, length);
        return;
    }

    MAKE_ROOM_FOR(writer, writer->text, writer->length, writer->room, length);
    if (writer->length + length > writer->room) {
        return;
    }
    memcpy(writer->text + writer->length, bytes, length);
    writer->length += length;
}

void write_mark(const MsfSemaTables *rules, Writer *writer, int mark) {
    MsfSemaList spelling = rules->marks[mark];
    if (spelling.n) {
        write_bytes(
            writer,
            rules->text + rules->spellings[2 * spelling.at],
            rules->spellings[2 * spelling.at + 1]
        );
    }
}

void write_label(
    const MsfSemaTables *rules,
    Writer *writer,
    const MsfNames *names,
    uint32_t label
) {
    if (label == MSF_SEMA_NO_NAME || label == MSF_SEMA_ANY_LABEL) {
        write_mark(rules, writer, MSF_SEMA_MARK_UNLABELED);
        return;
    }
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(names, label, &length);
    write_bytes(writer, text, length);
}

uint32_t written_name(Bind *bind, Writer *writer) {
    uint32_t name =
        writer->out_of_memory
            ? UINT32_MAX
            : msf_names_add(bind->names, (const uint8_t *)writer->text, (uint32_t)writer->length);
    free(writer->text);
    *writer = (Writer){0};
    if (name == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return MSF_SEMA_NO_NAME;
    }
    return name;
}

/* ============================================================================
 * STRUCTURAL TYPE FORMATTING
 * ============================================================================ */

typedef enum {
    SPELL_NORMAL,
    SPELL_SUGAR,
    SPELL_CANONICAL
} SpellMode;

typedef struct {
    const MsfSemaTables *rules;
    const MsfNames *names;
    const MsfSemaTy *tyargs;
    Bind *bind;
    const MsfModule *module;
    const MsfModule *const *imported;
    size_t nimported;
    SpellMode mode;
} Spelling;

static bool ty_write(
    const Spelling *spelling,
    Writer *writer,
    MsfSemaTy type,
    bool top_existential,
    bool omit_outer_metatype
);

static int module_protocol(
    const MsfSemaTables *rules,
    const MsfModule *module,
    const uint8_t *text,
    uint32_t length
) {
    uint32_t name = msf_names_find(&module->names, text, length);
    int found = -1;
    for (int32_t idx = (name == UINT32_MAX) ? -1 : chain(&module->types_by_name, name);
         idx >= 0;
         idx = module->types_by_name.next[idx]) {
        const ModuleType *type = &module->types.v[idx];
        if (type->extends || type->kind == MSF_SEMA_NO_NAME) {
            continue;
        }
        if (type->is_protocol) {
            return 1;
        }
        found = 0;
    }
    return found;
}

static bool nominal_is_protocol(const Spelling *spelling, MsfSemaTy type) {
    if (type.kind != MSF_SEMA_TY_NOMINAL || type.calls) {
        return false;
    }
    if (spelling->bind) {
        return existential(spelling->bind, type);
    }
    if (!spelling->module) {
        return false;
    }

    uint32_t length = 0;
    const uint8_t *text = msf_names_text(spelling->names, type.name, &length);
    if (!text) {
        return false;
    }
    int found = module_protocol(spelling->rules, spelling->module, text, length);
    for (size_t idx = 0; found < 0 && idx < spelling->nimported; idx++) {
        if (spelling->imported[idx] != spelling->module) {
            found = module_protocol(spelling->rules, spelling->imported[idx], text, length);
        }
    }
    return found == 1;
}

static bool existential_spelled_any(const Spelling *spelling, MsfSemaTy type) {
    if (type.nargs > 1 || spelling->bind != NULL) {
        return true;
    }
    if (!spelling->module || type.nargs != 1 || !spelling->tyargs) {
        return false;
    }

    MsfSemaTy member = spelling->tyargs[type.args];
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(spelling->names, member.name, &length);
    if (!text) {
        return false;
    }
    int found = module_protocol(spelling->rules, spelling->module, text, length);
    for (size_t idx = 0; found < 0 && idx < spelling->nimported; idx++) {
        if (spelling->imported[idx] != spelling->module) {
            found = module_protocol(spelling->rules, spelling->imported[idx], text, length);
        }
    }
    return found != 0;
}

static bool needs_parens_for_optional(
    const Spelling *spelling,
    MsfSemaTy inner,
    bool top_existential
) {
    if (inner.kind == MSF_SEMA_TY_FUNCTION || inner.kind == MSF_SEMA_TY_OPAQUE) {
        return true;
    }
    if (inner.kind == MSF_SEMA_TY_GENERIC_PARAM && inner.implicit_some) {
        return true;
    }
    if (inner.kind == MSF_SEMA_TY_EXISTENTIAL && inner.nargs > 0) {
        return top_existential ? existential_spelled_any(spelling, inner) : (inner.nargs > 1);
    }
    if (top_existential && nominal_is_protocol(spelling, inner)) {
        return true;
    }
    return false;
}

static void write_words(Writer *writer, const uint8_t *words, uint32_t length) {
    if (!length) {
        return;
    }
    write_bytes(writer, words, length);
    write_bytes(writer, " ", 1);
}

static bool write_listed(
    const Spelling *spelling,
    Writer *writer,
    MsfSemaTy type,
    uint8_t between_mark,
    bool *first_io
) {
    bool is_pack = (type.kind == MSF_SEMA_TY_TUPLE && type.pack);
    uint32_t count = is_pack ? type.nargs : 1;
    for (uint32_t idx = 0; idx < count; idx++) {
        if (!*first_io) {
            write_mark(spelling->rules, writer, between_mark);
        }
        *first_io = false;
        MsfSemaTy elem = is_pack ? spelling->tyargs[type.args + idx] : type;
        if (!ty_write(spelling, writer, elem, true, false)) {
            return false;
        }
    }
    return true;
}

static void write_convention(const MsfSemaTables *rules, Writer *writer, MsfSemaTy fn_type) {
    const MsfSemaTypeOf *type_of =
        (rules->convention_type_of >= 0) ? &rules->type_ofs[rules->convention_type_of] : NULL;
    if (fn_type.convention == MSF_SEMA_CONVENTION_DEFAULT || !type_of ||
        !rules->marks[MSF_SEMA_MARK_CONVENTION_ATTR].n ||
        fn_type.convention >= type_of->convention_words.n) {
        return;
    }

    write_mark(rules, writer, MSF_SEMA_MARK_CONVENTION_ATTR);
    const uint32_t *attr = &rules->spellings[2 * type_of->convention_words.at];
    write_bytes(writer, rules->text + attr[0], attr[1]);
    write_mark(rules, writer, MSF_SEMA_MARK_CONVENTION_OPEN);
    const uint32_t *kind =
        &rules->spellings[2 * (type_of->convention_words.at + fn_type.convention)];
    write_bytes(writer, rules->text + kind[0], kind[1]);
    write_mark(rules, writer, MSF_SEMA_MARK_CONVENTION_CLOSE);
    write_bytes(writer, " ", 1);
}

static bool write_function(const Spelling *spelling, Writer *writer, MsfSemaTy fn_type) {
    const MsfSemaTables *rules = spelling->rules;
    uint32_t arrow_length = 0;
    const uint8_t *arrow = msf_sema_function_arrow(rules, &arrow_length);
    if (!arrow || !fn_type.nargs || !spelling->tyargs) {
        return false;
    }

    write_convention(rules, writer, fn_type);
    write_mark(rules, writer, MSF_SEMA_MARK_LIST_OPEN);

    uint32_t part_count = fn_type.nargs - fn_type.thrown;
    bool first = true;
    for (uint32_t idx = 0; idx + 1 < part_count; idx++) {
        uint32_t word_len = 0;
        MsfSemaTy param = spelling->tyargs[fn_type.args + idx];
        if (param.kind == MSF_SEMA_TY_TUPLE && param.pack) {
            if (!write_listed(spelling, writer, param, MSF_SEMA_MARK_LIST_BETWEEN, &first)) {
                return false;
            }
            continue;
        }
        if (!first) {
            write_mark(rules, writer, MSF_SEMA_MARK_LIST_BETWEEN);
        }
        first = false;

        const uint8_t *before =
            msf_sema_param_words(spelling->names, fn_type, idx, false, &word_len);
        write_words(writer, before, word_len);
        if (!ty_write(spelling, writer, param, true, false)) {
            return false;
        }
        const uint8_t *after =
            msf_sema_param_words(spelling->names, fn_type, idx, true, &word_len);
        write_bytes(writer, after, word_len);
    }
    write_mark(rules, writer, MSF_SEMA_MARK_LIST_CLOSE);

    for (uint32_t eff_idx = 0; eff_idx < rules->neffects; eff_idx++) {
        if ((fn_type.effects >> eff_idx) & 1) {
            write_bytes(writer, " ", 1);
            write_bytes(
                writer,
                rules->text + rules->effects[eff_idx].word,
                rules->effects[eff_idx].nword
            );
        }
    }

    write_bytes(writer, " ", 1);
    write_bytes(writer, arrow, arrow_length);
    write_mark(rules, writer, MSF_SEMA_MARK_RESULT);
    return ty_write(spelling, writer, spelling->tyargs[fn_type.args + part_count - 1], true, false);
}

static bool write_tuple(const Spelling *spelling, Writer *writer, MsfSemaTy tuple_type) {
    if (!tuple_type.nargs) {
        uint32_t length = 0;
        const uint8_t *name = msf_sema_name_shown(spelling->names, tuple_type.name, &length);
        if (name && length) {
            write_bytes(writer, name, length);
            return true;
        }
        write_mark(spelling->rules, writer, MSF_SEMA_MARK_LIST_OPEN);
        write_mark(spelling->rules, writer, MSF_SEMA_MARK_LIST_CLOSE);
        return true;
    }
    if (!spelling->tyargs) {
        return false;
    }

    write_mark(spelling->rules, writer, MSF_SEMA_MARK_LIST_OPEN);
    for (uint32_t idx = 0; idx < tuple_type.nargs; idx++) {
        uint32_t label_len = 0;
        if (idx > 0) {
            write_mark(spelling->rules, writer, MSF_SEMA_MARK_LIST_BETWEEN);
        }
        const uint8_t *label = msf_sema_tuple_label(spelling->names, tuple_type, idx, &label_len);
        if (label) {
            write_bytes(writer, label, label_len);
            write_mark(spelling->rules, writer, MSF_SEMA_MARK_LABEL);
        }
        if (!ty_write(spelling, writer, spelling->tyargs[tuple_type.args + idx], true, false)) {
            return false;
        }
    }
    write_mark(spelling->rules, writer, MSF_SEMA_MARK_LIST_CLOSE);
    return true;
}

static bool sugared(
    const MsfSemaTables *rules,
    const uint8_t *name,
    uint32_t length,
    uint32_t arg_count
) {
    for (uint32_t idx = 0; arg_count && idx < rules->nnamed_type_ofs; idx++) {
        const MsfSemaTypeOf *rule = &rules->type_ofs[rules->named_type_ofs[idx]];
        if (arg_count > rule->names.n) {
            continue;
        }
        const uint32_t *spelling = &rules->spellings[2 * (rule->names.at + arg_count - 1)];
        if (same_bytes(name, length, rules->text + spelling[0], spelling[1])) {
            return true;
        }
    }
    return false;
}

static bool write_arguments(
    const Spelling *spelling,
    Writer *writer,
    MsfSemaTy type,
    uint32_t from_idx,
    uint32_t to_idx
) {
    write_mark(spelling->rules, writer, MSF_SEMA_MARK_ARGUMENTS_OPEN);
    bool first = true;
    for (uint32_t idx = from_idx; idx < to_idx; idx++) {
        if (!write_listed(
                spelling,
                writer,
                spelling->tyargs[type.args + idx],
                MSF_SEMA_MARK_ARGUMENTS_BETWEEN,
                &first
            )) {
            return false;
        }
    }
    write_mark(spelling->rules, writer, MSF_SEMA_MARK_ARGUMENTS_CLOSE);
    return true;
}

static bool write_nested(
    const Spelling *spelling,
    Writer *writer,
    MsfSemaTy type,
    const uint8_t *name,
    uint32_t length
) {
    uint32_t dot = length;
    while (dot > 0 && name[dot - 1] != '.') {
        dot--;
    }
    if (!dot) {
        return false;
    }

    write_bytes(writer, name, dot - 1);
    if (!write_arguments(spelling, writer, type, 0, type.outer)) {
        return false;
    }
    write_bytes(writer, name + dot - 1, length - dot + 1);
    return type.outer == type.nargs ||
           write_arguments(spelling, writer, type, type.outer, type.nargs);
}

static bool write_nominal_core(const Spelling *spelling, Writer *writer, MsfSemaTy type) {
    const MsfSemaTables *rules = spelling->rules;
    uint32_t length = 0;
    const uint8_t *name = msf_sema_name_shown(spelling->names, type.name, &length);
    if (!name) {
        return false;
    }
    if (type.outer && type.outer <= type.nargs && spelling->tyargs) {
        return write_nested(spelling, writer, type, name, length);
    }

    bool use_sugar = spelling->mode != SPELL_CANONICAL && sugared(rules, name, length, type.nargs);
    if (use_sugar) {
        write_mark(rules, writer, MSF_SEMA_MARK_SUGARED_OPEN);
    } else {
        write_bytes(writer, name, length);
    }
    if (type.nargs && !use_sugar) {
        write_mark(rules, writer, MSF_SEMA_MARK_ARGUMENTS_OPEN);
    }

    bool first = true;
    uint8_t between = use_sugar ? MSF_SEMA_MARK_SUGARED_BETWEEN : MSF_SEMA_MARK_ARGUMENTS_BETWEEN;
    for (uint32_t idx = 0; idx < type.nargs; idx++) {
        if (!spelling->tyargs) {
            return false;
        }
        if (!write_listed(spelling, writer, spelling->tyargs[type.args + idx], between, &first)) {
            return false;
        }
    }
    if (type.nargs) {
        write_mark(
            rules,
            writer,
            use_sugar ? MSF_SEMA_MARK_SUGARED_CLOSE : MSF_SEMA_MARK_ARGUMENTS_CLOSE
        );
    }
    return true;
}

static bool write_composition_members(const Spelling *spelling, Writer *writer, MsfSemaTy type) {
    if (!spelling->tyargs) {
        return false;
    }
    for (uint32_t idx = 0; idx < type.nargs; idx++) {
        if (idx > 0) {
            write_bytes(writer, " & ", 3);
        }
        MsfSemaTy member = spelling->tyargs[type.args + idx];
        if (member.kind == MSF_SEMA_TY_NOMINAL) {
            if (!write_nominal_core(spelling, writer, member)) {
                return false;
            }
        } else if (!ty_write(spelling, writer, member, false, false)) {
            return false;
        }
    }
    return true;
}

static bool ty_write(
    const Spelling *spelling,
    Writer *writer,
    MsfSemaTy type,
    bool top_existential,
    bool omit_outer_metatype
) {
    if (!ty_is_resolved(type) || type.calls) {
        return false;
    }
    if (type.kind == MSF_SEMA_TY_TUPLE && type.pack && type.nargs == 1 && spelling->tyargs) {
        return ty_write(
            spelling,
            writer,
            spelling->tyargs[type.args],
            top_existential,
            omit_outer_metatype
        );
    }

    if (spelling->mode == SPELL_SUGAR && type.written &&
        !(type.kind == MSF_SEMA_TY_METATYPE && omit_outer_metatype) &&
        !(type.kind == MSF_SEMA_TY_GENERIC_PARAM && type.pack)) {
        uint32_t length = 0;
        const uint8_t *name = msf_sema_name_shown(spelling->names, type.written - 1, &length);
        if (name) {
            write_bytes(writer, name, length);
            return true;
        }
    }

    switch (type.kind) {
    case MSF_SEMA_TY_NOMINAL:
        if (top_existential && nominal_is_protocol(spelling, type)) {
            write_mark(spelling->rules, writer, MSF_SEMA_MARK_EXISTENTIAL);
        }
        return write_nominal_core(spelling, writer, type);

    case MSF_SEMA_TY_GENERIC_PARAM:
    case MSF_SEMA_TY_DYNAMIC_SELF: {
        uint32_t length = 0;
        const uint8_t *name = msf_sema_name_shown(spelling->names, type.name, &length);
        if (!name) {
            return false;
        }
        if (type.kind == MSF_SEMA_TY_GENERIC_PARAM && type.pack) {
            write_mark(spelling->rules, writer, MSF_SEMA_MARK_PACK);
        }
        write_bytes(writer, name, length);
        return true;
    }

    case MSF_SEMA_TY_DEPENDENT_MEMBER: {
        if (type.nargs != 1 || !spelling->tyargs) {
            return false;
        }
        uint32_t length = 0;
        const uint8_t *member = msf_sema_name_shown(spelling->names, type.name, &length);
        if (!member) {
            return false;
        }
        if (!ty_write(spelling, writer, spelling->tyargs[type.args], false, true)) {
            return false;
        }
        write_bytes(writer, ".", 1);
        write_bytes(writer, member, length);
        return true;
    }

    case MSF_SEMA_TY_OPTIONAL: {
        if (type.nargs != 1 || !spelling->tyargs) {
            return false;
        }
        MsfSemaTy inner = spelling->tyargs[type.args];
        if (spelling->mode == SPELL_CANONICAL && spelling->bind) {
            const char *opt_str = spelling->rules->text + spelling->rules->optional_text;
            uint32_t opt_len = spelling->rules->optional_ntext;
            if (opt_len) {
                write_bytes(writer, opt_str, opt_len);
                write_mark(spelling->rules, writer, MSF_SEMA_MARK_ARGUMENTS_OPEN);
                if (!ty_write(spelling, writer, inner, true, omit_outer_metatype)) {
                    return false;
                }
                write_mark(spelling->rules, writer, MSF_SEMA_MARK_ARGUMENTS_CLOSE);
                return true;
            }
        }

        bool parens = needs_parens_for_optional(spelling, inner, top_existential);
        if (parens) {
            write_mark(spelling->rules, writer, MSF_SEMA_MARK_LIST_OPEN);
        }
        if (!ty_write(spelling, writer, inner, top_existential, false)) {
            return false;
        }
        if (parens) {
            write_mark(spelling->rules, writer, MSF_SEMA_MARK_LIST_CLOSE);
        }
        write_mark(spelling->rules, writer, MSF_SEMA_MARK_OPTIONAL);
        return true;
    }

    case MSF_SEMA_TY_METATYPE: {
        if (type.nargs != 1 || !spelling->tyargs) {
            return false;
        }
        MsfSemaTy inner = spelling->tyargs[type.args];
        if (omit_outer_metatype) {
            if (spelling->mode == SPELL_SUGAR && type.written) {
                uint32_t length = 0;
                const uint8_t *name =
                    msf_sema_name_shown(spelling->names, type.written - 1, &length);
                if (name) {
                    write_bytes(writer, name, length);
                    return true;
                }
            }
            return ty_write(spelling, writer, inner, false, false);
        }

        bool is_proto_meta = type.metatype_kind == MSF_SEMA_METATYPE_PROTOCOL &&
                             spelling->rules->metatype_words.n > 1;
        if (inner.kind == MSF_SEMA_TY_EXISTENTIAL && inner.nargs > 0) {
            if (is_proto_meta) {
                bool parens = inner.nargs > 1;
                if (parens) {
                    write_mark(spelling->rules, writer, MSF_SEMA_MARK_LIST_OPEN);
                }
                if (!write_composition_members(spelling, writer, inner)) {
                    return false;
                }
                if (parens) {
                    write_mark(spelling->rules, writer, MSF_SEMA_MARK_LIST_CLOSE);
                }
            } else {
                bool parens = existential_spelled_any(spelling, inner);
                if (parens) {
                    write_mark(spelling->rules, writer, MSF_SEMA_MARK_LIST_OPEN);
                }
                if (!ty_write(spelling, writer, inner, parens, false)) {
                    return false;
                }
                if (parens) {
                    write_mark(spelling->rules, writer, MSF_SEMA_MARK_LIST_CLOSE);
                }
            }
        } else {
            bool parens = inner.kind == MSF_SEMA_TY_FUNCTION ||
                          inner.kind == MSF_SEMA_TY_OPAQUE ||
                          (inner.kind == MSF_SEMA_TY_GENERIC_PARAM && inner.implicit_some);
            if (parens) {
                write_mark(spelling->rules, writer, MSF_SEMA_MARK_LIST_OPEN);
            }
            if (!ty_write(spelling, writer, inner, inner.kind != MSF_SEMA_TY_NOMINAL, false)) {
                return false;
            }
            if (parens) {
                write_mark(spelling->rules, writer, MSF_SEMA_MARK_LIST_CLOSE);
            }
        }

        if (is_proto_meta) {
            const uint32_t *proto_sp =
                &spelling->rules->spellings[2 * (spelling->rules->metatype_words.at + 1)];
            write_bytes(writer, ".", 1);
            write_bytes(writer, spelling->rules->text + proto_sp[0], proto_sp[1]);
        } else {
            write_mark(spelling->rules, writer, MSF_SEMA_MARK_METATYPE);
        }
        return true;
    }

    case MSF_SEMA_TY_TUPLE:
        return write_tuple(spelling, writer, type);

    case MSF_SEMA_TY_FUNCTION:
        return write_function(spelling, writer, type);

    case MSF_SEMA_TY_EXISTENTIAL:
        if (type.nargs == 0) {
            return write_nominal_core(spelling, writer, type);
        }
        if (top_existential && existential_spelled_any(spelling, type)) {
            write_mark(spelling->rules, writer, MSF_SEMA_MARK_EXISTENTIAL);
        }
        return write_composition_members(spelling, writer, type);

    case MSF_SEMA_TY_OPAQUE: {
        if (type.nargs != 1 || !spelling->tyargs) {
            return false;
        }
        if (top_existential) {
            int mark = spelling->rules->marks[MSF_SEMA_MARK_OPAQUE].n
                           ? MSF_SEMA_MARK_OPAQUE
                           : MSF_SEMA_MARK_EXISTENTIAL;
            write_mark(spelling->rules, writer, mark);
        }
        return ty_write(spelling, writer, spelling->tyargs[type.args], false, false);
    }

    case MSF_SEMA_TY_PACK_EXPANSION:
        if (type.nargs != 1 || !spelling->tyargs) {
            return false;
        }
        write_mark(spelling->rules, writer, MSF_SEMA_MARK_PACK_EXPANSION);
        return ty_write(
            spelling,
            writer,
            spelling->tyargs[type.args],
            top_existential,
            omit_outer_metatype
        );
    }
    return false;
}

static uint32_t ty_spelled_as(Bind *bind, MsfSemaTy type, bool value, SpellMode mode) {
    Writer writer = {0};
    Spelling spelling = {
        bind->rules,
        bind->names,
        bind->out->tyargs,
        bind,
        NULL,
        NULL,
        0,
        mode,
    };
    if (!ty_write(&spelling, &writer, type, value, value)) {
        free(writer.text);
        return MSF_SEMA_NO_NAME;
    }
    return written_name(bind, &writer);
}

uint32_t format_type_with_params(
    Bind *bind,
    uint32_t name,
    const uint32_t *params,
    uint32_t nparams
) {
    Writer writer = { 0 };
    uint32_t len = 0;
    const uint8_t *base = msf_names_text(bind->names, name, &len);
    write_bytes(&writer, base, len);
    write_mark(bind->rules, &writer, MSF_SEMA_MARK_ARGUMENTS_OPEN);
    for (uint32_t idx = 0; idx < nparams; idx++) {
        if (idx != 0) {
            write_mark(bind->rules, &writer, MSF_SEMA_MARK_ARGUMENTS_BETWEEN);
        }
        uint32_t param_len = 0;
        const uint8_t *param = msf_names_text(bind->names, params[idx], &param_len);
        write_bytes(&writer, param, param_len);
    }
    write_mark(bind->rules, &writer, MSF_SEMA_MARK_ARGUMENTS_CLOSE);
    uint32_t written = written_name(bind, &writer);
    return written == MSF_SEMA_NO_NAME ? name : written;
}

uint32_t ty_spelled(Bind *bind, MsfSemaTy type, bool value) {
    return ty_spelled_as(bind, type, value, SPELL_NORMAL);
}

uint32_t ty_spelled_canonical(Bind *bind, MsfSemaTy type, bool value) {
    return ty_spelled_as(bind, type, value, SPELL_CANONICAL);
}

static size_t written_into(Writer *writer, bool ok, char *text, size_t room) {
    size_t length = ok ? writer->length : 0;
    return finish_fixed_text(text, room, length);
}

size_t msf_sema_ty_spelled(
    const MsfSemaTables *rules,
    const MsfNames *names,
    const MsfSemaTy *tyargs,
    const MsfModule *module,
    MsfSemaTy type,
    char *text,
    size_t room
) {
    Writer writer = {.text = text, .room = room, .fixed = true};
    Spelling spelling = {rules, names, tyargs, NULL, module, NULL, 0, SPELL_NORMAL};
    bool ok = ty_write(&spelling, &writer, type, true, false);
    return written_into(&writer, ok, text, room);
}

void note_aka(Bind *bind, uint32_t name, uint32_t aka) {
    MsfSemaResult *out = bind->out;
    if (name == MSF_SEMA_NO_NAME || aka == MSF_SEMA_NO_NAME) {
        return;
    }
    for (size_t idx = 0; idx < out->nakas; idx++) {
        if (out->akas[idx].name == name) {
            return;
        }
    }
    PUSH(out, out->akas, out->nakas, out->akas_cap, ((MsfSemaAka){name, aka}));
}

static bool has_sugar(const Bind *bind, MsfSemaTy type, int depth) {
    if (depth > TYPE_DEPTH) {
        return false;
    }
    if (type.written) {
        return true;
    }
    for (uint32_t idx = 0; idx < type.nargs; idx++) {
        if (has_sugar(bind, bind->out->tyargs[type.args + idx], depth + 1)) {
            return true;
        }
    }
    return false;
}

uint32_t ty_shown(Bind *bind, MsfSemaTy type, bool value, uint32_t *aka_out) {
    *aka_out = MSF_SEMA_NO_NAME;
    if (!bind->rules->marks[MSF_SEMA_MARK_AKA_OPEN].n || !has_sugar(bind, type, 0)) {
        return ty_spelled(bind, type, value);
    }

    uint32_t shown = ty_spelled_as(bind, type, value, SPELL_SUGAR);
    uint32_t canon = ty_spelled_as(bind, type, value, SPELL_CANONICAL);
    if (shown == MSF_SEMA_NO_NAME || canon == MSF_SEMA_NO_NAME) {
        return ty_spelled(bind, type, value);
    }
    if (shown != canon) {
        *aka_out = canon;
    }
    return shown;
}

/* ============================================================================
 * COMPOUND LABELED NAME FORMATTING
 * ============================================================================ */

static void write_compound(
    const MsfSemaTables *rules,
    Writer *writer,
    const MsfNames *names,
    uint32_t base,
    const uint32_t *labels,
    uint32_t count
) {
    bool all_unlabeled = count > 0;
    for (uint32_t idx = 0; idx < count; idx++) {
        all_unlabeled &= (labels[idx] == MSF_SEMA_NO_NAME);
    }

    uint32_t length = 0;
    const uint8_t *text = msf_names_text(names, base, &length);
    const MsfSemaInitializers *inits = &rules->initializers;
    write_bytes(writer, text, length);

    bool is_call_member =
        same_bytes(text, length, rules->text + inits->call_member, inits->ncall_member);
    if (!(all_unlabeled && !is_call_member)) {
        write_mark(rules, writer, MSF_SEMA_MARK_COMPOUND_OPEN);
        labels_written(rules, writer, names, labels, count);
        write_mark(rules, writer, MSF_SEMA_MARK_COMPOUND_CLOSE);
    }
}

uint32_t compound_name(
    Bind *bind,
    const MsfNames *names,
    uint32_t base,
    const uint32_t *labels,
    uint32_t count
) {
    Writer writer = {0};
    write_compound(bind->rules, &writer, names, base, labels, count);
    return written_name(bind, &writer);
}

void labels_written(
    const MsfSemaTables *rules,
    Writer *writer,
    const MsfNames *names,
    const uint32_t *labels,
    uint32_t count
) {
    for (uint32_t idx = 0; idx < count; idx++) {
        write_label(rules, writer, names, labels[idx]);
        write_mark(rules, writer, MSF_SEMA_MARK_COMPOUND_AFTER);
    }
}

/* ============================================================================
 * STRUCTURAL TYPE EQUIVALENCE (same_ty)
 * ============================================================================ */

MsfSemaTy optional_as_mark(Bind *bind, MsfSemaTy type) {
    uint32_t optional = optional_type_name(bind);
    if (type.kind == MSF_SEMA_TY_NOMINAL && type.nargs == 1 && !type.outer &&
        type.name == optional) {
        MsfSemaTy inner = optional_as_mark(bind, bind->out->tyargs[type.args]);
        MsfSemaTy made = ty_wrap_optional(bind, inner, false, true);
        made.calls = type.calls;
        made.written = type.written;
        return made;
    }
    return type;
}

static SameTy same_ty_args(Bind *bind, MsfSemaTy one, MsfSemaTy other, bool check_param_flags) {
    SameTy same = SAME_YES;
    for (uint32_t idx = 0; idx < one.nargs && same != SAME_NO; idx++) {
        MsfSemaTy left = bind->out->tyargs[one.args + idx];
        MsfSemaTy right = bind->out->tyargs[other.args + idx];
        if (check_param_flags && left.param_flags != right.param_flags) {
            return SAME_NO;
        }
        SameTy arg_same = same_ty(bind, left, right);
        same = (arg_same == SAME_YES) ? same : arg_same;
    }
    return same;
}

static SameTy same_existential_member(Bind *bind, MsfSemaTy left, MsfSemaTy right) {
    if (!ty_is_resolved(left) || !ty_is_resolved(right) || left.calls || right.calls) {
        return SAME_UNKNOWN;
    }
    if (left.kind != right.kind || left.name != right.name || left.nargs != right.nargs) {
        return SAME_NO;
    }
    return same_ty_args(bind, left, right, false);
}

static SameTy existential_subset(Bind *bind, MsfSemaTy sub, MsfSemaTy sup) {
    SameTy same = SAME_YES;
    for (uint32_t sub_idx = 0; sub_idx < sub.nargs; sub_idx++) {
        MsfSemaTy sub_member = bind->out->tyargs[sub.args + sub_idx];
        SameTy best = SAME_NO;
        for (uint32_t sup_idx = 0; sup_idx < sup.nargs && best != SAME_YES; sup_idx++) {
            SameTy match =
                same_existential_member(bind, sub_member, bind->out->tyargs[sup.args + sup_idx]);
            if (match == SAME_YES) {
                best = SAME_YES;
            } else if (match == SAME_UNKNOWN) {
                best = SAME_UNKNOWN;
            }
        }
        if (best == SAME_NO) {
            return SAME_NO;
        }
        if (best == SAME_UNKNOWN) {
            same = SAME_UNKNOWN;
        }
    }
    return same;
}

SameTy same_ty(Bind *bind, MsfSemaTy one, MsfSemaTy other) {
    if (!ty_is_resolved(one) || !ty_is_resolved(other) || one.calls || other.calls) {
        return SAME_UNKNOWN;
    }

    one = optional_as_mark(bind, one);
    other = optional_as_mark(bind, other);
    if (one.kind == MSF_SEMA_TY_NOMINAL) {
        one = upgrade_protocol_value(bind, one);
    }
    if (other.kind == MSF_SEMA_TY_NOMINAL) {
        other = upgrade_protocol_value(bind, other);
    }

    if (one.kind != other.kind || one.effects != other.effects ||
        one.metatype_kind != other.metatype_kind ||
        (one.kind == MSF_SEMA_TY_FUNCTION &&
         (one.convention != other.convention || one.non_escaping != other.non_escaping))) {
        return SAME_NO;
    }

    if (one.kind == MSF_SEMA_TY_EXISTENTIAL) {
        if ((one.nargs == 0) != (other.nargs == 0)) {
            return SAME_NO;
        }
        if (one.nargs == 0) {
            return (one.name == other.name) ? SAME_YES : SAME_NO;
        }
        SameTy fwd = existential_subset(bind, one, other);
        if (fwd == SAME_NO) {
            return SAME_NO;
        }
        SameTy bwd = existential_subset(bind, other, one);
        if (bwd == SAME_NO) {
            return SAME_NO;
        }
        return (fwd == SAME_UNKNOWN || bwd == SAME_UNKNOWN) ? SAME_UNKNOWN : SAME_YES;
    }

    if (one.nargs != other.nargs) {
        return SAME_NO;
    }

    switch (one.kind) {
    case MSF_SEMA_TY_GENERIC_PARAM:
        if (one.protocol_self != other.protocol_self) {
            return SAME_NO;
        }
        if (one.protocol_self) {
            return SAME_YES;
        }
        if (one.bound != other.bound) {
            return SAME_NO;
        }
        if (one.param_scope && other.param_scope) {
            if (one.param_scope == other.param_scope) {
                if (one.param_index != other.param_index || one.name != other.name) {
                    return SAME_NO;
                }
            } else if (one.param_depth != other.param_depth ||
                       one.param_index != other.param_index) {
                return SAME_NO;
            }
        } else if (one.name != other.name) {
            return SAME_NO;
        }
        break;

    case MSF_SEMA_TY_DYNAMIC_SELF:
        if (one.bound != other.bound) {
            return SAME_NO;
        }
        break;

    case MSF_SEMA_TY_DEPENDENT_MEMBER:
    case MSF_SEMA_TY_NOMINAL:
    case MSF_SEMA_TY_TUPLE:
    case MSF_SEMA_TY_FUNCTION:
        if (one.name != other.name) {
            return SAME_NO;
        }
        break;

    case MSF_SEMA_TY_OPAQUE:
        if (one.hidden_by && other.hidden_by && one.hidden_by != other.hidden_by) {
            return SAME_NO;
        }
        break;

    default:
        break;
    }
    return same_ty_args(bind, one, other, one.kind == MSF_SEMA_TY_FUNCTION);
}

/* ============================================================================
 * DECLARATION HANDLE FORMATTING
 * ============================================================================ */

static void write_decl_name(
    const MsfSemaTables *rules,
    Writer *writer,
    const MsfNames *names,
    uint32_t name,
    const MsfSemaParam *sig,
    uint32_t sig_count
) {
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(names, name, &length);
    write_bytes(writer, text, length);
    if (!sig) {
        return;
    }

    write_mark(rules, writer, MSF_SEMA_MARK_COMPOUND_OPEN);
    for (uint32_t idx = 0; idx < sig_count; idx++) {
        write_label(rules, writer, names, sig[idx].label);
        write_mark(rules, writer, MSF_SEMA_MARK_COMPOUND_AFTER);
    }
    write_mark(rules, writer, MSF_SEMA_MARK_COMPOUND_CLOSE);
}

static void write_part(
    const Spelling *spelling,
    Writer *writer,
    MsfSemaTy type,
    bool omit_outer_metatype
) {
    size_t before = writer->length;
    if (ty_write(spelling, writer, type, true, omit_outer_metatype)) {
        return;
    }
    writer->length = before;
    write_bytes(writer, "_", 1);
}

static void write_decl_type(
    const Spelling *spelling,
    Writer *writer,
    MsfSemaTy type,
    const MsfSemaParam *sig,
    uint32_t sig_count
) {
    if (!sig || !type.calls) {
        write_part(spelling, writer, type, true);
        return;
    }

    uint32_t arrow_length = 0;
    const uint8_t *arrow = msf_sema_function_arrow(spelling->rules, &arrow_length);
    write_mark(spelling->rules, writer, MSF_SEMA_MARK_LIST_OPEN);
    for (uint32_t idx = 0; idx < sig_count; idx++) {
        if (idx > 0) {
            write_mark(spelling->rules, writer, MSF_SEMA_MARK_LIST_BETWEEN);
        }
        write_part(spelling, writer, sig[idx].type, false);
        if (sig[idx].flags & MSF_SEMA_PARAM_COLLECTED) {
            write_mark(spelling->rules, writer, MSF_SEMA_MARK_VARIADIC);
        }
    }
    write_mark(spelling->rules, writer, MSF_SEMA_MARK_LIST_CLOSE);
    write_bytes(writer, " ", 1);
    write_bytes(writer, arrow, arrow ? arrow_length : 0);
    write_bytes(writer, " ", 1);
    type.calls = false;
    write_part(spelling, writer, type, false);
}

static const MsfSemaParam *signature_at(const MsfSemaParam *sigs, uint32_t sig_offset) {
    static const MsfSemaParam no_parameters[1];
    if (sig_offset == MSF_SEMA_NO_NAME) {
        return NULL;
    }
    return sigs ? (sigs + sig_offset) : no_parameters;
}

static bool write_module_decl(
    const MsfSemaTables *rules,
    Writer *writer,
    const MsfSemaResult *result,
    MsfDeclId decl_id,
    unsigned how
) {
    const MsfModule *module = decl_id.module;
    const ModuleDecls *list = (decl_id.where == MSF_DECL_TOP) ? &module->top : &module->members;
    if (decl_id.index >= list->n) {
        return false;
    }

    const ModuleDecl *decl = &list->v[decl_id.index];
    if (module->name) {
        write_bytes(writer, module->name, strlen(module->name));
        write_bytes(writer, ".", 1);
    }
    if (decl->owner != UINT32_MAX && decl->owner < module->types.n) {
        uint32_t length = 0;
        const uint8_t *owner =
            msf_sema_name_shown(&module->names, module->types.v[decl->owner].name, &length);
        write_bytes(writer, owner, length);
        write_bytes(writer, ".", 1);
    }

    const MsfSemaParam *sig = signature_at(module->sigs.v, decl->sig);
    write_decl_name(rules, writer, &module->names, decl->name, sig, decl->nsig);
    if (how & MSF_SEMA_SPELL_TYPE) {
        Spelling spelling = {
            rules,
            &module->names,
            module->tyargs.v,
            NULL,
            decl->parameter ? NULL : module,
            (result && !decl->parameter) ? result->imported : NULL,
            (result && !decl->parameter) ? result->nimported : 0,
            SPELL_NORMAL,
        };
        write_bytes(writer, " : ", 3);
        write_decl_type(&spelling, writer, decl->type, sig, decl->nsig);
    }
    return true;
}

static bool write_file_decl(
    const MsfSemaTables *rules,
    Writer *writer,
    const MsfSemaResult *result,
    MsfDeclId decl_id,
    unsigned how
) {
    if (!result || !result->names || decl_id.index >= result->ndecls) {
        return false;
    }

    const MsfDecl *decl = &result->decls[decl_id.index];
    const MsfSemaParam *sig = signature_at(result->sigs, decl->sig);
    write_decl_name(rules, writer, result->names, decl->name, sig, decl->nsig);
    if (how & MSF_SEMA_SPELL_TYPE) {
        Spelling spelling = {
            rules,
            result->names,
            result->tyargs,
            NULL,
            decl->parameter ? NULL : result->module,
            decl->parameter ? NULL : result->imported,
            decl->parameter ? 0 : result->nimported,
            SPELL_NORMAL,
        };
        write_bytes(writer, " : ", 3);
        write_decl_type(&spelling, writer, decl->type, sig, decl->nsig);
    }
    return true;
}

size_t msf_decl_spelled(
    const MsfSemaTables *rules,
    const MsfSemaResult *result,
    MsfDeclId decl_id,
    unsigned how,
    char *text,
    size_t room
) {
    Writer writer = {.text = text, .room = room, .fixed = true};
    bool ok = false;
    if (decl_id.where == MSF_DECL_MODULE && decl_id.module && decl_id.module->name) {
        write_bytes(&writer, decl_id.module->name, strlen(decl_id.module->name));
        ok = true;
    } else if (decl_id.where == MSF_DECL_TOP || decl_id.where == MSF_DECL_MEMBER) {
        ok = decl_id.module && write_module_decl(rules, &writer, result, decl_id, how);
    } else if (decl_id.where == MSF_DECL_FILE) {
        ok = write_file_decl(rules, &writer, result, decl_id, how);
    }
    return written_into(&writer, ok, text, room);
}
