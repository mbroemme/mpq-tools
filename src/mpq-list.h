/*
 *  mpq-list.c -- member listing and listfile resolution.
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

#ifndef MPQ_LIST_H
#define MPQ_LIST_H

#include "mpq-cli.h"

/* Both resource readers use bounded chunks with independently growing candidates. */
#define MPQ_LIST_LISTFILE_CHUNK_SIZE 4096

/* Borrow a validated single-archive request through listing and resource cleanup. */
enum mpq_cli_status mpq_list__run(const char *program, const mpq_cli_request_s *request);

#endif
