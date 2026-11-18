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

#include "mpq-cli.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libmpq/mpq.h>

#include "mpq-extract.h"
#include "mpq-help.h"
#include "mpq-info.h"
#include "mpq-list.h"
#include "mpq-version.h"

typedef enum mpq_cli_status (*mpq_cli_handler)(
    const char *program, const mpq_cli_request_s *request
);

static const char *const command_names[] = { [MPQ_CLI_INFO] = "info",
                                             [MPQ_CLI_LIST] = "list",
                                             [MPQ_CLI_EXTRACT] = "extract" };

/* Preserve a display name even when argv[0] is missing or ends at a path separator. */
static const char *
mpq_cli__program_name(const char *path)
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

/* Return a borrowed constant spelling or NULL for NO_COMMAND. Valid enum required. */
static const char *
mpq_cli__command_name(enum mpq_cli_command command)
{
    return command_names[command];
}

/* Test whether a token begins an option. A lone hyphen remains an operand. */
static bool
mpq_cli__is_option(const char *token)
{
    return token[0] == '-' && token[1] != '\0';
}

/* Recognize only the exact short and long help spellings. */
static bool
mpq_cli__is_help(const char *token)
{
    return strcmp(token, "-h") == 0 || strcmp(token, "--help") == 0;
}

/* Recognize only the exact short and long version spellings. */
static bool
mpq_cli__is_version(const char *token)
{
    return strcmp(token, "-v") == 0 || strcmp(token, "--version") == 0;
}

/* Recognize the extract flag in either scope so misplaced uses can be explained. */
static bool
mpq_cli__is_quiet(const char *token)
{
    return strcmp(token, "-q") == 0 || strcmp(token, "--quiet") == 0;
}

/* Recognize only the listfile option and its supported attached-value form. */
static bool
mpq_cli__is_listfile(const char *token)
{
    return strcmp(token, "--listfile") == 0 ||
           strncmp(token, "--listfile=", sizeof("--listfile=") - 1) == 0;
}

/* Recognize supported index spellings without consuming their values. */
static bool
mpq_cli__is_index(const char *token)
{
    return strcmp(token, "-i") == 0 || strcmp(token, "--index") == 0 ||
           strncmp(token, "--index=", sizeof("--index=") - 1) == 0;
}

/* Recognize the extract-only name selector without interpreting its archive bytes. */
static bool
mpq_cli__is_name(const char *token)
{
    return strcmp(token, "-n") == 0 || strcmp(token, "--name") == 0 ||
           strncmp(token, "--name=", sizeof("--name=") - 1) == 0;
}

/* Accept only unsigned decimal syntax and check each digit before accumulation. */
static bool
mpq_cli__parse_index(const char *token, uint32_t *index)
{
    if (*token == '\0') {
        return false;
    }

    uint32_t value = 0;
    for (; *token != '\0'; token++) {
        if (*token < '0' || *token > '9') {
            return false;
        }
        uint32_t digit = (uint32_t)(*token - '0');
        if (value > (UINT32_MAX - digit) / 10u) {
            return false;
        }
        value = value * 10u + digit;
    }
    *index = value;
    return true;
}

/*
 * Report invalid syntax in the known command scope, or globally before selection.
 * The diagnostic and help hint use stderr and return the usage status.
 */
static enum mpq_cli_status
mpq_cli__usage_error(
    const char *program, enum mpq_cli_command command, const char *message, const char *token
)
{
    const char *name = mpq_cli__command_name(command);
    const char *separator = name != NULL ? " " : "";
    if (name == NULL) {
        name = "";
    }
    fprintf(stderr, "%s%s%s: %s", program, separator, name, message);
    if (token != NULL) {
        fprintf(stderr, " '%s'", token);
    }
    fprintf(
        stderr,
        "\n"
        "Use '%s%s%s --help' for additional help.\n",
        program, separator, name
    );
    return MPQ_CLI_USAGE;
}

/* The next token is a path value unless it is the end-of-options marker. */
static enum mpq_cli_status
mpq_cli__parse_listfile(
    const char *program, int argc, char *const argv[], int *position, mpq_cli_request_s *parsed
)
{
    const char *token = argv[*position];
    int remaining = argc - *position;
    const char *path = token + sizeof("--listfile") - 1;
    if (*path == '\0') {
        if (remaining == 1 || strcmp(argv[*position + 1], "--") == 0) {
            return mpq_cli__usage_error(program, parsed->command, "option requires a path", token);
        }
        ++*position;
        path = argv[*position];
    } else {
        path++;
    }
    if (*path == '\0') {
        return mpq_cli__usage_error(program, parsed->command, "empty listfile path", token);
    }

    /* Bound the owned vector by the remaining tokens. Path strings stay borrowed from argv. */
    if (parsed->listfiles == NULL) {
        if ((uintmax_t)remaining <= SIZE_MAX / sizeof(*parsed->listfiles)) {
            parsed->listfiles = malloc((size_t)remaining * sizeof(*parsed->listfiles));
        }
        if (parsed->listfiles == NULL) {
            fprintf(
                stderr, "%s %s: cannot allocate listfile paths\n", program,
                mpq_cli__command_name(parsed->command)
            );
            return MPQ_CLI_FAILURE;
        }
    }
    parsed->listfiles[parsed->listfile_count++] = path;
    return MPQ_CLI_SUCCESS;
}

/* Parse a single command scope. The caller owns both vectors, even on failure. */
static enum mpq_cli_status
mpq_cli__parse_command(
    const char *program, int argc, char *const argv[], int position, mpq_cli_request_s *parsed
)
{
    enum mpq_cli_command command = parsed->command;
    if (position == argc - 1 && mpq_cli__is_help(argv[position])) {
        parsed->action = MPQ_CLI_HELP;
        return MPQ_CLI_SUCCESS;
    }

    /* Stop interpreting options at the marker or at the first archive operand. */
    bool literal_operands = false;
    for (; position < argc && mpq_cli__is_option(argv[position]); position++) {
        const char *token = argv[position];
        if (strcmp(token, "--") == 0) {
            literal_operands = true;
            position++;
            break;
        }
        if (mpq_cli__is_help(token)) {
            return mpq_cli__usage_error(program, command, "help must stand alone", token);
        }
        if (strcmp(token, "--verbose") == 0 || mpq_cli__is_version(token)) {
            return mpq_cli__usage_error(
                program, command, "global option must precede the command", token
            );
        }
        if (mpq_cli__is_quiet(token)) {
            if (command != MPQ_CLI_EXTRACT) {
                return mpq_cli__usage_error(
                    program, command, "option applies only to extract", token
                );
            }

            /* Verbose was set in global scope. Reject a conflict before dispatch. */
            if (parsed->verbose) {
                return mpq_cli__usage_error(
                    program, command, "--quiet and --verbose cannot be combined", NULL
                );
            }
            parsed->quiet = true;
            continue;
        }
        bool preserve = strcmp(token, "--preserve-paths") == 0;
        if (preserve || strcmp(token, "-C") == 0 || strcmp(token, "--directory") == 0 ||
            strncmp(token, "--directory=", sizeof("--directory=") - 1) == 0) {
            if (command != MPQ_CLI_EXTRACT) {
                return mpq_cli__usage_error(
                    program, command, "option applies only to extract", token
                );
            }
            if (preserve) {
                parsed->preserve_paths = true;
                continue;
            }
            if (parsed->directory != NULL) {
                return mpq_cli__usage_error(
                    program, command, "directory supplied more than once", NULL
                );
            }
            const char *value = strchr(token, '=');
            if (value != NULL) {
                ++value;
            } else {
                if (position == argc - 1 || strcmp(argv[position + 1], "--") == 0) {
                    return mpq_cli__usage_error(
                        program, command, "option requires a directory", token
                    );
                }
                value = argv[++position];
            }
            if (!*value) {
                return mpq_cli__usage_error(program, command, "empty directory", NULL);
            }
            parsed->directory = value;
            continue;
        }
        if (mpq_cli__is_listfile(token)) {
            if (command == MPQ_CLI_INFO) {
                return mpq_cli__usage_error(
                    program, command, "option applies only to list and extract", token
                );
            }
            enum mpq_cli_status status =
                mpq_cli__parse_listfile(program, argc, argv, &position, parsed);
            if (status != MPQ_CLI_SUCCESS) {
                return status;
            }
            continue;
        }

        bool named = mpq_cli__is_name(token);
        if (!named && !mpq_cli__is_index(token)) {
            return mpq_cli__usage_error(program, command, "unknown command option", token);
        }
        if (named && command != MPQ_CLI_EXTRACT) {
            return mpq_cli__usage_error(program, command, "option applies only to extract", token);
        }
        if (command == MPQ_CLI_INFO) {
            return mpq_cli__usage_error(
                program, command, "option applies only to list and extract", token
            );
        }

        /* Consume literal option-looking values, reserving a separate -- as the marker. */
        int remaining = argc - position;
        const char *value = strchr(token, '=');
        if (value != NULL) {
            value++;
        } else {
            if (remaining == 1 || strcmp(argv[position + 1], "--") == 0) {
                return mpq_cli__usage_error(
                    program, command, named ? "option requires a name" : "option requires an index",
                    token
                );
            }
            value = argv[++position];
        }

        mpq_cli_selector_s selector = { .kind = named ? MPQ_CLI_NAME : MPQ_CLI_INDEX };
        if (named) {
            if (*value == '\0') {
                return mpq_cli__usage_error(program, command, "empty member name", token);
            }
            selector.value.name = value;
        } else if (!mpq_cli__parse_index(value, &selector.value.index)) {
            return mpq_cli__usage_error(program, command, "invalid index", value);
        }

        /* Each remaining token contributes at most one selector, including attached forms. */
        if (parsed->selectors == NULL) {
            if ((uintmax_t)remaining <= SIZE_MAX / sizeof(*parsed->selectors)) {
                parsed->selectors = malloc((size_t)remaining * sizeof(*parsed->selectors));
            }
            if (parsed->selectors == NULL) {
                fprintf(
                    stderr, "%s %s: cannot allocate %s selection\n", program,
                    mpq_cli__command_name(command), named ? "name" : "index"
                );
                return MPQ_CLI_FAILURE;
            }
        }
        parsed->selectors[parsed->selector_count++] = selector;
    }

    /* Options never resume after the first operand. The marker makes every operand literal. */
    if (!literal_operands) {
        for (int i = position; i < argc; i++) {
            if (mpq_cli__is_option(argv[i])) {
                return mpq_cli__usage_error(
                    program, command, "option after archive operand", argv[i]
                );
            }
        }
    }
    if (position == argc) {
        return mpq_cli__usage_error(program, command, "missing archive argument", NULL);
    }
    if (command != MPQ_CLI_INFO && position != argc - 1) {
        return mpq_cli__usage_error(
            program, command, "unexpected archive operand", argv[position + 1]
        );
    }
    if (parsed->directory && !parsed->preserve_paths) {
        return mpq_cli__usage_error(
            program, command, "--directory requires --preserve-paths", NULL
        );
    }
    parsed->archives = argv + position;
    parsed->archive_count = (size_t)(argc - position);
    return MPQ_CLI_SUCCESS;
}

/*
 * Free only the owned vectors and reset request state. Borrowed argv strings remain
 * untouched.
 */
static void
mpq_cli__clear(mpq_cli_request_s *request)
{
    free(request->selectors);
    free(request->listfiles);
    *request = (mpq_cli_request_s){ 0 };
}

/*
 * Initialize the caller result before recognizing any control action.
 * Keep parsing state private until command options and operands are valid.
 * Transfer both owned vectors on success and clean them up on failure.
 */
static enum mpq_cli_status
mpq_cli__parse(const char *program, int argc, char *const argv[], mpq_cli_request_s *request)
{
    *request = (mpq_cli_request_s){ 0 };

    /* Recognize standalone global control actions before scanning ordinary options. */
    if (argc == 2 && (mpq_cli__is_help(argv[1]) || mpq_cli__is_version(argv[1]))) {
        request->action = mpq_cli__is_help(argv[1]) ? MPQ_CLI_HELP : MPQ_CLI_VERSION;
        return MPQ_CLI_SUCCESS;
    }

    mpq_cli_request_s parsed = { 0 };
    int position = 1;
    for (; position < argc && mpq_cli__is_option(argv[position]); position++) {
        const char *token = argv[position];
        if (strcmp(token, "--verbose") == 0) {
            parsed.verbose = true;
        } else if (mpq_cli__is_help(token) || mpq_cli__is_version(token)) {
            return mpq_cli__usage_error(
                program, MPQ_CLI_NO_COMMAND, "option must stand alone", token
            );
        } else if (mpq_cli__is_quiet(token)) {
            return mpq_cli__usage_error(
                program, MPQ_CLI_NO_COMMAND, "option applies only to extract", token
            );
        } else if (mpq_cli__is_index(token) || mpq_cli__is_name(token) ||
                   mpq_cli__is_listfile(token)) {
            return mpq_cli__usage_error(
                program, MPQ_CLI_NO_COMMAND, "command option must follow its command", token
            );
        } else {
            return mpq_cli__usage_error(
                program, MPQ_CLI_NO_COMMAND, "unknown global option", token
            );
        }
    }

    if (position >= argc) {
        return mpq_cli__usage_error(program, MPQ_CLI_NO_COMMAND, "missing command", NULL);
    }

    /* Resolve the command before interpreting any command-local options. */
    for (enum mpq_cli_command command = MPQ_CLI_INFO; command <= MPQ_CLI_EXTRACT; command++) {
        if (strcmp(argv[position], mpq_cli__command_name(command)) == 0) {
            parsed.command = command;
            break;
        }
    }
    if (parsed.command == MPQ_CLI_NO_COMMAND) {
        return mpq_cli__usage_error(program, MPQ_CLI_NO_COMMAND, "unknown command", argv[position]);
    }

    /* Publish the parsed request only when command options and operands have been validated. */
    enum mpq_cli_status result = mpq_cli__parse_command(program, argc, argv, position + 1, &parsed);
    if (result == MPQ_CLI_SUCCESS) {
        *request = parsed;
    } else {
        mpq_cli__clear(&parsed);
    }
    return result;
}

/*
 * Write the shared process, command, archive and optional member prefix to stderr. Context
 * fields are borrowed during the call.
 */
void
mpq_cli__error_prefix(const mpq_cli_context_s *context)
{
    fprintf(stderr, "%s %s: '", context->program, mpq_cli__command_name(context->command));
    if (context->escape_paths) {
        mpq_cli__write_escaped(stderr, context->archive);
    } else {
        fputs(context->archive, stderr);
    }
    fputs("': ", stderr);
    if (context->index != NULL) {
        fprintf(stderr, "member %" PRIu32 ": ", *context->index);
    }
}

/*
 * Write a complete contextual diagnostic line to stderr using the borrowed context and
 * message.
 */
void
mpq_cli__error(const mpq_cli_context_s *context, const char *message)
{
    mpq_cli__error_prefix(context);
    fprintf(stderr, "%s\n", message);
}

/*
 * Return true for status zero. Otherwise report translated library status and return false
 * without taking ownership.
 */
bool
mpq_cli__library_ok(const mpq_cli_context_s *context, const char *operation, int32_t status)
{
    if (status == 0) {
        return true;
    }
    const char *message = libmpq__strerror(status);
    mpq_cli__error_prefix(context);
    fprintf(
        stderr, "cannot %s: %s (%" PRId32 ")\n", operation,
        message != NULL ? message : "unknown libmpq error", status
    );
    return false;
}

/*
 * Escape filename and archive label bytes without changing the operand or stored name.
 * Use uppercase byte escapes outside printable ASCII and for a lone hyphen.
 * Send the same byte representation to either the listing or diagnostic stream.
 */
void
mpq_cli__write_escaped(FILE *output, const char *label)
{
    if (label[0] == '-' && label[1] == '\0') {
        fprintf(output, "\\x%02X", (unsigned int)'-');
        return;
    }

    for (const unsigned char *byte = (const unsigned char *)label; *byte != 0; ++byte) {
        if (*byte == '\\') {
            fputs("\\\\", output);
        } else if (*byte < 0x20 || *byte > 0x7e) {
            fprintf(output, "\\x%02X", (unsigned int)*byte);
        } else {
            fputc(*byte, output);
        }
    }
}

/* Write one label on stdout, leaving its suffix and final flush to the caller. */
void
mpq_cli__print_escaped(const char *label)
{
    mpq_cli__write_escaped(stdout, label);
}

/* Keep candidate bytes out of the diagnostic syntax and leave room for the reason. */
void
mpq_cli__name_error_prefix(const mpq_cli_context_s *context, const char *name)
{
    mpq_cli__error_prefix(context);
    fputs("name '", stderr);
    mpq_cli__write_escaped(stderr, name);
    fputs("': ", stderr);
}

/*
 * Invoke the handler for a recognized command after the whole request has passed syntax
 * validation.
 */
static enum mpq_cli_status
mpq_cli__dispatch(const char *program, const mpq_cli_request_s *request)
{
    static const mpq_cli_handler handlers[] = { [MPQ_CLI_INFO] = mpq_info__run,
                                                [MPQ_CLI_LIST] = mpq_list__run,
                                                [MPQ_CLI_EXTRACT] = mpq_extract__run };
    return handlers[request->command](program, request);
}

/*
 * Run the CLI from the program entry point, owning the request through dispatch and cleanup.
 * Flush command or control output without masking an earlier failure.
 */
int
main(int argc, char **argv)
{
    const char *program = mpq_cli__program_name(argc > 0 ? argv[0] : NULL);
    mpq_cli_request_s request;

    /* Build the request before any archive or listfile can be opened. */
    enum mpq_cli_status result = mpq_cli__parse(program, argc, argv, &request);

    /* Dispatch only after the entire invocation has passed syntax validation. */
    if (result == MPQ_CLI_SUCCESS) {
        if (request.action == MPQ_CLI_HELP) {
            if (request.command == MPQ_CLI_NO_COMMAND) {
                mpq_help__global(program);
            } else {
                mpq_help__command(program, request.command);
            }
        } else if (request.action == MPQ_CLI_VERSION) {
            mpq_version__show(program);
        } else {
            result = mpq_cli__dispatch(program, &request);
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
