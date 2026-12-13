/*
 * names.c
 *
 * The table of names (msf/names.h): each distinct spelling once, numbered 0, 1, 2, … in the
 * order first seen. What sema compares is then a number, not bytes.
 *
 * The table is a hash table with open addressing:
 *
 *   entries  per id: the name's hash, and where its bytes are in `text`
 *   text     every name's bytes, one after another
 *   slots    a power-of-two count of slots, each an id + 1 (0: empty), at most half full;
 *            a name is looked for by linear probing from its hash's slot
 *
 * Which tokens are names is the caller's to say (a kind of the lexer's tables). Nothing here
 * knows a language.
 *
 * The table stands alone: it uses no other part of sema, and includes no sema header.
 */

#include "msf/names.h"

#include <stdlib.h>
#include <string.h>

#include "common.h" /* PUSH, same_bytes */


/* The first slot count, and the first room for the names' bytes. */
enum {
    FIRST_SLOT_COUNT = 1024,
    FIRST_TEXT_CAP = 4096
};


/* ============================================================
 * HASHING
 * ============================================================ */

/* Multiplies, and folds the 128-bit product into 64 bits (the wyhash family's mixing). */
static uint64_t mix(uint64_t left, uint64_t right) {
    __uint128_t product = (__uint128_t)left * right;

    return (uint64_t)product ^ (uint64_t)(product >> 64);
}


/*
 * A 64-bit hash of a short key: names are a few bytes to a few dozen. Eight bytes at a time,
 * each mixed in; the length is in the seed.
 */
static uint64_t hash_bytes(const uint8_t *text, uint32_t length) {
    const uint64_t key0 = 0xa0761d6478bd642full;
    const uint64_t key1 = 0xe7037ed1a0b428dbull;

    uint64_t hash = mix(length ^ key0, key1);
    uint32_t at = 0;

    for (; at + 8 <= length; at += 8) {
        uint64_t word;

        memcpy(&word, text + at, 8);
        hash = mix(hash ^ word, key1);
    }

    bool has_tail = at < length;

    if (has_tail) {
        uint64_t word = 0;

        memcpy(&word, text + at, length - at);
        hash = mix(hash ^ word, key0);
    }

    return mix(hash, key1 ^ length);
}


/* ============================================================
 * SLOTS
 * ============================================================ */

/*
 * Linear probing: where a hash starts, and the slot after `at`. grow_slots puts ids and
 * find_slot looks for them along this one walk.
 */
static size_t first_slot(uint64_t hash, size_t slot_count) {
    return hash & (slot_count - 1);
}

static size_t next_slot(size_t at, size_t slot_count) {
    return (at + 1) & (slot_count - 1);
}


/*
 * Twice as many slots, every id put again. Returns false, with out_of_memory set, when memory
 * runs out.
 */
static bool grow_slots(MsfNames *names) {
    if (names->slot_count > SIZE_MAX / (2 * sizeof *names->slots)) {
        names->out_of_memory = true;
        return false;
    }

    size_t slot_count = names->slot_count != 0 ? names->slot_count * 2 : FIRST_SLOT_COUNT;
    uint32_t *slots = calloc(slot_count, sizeof *slots);

    if (slots == NULL) {
        names->out_of_memory = true;
        return false;
    }

    for (size_t id = 0; id < names->count; id++) {
        size_t at = first_slot(names->entries[id].hash, slot_count);

        while (slots[at] != 0) {
            at = next_slot(at, slot_count);
        }

        slots[at] = (uint32_t)id + 1;
    }

    free(names->slots);
    names->slots = slots;
    names->slot_count = slot_count;

    return true;
}


/*
 * Where the name is: the slot holding its id, or the empty slot where the probe stopped, which
 * is where it would go. The table has slots.
 */
static size_t find_slot(const MsfNames *names, const uint8_t *text, uint32_t length, uint64_t hash) {
    size_t at = first_slot(hash, names->slot_count);

    while (names->slots[at] != 0) {
        const MsfNameEntry *entry = &names->entries[names->slots[at] - 1];

        bool same_name =
            entry->hash == hash && same_bytes(names->text + entry->start, entry->length, text, length);

        if (same_name) {
            break;
        }

        at = next_slot(at, names->slot_count);
    }

    return at;
}


/* ============================================================
 * TEXT
 * ============================================================ */

/*
 * Room in `text` for `length` more bytes, doubled until they fit. Returns false, with
 * out_of_memory set, when memory runs out.
 */
static bool grow_text(MsfNames *names, uint32_t length) {
    if (names->text_size > (size_t)UINT32_MAX - (size_t)length) {
        names->out_of_memory = true;
        return false;
    }

    size_t needed = names->text_size + (size_t)length;
    size_t cap = names->text_cap != 0 ? names->text_cap : FIRST_TEXT_CAP;

    while (cap < needed) {
        if (cap > SIZE_MAX / 2) {
            cap = needed;
            break;
        }
        cap *= 2;
    }

    uint8_t *grown = realloc(names->text, cap);

    if (grown == NULL) {
        names->out_of_memory = true;
        return false;
    }

    names->text = grown;
    names->text_cap = cap;

    return true;
}


/* ============================================================
 * THE TABLE
 * ============================================================ */

void msf_names_init(MsfNames *names) {
    memset(names, 0, sizeof *names);
}


void msf_names_free(MsfNames *names) {
    free(names->slots);
    free(names->entries);
    free(names->text);

    /* As new: ready to use again. */
    msf_names_init(names);
}


uint32_t msf_names_add(MsfNames *names, const uint8_t *text, uint32_t length) {
    /* At most half full. */
    bool slots_full = 2 * (names->count + 1) > names->slot_count;

    if (slots_full && !grow_slots(names)) {
        return UINT32_MAX;
    }

    uint64_t hash = hash_bytes(text, length);
    size_t at = find_slot(names, text, length, hash);

    bool already_there = names->slots[at] != 0;

    if (already_there) {
        return names->slots[at] - 1;
    }

    if (names->count >= (size_t)UINT32_MAX - 1 ||
        names->text_size > (size_t)UINT32_MAX - (size_t)length) {
        names->out_of_memory = true;
        return UINT32_MAX;
    }

    bool text_full = names->text_size + length > names->text_cap;

    if (text_full && !grow_text(names, length)) {
        return UINT32_MAX;
    }

    size_t id = names->count;

    MsfNameEntry entry = {
        .hash = hash,
        .start = (uint32_t)names->text_size,
        .length = length
    };

    PUSH(names, names->entries, names->count, names->cap, entry);

    /* Memory ran out (out_of_memory may be set from before). */
    if (names->count == id) {
        return UINT32_MAX;
    }

    memcpy(names->text + names->text_size, text, length);
    names->text_size += length;
    names->slots[at] = (uint32_t)id + 1;

    return (uint32_t)id;
}


uint32_t msf_names_find(const MsfNames *names, const uint8_t *text, uint32_t length) {
    if (names->slot_count == 0) {
        return UINT32_MAX;
    }

    size_t at = find_slot(names, text, length, hash_bytes(text, length));

    return names->slots[at] != 0 ? names->slots[at] - 1 : UINT32_MAX;
}


const uint8_t *msf_names_text(const MsfNames *names, uint32_t id, uint32_t *length) {
    *length = names->entries[id].length;

    return names->text + names->entries[id].start;
}


uint32_t msf_names_add_from(MsfNames *names, const MsfNames *from, uint32_t id) {
    uint32_t length;
    const uint8_t *text = msf_names_text(from, id, &length);

    return msf_names_add(names, text, length);
}


/* ============================================================
 * NAMES OF TOKENS
 * ============================================================ */

uint32_t msf_names_add_token(
    MsfNames *names,
    const uint8_t *source,
    const MsfLexerToken *token,
    uint16_t kind,
    int delimited
) {
    /* A delimited name (Swift: `class` in backticks) without its first and last byte. */
    bool trim = token->kind == kind && (int)token->form == delimited && token->len >= 2;

    return msf_names_add(names, source + token->pos + trim, token->len - 2 * trim);
}


bool msf_names_of_tokens(
    MsfNames *names,
    const uint8_t *source,
    const MsfLexerResult *lexed,
    uint16_t kind,
    int delimited,
    int32_t *ids
) {
    for (size_t index = 0; index < lexed->ntoks; index++) {
        const MsfLexerToken *token = &lexed->toks[index];

        ids[index] = -1;

        if (token->kind != kind) {
            continue;
        }

        uint32_t id = msf_names_add_token(names, source, token, kind, delimited);

        if (id == UINT32_MAX) {
            return false;
        }

        ids[index] = (int32_t)id;
    }

    return true;
}
