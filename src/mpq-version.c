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

#include "config.h"

#include "mpq-version.h"

#include <libmpq/mpq.h>

#include <stdio.h>

/*
 * Write configured app version, linked libmpq version and existing notice to stdout. CLI
 * checks the final write status.
 */
void
mpq_version__show(const char *program)
{
    printf(
        "%s %s (libmpq %s)\n"
        "Written by Maik Broemme <mbroemme@libmpq.org>\n"
        "\n"
        "This is free software; see the source for copying conditions.  There is NO\n"
        "warranty; not even for MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.\n",
        program, VERSION, libmpq__version()
    );
}
