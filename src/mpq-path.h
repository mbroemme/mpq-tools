/*
 *  mpq-path.h -- mpq-tools portable destination path validation.
 *
 *  Copyright (c) 2026 Maik Broemme <mbroemme@libmpq.org>
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

#ifndef MPQ_PATH_H
#define MPQ_PATH_H

#include <stdbool.h>
#include <stddef.h>

/* Test a bounded component for a reserved DOS device stem. */
bool mpq_path__device(const unsigned char *part, size_t length);

enum mpq_path_status
{
    MPQ_PATH_OK,
    MPQ_PATH_EMPTY_COMPONENT,
    MPQ_PATH_ROOTED,
    MPQ_PATH_NAVIGATION,
    MPQ_PATH_INVALID_BYTE,
    MPQ_PATH_PUNCTUATION,
    MPQ_PATH_TRAILING,
    MPQ_PATH_DEVICE,
    MPQ_PATH_OVERFLOW,
    MPQ_PATH_NOMEM
};

/*
 * Borrow length bytes (NULL permitted for length zero). SIZE_MAX is rejected
 * before reading input. Pass a writable output slot with no outstanding owner.
 * On success the caller owns a separate NUL-terminated relative spelling and
 * releases it with free(). On every failure *result is NULL.
 */
enum mpq_path_status mpq_path__normalize(const unsigned char *name, size_t length, char **result);

/* Borrow a NUL-terminated planned destination. Require canonical slash separators. */
enum mpq_path_status mpq_path__validate(const char *path);

#endif
