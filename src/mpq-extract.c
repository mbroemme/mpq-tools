/*
 *  mpq-extract.c -- functions for extract files from a given mpq archive.
 *
 *  Copyright (c) 2003-2008 Maik Broemme <mbroemme@libmpq.org>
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
 *
 *  $Id: mpq-extract.c,v 1.18 2004/02/12 00:39:17 mbroemme Exp $
 */

#include "config.h"

/* Request the Windows CRT rand_s declaration before the first system header. */
#if defined(_WIN32) && !defined(_CRT_RAND_S)
#define _CRT_RAND_S
#endif

#include "mpq-extract.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32

/* CRT descriptor operations and Win32 destination replacement. */
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>

#ifndef NOGDI
#define NOGDI
#endif
#include <windows.h>
#else

/* POSIX descriptor close and temporary path removal. */
#include <unistd.h>
#endif

#include <libmpq/mpq.h>

#include "mpq-filesystem.h"
#include "mpq-listfile.h"
#include "mpq-path.h"

/*
 * Format the index with a minimum of six decimal digits in caller storage.
 * Listing and extraction share this spelling for display and publication.
 */
bool
mpq_extract__file_name(uint32_t file_number, char *filename, size_t filename_size)
{
    int result = snprintf(filename, filename_size, "file%06" PRIu32 ".bin", file_number);
    return result >= 0 && (size_t)result < filename_size;
}

/* Pass the failed call's errno by value before formatting can change it. */
static void
mpq_extract__output_error(
    const mpq_cli_context_s *context, const char *filename, const char *operation, int error
)
{
    mpq_cli__error_prefix(context);
    fprintf(
        stderr, "cannot %s '%s': %s\n", operation, filename,
        error != 0 ? strerror(error) : "I/O error"
    );
}

/* Only discard paths acquired by this invocation through exclusive creation. */
static void
mpq_extract__discard_temp(const mpq_cli_context_s *context, const char *temp_name)
{
    errno = 0;
#ifdef _WIN32
    int result = _unlink(temp_name);
#else
    int result = unlink(temp_name);
#endif
    if (result != 0) {
        mpq_extract__output_error(context, temp_name, "remove temporary output", errno);
    }
}

#ifdef _WIN32

/* Keep the temporary beside the destination and retry only on name collisions. */
static int
mpq_extract__create_temp(char *temp_name)
{
    for (unsigned int attempt = 0; attempt < 16; attempt++) {
        unsigned int random[4];
        for (size_t i = 0; i < 4; i++) {
            int result = rand_s(&random[i]);
            if (result != 0) {
                errno = result;
                return -1;
            }
        }

        snprintf(
            temp_name, sizeof(MPQ_EXTRACT_TEMP_FILENAME_TEMPLATE), ".mpq-extract-%08x%08x%08x%08x",
            random[0], random[1], random[2], random[3]
        );
        int fd = _open(temp_name, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
        if (fd >= 0 || errno != EEXIST) {
            return fd;
        }
    }
    return -1;
}
#endif

/*
 * Open an exclusive temporary and transfer its descriptor to the returned FILE.
 * If attachment fails, this helper reports the error and cleans up both resources.
 */
static FILE *
mpq_extract__open_temp(const mpq_cli_context_s *context, char *temp_name, const char *filename)
{
    errno = 0;
#ifdef _WIN32
    int fd = mpq_extract__create_temp(temp_name);
#else
    int fd = mkstemp(temp_name);
#endif
    if (fd < 0) {
        mpq_extract__output_error(context, filename, "create temporary output for", errno);
        return NULL;
    }

    errno = 0;
#ifdef _WIN32
    FILE *fp = _fdopen(fd, "wb");
#else
    FILE *fp = fdopen(fd, "wb");
#endif
    if (fp == NULL) {
        mpq_extract__output_error(context, temp_name, "attach temporary output stream to", errno);
        errno = 0;
#ifdef _WIN32
        int close_result = _close(fd);
#else
        int close_result = close(fd);
#endif
        if (close_result != 0) {
            mpq_extract__output_error(
                context, temp_name, "close temporary output descriptor", errno
            );
        }
        mpq_extract__discard_temp(context, temp_name);
    }
    return fp;
}

/* Replace the destination only after the stream and temporary output have closed. */
static bool
mpq_extract__publish(const mpq_cli_context_s *context, const char *temp_name, const char *filename)
{
#ifdef _WIN32
    if (!MoveFileExA(temp_name, filename, MOVEFILE_REPLACE_EXISTING)) {

        /* Read the native error before any diagnostic calls. */
        DWORD error = GetLastError();
        mpq_cli__error_prefix(context);
        fprintf(
            stderr, "cannot publish output '%s': Windows error %lu\n", filename,
            (unsigned long)error
        );
        return false;
    }
#else
    errno = 0;
    if (rename(temp_name, filename) != 0) {
        mpq_extract__output_error(context, filename, "publish output", errno);
        return false;
    }
#endif
    return true;
}

/* The coordinator owns the reader until the writer takes it. The buffer is borrowed. */
typedef struct
{
    mpq_stream_s *reader;
    libmpq__off_t size;
    uint8_t *buffer;
} mpq_extract_payload_s;

enum mpq_extract_transfer
{
    MPQ_EXTRACT_COMPLETE,
    MPQ_EXTRACT_READ_ERROR,
    MPQ_EXTRACT_INVALID_COUNT,
    MPQ_EXTRACT_SIZE_EXCEEDED,
    MPQ_EXTRACT_PREMATURE_EOF,
    MPQ_EXTRACT_WRITE_ERROR
};

/* Preserve the transfer failure independently of the subsequent reader close. */
typedef struct
{
    enum mpq_extract_transfer transfer;
    int32_t read_status;
    int write_errno;
    int32_t close_status;
} mpq_extract_payload_result_s;

/* Borrow both streams and the command buffer. No destination lifecycle or diagnostics here. */
static mpq_extract_payload_result_s
mpq_extract__copy_stream(mpq_stream_s *reader, FILE *fp, uint8_t *buffer, libmpq__off_t size)
{
    const libmpq__off_t request = MPQ_EXTRACT_BUFFER_SIZE;
    libmpq__off_t total = 0;
    for (;;) {
        libmpq__off_t transferred = -1;

        /* A failed read can report partial progress. Discard those bytes. */
        int32_t status = libmpq__stream_read(reader, buffer, request, &transferred);
        if (status != 0) {
            return (mpq_extract_payload_result_s){ .transfer = MPQ_EXTRACT_READ_ERROR,
                                                   .read_status = status };
        }

        /* A positive short read is valid. Require explicit EOF at the expected total. */
        if (transferred < 0 || transferred > request) {
            return (mpq_extract_payload_result_s){ .transfer = MPQ_EXTRACT_INVALID_COUNT };
        }
        if (transferred > size - total) {
            return (mpq_extract_payload_result_s){ .transfer = MPQ_EXTRACT_SIZE_EXCEEDED };
        }
        if (transferred == 0) {
            if (total != size) {
                return (mpq_extract_payload_result_s){ .transfer = MPQ_EXTRACT_PREMATURE_EOF };
            }
            return (mpq_extract_payload_result_s){ .transfer = MPQ_EXTRACT_COMPLETE };
        }

        size_t bytes = (size_t)transferred;
        errno = 0;
        if (fwrite(buffer, 1, bytes, fp) != bytes) {
            return (mpq_extract_payload_result_s){ .transfer = MPQ_EXTRACT_WRITE_ERROR,
                                                   .write_errno = errno };
        }
        total += transferred;
    }
}

/* Take the reader exactly once, including on failure. The destination owner closes fp. */
static mpq_extract_payload_result_s
mpq_extract__write_payload(mpq_extract_payload_s *payload, FILE *fp)
{
    mpq_stream_s *reader = payload->reader;
    payload->reader = NULL;
    mpq_extract_payload_result_s result =
        mpq_extract__copy_stream(reader, fp, payload->buffer, payload->size);
    result.close_status = libmpq__stream_close(reader);
    return result;
}

/* Generated extraction reports the first payload failure using its temporary filename. */
static bool
mpq_extract__payload_ok(
    const mpq_cli_context_s *context, const char *temp_name, mpq_extract_payload_result_s result
)
{
    switch (result.transfer) {
    case MPQ_EXTRACT_COMPLETE:
        return mpq_cli__library_ok(context, "close member stream", result.close_status);
    case MPQ_EXTRACT_READ_ERROR:
        return mpq_cli__library_ok(context, "read member stream", result.read_status);
    case MPQ_EXTRACT_INVALID_COUNT:
    case MPQ_EXTRACT_SIZE_EXCEEDED:
        mpq_cli__error(context, "invalid member stream transfer count");
        break;
    case MPQ_EXTRACT_PREMATURE_EOF:
        mpq_cli__error(context, "premature end of member stream");
        break;
    case MPQ_EXTRACT_WRITE_ERROR:
        mpq_extract__output_error(context, temp_name, "write temporary output", result.write_errno);
        break;
    }
    return false;
}

/*
 * Enumerate strict identities for the original spelling. Aliases of the first index
 * share a payload. Retain two distinct indices for bounded ambiguity diagnostics.
 */
static bool
mpq_extract__resolve(
    const mpq_cli_context_s *context, mpq_archive_s *archive, uint32_t count, const char *name,
    mpq_listfile_match_s *match
)
{
    uint32_t other = 0;
    bool ambiguous = false;
    for (uint32_t ordinal = 0;; ++ordinal) {
        mpq_file_identity_s identity;
        int32_t status = libmpq__file_identity(archive, name, ordinal, &identity);
        if (status == LIBMPQ_ERROR_EXIST) {
            if (ordinal == 0) {
                mpq_cli__name_error_prefix(context, name);
                fputs("no matching member identity\n", stderr);
                return false;
            }
            break;
        }
        if (!mpq_cli__library_ok(context, "enumerate member name identities", status)) {

            /* FORMAT also covers indistinguishable tuples, for which there is no safe first hit. */
            if (status == LIBMPQ_ERROR_FORMAT) {
                mpq_cli__name_error_prefix(context, name);
                fputs("use --index to select a known member number\n", stderr);
            }
            return false;
        }
        if (identity.file_number >= count) {
            mpq_cli__error(context, "name identity member index is out of range");
            return false;
        }
        if (ordinal == 0) {
            *match = (mpq_listfile_match_s){ name, identity, true };
        } else if (!ambiguous && identity.file_number != match->identity.file_number) {
            other = identity.file_number;
            ambiguous = true;
        }
        if (ordinal == UINT32_MAX) {
            mpq_cli__error(context, "member identity ordinal exceeds the supported range");
            return false;
        }
    }
    if (ambiguous) {
        mpq_cli__name_error_prefix(context, name);
        fprintf(
            stderr,
            "ambiguous member name; use --index (matches include %" PRIu32 " and %" PRIu32 ")\n",
            match->identity.file_number, other
        );
        return false;
    }
    return true;
}

/*
 * Verify the tuple on the same stable archive before supplying its raw spelling as
 * decryption context. The reader has no atomic index-and-name stream opener.
 */
static bool
mpq_extract__verify_exact(
    const mpq_cli_context_s *context, mpq_archive_s *archive, const mpq_listfile_match_s *match
)
{
    uint32_t resolved;
    int32_t status = libmpq__file_number_from_identity(
        archive, match->name, match->identity.locale, match->identity.platform, &resolved
    );
    if (!mpq_cli__library_ok(context, "verify exact member identity", status)) {
        return false;
    }
    if (resolved != *context->index) {
        mpq_cli__error(context, "exact member identity resolves to a different index");
        return false;
    }
    return true;
}

/* Revalidate the retained tuple immediately before named payload opening. */
static bool
mpq_extract__open_exact(
    const mpq_cli_context_s *context, mpq_archive_s *archive, const mpq_listfile_match_s *match,
    mpq_stream_s **stream
)
{
    if (!mpq_extract__verify_exact(context, archive, match)) {
        return false;
    }
    return mpq_cli__library_ok(
        context, "open exact named member stream",
        libmpq__stream_open_name_identity(
            archive, match->name, match->identity.locale, match->identity.platform, stream
        )
    );
}

#if MPQ_FS_ENABLED
enum mpq_extract_spelling
{
    MPQ_EXTRACT_GENERATED,
    MPQ_EXTRACT_MAPPED,
    MPQ_EXTRACT_EXPLICIT
};

typedef struct
{
    uint32_t index;
    enum mpq_extract_spelling source;
    const char *raw; /* Borrowed map or argv storage. Generate index names on demand. */
    size_t length;
    char *path;
    mpq_listfile_match_s named; /* Only explicit selectors have a verified reader identity. */
} mpq_extract_destination_s;

typedef struct
{
    mpq_extract_destination_s *rows;
    size_t count;
} mpq_extract_plan_s;

enum mpq_extract_plan_status
{
    MPQ_EXTRACT_PLAN_OK,
    MPQ_EXTRACT_SELECTION,
    MPQ_EXTRACT_PLAN_SIZE,
    MPQ_EXTRACT_PLAN_MEMORY,
    MPQ_EXTRACT_PATH,
    MPQ_EXTRACT_DUPLICATE,
    MPQ_EXTRACT_LEAF_CASE,
    MPQ_EXTRACT_DIRECTORY_CASE,
    MPQ_EXTRACT_ANCESTOR
};

/* Positions are zero-based. Collision paths transfer here before partial plan cleanup. */
typedef struct
{
    size_t position;
    uint32_t index;
    char *path;
} mpq_extract_witness_s;

typedef struct
{
    enum mpq_extract_plan_status status;
    enum mpq_path_status reason;
    const char *raw;
    mpq_extract_witness_s first, second;
} mpq_extract_problem_s;

/* Release normalized paths and record storage, including partially constructed plans. */
static void
mpq_extract__discard_plan(mpq_extract_plan_s *plan)
{
    for (size_t i = 0; i < plan->count; ++i) {
        free(plan->rows[i].path);
    }
    free(plan->rows);
    *plan = (mpq_extract_plan_s){ 0 };
}

/* Release retained collision witnesses after their diagnostic has been consumed. */
static void
mpq_extract__discard_problem(mpq_extract_problem_s *problem)
{
    free(problem->first.path);
    free(problem->second.path);
    *problem = (mpq_extract_problem_s){ 0 };
}

/* Paths are validated ASCII. Rank path end first, then component end, then bytes. */
static unsigned
mpq_extract__key(unsigned char c)
{
    if (c == '/') {
        return 1;
    }
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

/* Compare component sequences without allocating keys. Ordinals break ties. */
static bool
mpq_extract__before(const mpq_extract_destination_s *rows, size_t a, size_t b)
{
    const char *left = rows[a].path, *right = rows[b].path;
    for (;;) {
        unsigned x = mpq_extract__key((unsigned char)*left++);
        unsigned y = mpq_extract__key((unsigned char)*right++);
        if (x != y) {
            return x < y;
        }
        if (x == 0) {
            return a < b;
        }
    }
}

/* Restore a max heap. The parent bound makes both child calculations representable. */
static void
mpq_extract__sift(const mpq_extract_destination_s *rows, size_t *order, size_t n, size_t parent)
{
    size_t value = order[parent];
    while (parent < n / 2) {
        size_t child = 2 * parent + 1;
        if (child + 1 < n && mpq_extract__before(rows, order[child], order[child + 1])) {
            ++child;
        }
        if (!mpq_extract__before(rows, value, order[child])) {
            break;
        }
        order[parent] = order[child];
        parent = child;
    }
    order[parent] = value;
}

/* Check spelling only after confirming that an entire folded component is shared. */
static enum mpq_extract_plan_status
mpq_extract__conflict(const char *left, const char *right)
{
    for (;;) {
        bool different = false;
        while (*left && *left != '/' && *right && *right != '/') {
            if (mpq_extract__key((unsigned char)*left) != mpq_extract__key((unsigned char)*right)) {
                return MPQ_EXTRACT_PLAN_OK;
            }
            different |= *left++ != *right++;
        }
        if ((*left && *left != '/') || (*right && *right != '/')) {
            return MPQ_EXTRACT_PLAN_OK;
        }
        if (!*left && !*right) {
            return different ? MPQ_EXTRACT_LEAF_CASE : MPQ_EXTRACT_DUPLICATE;
        }
        if (!*left || !*right) {
            return MPQ_EXTRACT_ANCESTOR;
        }
        if (different) {
            return MPQ_EXTRACT_DIRECTORY_CASE;
        }
        ++left;
        ++right;
    }
}

/* Sort ordinals only. Equal component prefixes occupy contiguous ranges. */
static enum mpq_extract_plan_status
mpq_extract__collisions(mpq_extract_plan_s *plan, mpq_extract_problem_s *problem)
{
    size_t n = plan->count;
    if (n < 2) {
        return MPQ_EXTRACT_PLAN_OK;
    }
    if (n > SIZE_MAX / sizeof(size_t)) {
        return MPQ_EXTRACT_PLAN_SIZE;
    }
    size_t *order = malloc(n * sizeof(*order));
    if (order == NULL) {
        return MPQ_EXTRACT_PLAN_MEMORY;
    }
    for (size_t i = 0; i < n; ++i) {
        order[i] = i;
    }
    for (size_t i = n / 2; i > 0; --i) {
        mpq_extract__sift(plan->rows, order, n, i - 1);
    }
    for (size_t i = n - 1; i > 0; --i) {
        size_t last = order[i];
        order[i] = order[0];
        order[0] = last;
        mpq_extract__sift(plan->rows, order, i, 0);
    }
    enum mpq_extract_plan_status status = MPQ_EXTRACT_PLAN_OK;
    for (size_t i = 1; i < n; ++i) {
        size_t a = order[i - 1], b = order[i];
        mpq_extract_destination_s *left = &plan->rows[a], *right = &plan->rows[b];
        status = mpq_extract__conflict(left->path, right->path);
        if (status != MPQ_EXTRACT_PLAN_OK) {
            problem->first = (mpq_extract_witness_s){ a, left->index, left->path };
            problem->second = (mpq_extract_witness_s){ b, right->index, right->path };
            left->path = right->path = NULL;
            break;
        }
    }
    free(order);
    return status;
}

/* Populate one fixed record. Selection identity and destination spelling are independent. */
static enum mpq_extract_plan_status
mpq_extract__destination(
    mpq_extract_destination_s *row, const mpq_cli_selector_s *selector, mpq_cli_context_s context,
    mpq_archive_s *archive, uint32_t members, const mpq_listfile_s *map,
    mpq_extract_problem_s *problem
)
{
    context.index = NULL;
    if (selector != NULL && selector->kind == MPQ_CLI_NAME) {
        if (!mpq_extract__resolve(&context, archive, members, selector->value.name, &row->named)) {
            return MPQ_EXTRACT_SELECTION;
        }
        row->index = row->named.identity.file_number;
        context.index = &row->index;
        if (!mpq_extract__verify_exact(&context, archive, &row->named)) {
            return MPQ_EXTRACT_SELECTION;
        }
    } else {
        if (selector != NULL) {
            row->index = selector->value.index;
        }
        if (row->index >= members) {
            context.index = &row->index;
            mpq_cli__error(&context, "out of range");
            return MPQ_EXTRACT_SELECTION;
        }
    }

    char generated[MPQ_GENERATED_FILENAME_SIZE];
    const char *raw;
    mpq_listfile_match_s preferred;
    if (mpq_listfile__preferred(map, row->index, &preferred)) {
        row->source = MPQ_EXTRACT_MAPPED;
        raw = row->raw = preferred.name;
    } else if (row->named.name != NULL) {
        row->source = MPQ_EXTRACT_EXPLICIT;
        raw = row->raw = row->named.name;
    } else {
        row->source = MPQ_EXTRACT_GENERATED;
        if (!mpq_extract__file_name(row->index, generated, sizeof(generated))) {
            return MPQ_EXTRACT_PLAN_SIZE;
        }
        raw = generated;
    }
    row->length = strlen(raw);
    problem->reason = mpq_path__normalize((const unsigned char *)raw, row->length, &row->path);
    if (problem->reason != MPQ_PATH_OK) {
        problem->first.index = row->index;
        problem->raw = row->raw;
        if (problem->reason == MPQ_PATH_OVERFLOW) {
            return MPQ_EXTRACT_PLAN_SIZE;
        }
        return problem->reason == MPQ_PATH_NOMEM ? MPQ_EXTRACT_PLAN_MEMORY : MPQ_EXTRACT_PATH;
    }
    return MPQ_EXTRACT_PLAN_OK;
}

/*
 * Output slots must have no outstanding owners. False leaves the plan empty.
 * Keep the request and map alive through consumption of the plan or problem.
 */
static bool
mpq_extract__plan(
    mpq_extract_plan_s *plan, mpq_extract_problem_s *problem, mpq_cli_context_s context,
    const mpq_cli_request_s *request, mpq_archive_s *archive, uint32_t members,
    const mpq_listfile_s *map
)
{
    *plan = (mpq_extract_plan_s){ 0 };
    *problem = (mpq_extract_problem_s){ 0 };
    bool all = request->selector_count == 0;
    uintmax_t visits = all ? (uintmax_t)members : (uintmax_t)request->selector_count;
    if (visits > SIZE_MAX / sizeof(*plan->rows)) {
        problem->status = MPQ_EXTRACT_PLAN_SIZE;
        return false;
    }
    size_t count = (size_t)visits;
    if (count == 0) {
        return true;
    }
    plan->rows = calloc(count, sizeof(*plan->rows));
    if (plan->rows == NULL) {
        problem->status = MPQ_EXTRACT_PLAN_MEMORY;
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        mpq_extract_destination_s *row = &plan->rows[i];
        const mpq_cli_selector_s *selector = all ? NULL : &request->selectors[i];
        if (all) {
            row->index = (uint32_t)i;
        }
        problem->first.position = i;
        problem->status =
            mpq_extract__destination(row, selector, context, archive, members, map, problem);
        if (problem->status != MPQ_EXTRACT_PLAN_OK) {
            break;
        }
        ++plan->count;
    }
    if (problem->status == MPQ_EXTRACT_PLAN_OK) {
        problem->status = mpq_extract__collisions(plan, problem);
    }
    if (problem->status != MPQ_EXTRACT_PLAN_OK) {
        mpq_extract__discard_plan(plan);
        return false;
    }
    return true;
}

#endif

/*
 * Explicit names open by verified tuple. Numeric opens can recover only from an
 * unknown key and only with the first retained exact spelling in a requested map.
 */
static bool
mpq_extract__open_stream(
    const mpq_cli_context_s *context, mpq_archive_s *archive, const mpq_listfile_match_s *named,
    const mpq_listfile_s *map, mpq_stream_s **stream
)
{
    if (named != NULL) {
        return mpq_extract__open_exact(context, archive, named, stream);
    }
    int32_t status = libmpq__stream_open(archive, *context->index, stream);
    mpq_listfile_match_s candidate;
    if (status == LIBMPQ_ERROR_DECRYPT &&
        mpq_listfile__preferred_exact(map, *context->index, &candidate)) {
        return mpq_extract__open_exact(context, archive, &candidate, stream);
    }
    return mpq_cli__library_ok(context, "open member stream", status);
}

/* Stream to an owned temporary so an incomplete extraction leaves the destination intact. */
static bool
mpq_extract__extract_file(
    const mpq_cli_context_s *context, mpq_archive_s *archive, const mpq_listfile_match_s *named,
    const mpq_listfile_s *map, uint8_t *buffer, bool quiet
)
{
    char filename[MPQ_GENERATED_FILENAME_SIZE];
    if (!mpq_extract__file_name(*context->index, filename, sizeof(filename))) {
        mpq_cli__error(context, "cannot generate member filename");
        return false;
    }

    mpq_extract_payload_s payload = { .size = -1, .buffer = buffer };
    if (!mpq_extract__open_stream(context, archive, named, map, &payload.reader)) {
        return false;
    }

    char temp_name[] = MPQ_EXTRACT_TEMP_FILENAME_TEMPLATE;
    FILE *fp = NULL;
    if (mpq_cli__library_ok(
            context, "obtain member stream size", libmpq__stream_size(payload.reader, &payload.size)
        )) {
        if (payload.size < 0) {
            mpq_cli__error(context, "negative member stream size");
        } else {
            fp = mpq_extract__open_temp(context, temp_name, filename);
        }
    }

    /* Preparation failed before writer entry. Consume the reader and keep the first error. */
    if (fp == NULL) {
        libmpq__stream_close(payload.reader);
        return false;
    }

    mpq_extract_payload_result_s result = mpq_extract__write_payload(&payload, fp);
    bool success = mpq_extract__payload_ok(context, temp_name, result);
    errno = 0;
    int close_result = fclose(fp);
    if (close_result != 0 && success) {
        mpq_extract__output_error(context, temp_name, "close temporary output", errno);
        success = false;
    }

    /*
     * Publish completed output or remove the temporary file while the destination is
     * unchanged.
     */
    success = success && mpq_extract__publish(context, temp_name, filename);
    if (!success) {
        mpq_extract__discard_temp(context, temp_name);
    } else if (!quiet) {
        printf("Extracted: %s\n", filename);
    }
    return success;
}

/* Borrow one open archive and reuse a single caller buffer for all selected members. */
static bool
mpq_extract__members(
    mpq_cli_context_s context, const mpq_cli_request_s *request, mpq_archive_s *archive,
    uint32_t count, const mpq_listfile_s *map
)
{
    bool all = request->selector_count == 0;
    uint8_t *buffer = NULL;
    bool success = true;
    size_t selections = all ? count : request->selector_count;
    for (size_t i = 0; i < selections; i++) {
        uint32_t index = (uint32_t)i;
        mpq_listfile_match_s match;
        const mpq_listfile_match_s *named = NULL;
        context.index = NULL;
        if (!all) {
            const mpq_cli_selector_s *selector = &request->selectors[i];
            if (selector->kind == MPQ_CLI_NAME) {
                if (!mpq_extract__resolve(&context, archive, count, selector->value.name, &match)) {
                    success = false;
                    break;
                }
                index = match.identity.file_number;
                named = &match;
            } else {
                index = selector->value.index;
            }
        }
        context.index = &index;
        if (index >= count) {
            mpq_cli__error(&context, "out of range");
            success = false;
            break;
        }

        /* Allocate one transfer buffer only after the first valid member is selected. */
        if (buffer == NULL) {
            const size_t capacity = MPQ_EXTRACT_BUFFER_SIZE;
            buffer = malloc(capacity);
            if (buffer == NULL) {
                context.index = NULL;
                mpq_cli__error(&context, "cannot allocate extraction buffer");
                success = false;
                break;
            }
        }
        if (request->verbose && !all) {
            fprintf(
                stderr, "%s extract: '%s': extracting member %" PRIu32 "\n", context.program,
                context.archive, index
            );
        }
        if (!mpq_extract__extract_file(&context, archive, named, map, buffer, request->quiet)) {
            success = false;
            break;
        }
    }
    free(buffer);
    return success;
}

#if MPQ_FS_ENABLED

/* The callback consumes the reader slot but only borrows the filesystem's FILE. */
typedef struct
{
    mpq_extract_payload_s payload;
    mpq_extract_payload_result_s result;
} mpq_extract_writer_s;

/* Keep detailed transfer and reader-close failures for the extraction diagnostics. */
static int
mpq_extract__writer(FILE *output, void *context)
{
    mpq_extract_writer_s *writer = context;
    writer->result = mpq_extract__write_payload(&writer->payload, output);
    return writer->result.transfer != MPQ_EXTRACT_COMPLETE || writer->result.close_status != 0;
}

/* Explain accepted lexical classifications without printing raw archive bytes. */
static const char *
mpq_extract__path_reason(enum mpq_path_status status)
{
    switch (status) {
    case MPQ_PATH_EMPTY_COMPONENT:
        return "empty component";
    case MPQ_PATH_ROOTED:
        return "rooted path";
    case MPQ_PATH_NAVIGATION:
        return "navigation component";
    case MPQ_PATH_INVALID_BYTE:
        return "unsupported destination byte";
    case MPQ_PATH_PUNCTUATION:
        return "reserved punctuation";
    case MPQ_PATH_TRAILING:
        return "trailing space or dot";
    case MPQ_PATH_DEVICE:
        return "reserved device name";
    default:
        return "invalid destination";
    }
}

/* Show the actual selected members and positions, even for two visits to one member. */
static void
mpq_extract__plan_error(mpq_cli_context_s context, const mpq_extract_problem_s *problem)
{
    const char *classification;
    switch (problem->status) {
    case MPQ_EXTRACT_PATH:
        context.index = &problem->first.index;
        mpq_cli__name_error_prefix(&context, problem->raw);
        fprintf(
            stderr, "selection %zu: %s; omit --preserve-paths and its directory option\n",
            problem->first.position + 1, mpq_extract__path_reason(problem->reason)
        );
        return;
    case MPQ_EXTRACT_PLAN_MEMORY:
        mpq_cli__error(&context, "cannot allocate destination plan");
        return;
    case MPQ_EXTRACT_PLAN_SIZE:
        mpq_cli__error(&context, "destination plan too large");
        return;
    case MPQ_EXTRACT_DUPLICATE:
        classification = "duplicate destination";
        break;
    case MPQ_EXTRACT_LEAF_CASE:
        classification = "destination case conflict";
        break;
    case MPQ_EXTRACT_DIRECTORY_CASE:
        classification = "directory case conflict";
        break;
    case MPQ_EXTRACT_ANCESTOR:
        classification = "file/directory conflict";
        break;
    default:
        return; /* Selection diagnostics were emitted at the failed reader operation. */
    }
    mpq_cli__error_prefix(&context);
    fprintf(
        stderr, "%s: selection %zu (member %" PRIu32 ") '", classification,
        problem->first.position + 1, problem->first.index
    );
    mpq_cli__write_escaped(stderr, problem->first.path);
    fprintf(
        stderr, "' and selection %zu (member %" PRIu32 ") '", problem->second.position + 1,
        problem->second.index
    );
    mpq_cli__write_escaped(stderr, problem->second.path);
    fputs("'\n", stderr);
}

/* Expand the writer record at its position in the filesystem error sequence. */
static void
mpq_extract__fs_error(
    const mpq_cli_context_s *context, const char *path, mpq_filesystem_error_s error,
    const mpq_extract_writer_s *writer
)
{
    if (error.domain == MPQ_FS_WRITER) {
        const mpq_extract_payload_result_s result = writer->result;
        if (result.transfer == MPQ_EXTRACT_WRITE_ERROR) {
            mpq_cli__error_prefix(context);
            mpq_cli__write_escaped(stderr, path);
            fprintf(
                stderr, ": write payload: %s (errno %d)\n",
                result.write_errno ? strerror(result.write_errno) : "I/O error", result.write_errno
            );
        } else {
            mpq_extract__payload_ok(context, path, result);
        }
        if (result.transfer != MPQ_EXTRACT_COMPLETE && result.close_status) {
            mpq_cli__library_ok(context, "close member stream", result.close_status);
        }
        return;
    }
    mpq_cli__error_prefix(context);
    mpq_cli__write_escaped(stderr, path);
    if (error.domain == MPQ_FS_POSIX) {
        const char *op = error.operation;
        if (error.code == EEXIST && strcmp(op, "publish") == 0) {
            op = "publish (destination exists)";
        }
        fprintf(
            stderr, ": %s: %s (errno %" PRIu32 ")\n", op, strerror((int)error.code), error.code
        );
    } else {
        fprintf(stderr, ": %s (policy %" PRIu32 ")\n", error.operation, error.code);
    }
}

/* Report errors in encounter order and describe only residue owned by this attempt. */
static bool
mpq_extract__fs_result(
    const mpq_cli_context_s *context, const char *path, const mpq_filesystem_result_s *r,
    const mpq_extract_writer_s *writer
)
{
    if (r->primary.operation == NULL) {
        return true;
    }
    if (r->phase == MPQ_FS_PUBLISHED) {
        mpq_cli__error_prefix(context);
        fputs("published '", stderr);
        mpq_cli__write_escaped(stderr, path);
        fputs("' before cleanup failed\n", stderr);
    }
    mpq_extract__fs_error(context, path, r->primary, writer);
    for (unsigned i = 0; i < r->secondary_count; ++i) {
        mpq_extract__fs_error(context, path, r->secondary[i], writer);
    }
    if (r->secondary_truncated) {
        mpq_cli__error(context, "additional cleanup errors were truncated");
    }
    if (r->residue != MPQ_FS_NONE) {
        mpq_cli__error_prefix(context);
        fputs(
            r->residue == MPQ_FS_PRESENT ? "temporary remains: " : "temporary may remain: ", stderr
        );

        /* Normalization guarantees printable ASCII and forward-slash separators. */
        const char *slash = (strrchr)(path, '/');
        if (slash != NULL) {
            fwrite(path, 1, (size_t)(slash - path) + 1, stderr);
        }
        mpq_cli__write_escaped(stderr, r->temporary);
        fputc('\n', stderr);
    }
    return false;
}

/* Open one verified reader and consume its slot locally if the writer never ran. */
static bool
mpq_extract__resolved_file(
    mpq_cli_context_s context, const mpq_extract_destination_s *row, mpq_archive_s *archive,
    const mpq_listfile_s *map, const mpq_filesystem_root_s *root, uint8_t *buffer, bool quiet
)
{
    context.index = &row->index;
    char generated[MPQ_GENERATED_FILENAME_SIZE];
    const char *raw = row->raw;
    if (row->source == MPQ_EXTRACT_GENERATED) {
        if (!mpq_extract__file_name(row->index, generated, sizeof(generated))) {
            mpq_cli__error(&context, "cannot generate member filename");
            return false;
        }
        raw = generated;
    }
    mpq_extract_writer_s writer = { .payload = { .buffer = buffer, .size = -1 } };
    if (!mpq_extract__open_stream(
            &context, archive, row->named.name ? &row->named : NULL, map, &writer.payload.reader
        )) {
        return false;
    }
    bool ok = mpq_cli__library_ok(
        &context, "obtain member stream size",
        libmpq__stream_size(writer.payload.reader, &writer.payload.size)
    );
    if (ok && writer.payload.size < 0) {
        mpq_cli__error(&context, "negative member stream size");
        ok = false;
    }
    if (ok) {
        mpq_filesystem_result_s r = mpq_filesystem__publish(
            root, (const unsigned char *)raw, row->length, mpq_extract__writer, &writer
        );
        if (r.phase == MPQ_FS_PUBLISHED && !quiet) {
            fputs("Extracted: ", stdout);
            mpq_cli__print_escaped(row->path);
            fputc('\n', stdout);
        }
        ok = mpq_extract__fs_result(&context, row->path, &r, &writer);
    }
    if (writer.payload.reader != NULL) {
        int32_t status = libmpq__stream_close(writer.payload.reader);
        if (!mpq_cli__library_ok(&context, "close member stream", status)) {
            ok = false;
        }
    }
    return ok;
}

/* Finish the complete plan before acquiring the root or opening selected readers. */
static bool
mpq_extract__resolved(
    mpq_cli_context_s context, const mpq_cli_request_s *request, mpq_archive_s *archive,
    uint32_t count, const mpq_listfile_s *map
)
{
    mpq_extract_plan_s plan;
    mpq_extract_problem_s problem;
    if (!mpq_extract__plan(&plan, &problem, context, request, archive, count, map)) {
        mpq_extract__plan_error(context, &problem);
        mpq_extract__discard_problem(&problem);
        return false;
    }
    const char *path = request->directory ? request->directory : ".";
    mpq_filesystem_root_s *root;
    mpq_filesystem_result_s opened = mpq_filesystem__open(path, &root);
    bool ok = mpq_extract__fs_result(&context, path, &opened, NULL);
    uint8_t *buffer = NULL;
    if (ok && plan.count) {
        buffer = malloc(MPQ_EXTRACT_BUFFER_SIZE);
        if (buffer == NULL) {
            mpq_cli__error(&context, "cannot allocate extraction buffer");
            ok = false;
        }
    }
    for (size_t i = 0; ok && i < plan.count; ++i) {
        if (request->verbose) {
            mpq_cli__error_prefix(&context);
            fprintf(stderr, "extracting member %" PRIu32 "\n", plan.rows[i].index);
        }
        ok = mpq_extract__resolved_file(
            context, &plan.rows[i], archive, map, root, buffer, request->quiet
        );
    }
    free(buffer);
    mpq_filesystem_error_s closed = mpq_filesystem__close(root);
    if (closed.operation) {
        mpq_extract__fs_error(&context, path, closed, NULL);
        ok = false;
    }
    mpq_extract__discard_plan(&plan);
    mpq_extract__discard_problem(&problem);
    return ok;
}
#endif

/*
 * Own the archive and map until extraction ends. Generated extraction opens a map
 * only on explicit request. Resolved destinations always request name resolution.
 */
enum mpq_cli_status
mpq_extract__run(const char *program, const mpq_cli_request_s *request)
{
    const char *path = request->archives[0];
    mpq_cli_context_s context = { program, request->command, path, NULL, request->preserve_paths };
#if !MPQ_FS_ENABLED
    if (request->preserve_paths) {
        mpq_cli__error(&context, "resolved extraction unavailable in this build");
        return MPQ_CLI_FAILURE;
    }
#endif
    if (request->verbose) {
        mpq_cli__error_prefix(&context);
        fprintf(
            stderr, "extracting %s members\n", request->selector_count == 0 ? "all" : "selected"
        );
    }
    mpq_archive_s *archive;
    if (!mpq_cli__library_ok(&context, "open archive", libmpq__archive_open(&archive, path, -1))) {
        return MPQ_CLI_FAILURE;
    }

    uint32_t count;
    mpq_listfile_s *map = NULL;
    bool success =
        mpq_cli__library_ok(
            &context, "obtain archive member count", libmpq__archive_files(archive, &count)
        ) &&
        ((!request->preserve_paths && request->listfile_count == 0) ||
         mpq_listfile__open(
             &map, &context, archive, count, request->listfiles, request->listfile_count
         ));
    if (success) {
#if MPQ_FS_ENABLED
        if (request->preserve_paths) {
            success = mpq_extract__resolved(context, request, archive, count, map);
        } else
#endif
        {
            success = mpq_extract__members(context, request, archive, count, map);
        }
    }
    mpq_listfile__close(map);
    int32_t close_status = libmpq__archive_close(archive);
    if ((success || request->preserve_paths) &&
        !mpq_cli__library_ok(&context, "close archive", close_status)) {
        success = false;
    }
    if (!success) {
        return MPQ_CLI_FAILURE;
    }
    return MPQ_CLI_SUCCESS;
}
