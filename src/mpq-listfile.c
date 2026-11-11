/*
 * Copyright (c) 2026 Maik Broemme <mbroemme@libmpq.org>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

#include "mpq-listfile.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct mpq_listfile_spelling
{
    char *name;
    uint32_t hash;
} mpq_listfile_spelling_s;

typedef struct mpq_listfile_match
{
    const char *name;
    mpq_file_identity_s identity;
    size_t order;
    bool exact;
} mpq_listfile_match_s;

/* Cache successful byte spellings only. Matches borrow the allocated spelling strings. */
struct mpq_listfile
{
    mpq_listfile_spelling_s *spellings;
    size_t spelling_capacity;
    size_t spelling_count;
    mpq_listfile_match_s *matches;
    size_t match_capacity;
    size_t match_count;
};

typedef struct mpq_listfile_input
{
    const mpq_cli_context_s *context;
    const char *path;
    mpq_archive_s *archive;
    uint32_t members;
    mpq_listfile_s *mapping;
    char *candidate;
    size_t length;
    size_t capacity;
} mpq_listfile_input_s;

static void
mpq_listfile__error(const mpq_listfile_input_s *input, const char *message)
{
    mpq_cli__error_prefix(input->context);
    fprintf(stderr, "listfile '%s': %s\n", input->path, message);
}

static void
mpq_listfile__io_error(const mpq_listfile_input_s *input, const char *action, int error)
{
    mpq_cli__error_prefix(input->context);
    fprintf(
        stderr, "listfile '%s': cannot %s: %s\n", input->path, action,
        error != 0 ? strerror(error) : "I/O error"
    );
}

static void
mpq_listfile__lookup_error(const mpq_listfile_input_s *input, const char *action, int32_t status)
{
    const char *message = libmpq__strerror(status);
    mpq_cli__error_prefix(input->context);
    fprintf(
        stderr, "listfile '%s': cannot %s: %s (%" PRId32 ")\n", input->path, action,
        message != NULL ? message : "unknown libmpq error", status
    );
}

/* Grow geometrically, allowing the last representable allocation without overflow. */
static size_t
mpq_listfile__capacity(size_t current, size_t required, size_t element_size)
{
    size_t limit = SIZE_MAX / element_size;
    if (required > limit) {
        return 0;
    }
    size_t next = current == 0 ? 1 : current;
    while (next < required) {
        next = next <= limit / 2 ? next * 2 : limit;
    }
    return next;
}

/* Probe a table that is at most half full. Hashes choose a slot, bytes establish equality. */
static mpq_listfile_spelling_s *
mpq_listfile__spelling_slot(
    mpq_listfile_spelling_s *spellings, size_t capacity, uint32_t hash, const char *name
)
{
    size_t slot = hash % capacity;
    while (spellings[slot].name != NULL &&
           (spellings[slot].hash != hash || strcmp(spellings[slot].name, name) != 0)) {
        slot = (slot + 1) % capacity;
    }
    return &spellings[slot];
}

static bool
mpq_listfile__grow_spellings(const mpq_listfile_input_s *input)
{
    mpq_listfile_s *mapping = input->mapping;
    size_t limit = SIZE_MAX / sizeof(*mapping->spellings);
    if (mapping->spelling_count >= limit / 2) {
        mpq_listfile__error(input, "too many resolved names");
        return false;
    }
    size_t capacity = mpq_listfile__capacity(
        mapping->spelling_capacity, (mapping->spelling_count + 1) * 2, sizeof(*mapping->spellings)
    );
    mpq_listfile_spelling_s *spellings = calloc(capacity, sizeof(*spellings));
    if (spellings == NULL) {
        mpq_listfile__error(input, "cannot allocate resolved name cache");
        return false;
    }
    for (size_t i = 0; i < mapping->spelling_capacity; ++i) {
        mpq_listfile_spelling_s entry = mapping->spellings[i];
        if (entry.name != NULL) {
            *mpq_listfile__spelling_slot(spellings, capacity, entry.hash, entry.name) = entry;
        }
    }
    free(mapping->spellings);
    mapping->spellings = spellings;
    mapping->spelling_capacity = capacity;
    return true;
}

static const char *
mpq_listfile__retain(const mpq_listfile_input_s *input, uint32_t hash)
{
    mpq_listfile_s *mapping = input->mapping;
    if (mapping->spelling_count == mapping->spelling_capacity / 2 &&
        !mpq_listfile__grow_spellings(input)) {
        return NULL;
    }

    /* The parser reserved room for the string terminator when it appended each byte. */
    char *copy = malloc(input->length + 1);
    if (copy == NULL) {
        mpq_listfile__error(input, "cannot allocate resolved name");
        return NULL;
    }
    memcpy(copy, input->candidate, input->length + 1);
    mpq_listfile_spelling_s *slot = mpq_listfile__spelling_slot(
        mapping->spellings, mapping->spelling_capacity, hash, input->candidate
    );
    *slot = (mpq_listfile_spelling_s){ copy, hash };
    mapping->spelling_count++;
    return copy;
}

static bool
mpq_listfile__record(
    const mpq_listfile_input_s *input, const char *name, mpq_file_identity_s identity, bool exact
)
{
    mpq_listfile_s *mapping = input->mapping;
    if (identity.file_number >= input->members) {
        mpq_listfile__error(input, "resolved member index is out of range");
        return false;
    }
    if (mapping->match_count == mapping->match_capacity) {
        size_t capacity = mpq_listfile__capacity(
            mapping->match_capacity, mapping->match_count + 1, sizeof(*mapping->matches)
        );
        if (capacity == 0) {
            mpq_listfile__error(input, "too many resolved member identities");
            return false;
        }
        mpq_listfile_match_s *matches = realloc(mapping->matches, capacity * sizeof(*matches));
        if (matches == NULL) {
            mpq_listfile__error(input, "cannot allocate resolved member identities");
            return false;
        }
        mapping->matches = matches;
        mapping->match_capacity = capacity;
    }

    size_t order = mapping->match_count++;
    mapping->matches[order] = (mpq_listfile_match_s){ name, identity, order, exact };
    return true;
}

/* The pin's ordinary lookup reaches the same classic/HET probe chains as strict lookup. */
static bool
mpq_listfile__resolve(const mpq_listfile_input_s *input)
{
    uint32_t start;
    uint32_t hash_a;
    uint32_t hash_b;
    libmpq__file_hash(input->candidate, &start, &hash_a, &hash_b);
    uint32_t hash = start ^ hash_a ^ hash_b;

    const mpq_listfile_s *mapping = input->mapping;
    if (mapping->spelling_capacity != 0 &&
        mpq_listfile__spelling_slot(
            mapping->spellings, mapping->spelling_capacity, hash, input->candidate
        )
                ->name != NULL) {
        return true;
    }

    uint32_t ordinary;
    int32_t status = libmpq__file_number(input->archive, input->candidate, &ordinary);
    if (status == LIBMPQ_ERROR_EXIST) {
        return true;
    }
    if (status != 0) {
        mpq_listfile__lookup_error(input, "resolve filename", status);
        return false;
    }

    const char *name = mpq_listfile__retain(input, hash);
    if (name == NULL) {
        return false;
    }

    /* Strict enumeration can find more members than the ordinary first hit. */
    bool ordinary_qualified = false;
    for (uint32_t ordinal = 0;; ++ordinal) {
        mpq_file_identity_s identity;
        status = libmpq__file_identity(input->archive, name, ordinal, &identity);
        if (status == LIBMPQ_ERROR_EXIST) {
            break;
        }
        if (status != 0) {

            /* The API does not separate ambiguity from other FORMAT failures. */
            mpq_listfile__lookup_error(input, "enumerate filename identities", status);
            return false;
        }
        if (!mpq_listfile__record(input, name, identity, true)) {
            return false;
        }
        ordinary_qualified = ordinary_qualified || identity.file_number == ordinary;
        if (ordinal == UINT32_MAX) {
            mpq_listfile__error(input, "filename identity ordinal exceeds the supported range");
            return false;
        }
    }

    /* A usable ordinary hit need not have an exact tuple. Leave its selector unqualified. */
    return ordinary_qualified ||
           mpq_listfile__record(
               input, name, (mpq_file_identity_s){ .file_number = ordinary }, false
           );
}

static bool
mpq_listfile__finish_candidate(mpq_listfile_input_s *input)
{
    if (input->length == 0) {
        return true;
    }
    input->candidate[input->length] = '\0';
    bool success = mpq_listfile__resolve(input);
    input->length = 0;
    return success;
}

static bool
mpq_listfile__append(mpq_listfile_input_s *input, unsigned char byte)
{
    if (input->length > SIZE_MAX - 2) {
        mpq_listfile__error(input, "filename candidate exceeds the supported size");
        return false;
    }
    size_t required = input->length + 2;
    if (required > input->capacity) {
        size_t capacity = mpq_listfile__capacity(input->capacity, required, sizeof(char));
        char *candidate = realloc(input->candidate, capacity);
        if (candidate == NULL) {
            mpq_listfile__error(input, "cannot allocate filename candidate");
            return false;
        }
        input->candidate = candidate;
        input->capacity = capacity;
    }
    ((unsigned char *)input->candidate)[input->length++] = byte;
    return true;
}

/* CRLF is two delimiters with an ignored empty line, even across chunks. */
static bool
mpq_listfile__consume(mpq_listfile_input_s *input, const unsigned char *bytes, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        unsigned char byte = bytes[i];
        if (byte == 0) {
            mpq_listfile__error(input, "embedded NUL in filename list");
            return false;
        }
        if (byte == '\r' || byte == '\n') {
            if (!mpq_listfile__finish_candidate(input)) {
                return false;
            }
        } else if (!mpq_listfile__append(input, byte)) {
            return false;
        }
    }
    return true;
}

static bool
mpq_listfile__consume_prefix(mpq_listfile_input_s *input, const unsigned char *prefix, size_t count)
{
    if (count >= 2 &&
        ((prefix[0] == 0xff && prefix[1] == 0xfe) || (prefix[0] == 0xfe && prefix[1] == 0xff))) {
        mpq_listfile__error(input, "UTF-16 listfiles are unsupported");
        return false;
    }
    if (count == 3 && memcmp(prefix, "\xef\xbb\xbf", 3) == 0) {
        return true;
    }
    return mpq_listfile__consume(input, prefix, count);
}

/* Retain the first three bytes across short reads before deciding whether to strip a BOM. */
static bool
mpq_listfile__read(mpq_listfile_input_s *input, FILE *file)
{
    unsigned char chunk[4096];
    unsigned char prefix[3];
    size_t prefix_length = 0;
    for (;;) {
        errno = 0;
        size_t count = fread(chunk, 1, sizeof(chunk), file);
        int error = errno;
        if (ferror(file)) {
            mpq_listfile__io_error(input, "read", error);
            return false;
        }
        if (count == 0) {
            break;
        }
        size_t start = 0;
        if (prefix_length < sizeof(prefix)) {
            while (prefix_length < sizeof(prefix) && start < count) {
                prefix[prefix_length++] = chunk[start++];
            }
            if (prefix_length == sizeof(prefix) &&
                !mpq_listfile__consume_prefix(input, prefix, prefix_length)) {
                return false;
            }
        }
        if (!mpq_listfile__consume(input, chunk + start, count - start)) {
            return false;
        }
        if (feof(file)) {
            break;
        }
    }
    return (prefix_length == sizeof(prefix) ||
            mpq_listfile__consume_prefix(input, prefix, prefix_length)) &&
           mpq_listfile__finish_candidate(input);
}

static bool
mpq_listfile__read_path(mpq_listfile_input_s *input)
{
    errno = 0;
    FILE *file = fopen(input->path, "rb");
    if (file == NULL) {
        mpq_listfile__io_error(input, "open", errno);
        return false;
    }

    bool success = mpq_listfile__read(input, file);
    errno = 0;
    if (fclose(file) != 0 && success) {
        mpq_listfile__io_error(input, "close", errno);
        return false;
    }
    return success;
}

static int
mpq_listfile__compare(const void *left, const void *right)
{
    const mpq_listfile_match_s *a = left;
    const mpq_listfile_match_s *b = right;
    if (a->identity.file_number != b->identity.file_number) {
        return a->identity.file_number < b->identity.file_number ? -1 : 1;
    }
    return a->order < b->order ? -1 : a->order != b->order;
}

bool
mpq_listfile__load(
    mpq_listfile_s **result, const mpq_cli_context_s *context, mpq_archive_s *archive,
    uint32_t members, const char *const *paths, size_t count
)
{
    *result = NULL;
    if (count == 0) {
        return true;
    }
    mpq_listfile_input_s input = {
        .context = context, .path = paths[0], .archive = archive, .members = members
    };
    input.mapping = calloc(1, sizeof(*input.mapping));
    if (input.mapping == NULL) {
        mpq_listfile__error(&input, "cannot allocate resolved member mapping");
        return false;
    }

    bool success = true;
    for (size_t i = 0; i < count && success; ++i) {
        input.path = paths[i];
        success = mpq_listfile__read_path(&input);
    }
    free(input.candidate);
    if (!success) {
        mpq_listfile__free(input.mapping);
        return false;
    }
    if (input.mapping->match_count > 1) {
        qsort(
            input.mapping->matches, input.mapping->match_count, sizeof(*input.mapping->matches),
            mpq_listfile__compare
        );
    }
    *result = input.mapping;
    return true;
}

const char *
mpq_listfile__name(const mpq_listfile_s *mapping, uint32_t index)
{
    if (mapping == NULL) {
        return NULL;
    }

    /* Lower bound finds the earliest match in the original resource order. */
    size_t low = 0;
    size_t high = mapping->match_count;
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        if (mapping->matches[mid].identity.file_number < index) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }
    return low < mapping->match_count && mapping->matches[low].identity.file_number == index
               ? mapping->matches[low].name
               : NULL;
}

void
mpq_listfile__free(mpq_listfile_s *mapping)
{
    if (mapping == NULL) {
        return;
    }
    for (size_t i = 0; i < mapping->spelling_capacity; ++i) {
        free(mapping->spellings[i].name);
    }
    free(mapping->spellings);
    free(mapping->matches);
    free(mapping);
}
