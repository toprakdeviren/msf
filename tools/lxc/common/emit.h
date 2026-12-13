/*
 * common/emit.h
 *
 * The C emitter shared by lexer/emit.c, parser/emit.c and sema/emit{,_arrays}.c.
 *
 * Knows only how to write valid ISO C11 (zero warnings under -std=c11 -pedantic -Wall -Wextra):
 *
 *   RECORDS    CRecord (dense, multiline, or sparse), c_field_open, and C_FIELD (designated
 *              initializers whose printf conversion comes from the member's C type via _Generic)
 *   ARRAYS     unified empty-array policy: an empty array (count == 0) is not emitted and its
 *              pointer field in the tables struct is NULL, matching in-memory VEC.v == NULL
 *   NUMBERS    C_NUMBER_ARRAY, C_INLINE_NUMBERS, c_hex32_array
 *   STRINGS    c_string_or_null, c_string_array, c_text_pool (string literal under 4095 bytes;
 *              NUL-terminated byte array at 4095 bytes or more, avoiding ISO C's 4095-byte
 *              string literal limit)
 */

#ifndef LX_COMMON_EMIT_H
#define LX_COMMON_EMIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "common/util.h"
#include "msf/sema_tables.h"


/* ============================================================
 * RECORDS
 * ============================================================ */

/* A C struct initializer being written. Comma handling is centralized in c_field_open. */
typedef struct {
    FILE *out;
    bool sparse;            /* omit zero scalar / NULL string fields; close with `0}` if empty */
    bool multiline;         /* `,\n  ` between fields and `\n}` at the end */
    bool has_fields;        /* true once at least one field has been written */
} CRecord;

/* Writes `{`, dense single-line (`", "` between fields). */
CRecord c_record_open(FILE *out);

/* Writes `{\n  `, dense multi-line (`",\n  "` between fields, `"\n}"` at close). */
CRecord c_record_open_multiline(FILE *out);

/* Writes `{`, sparse single-line (zero scalar / NULL string fields omitted; `0}` if none). */
CRecord c_record_sparse(FILE *out);

/* Closes the record with `}` (or `0}` when sparse and empty, or `\n}` when multiline). */
void c_record_close(CRecord *record);

/* Writes the separator (if needed) and `.NAME = `, returning record->out for the value. */
FILE *c_field_open(CRecord *record, const char *name);

/* Writes a string literal (via c_string) or NULL. */
void c_string_or_null(FILE *out, const char *text);

/* Writes `{at, n}` for an MsfSemaList value. */
void c_sema_list_value(FILE *out, MsfSemaList list);

/* Writes `{{0x...ull, ...}}` for an MsfSemaFacts or MsfSemaFlags value. */
void c_sema_facts_value(FILE *out, MsfSemaFacts facts);
void c_sema_flags_value(FILE *out, MsfSemaFlags flags);
void c_sema_flags_array(FILE *out, const char *name, const MsfSemaFlags *values, size_t count);
void c_inline_sema_flags(FILE *out, const MsfSemaFlags *values, size_t count);

/* Typed field writers selected by C_FIELD via _Generic. */
void c_field_bool(CRecord *record, const char *name, bool value);
void c_field_schar(CRecord *record, const char *name, signed char value);
void c_field_short(CRecord *record, const char *name, short value);
void c_field_int(CRecord *record, const char *name, int value);
void c_field_long(CRecord *record, const char *name, long value);
void c_field_llong(CRecord *record, const char *name, long long value);
void c_field_uchar(CRecord *record, const char *name, unsigned char value);
void c_field_ushort(CRecord *record, const char *name, unsigned short value);
void c_field_uint(CRecord *record, const char *name, unsigned int value);
void c_field_ulong(CRecord *record, const char *name, unsigned long value);
void c_field_ullong(CRecord *record, const char *name, unsigned long long value);
void c_field_string(CRecord *record, const char *name, const char *value);
void c_field_sema_list(CRecord *record, const char *name, MsfSemaList value);
void c_field_sema_facts(CRecord *record, const char *name, MsfSemaFacts value);
void c_field_sema_flags(CRecord *record, const char *name, MsfSemaFlags value);

/* Writes `.MEMBER = VALUE` using the member's own C type. Function-pointer selection in _Generic
   avoids type-checking unselected branches under C11. */
#define C_FIELD(record, ptr, member)                              \
    _Generic((ptr)->member,                                       \
        _Bool: c_field_bool,                                      \
        signed char: c_field_schar,                               \
        short: c_field_short,                                     \
        int: c_field_int,                                         \
        long: c_field_long,                                       \
        long long: c_field_llong,                                 \
        unsigned char: c_field_uchar,                             \
        unsigned short: c_field_ushort,                           \
        unsigned int: c_field_uint,                               \
        unsigned long: c_field_ulong,                             \
        unsigned long long: c_field_ullong,                       \
        const char *: c_field_string,                             \
        char *: c_field_string,                                   \
        MsfSemaList: c_field_sema_list,                           \
        MsfSemaFacts: c_field_sema_facts,                         \
        MsfSemaFlags: c_field_sema_flags                          \
    )((record), #member, (ptr)->member)

/* Writes `.FIELD = ARRAY_NAME` when count > 0, or `.FIELD = NULL` when count == 0. */
void c_field_array(CRecord *record, const char *field, const char *array_name, size_t count);

/* Writes `.FIELD = (count ? ARRAY_NAME : NULL)` followed by `.COUNT_FIELD = count`. */
void c_field_counted_array(CRecord *record, const char *field, const char *count_field,
                           const char *array_name, size_t count);


/* ============================================================
 * ARRAYS AND POOLS
 * ============================================================ */

/* Opens `static const TYPE NAME[COUNT] = {\n` and returns true; writes nothing and returns false
   when count == 0. */
bool c_array_open(FILE *out, const char *type, const char *name, size_t count);

/* Opens `static const TYPE NAME[COUNT] = {` (no trailing newline) and returns true; writes
   nothing and returns false when count == 0. */
bool c_array_open_inline(FILE *out, const char *type, const char *name, size_t count);

/* Closes an array opened with c_array_open (`};\n`). */
void c_array_close(FILE *out);

/* Closes an array opened with c_array_open_inline (`\n};\n`). */
void c_array_close_line(FILE *out);

/* Typed numeric array writers selected by C_NUMBER_ARRAY and C_INLINE_NUMBERS. */
void c_number_array_u8(FILE *out, const char *type, const char *name, const uint8_t *values,
                       size_t count, unsigned per_line);
void c_number_array_u16(FILE *out, const char *type, const char *name, const uint16_t *values,
                        size_t count, unsigned per_line);
void c_number_array_u32(FILE *out, const char *type, const char *name, const uint32_t *values,
                        size_t count, unsigned per_line);
void c_number_array_u64(FILE *out, const char *type, const char *name, const uint64_t *values,
                        size_t count, unsigned per_line);
void c_number_array_i8(FILE *out, const char *type, const char *name, const int8_t *values,
                       size_t count, unsigned per_line);
void c_number_array_i16(FILE *out, const char *type, const char *name, const int16_t *values,
                        size_t count, unsigned per_line);
void c_number_array_i32(FILE *out, const char *type, const char *name, const int32_t *values,
                        size_t count, unsigned per_line);

#define C_NUMBER_ARRAY(out, type, name, values, count, per_line)       \
    _Generic(*(values),                                                \
        uint8_t: c_number_array_u8,                                    \
        uint16_t: c_number_array_u16,                                  \
        uint32_t: c_number_array_u32,                                  \
        int8_t: c_number_array_i8,                                     \
        int16_t: c_number_array_i16,                                   \
        int32_t: c_number_array_i32                                    \
    )((out), (type), (name), (values), (size_t)(count), (per_line))

void c_inline_numbers_u8(FILE *out, const uint8_t *values, size_t count);
void c_inline_numbers_u16(FILE *out, const uint16_t *values, size_t count);
void c_inline_numbers_u32(FILE *out, const uint32_t *values, size_t count);
void c_inline_numbers_u64(FILE *out, const uint64_t *values, size_t count);
void c_inline_numbers_i8(FILE *out, const int8_t *values, size_t count);
void c_inline_numbers_i16(FILE *out, const int16_t *values, size_t count);
void c_inline_numbers_i32(FILE *out, const int32_t *values, size_t count);

/* Writes `{v[0], v[1], ...}` inline. */
#define C_INLINE_NUMBERS(out, values, count)                           \
    _Generic(*(values),                                                \
        uint8_t: c_inline_numbers_u8,                                  \
        uint16_t: c_inline_numbers_u16,                                \
        uint32_t: c_inline_numbers_u32,                                \
        int8_t: c_inline_numbers_i8,                                   \
        int16_t: c_inline_numbers_i16,                                 \
        int32_t: c_inline_numbers_i32                                  \
    )((out), (values), (size_t)(count))

/* `static const uint32_t NAME[COUNT] = { 0x..., };`, omitted when count == 0. */
void c_hex32_array(FILE *out, const char *name, const uint32_t *values, size_t count,
                   unsigned per_line);

/* `static const char *const NAME[COUNT] = { ... };`, omitted when count == 0. */
void c_string_array(FILE *out, const char *name, const char *const *strings, size_t count,
                    unsigned per_line);

/* `static const char NAME[] = ...;`: always emitted so `.text = NAME` is non-NULL. Uses a string
   literal when length < 4095 and a NUL-terminated byte array when length >= 4095 (ISO C11
   5.2.4.1 minimum string literal limit). */
void c_text_pool(FILE *out, const char *name, const char *text, size_t length);

#endif
