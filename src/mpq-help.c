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

#include "mpq-help.h"

#include <stdio.h>

/* Write global help using the invocation basename. The CLI checks stdout. */
void
mpq_help__global(const char *program)
{
    printf(
        "Usage: %s [OPTIONS] COMMAND\n"
        "\n"
        "Inspect MPQ archives and extract their members.\n"
        "\n"
        "Commands:\n"
        "  info       Show archive information\n"
        "  list       List archive members\n"
        "  extract    Extract archive members\n"
        "\n"
        "Options:\n"
        "  -h, --help       Show help\n"
        "  -v, --version    Show version information\n"
        "      --verbose    Show detailed diagnostics\n"
        "\n"
        "Use '%s COMMAND --help' for additional help.\n",
        program, program
    );
}

/* Show the information command's archive operands and help option. */
static void
mpq_help__info(const char *program)
{
    printf(
        "Usage: %s info [OPTIONS] ARCHIVE...\n"
        "\n"
        "Show information about one or more MPQ archives.\n"
        "\n"
        "Options:\n"
        "  -h, --help    Show help\n",
        program
    );
}

/* Show the listing options and the default selection and name resolution behavior. */
static void
mpq_help__list(const char *program)
{
    printf(
        "Usage: %s list [OPTIONS] ARCHIVE\n"
        "\n"
        "List archive members and resolve available names.\n"
        "Internal listfiles are processed automatically.\n"
        "\n"
        "Options:\n"
        "  -h, --help           Show help\n"
        "  -i, --index INDEX    Select a member by zero-based index.\n"
        "                       Repeat to select multiple members.\n"
        "                       Default: all members.\n"
        "      --listfile PATH  Resolve names using an external listfile.\n"
        "                       Repeat to supply multiple listfiles.\n"
        "                       Explicit listfiles take precedence.\n",
        program
    );
}

/* Show the extraction options, including the scope and effect of quiet. */
static void
mpq_help__extract(const char *program)
{
    printf(
        "Usage: %s extract [OPTIONS] ARCHIVE\n"
        "\n"
        "Extract all members unless a selection is specified.\n"
        "By default, use generated filenames in the current directory.\n"
        "\n"
        "Options:\n"
        "  -h, --help           Show help\n"
        "  -i, --index INDEX    Select a member by zero-based index.\n"
        "                       Repeat to select multiple members.\n"
        "  -n, --name NAME      Select a member by archive name.\n"
        "                       Repeat to select multiple members.\n"
        "      --listfile PATH  Supply names for decryption and path resolution.\n"
        "                       Repeat to supply multiple listfiles.\n"
        "      --preserve-paths Use resolved member paths without replacing\n"
        "                       existing entries. Not available in every build.\n"
        "  -C, --directory DIR  Extract into an existing directory.\n"
        "                       Requires --preserve-paths.\n"
        "  -q, --quiet          Suppress successful extraction notices\n",
        program
    );
}

/* Route help for a recognized command to its stdout writer. The CLI checks stdout. */
void
mpq_help__command(const char *program, enum mpq_cli_command command)
{
    switch (command) {
    case MPQ_CLI_INFO:
        mpq_help__info(program);
        break;
    case MPQ_CLI_LIST:
        mpq_help__list(program);
        break;
    case MPQ_CLI_EXTRACT:
        mpq_help__extract(program);
        break;
    case MPQ_CLI_NO_COMMAND:
        break;
    }
}
