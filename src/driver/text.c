/*
 * text.c
 *
 * Text the driver owns: a copy of a given text, a list of such copies, a file read whole.
 *
 * Every function here tells when memory runs out (an Owner's flag, or a status). None exits.
 */

#include "internal.h"


char *copy_text(Owner *owner, const char *text, size_t length) {
    char *copy = malloc(length + 1);

    if (copy == NULL) {
        owner->out_of_memory = true;
        return NULL;
    }

    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}


void strings_take(Owner *owner, Strings *strings, char *owned_text) {
    if (owned_text == NULL) {
        return;
    }

    size_t count_before = strings->n;
    VPUSH(owner, *strings, owned_text);

    if (strings->n == count_before) {
        free(owned_text);
    }
}


void strings_push_copy(Owner *owner, Strings *strings, const char *text, size_t length) {
    strings_take(owner, strings, copy_text(owner, text, length));
}


void strings_free(Strings *strings) {
    for (size_t index = 0; index < strings->n; index++) {
        free(strings->v[index]);
    }

    free(strings->v);
    *strings = (Strings) { 0 };
}


uint64_t hash_bytes(uint64_t hash, const void *bytes, size_t length) {
    const uint8_t *data = bytes;

    for (size_t index = 0; index < length; index++) {
        hash ^= data[index];
        hash *= FNV1A_PRIME;
    }

    return hash;
}


uint64_t hash_file_contents(uint64_t hash, const char *path) {
    static const uint8_t missing_marker = 0;
    static const uint8_t present_marker = 1;
    FILE *file = path != NULL ? fopen(path, "rb") : NULL;

    if (file == NULL) {
        return hash_bytes(hash, &missing_marker, 1);
    }

    hash = hash_bytes(hash, &present_marker, 1);

    uint8_t buffer[16384];
    size_t got;

    while ((got = fread(buffer, 1, sizeof buffer, file)) != 0) {
        hash = hash_bytes(hash, buffer, got);
    }

    fclose(file);
    return hash;
}


bool text_ends_with(const char *text, const char *end) {
    size_t text_length = strlen(text);
    size_t end_length = strlen(end);

    return text_length > end_length && strcmp(text + text_length - end_length, end) == 0;
}


/* The file's size, the file at its start again. False: it has none, or it is too long. */
static bool size_of_file(FILE *file, long *size) {
    if (fseek(file, 0, SEEK_END) != 0) {
        return false;
    }

    *size = ftell(file);

    if (*size < 0 || (unsigned long)*size > LARGEST_SOURCE) {
        return false;
    }

    return fseek(file, 0, SEEK_SET) == 0;
}


char *read_whole_file(const char *path, size_t *length, MsfStatus *status) {
    MsfStatus why = MSF_ERROR_READ;
    char *text = NULL;
    FILE *file = fopen(path, "rb");
    long size = 0;

    if (file != NULL && size_of_file(file, &size)) {
        text = malloc((size_t)size + 1);

        if (text == NULL) {
            why = MSF_ERROR_MEMORY;
        } else if (fread(text, 1, (size_t)size, file) == (size_t)size) {
            text[size] = '\0';
            *length = (size_t)size;
            why = MSF_OK;
        }
    }

    if (why != MSF_OK) {
        free(text);
        text = NULL;
    }

    if (status != NULL) {
        *status = why;
    }

    if (file != NULL) {
        fclose(file);
    }

    return text;
}
