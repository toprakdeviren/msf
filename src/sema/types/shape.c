/*
 * shape.c — Canonical shape names for tuple labels and function parameter words.
 *
 * Tuple element labels and function parameter modifier words (`inout`, `...`)
 * are interned into `MsfNames` as compact shape records (`MsfSemaTy.name`) so
 * they travel across module tables like any other name:
 *
 *   tuple      field i: element i's label (empty when unlabeled)
 *   function   field i: modifier words before parameter i's type (`inout`),
 *              followed by `SHAPE_WORD_END`, followed by tail words (`...`)
 *
 * Trailing empty fields are omitted so any arity with no labels or parameter
 * words shares a single canonical empty shape. Function effects (`MsfSemaTy.effects`)
 * and the function arrow (`msf_sema_function_arrow`) come directly from `.scope` rules.
 */

#include "internal.h"

enum {
    SHAPE_HEAD = 1,
    SHAPE_FIELD_END = 0x1f,
    SHAPE_WORD_END = 0x1e,
    SHAPE_INLINE = 512
};

typedef struct {
    char inline_text[SHAPE_INLINE];
    char *heap_text;
    size_t cap;
    size_t length;
    size_t kept;
    bool out_of_memory;
} ShapeText;

/* ============================================================================
 * GROWING SHAPE BUFFER
 * ============================================================================ */

static void shape_start(ShapeText *shape) {
    shape->heap_text = NULL;
    shape->cap = SHAPE_INLINE;
    shape->inline_text[0] = SHAPE_HEAD;
    shape->length = 1;
    shape->kept = 1;
    shape->out_of_memory = false;
}

static void shape_free(ShapeText *shape) {
    free(shape->heap_text);
    shape->heap_text = NULL;
}

static bool shape_grow(ShapeText *shape, size_t needed) {
    if (needed <= shape->cap) {
        return true;
    }

    size_t next_cap = shape->cap ? shape->cap * 2 : SHAPE_INLINE;
    while (next_cap < needed) {
        next_cap *= 2;
    }
    if (next_cap > UINT32_MAX) {
        shape->out_of_memory = true;
        return false;
    }

    char *grown = NULL;
    if (shape->heap_text) {
        grown = realloc(shape->heap_text, next_cap);
    } else {
        grown = malloc(next_cap);
        if (grown) {
            memcpy(grown, shape->inline_text, shape->length);
        }
    }
    if (!grown) {
        shape->out_of_memory = true;
        return false;
    }

    shape->heap_text = grown;
    shape->cap = next_cap;
    return true;
}

static void shape_put(ShapeText *shape, const void *bytes, size_t length) {
    if (shape->out_of_memory || !length) {
        return;
    }
    if (!shape_grow(shape, shape->length + length + 1)) {
        return;
    }
    char *buf = shape->heap_text ? shape->heap_text : shape->inline_text;
    memcpy(buf + shape->length, bytes, length);
    shape->length += length;
}

static void shape_field_end(ShapeText *shape, bool has_content) {
    if (has_content) {
        shape->kept = shape->length;
    }
    shape_put(shape, (char[]){SHAPE_FIELD_END}, 1);
}

static uint32_t shape_name(Bind *bind, ShapeText *shape) {
    if (shape->out_of_memory) {
        bind->out->out_of_memory = true;
        shape_free(shape);
        return MSF_SEMA_NO_NAME;
    }

    const char *text = shape->heap_text ? shape->heap_text : shape->inline_text;
    uint32_t name = msf_names_add(bind->names, (const uint8_t *)text, (uint32_t)shape->kept);
    shape_free(shape);
    if (name == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return MSF_SEMA_NO_NAME;
    }
    return name;
}

/* ============================================================================
 * TUPLES & BUILTIN EXISTENTIALS
 * ============================================================================ */

uint32_t tuple_labels_name(Bind *bind, const uint32_t *labels, uint32_t count) {
    if (!count) {
        if (bind->rules->vocab_empty_tuple != MSF_SEMA_VOCAB_NONE) {
            return vocab_name(bind, bind->rules->vocab_empty_tuple);
        }
        Writer writer = {0};
        write_mark(bind->rules, &writer, MSF_SEMA_MARK_LIST_OPEN);
        write_mark(bind->rules, &writer, MSF_SEMA_MARK_LIST_CLOSE);
        return written_name(bind, &writer);
    }

    ShapeText shape;
    shape_start(&shape);
    for (uint32_t index = 0; index < count; index++) {
        const MsfLexerToken *label_token =
            (labels[index] == UINT32_MAX)
                ? NULL
                : &bind->tokens[node(bind, labels[index])->first];
        if (label_token) {
            shape_put(&shape, bind->src + label_token->pos, label_token->len);
        }
        shape_field_end(&shape, label_token != NULL);
    }
    return shape_name(bind, &shape);
}

uint32_t tuple_label_names(Bind *bind, const uint32_t *label_names, uint32_t count) {
    if (!count) {
        return tuple_labels_name(bind, NULL, 0);
    }

    ShapeText shape;
    shape_start(&shape);
    for (uint32_t index = 0; index < count; index++) {
        uint32_t name = label_names ? label_names[index] : MSF_SEMA_NO_NAME;
        if (name != MSF_SEMA_NO_NAME) {
            uint32_t len = 0;
            const uint8_t *text = msf_names_text(bind->names, name, &len);
            if (text && len) {
                shape_put(&shape, text, len);
                shape_field_end(&shape, true);
                continue;
            }
        }
        shape_field_end(&shape, false);
    }
    return shape_name(bind, &shape);
}

bool builtin_existential_name(const Bind *bind, uint32_t name) {
    if (name == MSF_SEMA_NO_NAME) {
        return false;
    }
    const MsfSemaList tops = bind->rules->tops;
    uint32_t mask = bind->rules->tops_existential_mask;
    bool matches_top = false;
    for (uint32_t i = 0; i < tops.n && mask != 0; i++) {
        if (((mask >> i) & 1u) != 0 && vocab_slot_equals_name(bind, tops.at + i, name)) {
            matches_top = true;
            break;
        }
    }
    if (!matches_top) {
        return false;
    }

    if (bind->nuniverse && nominal_named((Bind *)bind, name)) {
        return false;
    }
    for (size_t type_idx = 0; !bind->nuniverse && type_idx < bind->out->ntypes; type_idx++) {
        if (!bind->out->types[type_idx].extends && bind->out->types[type_idx].name == name) {
            return false;
        }
    }
    return true;
}

MsfSemaTy named_ty(Bind *bind, uint8_t kind, uint32_t name) {
    if (vocab_equals_name(bind, bind->rules->vocab_empty_tuple, name)) {
        return ty_plain(MSF_SEMA_TY_TUPLE, name);
    }
    if (kind == MSF_SEMA_TY_NOMINAL && builtin_existential_name(bind, name)) {
        return ty_plain(MSF_SEMA_TY_EXISTENTIAL, name);
    }
    return ty_plain(kind, name);
}

/* ============================================================================
 * FUNCTION PARAMETER SHAPES
 * ============================================================================ */

static void put_tokens(const Bind *bind, ShapeText *shape, uint32_t from_tok, uint32_t to_tok) {
    for (uint32_t index = from_tok; index < to_tok; index++) {
        const MsfLexerToken *token = &bind->tokens[index];
        if (index > from_tok &&
            token->pos > bind->tokens[index - 1].pos + bind->tokens[index - 1].len) {
            shape_put(shape, " ", 1);
        }
        shape_put(shape, bind->src + token->pos, token->len);
    }
}

uint32_t function_shape(Bind *bind, const ParamWords *params, uint32_t count) {
    ShapeText shape;
    shape_start(&shape);
    for (uint32_t index = 0; index < count; index++) {
        const ParamWords *words = &params[index];
        put_tokens(bind, &shape, words->before_from, words->before_to);
        shape_put(&shape, (char[]){SHAPE_WORD_END}, 1);
        put_tokens(bind, &shape, words->after_from, words->after_to);
        bool has_words =
            words->before_to > words->before_from || words->after_to > words->after_from;
        shape_field_end(&shape, has_words);
    }
    return shape_name(bind, &shape);
}

uint32_t plain_function_shape(Bind *bind) {
    return function_shape(bind, NULL, 0);
}

static const uint8_t *param_word_spelling(
    const Bind *bind,
    uint8_t word_index,
    uint32_t *length_out
) {
    int32_t rule_idx = bind->rules->param_words_type_of;
    if (!word_index || rule_idx < 0) {
        return NULL;
    }

    const MsfSemaTypeOf *rule = &bind->rules->type_ofs[rule_idx];
    uint32_t ordinal = (uint32_t)(word_index - 1);
    const uint32_t *spelling = NULL;
    if (ordinal < rule->marks.n) {
        spelling = &bind->rules->spellings[2 * (rule->marks.at + ordinal)];
    } else if (ordinal - rule->marks.n < rule->words.n) {
        uint32_t word_offset = ordinal - rule->marks.n;
        spelling = &bind->rules->spellings[2 * (rule->words.at + word_offset)];
    }

    if (spelling) {
        *length_out = spelling[1];
        return (const uint8_t *)bind->rules->text + spelling[0];
    }
    return NULL;
}

uint32_t signature_shape(Bind *bind, const MsfSemaParam *params, uint32_t count) {
    MsfSemaList variadic = bind->rules->marks[MSF_SEMA_MARK_VARIADIC];
    const uint32_t *tail = variadic.n ? &bind->rules->spellings[2 * variadic.at] : NULL;

    ShapeText shape;
    shape_start(&shape);
    bool any_words = false;
    for (uint32_t index = 0; index < count; index++) {
        uint8_t word_index = params[index].word
                                 ? params[index].word
                                 : ((params[index].flags & MSF_SEMA_PARAM_INOUT) ? 1 : 0);
        uint32_t before_length = 0;
        const uint8_t *before = param_word_spelling(bind, word_index, &before_length);
        bool has_tail = tail && (params[index].flags & MSF_SEMA_PARAM_VARIADIC);
        if (before) {
            shape_put(&shape, before, before_length);
        }
        shape_put(&shape, (char[]){SHAPE_WORD_END}, 1);
        if (has_tail) {
            shape_put(&shape, bind->rules->text + tail[0], tail[1]);
        }
        shape_field_end(&shape, before != NULL || has_tail);
        any_words |= (before != NULL || has_tail);
    }

    if (!any_words) {
        shape_free(&shape);
        return 0;
    }
    return shape_name(bind, &shape);
}

const uint8_t *msf_sema_function_arrow(const MsfSemaTables *rules, uint32_t *length_out) {
    int32_t rule_idx = rules->closure_head_type_of;
    if (rule_idx < 0 || !rules->type_ofs[rule_idx].nunwritten_arrow) {
        return NULL;
    }
    *length_out = rules->type_ofs[rule_idx].nunwritten_arrow;
    return (const uint8_t *)rules->text + rules->type_ofs[rule_idx].unwritten_arrow;
}

/* ============================================================================
 * READING INTERNALLY ENCODED SHAPES
 * ============================================================================ */

static bool shape_field(
    const MsfNames *names,
    uint32_t name,
    uint32_t field_index,
    const uint8_t **text_out,
    uint32_t *length_out
) {
    uint32_t total_len = 0;
    const uint8_t *shape =
        (name == MSF_SEMA_NO_NAME) ? NULL : msf_names_text(names, name, &total_len);
    if (!shape || !total_len || shape[0] != SHAPE_HEAD) {
        return false;
    }

    uint32_t offset = 1;
    for (uint32_t cur_field = 0; cur_field < field_index; cur_field++) {
        while (offset < total_len && shape[offset] != SHAPE_FIELD_END) {
            offset++;
        }
        if (offset >= total_len) {
            return false;
        }
        offset++;
    }

    uint32_t end_offset = offset;
    while (end_offset < total_len && shape[end_offset] != SHAPE_FIELD_END) {
        end_offset++;
    }
    *text_out = shape + offset;
    *length_out = end_offset - offset;
    return true;
}

const uint8_t *msf_sema_tuple_label(
    const MsfNames *names,
    MsfSemaTy tuple_type,
    uint32_t elem_index,
    uint32_t *length_out
) {
    const uint8_t *text = NULL;
    *length_out = 0;
    if (tuple_type.kind != MSF_SEMA_TY_TUPLE ||
        !shape_field(names, tuple_type.name, elem_index, &text, length_out) ||
        !*length_out) {
        return NULL;
    }
    return text;
}

const uint8_t *msf_sema_param_words(
    const MsfNames *names,
    MsfSemaTy fn_type,
    uint32_t param_index,
    bool after_type,
    uint32_t *length_out
) {
    const uint8_t *text = NULL;
    uint32_t field_len = 0;
    *length_out = 0;
    if (fn_type.kind != MSF_SEMA_TY_FUNCTION ||
        !shape_field(names, fn_type.name, param_index, &text, &field_len)) {
        return NULL;
    }

    uint32_t split = 0;
    while (split < field_len && text[split] != SHAPE_WORD_END) {
        split++;
    }
    if (split == field_len) {
        return NULL;
    }

    *length_out = after_type ? (field_len - split - 1) : split;
    if (!*length_out) {
        return NULL;
    }
    return text + (after_type ? (split + 1) : 0);
}

bool msf_sema_param_has_tail(
    const MsfNames *names,
    MsfSemaTy fn_type,
    uint32_t param_index
) {
    if (fn_type.kind != MSF_SEMA_TY_FUNCTION ||
        param_index + 1 >= fn_type.nargs - fn_type.thrown) {
        return false;
    }
    uint32_t length = 0;
    return msf_sema_param_words(names, fn_type, param_index, true, &length) != NULL;
}
