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

/*
 * Write global usage to stdout using the caller's display name. CLI checks the final write
 * status.
 */
void
mpq_help__global(const char *program)
{
    printf(
        "Usage: %s [OPTIONS] COMMAND\n"
        "\n"
        "Commands:\n"
        "  info             Display archive information\n"
        "  list             List archive members\n"
        "  extract          Extract archive members\n"
        "\n"
        "Options:\n"
        "  -h, --help       Display this help\n"
        "  -v, --version    Display version information\n"
        "  -q, --quiet      Suppress successful extraction notices\n"
        "      --verbose    Display additional diagnostic information\n"
        "\n"
        "Run '%s COMMAND --help' for command-specific help.\n",
        program, program
    );
}

/*
 * Write help for a recognized command to stdout using its canonical name. CLI checks the
 * final write status.
 */
void
mpq_help__command(const char *program, enum mpq_cli_command command)
{
    const char *name = mpq_cli__command_name(command);
    if (command == MPQ_CLI_INFO) {
        printf(
            "Usage: %s [OPTIONS] info [--] ARCHIVE [ARCHIVE...]\n"
            "\n"
            "Display information about one or more MPQ archives in operand order.\n"
            "\n"
            "Options:\n"
            "  -h, --help       Display this help\n",
            program
        );
    } else {
        printf(
            "Usage: %s [OPTIONS] %s [-i INDEX]...%s [--] ARCHIVE\n"
            "\n"
            "%s all members or selected members of an MPQ archive.\n"
            "\n"
            "Options:\n"
            "  -h, --help          Display this help\n"
            "  -i, --index INDEX   Select a zero-based member index (repeatable)\n",
            program, name, command == MPQ_CLI_LIST ? " [--listfile PATH]..." : "",
            command == MPQ_CLI_LIST ? "List" : "Extract"
        );
        if (command == MPQ_CLI_LIST) {
            puts(
                "      --listfile PATH  Resolve name candidates from an external list (repeatable)"
            );
        }
    }

    printf(
        "\n"
        "Place global options before the command and command options before operands.\n"
        "Use -h or --help alone after the command.\n"
        "Use -- after the command and before operands to end option parsing.\n"
    );
    if (command == MPQ_CLI_LIST) {
        puts("Use --listfile=PATH as an alternative to --listfile PATH.");
    }
    if (command != MPQ_CLI_INFO) {
        printf(
            "Use --index INDEX or --index=INDEX as alternatives to -i INDEX.\n"
            "Indexes are processed in request order. Omit indexes to use all members.\n"
            "\n"
            "Examples:\n"
            "  %s %s archive.mpq\n"
            "  %s %s -i 0 -i 7 archive.mpq\n",
            program, name, program, name
        );
    } else {
        printf(
            "\n"
            "Examples:\n"
            "  %s info archive.mpq\n"
            "  %s info base.mpq expansion.mpq\n",
            program, program
        );
    }
}
