/*
 *  mpq-filesystem.h -- mpq-tools directory-relative output.
 *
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

#ifndef MPQ_FILESYSTEM_H
#define MPQ_FILESYSTEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "mpq-path.h"

typedef struct mpq_filesystem_root mpq_filesystem_root_s;

enum mpq_filesystem_phase
{
    MPQ_FS_INITIAL,
    MPQ_FS_TEMPORARY,
    MPQ_FS_WRITING,
    MPQ_FS_CLOSED,
    MPQ_FS_PUBLISHED
};
enum mpq_filesystem_domain
{
    MPQ_FS_OK,
    MPQ_FS_POSIX,
    MPQ_FS_CRT,
    MPQ_FS_WIN32,
    MPQ_FS_NT,
    MPQ_FS_WRITER,
    MPQ_FS_POLICY
};

/* Store signed writer and NT values as their original 32-bit bit patterns. */
typedef struct
{
    const char *operation;
    enum mpq_filesystem_domain domain;
    uint32_t code;
} mpq_filesystem_error_s;
enum mpq_filesystem_residue
{
    MPQ_FS_NONE,
    MPQ_FS_PRESENT,
    MPQ_FS_UNCERTAIN
};

/*
 * Keep the first failure and the earliest secondary errors in encounter order.
 * secondary_count is the number retained. Once capacity is exceeded,
 * secondary_truncated stays true and the retained records remain intact.
 */
typedef struct
{
    enum mpq_filesystem_phase phase;
    enum mpq_path_status path_status;
    mpq_filesystem_error_s primary;
    unsigned secondary_count;
    bool secondary_truncated; /* Further errors were observed after the array filled. */
    mpq_filesystem_error_s secondary[4];
    enum mpq_filesystem_residue residue;
    char temporary[sizeof(".mpq-extract-00000000000000000000000000000000")];
} mpq_filesystem_result_s;

/*
 * Borrow stream until return. Zero certifies complete payload and source
 * checks. Save richer decoding details in context on failure.
 */
typedef int (*mpq_filesystem_writer)(FILE *stream, void *context);

/* Report compiled support only. Opening a root still requires runtime checks. */
bool mpq_filesystem__resolved_available(void);

/*
 * Borrow the original Unix path bytes. Unavailable builds do not interpret path.
 * On success the caller owns *result. On failure it is NULL.
 */
mpq_filesystem_result_s mpq_filesystem__open(const char *path, mpq_filesystem_root_s **result);

/* Only generated extraction supplies an index-formatted replacement target. */
typedef struct
{
    char basename[sizeof("file4294967295.bin")];
} mpq_filesystem_generated_s;

/* Borrow the generated basename and writer. Replace only in the working directory. */
mpq_filesystem_result_s mpq_filesystem__publish_generated(
    const mpq_filesystem_generated_s *name, mpq_filesystem_writer writer, void *context
);

/* Validate the raw span before any member filesystem operation. */
mpq_filesystem_result_s mpq_filesystem__publish(
    const mpq_filesystem_root_s *root, const unsigned char *name, size_t length,
    mpq_filesystem_writer writer, void *context
);

/* Consume the root even when releasing its native handle reports an error. */
mpq_filesystem_error_s mpq_filesystem__close(mpq_filesystem_root_s *root);

#endif
