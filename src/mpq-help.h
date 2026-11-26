/*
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

#ifndef MPQ_HELP_H
#define MPQ_HELP_H

#include "mpq-cli.h"

/* Write global help using the borrowed program name. The caller checks stdout. */
void mpq_help__global(const char *program);

/* Write help for a recognized command. The caller checks stdout. */
void mpq_help__command(const char *program, enum mpq_cli_command command);

#endif
