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

#ifndef MPQ_EXTRACT_H
#define MPQ_EXTRACT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mpq-cli.h"

/* A generated member name holds ten decimal digits plus its affixes and NUL. */
#define MPQ_GENERATED_FILENAME_SIZE sizeof("file4294967295.xxx")
#define MPQ_EXTRACT_BUFFER_SIZE (64u * 1024u)

#ifdef _WIN32
#define MPQ_EXTRACT_TEMP_FILENAME_TEMPLATE ".mpq-extract-00000000000000000000000000000000"
#else
#define MPQ_EXTRACT_TEMP_FILENAME_TEMPLATE ".mpq-extract-XXXXXX"
#endif

/* Borrow a validated single-archive request through publication and cleanup. */
enum mpq_cli_status mpq_extract__run(const char *program, const mpq_cli_request_s *request);

/* Write to caller storage and return false if formatting fails or truncates. */
bool mpq_extract__file_name(uint32_t file_number, char *filename, size_t filename_size);

#endif
