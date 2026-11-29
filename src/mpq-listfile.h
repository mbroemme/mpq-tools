/*
 *  mpq-listfile.h -- private interface for preferred archive name mappings.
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

#ifndef MPQ_LISTFILE_H
#define MPQ_LISTFILE_H

#include "mpq-cli.h"

#include <libmpq/mpq.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct mpq_listfile mpq_listfile_s;

/* Borrow the spelling from the map or selector and copy the exact identity. */
typedef struct mpq_listfile_match
{
    const char *name;
    mpq_file_identity_s identity;
} mpq_listfile_match_s;

/*
 * Open a map and transfer ownership on success (possibly NULL). Release partial state
 * and set result to NULL on failure. Context, archive and ordered paths are borrowed.
 */
bool mpq_listfile__open(
    mpq_listfile_s **result, const mpq_cli_context_s *context, mpq_archive_s *archive,
    uint32_t members, const char *const *paths, size_t count
);

/* Borrow the earliest spelling until map close. Return NULL on a miss or absent map. */
const char *mpq_listfile__preferred(const mpq_listfile_s *mapping, uint32_t index);

/*
 * Borrow the earliest exact spelling until map close and copy its identity.
 * Return false without changing match on a miss or absent map. Recheck before opening.
 */
bool mpq_listfile__preferred_exact(
    const mpq_listfile_s *mapping, uint32_t index, mpq_listfile_match_s *match
);

/* Close the mapping and release every owned spelling. Accept NULL. */
void mpq_listfile__close(mpq_listfile_s *mapping);

#endif
