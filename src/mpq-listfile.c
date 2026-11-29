/*
 *  mpq-listfile.c -- listfile parsing and member identity resolution.
 *
 *  Listfile parsing copyright (c) 2026 Maik Broemme <mbroemme@libmpq.org>
 *  Member listing copyright (c) 2003-2008 Maik Broemme <mbroemme@libmpq.org>
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */

#include "config.h"

#include "mpq-cli.h"
#include "mpq-listfile.h"

#include <libmpq/mpq.h>

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Both resource readers use bounded chunks with independently growing candidates. */
#define MPQ_LISTFILE_CHUNK_SIZE 4096

static const char internal_listfile[] = "(listfile)";

typedef struct mpq_listfile_spelling
{
    char *name;
    uint32_t hash;
    size_t first_match;
} mpq_listfile_spelling_s;

typedef struct mpq_listfile_row
{
    char *name;
    mpq_file_identity_s identity;
    size_t order;
    bool exact;
} mpq_listfile_row_s;

/* Cache successful byte spellings only. Matches borrow the allocated spelling strings. */
struct mpq_listfile
{
    mpq_listfile_spelling_s *spellings;
    size_t spelling_capacity;
    size_t spelling_count;
    mpq_listfile_row_s *matches;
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
    bool fatal;
} mpq_listfile_input_s;

/* Keep legacy resource labels intact and escape paths for resolved extraction. */
static void
mpq_listfile__resource_prefix(const mpq_listfile_input_s *input)
{
    mpq_cli__error_prefix(input->context);
    fputs("listfile '", stderr);
    if (input->context->escape_paths) {
        mpq_cli__write_escaped(stderr, input->path);
    } else {
        fputs(input->path, stderr);
    }
    fputs("': ", stderr);
}

/*
 * Write resource-qualified diagnostic through CLI context. Leave failure classification to
 * caller.
 */
static void
mpq_listfile__error(const mpq_listfile_input_s *input, const char *message)
{
    mpq_listfile__resource_prefix(input);
    fprintf(stderr, "%s\n", message);
}

/* Mark parser or mapping failure fatal and report it. Return false for propagation. */
static bool
mpq_listfile__application_error(mpq_listfile_input_s *input, const char *message)
{
    input->fatal = true;
    mpq_listfile__error(input, message);
    return false;
}

/*
 * Report saved errno and path or member context without changing caller's failure
 * classification.
 */
static void
mpq_listfile__io_error(const mpq_listfile_input_s *input, const char *action, int error)
{
    mpq_listfile__resource_prefix(input);
    fprintf(stderr, "cannot %s: %s\n", action, error != 0 ? strerror(error) : "I/O error");
}

/* Report libmpq status. Mark MALLOC fatal even for optional internal input. */
static void
mpq_listfile__library_error(mpq_listfile_input_s *input, const char *action, int32_t status)
{
    if (status == LIBMPQ_ERROR_MALLOC) {
        input->fatal = true;
    }
    const char *message = libmpq__strerror(status);
    mpq_listfile__resource_prefix(input);
    fprintf(
        stderr, "cannot %s: %s (%" PRId32 ")\n", action,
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

/*
 * Allocate a replacement table and rebuild probe chains at the new capacity.
 * Keep existing spelling allocations and their first-match positions intact.
 */
static bool
mpq_listfile__grow_spellings(mpq_listfile_input_s *input)
{
    mpq_listfile_s *mapping = input->mapping;
    size_t limit = SIZE_MAX / sizeof(*mapping->spellings);
    if (mapping->spelling_count >= limit / 2) {
        return mpq_listfile__application_error(input, "too many resolved names");
    }
    size_t capacity = mpq_listfile__capacity(
        mapping->spelling_capacity, (mapping->spelling_count + 1) * 2, sizeof(*mapping->spellings)
    );
    mpq_listfile_spelling_s *spellings = calloc(capacity, sizeof(*spellings));
    if (spellings == NULL) {
        return mpq_listfile__application_error(input, "cannot allocate resolved name cache");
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

/*
 * Copy a candidate only after a successful ordinary lookup.
 * The cache owns the copy and records where its match rows begin for rollback.
 */
static char *
mpq_listfile__retain(mpq_listfile_input_s *input, uint32_t hash)
{
    mpq_listfile_s *mapping = input->mapping;
    if ((mapping->spelling_capacity == 0 ||
         mapping->spelling_count == mapping->spelling_capacity / 2) &&
        !mpq_listfile__grow_spellings(input)) {
        return NULL;
    }

    /* The parser reserved room for the string terminator when it appended each byte. */
    char *copy = malloc(input->length + 1);
    if (copy == NULL) {
        mpq_listfile__application_error(input, "cannot allocate resolved name");
        return NULL;
    }
    memcpy(copy, input->candidate, input->length + 1);
    mpq_listfile_spelling_s *slot = mpq_listfile__spelling_slot(
        mapping->spellings, mapping->spelling_capacity, hash, input->candidate
    );
    *slot = (mpq_listfile_spelling_s){ copy, hash, mapping->match_count };
    mapping->spelling_count++;
    return copy;
}

/*
 * Append a validated member index with an exact identity or unqualified fallback.
 * The row borrows the cache-owned spelling and records its encounter order.
 */
static bool
mpq_listfile__record(
    mpq_listfile_input_s *input, char *name, mpq_file_identity_s identity, bool exact
)
{
    mpq_listfile_s *mapping = input->mapping;
    if (identity.file_number >= input->members) {
        return mpq_listfile__application_error(input, "resolved member index is out of range");
    }
    if (mapping->match_count >= mapping->match_capacity) {
        size_t capacity = mpq_listfile__capacity(
            mapping->match_capacity, mapping->match_count + 1, sizeof(*mapping->matches)
        );
        if (capacity <= mapping->match_count) {
            return mpq_listfile__application_error(input, "too many resolved member identities");
        }
        mpq_listfile_row_s *matches = realloc(mapping->matches, capacity * sizeof(*matches));
        if (matches == NULL) {
            return mpq_listfile__application_error(
                input, "cannot allocate resolved member identities"
            );
        }
        mapping->matches = matches;
        mapping->match_capacity = capacity;
    }

    size_t order = mapping->match_count++;
    mapping->matches[order] = (mpq_listfile_row_s){ name, identity, order, exact };
    return true;
}

/* Fold libmpq filename hashes into a cache bucket key. Byte equality is still required. */
static uint32_t
mpq_listfile__hash(const char *name)
{
    uint32_t start;
    uint32_t hash_a;
    uint32_t hash_b;
    libmpq__file_hash(name, &start, &hash_a, &hash_b);
    return start ^ hash_a ^ hash_b;
}

/* The pin's ordinary lookup reaches the same classic/HET probe chains as strict lookup. */
static bool
mpq_listfile__resolve(mpq_listfile_input_s *input)
{
    uint32_t hash = mpq_listfile__hash(input->candidate);
    const mpq_listfile_s *mapping = input->mapping;
    if (mapping->spelling_capacity != 0 &&
        mpq_listfile__spelling_slot(
            mapping->spellings, mapping->spelling_capacity, hash, input->candidate
        )
                ->name != NULL) {
        return true;
    }

    /* Use the ordinary lookup to discard misses without retaining candidate strings. */
    uint32_t ordinary;
    int32_t status = libmpq__file_number(input->archive, input->candidate, &ordinary);
    if (status == LIBMPQ_ERROR_EXIST) {
        return true;
    }
    if (status != 0) {
        mpq_listfile__library_error(input, "resolve filename", status);
        return false;
    }

    char *name = mpq_listfile__retain(input, hash);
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
            mpq_listfile__library_error(input, "enumerate filename identities", status);
            return false;
        }
        if (!mpq_listfile__record(input, name, identity, true)) {
            return false;
        }
        ordinary_qualified = ordinary_qualified || identity.file_number == ordinary;
        if (ordinal == UINT32_MAX) {
            return mpq_listfile__application_error(
                input, "filename identity ordinal exceeds the supported range"
            );
        }
    }

    /* A usable ordinary hit need not have an exact tuple. Leave its selector unqualified. */
    return ordinary_qualified ||
           mpq_listfile__record(
               input, name, (mpq_file_identity_s){ .file_number = ordinary }, false
           );
}

/*
 * Skip empty record or terminate accumulated bytes for lookup, then reset cursor for next
 * record.
 */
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

/*
 * Grow the working buffer with checked arithmetic and reserve a trailing NUL. Keep the
 * original unsigned byte.
 */
static bool
mpq_listfile__append(mpq_listfile_input_s *input, unsigned char byte)
{
    if (input->length > SIZE_MAX - 2) {
        return mpq_listfile__application_error(
            input, "filename candidate exceeds the supported size"
        );
    }
    size_t required = input->length + 2;
    if (required > input->capacity) {
        size_t capacity = mpq_listfile__capacity(input->capacity, required, sizeof(char));

        char *candidate = realloc(input->candidate, capacity);
        if (candidate == NULL) {
            return mpq_listfile__application_error(input, "cannot allocate filename candidate");
        }
        input->candidate = candidate;
        input->capacity = capacity;
    }
    memcpy(input->candidate + input->length, &byte, sizeof(byte));
    input->length++;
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

/*
 * At external input start only, drop one UTF-8 BOM, reject UTF-16 BOMs, or forward
 * unchanged prefix bytes.
 */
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
    unsigned char chunk[MPQ_LISTFILE_CHUNK_SIZE];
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

        /* Collect the external prefix across reads before forwarding candidate bytes. */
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

/*
 * Own the binary input for one explicit path and close it once.
 * Keep a read failure authoritative if closing also fails.
 */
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

/* Lazily allocate a zero-initialized owned mapping. Leave an existing mapping intact. */
static bool
mpq_listfile__ensure_mapping(mpq_listfile_input_s *input)
{
    if (input->mapping != NULL) {
        return true;
    }
    input->mapping = calloc(1, sizeof(*input->mapping));
    if (input->mapping == NULL) {
        return mpq_listfile__application_error(input, "cannot allocate resolved member mapping");
    }
    return true;
}

/*
 * Rows are still in encounter order and every surviving spelling owns at least
 * one row. Rebuild the probe chains from those rows without allocating.
 */
static void
mpq_listfile__rollback(mpq_listfile_s *mapping, size_t matches, size_t spellings)
{
    if (mapping->spelling_count == spellings) {
        return;
    }
    for (size_t i = 0; i < mapping->spelling_capacity; ++i) {
        mpq_listfile_spelling_s *entry = &mapping->spellings[i];
        if (entry->first_match >= matches) {
            free(entry->name);
        }
        *entry = (mpq_listfile_spelling_s){ 0 };
    }
    for (size_t i = 0; i < matches; ++i) {
        char *name = mapping->matches[i].name;
        if (i == 0 || name != mapping->matches[i - 1].name) {
            uint32_t hash = mpq_listfile__hash(name);
            mpq_listfile_spelling_s *slot = mpq_listfile__spelling_slot(
                mapping->spellings, mapping->spelling_capacity, hash, name
            );
            *slot = (mpq_listfile_spelling_s){ name, hash, i };
        }
    }
    if (mapping->match_count > matches) {
        memset(
            mapping->matches + matches, 0,
            (mapping->match_count - matches) * sizeof(*mapping->matches)
        );
    }
    mapping->match_count = matches;
    mapping->spelling_count = spellings;
}

/* Preserve the raw internal prefix. Only the external file reader handles BOMs. */
static bool
mpq_listfile__read_stream(mpq_listfile_input_s *input, mpq_stream_s *stream, libmpq__off_t expected)
{
    unsigned char chunk[MPQ_LISTFILE_CHUNK_SIZE];
    libmpq__off_t total = 0;
    for (;;) {
        libmpq__off_t count = -1;
        int32_t status = libmpq__stream_read(stream, chunk, sizeof(chunk), &count);
        if (status != 0) {
            mpq_listfile__library_error(input, "read member stream", status);
            return false;
        }

        /* Validate short reads against the request and remaining size before accumulation. */
        if (count < 0 || count > (libmpq__off_t)sizeof(chunk) || count > expected - total) {
            mpq_listfile__error(input, "invalid member stream transfer count");
            return false;
        }
        if (count == 0) {
            if (total != expected) {
                mpq_listfile__error(input, "premature end of member stream");
                return false;
            }
            return mpq_listfile__finish_candidate(input);
        }
        if (!mpq_listfile__consume(input, chunk, (size_t)count)) {
            return false;
        }
        total += count;
    }
}

/* Missing neutral identity is silent. Other source failures retain their diagnostics. */
static bool
mpq_listfile__read_internal(mpq_listfile_input_s *input)
{
    input->path = internal_listfile;
    uint32_t index;
    int32_t status =
        libmpq__file_number_from_identity(input->archive, internal_listfile, 0, 0, &index);
    if (status == LIBMPQ_ERROR_EXIST) {
        return true;
    }
    if (status != 0) {
        mpq_listfile__library_error(input, "locate neutral member", status);
        return !input->fatal;
    }
    if (index >= input->members) {
        return mpq_listfile__application_error(input, "neutral member index is out of range");
    }

    libmpq__off_t expected;
    status = libmpq__file_size_unpacked(input->archive, index, &expected);
    if (status != 0) {
        mpq_listfile__library_error(input, "obtain unpacked member size", status);
        return !input->fatal;
    }
    if (expected < 0) {
        mpq_listfile__error(input, "invalid unpacked member size");
        return true;
    }

    /* Open by exact name and identity to supply libmpq with the filename decryption context. */
    mpq_stream_s *stream = NULL;
    status = libmpq__stream_open_name_identity(input->archive, internal_listfile, 0, 0, &stream);
    if (status != 0) {
        mpq_listfile__library_error(input, "open member stream", status);
        return !input->fatal;
    }

    /* A close error also invalidates tentative rows. Finish before publishing any names. */
    bool success = mpq_listfile__ensure_mapping(input);
    size_t matches = success ? input->mapping->match_count : 0;
    size_t spellings = success ? input->mapping->spelling_count : 0;
    success = success && mpq_listfile__read_stream(input, stream, expected);
    status = libmpq__stream_close(stream);
    if (success && status != 0) {
        mpq_listfile__library_error(input, "close member stream", status);
        success = false;
    }
    if (!success && !input->fatal) {
        mpq_listfile__rollback(input->mapping, matches, spellings);
        input->length = 0;
    }
    return !input->fatal;
}

/*
 * Order rows first by member index, then by their original encounter order.
 * A lower-bound search can then return the preferred spelling for a member.
 */
static int
mpq_listfile__compare(const void *left, const void *right)
{
    const mpq_listfile_row_s *a = left;
    const mpq_listfile_row_s *b = right;
    if (a->identity.file_number != b->identity.file_number) {
        return a->identity.file_number < b->identity.file_number ? -1 : 1;
    }
    return a->order < b->order ? -1 : a->order != b->order;
}

/*
 * Close the map and release every cache-owned spelling once. Match rows only borrow names.
 * Accept an absent map so listing can use the same cleanup after any result.
 */
void
mpq_listfile__close(mpq_listfile_s *mapping)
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

/*
 * Open the map by processing ordered external paths before the optional internal source.
 * Finalize encounter-order preference only after all resource handling is complete.
 * Transfer the finished mapping on success or release partial state on failure.
 */
bool
mpq_listfile__open(
    mpq_listfile_s **result, const mpq_cli_context_s *context, mpq_archive_s *archive,
    uint32_t members, const char *const *paths, size_t count
)
{
    *result = NULL;
    mpq_listfile_input_s input = { .context = context, .archive = archive, .members = members };

    bool success = true;
    for (size_t i = 0; i < count && success; ++i) {
        input.path = paths[i];
        success = mpq_listfile__ensure_mapping(&input) && mpq_listfile__read_path(&input);
    }
    success = success && mpq_listfile__read_internal(&input);
    free(input.candidate);
    if (!success) {
        mpq_listfile__close(input.mapping);
        return false;
    }

    /* Sort only after optional rollback is complete and no more names can be added. */
    if (input.mapping != NULL && input.mapping->match_count > 1) {
        qsort(
            input.mapping->matches, input.mapping->match_count, sizeof(*input.mapping->matches),
            mpq_listfile__compare
        );
    }
    *result = input.mapping;
    return true;
}

/* Borrow the first eligible row from the finalized mapping. */
static const mpq_listfile_row_s *
mpq_listfile__find(const mpq_listfile_s *mapping, uint32_t index, bool exact_only)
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
    for (; low < mapping->match_count && mapping->matches[low].identity.file_number == index;
         ++low) {
        const mpq_listfile_row_s *row = &mapping->matches[low];
        if (!exact_only || row->exact) {
            return row;
        }
    }
    return NULL;
}

/* Return the earliest display candidate, including an ordinary-only match. */
const char *
mpq_listfile__preferred(const mpq_listfile_s *mapping, uint32_t index)
{
    const mpq_listfile_row_s *row = mpq_listfile__find(mapping, index, false);
    return row != NULL ? row->name : NULL;
}

/* Skip ordinary-only rows when a reader needs a tuple it can revalidate. */
bool
mpq_listfile__preferred_exact(
    const mpq_listfile_s *mapping, uint32_t index, mpq_listfile_match_s *match
)
{
    const mpq_listfile_row_s *row = mpq_listfile__find(mapping, index, true);
    if (row == NULL) {
        return false;
    }
    *match = (mpq_listfile_match_s){ .name = row->name, .identity = row->identity };
    return true;
}
