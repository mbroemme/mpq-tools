/*
 *  mpq-info.h -- private interface for archive information.
 *
 *  Copyright (c) 2003-2007 Maik Broemme <mbroemme@libmpq.org>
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

#ifndef MPQ_INFO_H
#define MPQ_INFO_H

#include <libmpq/mpq.h>

#include "mpq-cli.h"

/* Sign, up to 21 digits for a percentage, decimal places, percent and NUL. */
#define MPQ_INFO_SAVINGS_SIZE 32u

typedef struct mpq_info_sizes
{
    libmpq__off_t packed;
    libmpq__off_t unpacked;
} mpq_info_sizes_s;

/* Accept nonnegative totals and a writable result buffer of the named size. */
void mpq_info__savings(const mpq_info_sizes_s *sizes, char result[MPQ_INFO_SAVINGS_SIZE]);

/* Borrow a validated info request with one or more archive operands. */
enum mpq_cli_status mpq_info__run(const char *program, const mpq_cli_request_s *request);

#endif
