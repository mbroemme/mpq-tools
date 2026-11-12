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

#ifndef MPQ_LISTFILE_H
#define MPQ_LISTFILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <libmpq/mpq.h>

#include "mpq-cli.h"

typedef struct mpq_listfile mpq_listfile_s;

/*
 * Resolve ordered paths, then the optional neutral internal listfile, against a
 * borrowed archive. The output receives an owned mapping on success, or NULL
 * when there are no sources or on failure. Destroy it with mpq_listfile__free.
 */
bool mpq_listfile__load(
    mpq_listfile_s **result, const mpq_cli_context_s *context, mpq_archive_s *archive,
    uint32_t members, const char *const *paths, size_t count
);

/* Borrow the preferred spelling until the mapping is freed. Missing names return NULL. */
const char *mpq_listfile__name(const mpq_listfile_s *mapping, uint32_t index);

void mpq_listfile__free(mpq_listfile_s *mapping);

#endif
