/* names.h — a table of names: each distinct spelling once, numbered 0, 1, 2, … in the order
 * first seen. What later stages (name lookup, a symbol table) compare is then a number, not
 * bytes. Knows no language: which tokens are names is the caller's to say (a kind of the
 * tables, `identifier` for Swift). */
#ifndef MSF_NAMES_H
#define MSF_NAMES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lexer.h"

/* A name of the table: its hash, and where its bytes are in text. */
typedef struct {
  uint64_t hash;
  uint32_t start, length; /* into text */
} MsfNameEntry;

typedef struct {
  uint32_t *slots;      /* open addressing: a name's id + 1, 0 empty */
  size_t slot_count;    /* a power of two */
  MsfNameEntry *entries; /* per id */
  size_t count, cap;    /* ids */
  uint8_t *text;        /* every name's bytes, one after another */
  size_t text_size, text_cap;
  bool out_of_memory;
} MsfNames;

MSF_API void msf_names_init(MsfNames *names);
MSF_API void msf_names_free(MsfNames *names);

/* The name's id: the one it has, or a new one. UINT32_MAX when memory ran out. A new name is
   copied after the table's bytes (MsfNames.text) grow, so `text` may point into the table only
   at a whole name of it (found: nothing moves). */
MSF_API uint32_t msf_names_add(MsfNames *names, const uint8_t *text, uint32_t length);

/* The name's id if it has one, else UINT32_MAX. Reads only: threads may share the table. */
MSF_API uint32_t msf_names_find(const MsfNames *names, const uint8_t *text, uint32_t length);

/* A name's bytes (not NUL-terminated); they move when a name is added to the table. */
MSF_API const uint8_t *msf_names_text(const MsfNames *names, uint32_t id, uint32_t *length);

/* Name `id` of table `from` in this table (by its text): its id here, added if new.
   UINT32_MAX when memory ran out. */
MSF_API uint32_t msf_names_add_from(MsfNames *names, const MsfNames *from, uint32_t id);

/* A token's name id (msf_names_add): its bytes in src; a token of kind `kind` in form
   `delimited` (-1: none), at least 2 bytes long, without its first and last byte (Swift:
   `class` in backticks is the name class). UINT32_MAX when memory ran out. */
MSF_API uint32_t msf_names_add_token(MsfNames *names, const uint8_t *src, const MsfLexerToken *token,
                            uint16_t kind, int delimited);

/* For every token of `lexed` whose kind is `kind`: its name's id (msf_names_add_token, with
   `delimited`) in ids[i]; -1 for the others. ids has room for lexed->ntoks. False when memory
   ran out. */
MSF_API bool msf_names_of_tokens(MsfNames *names, const uint8_t *src, const MsfLexerResult *lexed, uint16_t kind,
                        int delimited, int32_t *ids);

#endif
