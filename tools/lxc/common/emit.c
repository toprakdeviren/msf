/*
 * common/emit.c
 *
 * The C emitter shared by lexer/emit.c, parser/emit.c and sema/emit{,_arrays}.c (common/emit.h).
 */

#include "common/emit.h"

#include <string.h>


/* ISO C11 5.2.4.1 minimum guaranteed length of a string literal. */
#define C11_STRING_LIMIT 4095


/* ============================================================
 * RECORDS
 * ============================================================ */

CRecord c_record_open(FILE *out) {
    fputc('{', out);
    return (CRecord){ .out = out, .sparse = false, .multiline = false, .has_fields = false };
}


CRecord c_record_open_multiline(FILE *out) {
    fputs("{\n  ", out);
    return (CRecord){ .out = out, .sparse = false, .multiline = true, .has_fields = false };
}


CRecord c_record_sparse(FILE *out) {
    fputc('{', out);
    return (CRecord){ .out = out, .sparse = true, .multiline = false, .has_fields = false };
}


void c_record_close(CRecord *record) {
    if (record->multiline) {
        fputs("\n}", record->out);
    } else if (record->sparse && !record->has_fields) {
        fputs("0}", record->out);
    } else {
        fputc('}', record->out);
    }
}


FILE *c_field_open(CRecord *record, const char *name) {
    if (record->has_fields) {
        fputs(record->multiline ? ",\n  " : ", ", record->out);
    }

    fprintf(record->out, ".%s = ", name);
    record->has_fields = true;
    return record->out;
}


void c_string_or_null(FILE *out, const char *text) {
    if (text == NULL) {
        fputs("NULL", out);
        return;
    }

    c_string(out, text, strlen(text));
}


void c_sema_list_value(FILE *out, MsfSemaList list) {
    fprintf(out, "{%u, %u}", list.at, list.n);
}


void c_sema_facts_value(FILE *out, MsfSemaFacts facts) {
    fputs("{{", out);

    for (unsigned word = 0; word < MSF_SEMA_MAX_FACTS / 64; word++) {
        fprintf(out, "%s0x%llxull", word ? ", " : "", (unsigned long long)facts.w[word]);
    }

    fputs("}}", out);
}


void c_sema_flags_value(FILE *out, MsfSemaFlags flags) {
    fputs("{{", out);

    for (unsigned word = 0; word < MSF_SEMA_MAX_FLAGS / 64; word++) {
        fprintf(out, "%s0x%llxull", word ? ", " : "", (unsigned long long)flags.w[word]);
    }

    fputs("}}", out);
}


void c_sema_flags_array(FILE *out, const char *name, const MsfSemaFlags *values, size_t count) {
    if (!c_array_open(out, "MsfSemaFlags", name, count)) {
        return;
    }

    for (size_t index = 0; index < count; index++) {
        fputs("  ", out);
        c_sema_flags_value(out, values[index]);
        fputs(",\n", out);
    }

    c_array_close(out);
}


void c_inline_sema_flags(FILE *out, const MsfSemaFlags *values, size_t count) {
    fputc('{', out);

    for (size_t index = 0; index < count; index++) {
        if (index > 0) {
            fputs(", ", out);
        }

        c_sema_flags_value(out, values[index]);
    }

    fputc('}', out);
}


void c_field_bool(CRecord *record, const char *name, bool value) {
    if (record->sparse && !value) {
        return;
    }

    fprintf(c_field_open(record, name), "%d", value ? 1 : 0);
}


void c_field_schar(CRecord *record, const char *name, signed char value) {
    if (record->sparse && value == 0) {
        return;
    }

    fprintf(c_field_open(record, name), "%d", (int)value);
}


void c_field_short(CRecord *record, const char *name, short value) {
    if (record->sparse && value == 0) {
        return;
    }

    fprintf(c_field_open(record, name), "%d", (int)value);
}


void c_field_int(CRecord *record, const char *name, int value) {
    if (record->sparse && value == 0) {
        return;
    }

    fprintf(c_field_open(record, name), "%d", value);
}


void c_field_long(CRecord *record, const char *name, long value) {
    if (record->sparse && value == 0) {
        return;
    }

    fprintf(c_field_open(record, name), "%ld", value);
}


void c_field_llong(CRecord *record, const char *name, long long value) {
    if (record->sparse && value == 0) {
        return;
    }

    fprintf(c_field_open(record, name), "%lld", value);
}


void c_field_uchar(CRecord *record, const char *name, unsigned char value) {
    if (record->sparse && value == 0) {
        return;
    }

    fprintf(c_field_open(record, name), "%u", (unsigned)value);
}


void c_field_ushort(CRecord *record, const char *name, unsigned short value) {
    if (record->sparse && value == 0) {
        return;
    }

    fprintf(c_field_open(record, name), "%u", (unsigned)value);
}


void c_field_uint(CRecord *record, const char *name, unsigned int value) {
    if (record->sparse && value == 0) {
        return;
    }

    fprintf(c_field_open(record, name), "%uu", value);
}


void c_field_ulong(CRecord *record, const char *name, unsigned long value) {
    if (record->sparse && value == 0) {
        return;
    }

    fprintf(c_field_open(record, name), "%luul", value);
}


void c_field_ullong(CRecord *record, const char *name, unsigned long long value) {
    if (record->sparse && value == 0) {
        return;
    }

    fprintf(c_field_open(record, name), "%lluull", value);
}


void c_field_string(CRecord *record, const char *name, const char *value) {
    if (record->sparse && value == NULL) {
        return;
    }

    c_string_or_null(c_field_open(record, name), value);
}


void c_field_sema_list(CRecord *record, const char *name, MsfSemaList value) {
    c_sema_list_value(c_field_open(record, name), value);
}


void c_field_sema_facts(CRecord *record, const char *name, MsfSemaFacts value) {
    c_sema_facts_value(c_field_open(record, name), value);
}


void c_field_sema_flags(CRecord *record, const char *name, MsfSemaFlags value) {
    c_sema_flags_value(c_field_open(record, name), value);
}


void c_field_array(CRecord *record, const char *field, const char *array_name, size_t count) {
    if (record->sparse && count == 0) {
        return;
    }

    fputs(count ? array_name : "NULL", c_field_open(record, field));
}


void c_field_counted_array(CRecord *record, const char *field, const char *count_field,
                           const char *array_name, size_t count) {
    c_field_array(record, field, array_name, count);
    fprintf(c_field_open(record, count_field), "%zuu", count);
}


/* ============================================================
 * ARRAYS AND POOLS
 * ============================================================ */

bool c_array_open(FILE *out, const char *type, const char *name, size_t count) {
    if (count == 0) {
        return false;
    }

    fprintf(out, "static const %s %s[%zu] = {\n", type, name, count);
    return true;
}


bool c_array_open_inline(FILE *out, const char *type, const char *name, size_t count) {
    if (count == 0) {
        return false;
    }

    fprintf(out, "static const %s %s[%zu] = {", type, name, count);
    return true;
}


void c_array_close(FILE *out) {
    fputs("};\n", out);
}


void c_array_close_line(FILE *out) {
    fputs("\n};\n", out);
}


void c_number_array_u8(FILE *out, const char *type, const char *name, const uint8_t *values,
                       size_t count, unsigned per_line) {
    if (!c_array_open_inline(out, type, name, count)) {
        return;
    }

    for (size_t index = 0; index < count; index++) {
        fprintf(out, "%s%u,", index % per_line ? "" : "\n  ", (unsigned)values[index]);
    }

    c_array_close_line(out);
}


void c_number_array_u16(FILE *out, const char *type, const char *name, const uint16_t *values,
                        size_t count, unsigned per_line) {
    if (!c_array_open_inline(out, type, name, count)) {
        return;
    }

    for (size_t index = 0; index < count; index++) {
        fprintf(out, "%s%u,", index % per_line ? "" : "\n  ", (unsigned)values[index]);
    }

    c_array_close_line(out);
}


void c_number_array_u32(FILE *out, const char *type, const char *name, const uint32_t *values,
                        size_t count, unsigned per_line) {
    if (!c_array_open_inline(out, type, name, count)) {
        return;
    }

    for (size_t index = 0; index < count; index++) {
        fprintf(out, "%s%u,", index % per_line ? "" : "\n  ", values[index]);
    }

    c_array_close_line(out);
}


void c_number_array_u64(FILE *out, const char *type, const char *name, const uint64_t *values,
                        size_t count, unsigned per_line) {
    if (!c_array_open_inline(out, type, name, count)) {
        return;
    }

    for (size_t index = 0; index < count; index++) {
        fprintf(out, "%s0x%llxull,", index % per_line ? " " : "\n  ",
                (unsigned long long)values[index]);
    }

    c_array_close_line(out);
}


void c_number_array_i8(FILE *out, const char *type, const char *name, const int8_t *values,
                       size_t count, unsigned per_line) {
    if (!c_array_open_inline(out, type, name, count)) {
        return;
    }

    for (size_t index = 0; index < count; index++) {
        fprintf(out, "%s%d,", index % per_line ? "" : "\n  ", (int)values[index]);
    }

    c_array_close_line(out);
}


void c_number_array_i16(FILE *out, const char *type, const char *name, const int16_t *values,
                        size_t count, unsigned per_line) {
    if (!c_array_open_inline(out, type, name, count)) {
        return;
    }

    for (size_t index = 0; index < count; index++) {
        fprintf(out, "%s%d,", index % per_line ? "" : "\n  ", (int)values[index]);
    }

    c_array_close_line(out);
}


void c_number_array_i32(FILE *out, const char *type, const char *name, const int32_t *values,
                        size_t count, unsigned per_line) {
    if (!c_array_open_inline(out, type, name, count)) {
        return;
    }

    for (size_t index = 0; index < count; index++) {
        fprintf(out, "%s%d,", index % per_line ? "" : "\n  ", values[index]);
    }

    c_array_close_line(out);
}


void c_inline_numbers_u8(FILE *out, const uint8_t *values, size_t count) {
    fputc('{', out);

    for (size_t index = 0; index < count; index++) {
        fprintf(out, "%s%u", index ? ", " : "", (unsigned)values[index]);
    }

    fputc('}', out);
}


void c_inline_numbers_u16(FILE *out, const uint16_t *values, size_t count) {
    fputc('{', out);

    for (size_t index = 0; index < count; index++) {
        fprintf(out, "%s%u", index ? ", " : "", (unsigned)values[index]);
    }

    fputc('}', out);
}


void c_inline_numbers_u32(FILE *out, const uint32_t *values, size_t count) {
    fputc('{', out);

    for (size_t index = 0; index < count; index++) {
        fprintf(out, "%s%u", index ? ", " : "", values[index]);
    }

    fputc('}', out);
}


void c_inline_numbers_u64(FILE *out, const uint64_t *values, size_t count) {
    fputc('{', out);

    for (size_t index = 0; index < count; index++) {
        fprintf(out, "%s0x%llxull", index ? ", " : "", (unsigned long long)values[index]);
    }

    fputc('}', out);
}


void c_inline_numbers_i8(FILE *out, const int8_t *values, size_t count) {
    fputc('{', out);

    for (size_t index = 0; index < count; index++) {
        fprintf(out, "%s%d", index ? ", " : "", (int)values[index]);
    }

    fputc('}', out);
}


void c_inline_numbers_i16(FILE *out, const int16_t *values, size_t count) {
    fputc('{', out);

    for (size_t index = 0; index < count; index++) {
        fprintf(out, "%s%d", index ? ", " : "", (int)values[index]);
    }

    fputc('}', out);
}


void c_inline_numbers_i32(FILE *out, const int32_t *values, size_t count) {
    fputc('{', out);

    for (size_t index = 0; index < count; index++) {
        fprintf(out, "%s%d", index ? ", " : "", values[index]);
    }

    fputc('}', out);
}


void c_hex32_array(FILE *out, const char *name, const uint32_t *values, size_t count,
                   unsigned per_line) {
    if (!c_array_open_inline(out, "uint32_t", name, count)) {
        return;
    }

    for (size_t index = 0; index < count; index++) {
        fprintf(out, "%s0x%08xu,", index % per_line ? " " : "\n  ", values[index]);
    }

    c_array_close_line(out);
}


void c_string_array(FILE *out, const char *name, const char *const *strings, size_t count,
                    unsigned per_line) {
    if (!c_array_open_inline(out, "char *const", name, count)) {
        return;
    }

    for (size_t index = 0; index < count; index++) {
        fputs(index % per_line ? " " : "\n  ", out);
        c_string_or_null(out, strings[index]);
        fputc(',', out);
    }

    c_array_close_line(out);
}


void c_text_pool(FILE *out, const char *name, const char *text, size_t length) {
    fprintf(out, "static const char %s[] = ", name);

    if (length < C11_STRING_LIMIT) {
        c_string(out, text ? text : "", length);
        fputs(";\n", out);
        return;
    }

    fputc('{', out);

    for (size_t index = 0; index < length; index++) {
        unsigned char byte = (unsigned char)text[index];

        if (byte < 0x80) {
            fprintf(out, "%s%u,", index % 24 ? "" : "\n  ", (unsigned)byte);
        } else {
            fprintf(out, "%s(char)0x%02x,", index % 24 ? "" : "\n  ", (unsigned)byte);
        }
    }

    fprintf(out, "%s0\n};\n", length % 24 ? "" : "\n  ");
}
