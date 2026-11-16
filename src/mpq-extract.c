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

#include "mpq-listfile.h"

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
mpq_extract__open_exact(
    const mpq_cli_context_s *context, mpq_archive_s *archive, const mpq_listfile_match_s *match,
    mpq_stream_s **stream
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
    return mpq_cli__library_ok(
        context, "open exact named member stream",
        libmpq__stream_open_name_identity(
            archive, match->name, match->identity.locale, match->identity.platform, stream
        )
    );
}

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

/*
 * Own the archive and any explicitly requested map until extraction ends. Preserve failure
 * status.
 */
enum mpq_cli_status
mpq_extract__run(const char *program, const mpq_cli_request_s *request)
{
    const char *path = request->archives[0];
    if (request->verbose) {
        fprintf(
            stderr, "%s extract: '%s': extracting %s members\n", program, path,
            request->selector_count == 0 ? "all" : "selected"
        );
    }
    mpq_cli_context_s context = { program, request->command, path, NULL };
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
        (request->listfile_count == 0 ||
         mpq_listfile__open(
             &map, &context, archive, count, request->listfiles, request->listfile_count
         )) &&
        mpq_extract__members(context, request, archive, count, map);
    mpq_listfile__close(map);
    int32_t close_status = libmpq__archive_close(archive);
    if (!success || !mpq_cli__library_ok(&context, "close archive", close_status)) {
        return MPQ_CLI_FAILURE;
    }
    return MPQ_CLI_SUCCESS;
}
