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

#include "config.h"

#include "mpq-cli.h"

#include <stdio.h>

#include <libmpq/mpq.h>

/* Preserve a display name even when argv[0] is missing or ends at a path separator. */
static const char *
mpq_main__program_name(const char *path)
{
    if (path == NULL) {
        return "mpq";
    }

    const char *name = path;
    for (; *path != '\0'; path++) {
        if (*path == '/'
#ifdef _WIN32
            || *path == '\\'
#endif
        ) {
            name = path + 1;
        }
    }
    return *name != '\0' ? name : "mpq";
}

static void
mpq_main__help(const char *program)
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

static void
mpq_main__command_help(const char *program, enum mpq_cli_command command)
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

static void
mpq_main__version(const char *program)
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

static enum mpq_cli_status
mpq_main__dispatch(const char *program, const mpq_cli_request_s *request)
{
    static const mpq_cli_handler handlers[] = { [MPQ_CLI_INFO] = mpq_info__run,
                                                [MPQ_CLI_LIST] = mpq_list__run,
                                                [MPQ_CLI_EXTRACT] = mpq_extract__run };
    return handlers[request->command](program, request);
}

int
main(int argc, char **argv)
{
    const char *program = mpq_main__program_name(argc > 0 ? argv[0] : NULL);
    mpq_cli_request_s request;
    enum mpq_cli_status result = mpq_cli__parse(program, argc, argv, &request);

    /* Dispatch only after the entire invocation has passed syntax validation. */
    if (result == MPQ_CLI_SUCCESS) {
        if (request.action == MPQ_CLI_HELP) {
            if (request.command == MPQ_CLI_NO_COMMAND) {
                mpq_main__help(program);
            } else {
                mpq_main__command_help(program, request.command);
            }
        } else if (request.action == MPQ_CLI_VERSION) {
            mpq_main__version(program);
        } else {
            result = mpq_main__dispatch(program, &request);
        }

        /* Report buffered output failures without masking an earlier command failure. */
        if (fflush(stdout) == EOF || ferror(stdout)) {
            if (result == MPQ_CLI_SUCCESS) {
                fprintf(stderr, "%s: cannot write standard output\n", program);
                result = MPQ_CLI_FAILURE;
            }
        }
    }
    mpq_cli__clear(&request);
    return result;
}
