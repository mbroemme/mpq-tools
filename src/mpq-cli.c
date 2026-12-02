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

#include "mpq-cli.h"
#include "mpq-extract.h"
#include "mpq-help.h"
#include "mpq-info.h"
#include "mpq-list.h"
#include "mpq-version.h"

#include <libmpq/mpq.h>

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <limits.h>
#include <wchar.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

typedef enum mpq_cli_status (*mpq_cli_handler)(
    const char *program, const mpq_cli_request_s *request
);

static const char *const command_names[] = { [MPQ_CLI_INFO] = "info",
                                             [MPQ_CLI_LIST] = "list",
                                             [MPQ_CLI_EXTRACT] = "extract" };

#ifdef _WIN32
typedef wchar_t mpq_cli_char;

#ifdef __MINGW32__

/* Keep wildcard operands literal at MinGW console startup. */
int _dowildcard = 0;
#endif

/* Slots point into the request or its fixed-capacity vectors until dispatch. */
struct mpq_cli_operand
{
    int position;
    size_t offset;
    const char *kind;
    const char **slot;
    char *bytes;
    char *archive_path;
};

/* Escape UTF-16 units for diagnostics only, keeping ordinary ASCII intact. */
static char *
mpq_cli__display(const wchar_t *text)
{
    size_t length = wcslen(text);
    if (length > (SIZE_MAX - 1) / 6) {
        return NULL;
    }
    char *out = malloc(length * 6 + 1);
    if (out == NULL) {
        return NULL;
    }
    bool mixed = false;
    for (size_t i = 0; i < length; ++i) {
        if (text[i] > 127) {
            mixed = true;
            break;
        }
    }
    char *next = out;
    for (; *text; ++text) {
        if (mixed && (*text < 32 || *text > 126 || *text == '\\' || *text == '\'')) {
            snprintf(next, 7, "\\u%04X", (unsigned)*text);
            next += 6;
        } else {
            *next++ = (char)*text;
        }
    }
    *next = '\0';
    return out;
}

/* Require strict conversion in both directions, including the terminating NUL. */
static const char *
mpq_cli__encode(const wchar_t *value, UINT page, char **bytes)
{
    size_t length = wcslen(value);
    if (length >= INT_MAX) {
        return "argument too long";
    }

    /* Legacy pages can silently replace ill-formed UTF-16. */
    for (size_t i = 0; i < length; ++i) {
        if (value[i] >= 0xd800 && value[i] <= 0xdbff) {
            ++i;
            if (value[i] < 0xdc00 || value[i] > 0xdfff) {
                return "invalid Unicode";
            }
        } else if (value[i] >= 0xdc00 && value[i] <= 0xdfff) {
            return "invalid Unicode";
        }
    }

    BOOL used = FALSE;
    BOOL *substitution = page == CP_UTF8 ? NULL : &used;
    DWORD flags = page == CP_UTF8 ? WC_ERR_INVALID_CHARS : WC_NO_BEST_FIT_CHARS;
    int count = WideCharToMultiByte(page, flags, value, -1, NULL, 0, NULL, substitution);
    if (count <= 0) {
        return "unsupported conversion";
    }
    if (used) {
        return "unrepresentable character";
    }
    *bytes = malloc((size_t)count);
    if (*bytes == NULL) {
        return "allocation failure";
    }
    if (WideCharToMultiByte(page, flags, value, -1, *bytes, count, NULL, substitution) != count ||
        (*bytes)[count - 1] != '\0' || strlen(*bytes) != (size_t)count - 1) {
        return "conversion failed";
    }
    if (used) {
        return "unrepresentable character";
    }

    int units = MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, *bytes, -1, NULL, 0);
    if (units <= 0 || (size_t)units > SIZE_MAX / sizeof(wchar_t)) {
        return "decoding unavailable";
    }
    if ((size_t)units != length + 1) {
        return "unrepresentable character";
    }
    size_t size = (size_t)units * sizeof(wchar_t);
    wchar_t *decoded = malloc(size);
    if (decoded == NULL) {
        return "allocation failure";
    }
    const char *error = NULL;
    if (MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, *bytes, -1, decoded, units) != units) {
        error = "decoding failed";
    } else if (memcmp(decoded, value, size) != 0) {
        error = "unrepresentable character";
    }
    free(decoded);
    return error;
}

/* Convert only parser-selected operands, in input order, after syntax validation. */
static enum mpq_cli_status
mpq_cli__convert(const char *program, wchar_t *const argv[], mpq_cli_request_s *request)
{
    UINT page = GetACP();

    /* Archive operands form the final contiguous group in every command. */
    size_t first_archive = request->operand_count - request->archive_count;
    for (size_t i = 0; i < request->operand_count; ++i) {
        struct mpq_cli_operand *operand = &request->operands[i];
        const wchar_t *value = argv[operand->position] + operand->offset;
        UINT encoding = operand->slot == &request->directory ? CP_UTF8 : page;
        const char *error = mpq_cli__encode(value, encoding, &operand->bytes);

        /* libmpq opens UTF-8 paths. Keep the ACP bytes for request labels. */
        if (error == NULL && i >= first_archive && page != CP_UTF8) {
            for (const wchar_t *c = value; *c; ++c) {
                if (*c > 127) {
                    error = mpq_cli__encode(value, CP_UTF8, &operand->archive_path);
                    break;
                }
            }
        }
        if (error != NULL) {
            char *label = mpq_cli__display(value);
            fprintf(stderr, "%s: %s: %s", program, operand->kind, error);
            if (label != NULL) {
                fprintf(stderr, ": '%s'", label);
            }
            fputc('\n', stderr);
            free(label);
            return MPQ_CLI_FAILURE;
        }
        *operand->slot = operand->bytes;
    }
    return MPQ_CLI_SUCCESS;
}
#else
typedef char mpq_cli_char;
#endif

/* Borrow the label until the caller frees storage, which is NULL on Unix. */
static const char *
mpq_cli__label(const mpq_cli_char *text, char **storage)
{
#ifdef _WIN32
    *storage = text ? mpq_cli__display(text) : NULL;
    return *storage;
#else
    *storage = NULL;
    return text;
#endif
}

/* Record one original value per consumed token. Unix already supplies bytes. */
static void
mpq_cli__operand(
    mpq_cli_request_s *request, mpq_cli_char *const argv[], int position, size_t offset,
    const char *kind, const char **slot
)
{
#ifdef _WIN32
    (void)argv;
    request->operands[request->operand_count++] =
        (struct mpq_cli_operand){ position, offset, kind, slot, NULL, NULL };
#else
    (void)request;
    (void)kind;
    *slot = argv[position] + offset;
#endif
}

/* Compare native argument units directly with the ASCII command grammar. */
static bool
mpq_cli__match(const mpq_cli_char *token, const char *syntax, bool attached)
{
    while (*syntax) {
        if (*token++ != *syntax++) {
            return false;
        }
    }
    return !*token || (attached && *token == '=');
}

/* Preserve a display name even when argv[0] is missing or ends at a path separator. */
static const mpq_cli_char *
mpq_cli__program_name(const mpq_cli_char *path)
{
    if (path == NULL) {
        return NULL;
    }

    const mpq_cli_char *name = path;
    for (; *path != '\0'; path++) {
        if (*path == '/'
#ifdef _WIN32
            || *path == '\\'
#endif
        ) {
            name = path + 1;
        }
    }
    return *name != '\0' ? name : NULL;
}

/* Return a borrowed constant spelling or NULL for NO_COMMAND. Valid enum required. */
static const char *
mpq_cli__command_name(enum mpq_cli_command command)
{
    return command_names[command];
}

/* Test whether a token begins an option. A lone hyphen remains an operand. */
static bool
mpq_cli__is_option(const mpq_cli_char *token)
{
    return token[0] == '-' && token[1] != '\0';
}

/* Recognize only the exact short and long help spellings. */
static bool
mpq_cli__is_help(const mpq_cli_char *token)
{
    return mpq_cli__match(token, "-h", false) || mpq_cli__match(token, "--help", false);
}

/* Recognize only the exact short and long version spellings. */
static bool
mpq_cli__is_version(const mpq_cli_char *token)
{
    return mpq_cli__match(token, "-v", false) || mpq_cli__match(token, "--version", false);
}

/* Recognize the extract flag in either scope so misplaced uses can be explained. */
static bool
mpq_cli__is_quiet(const mpq_cli_char *token)
{
    return mpq_cli__match(token, "-q", false) || mpq_cli__match(token, "--quiet", false);
}

/* Recognize only the listfile option and its supported attached-value form. */
static bool
mpq_cli__is_listfile(const mpq_cli_char *token)
{
    return mpq_cli__match(token, "--listfile", true);
}

/* Recognize supported index spellings without consuming their values. */
static bool
mpq_cli__is_index(const mpq_cli_char *token)
{
    return mpq_cli__match(token, "-i", false) || mpq_cli__match(token, "--index", true);
}

/* Recognize the extract-only name selector without interpreting its archive bytes. */
static bool
mpq_cli__is_name(const mpq_cli_char *token)
{
    return mpq_cli__match(token, "-n", false) || mpq_cli__match(token, "--name", true);
}

/* Recognize the path preservation flag without accepting a value. */
static bool
mpq_cli__is_preserve_paths(const mpq_cli_char *token)
{
    return mpq_cli__match(token, "--preserve-paths", false);
}

/* Recognize directory spellings before consuming the destination. */
static bool
mpq_cli__is_directory(const mpq_cli_char *token)
{
    return mpq_cli__match(token, "-C", false) || mpq_cli__match(token, "--directory", true);
}

/* Accept only unsigned decimal syntax and check each digit before accumulation. */
static bool
mpq_cli__parse_index(const mpq_cli_char *token, uint32_t *index)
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
    const char *program, enum mpq_cli_command command, const char *message,
    const mpq_cli_char *token
)
{
    const char *name = mpq_cli__command_name(command);
    const char *separator = name != NULL ? " " : "";
    if (name == NULL) {
        name = "";
    }
    fprintf(stderr, "%s%s%s: %s", program, separator, name, message);
    char *storage;
    const char *label = mpq_cli__label(token, &storage);
    if (label != NULL) {
        fprintf(stderr, " '%s'", label);
    }
    free(storage);
    fprintf(
        stderr,
        "\n"
        "Use '%s%s%s --help' for additional help.\n",
        program, separator, name
    );
    return MPQ_CLI_USAGE;
}

/*
 * Consume the value of an already recognized option. Attached prefixes are
 * ASCII, so their offsets also index the original Windows argument units.
 */
static bool
mpq_cli__value(int argc, mpq_cli_char *const argv[], int *position, size_t *offset)
{
    const mpq_cli_char *token = argv[*position];
    for (size_t i = 0; token[i]; ++i) {
        if (token[i] == '=') {
            *offset = i + 1;
            return true;
        }
    }
    if (*position == argc - 1 || mpq_cli__match(argv[*position + 1], "--", false)) {
        return false;
    }
    ++*position;
    *offset = 0;
    return true;
}

/* The next token is a path value unless it is the end-of-options marker. */
static enum mpq_cli_status
mpq_cli__parse_listfile(
    const char *program, int argc, mpq_cli_char *const argv[], int *position,
    mpq_cli_request_s *parsed
)
{
    const mpq_cli_char *token = argv[*position];
    size_t offset;
    if (!mpq_cli__value(argc, argv, position, &offset)) {
        return mpq_cli__usage_error(program, parsed->command, "option requires a path", token);
    }
    if (!argv[*position][offset]) {
        return mpq_cli__usage_error(program, parsed->command, "empty listfile path", token);
    }

    /* Bound the owned vector by the remaining tokens. */
    if (parsed->listfiles == NULL) {
        int remaining = argc - *position;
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
    mpq_cli__operand(
        parsed, argv, *position, offset, "listfile", &parsed->listfiles[parsed->listfile_count++]
    );
    return MPQ_CLI_SUCCESS;
}

/* Parse a single command scope. The caller owns both vectors, even on failure. */
static enum mpq_cli_status
mpq_cli__parse_command(
    const char *program, int argc, mpq_cli_char *const argv[], int position,
    mpq_cli_request_s *parsed
)
{
    enum mpq_cli_command command = parsed->command;
    if (position == argc - 1 && mpq_cli__is_help(argv[position])) {
        parsed->action = MPQ_CLI_HELP;
        return MPQ_CLI_SUCCESS;
    }

    /* Stop interpreting options at the marker or at the first archive operand. */
    bool literal_operands = false;
    bool directory = false;
    for (; position < argc && mpq_cli__is_option(argv[position]); position++) {
        const mpq_cli_char *token = argv[position];
        if (mpq_cli__match(token, "--", false)) {
            literal_operands = true;
            position++;
            break;
        }
        if (mpq_cli__is_help(token)) {
            return mpq_cli__usage_error(program, command, "help must stand alone", token);
        }
        if (mpq_cli__match(token, "--verbose", false) || mpq_cli__is_version(token)) {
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
        bool preserve = mpq_cli__is_preserve_paths(token);
        if (preserve || mpq_cli__is_directory(token)) {
            if (command != MPQ_CLI_EXTRACT) {
                return mpq_cli__usage_error(
                    program, command, "option applies only to extract", token
                );
            }
            if (preserve) {
                parsed->preserve_paths = true;
                continue;
            }
            if (directory) {
                return mpq_cli__usage_error(
                    program, command, "directory supplied more than once", NULL
                );
            }
            size_t offset;
            if (!mpq_cli__value(argc, argv, &position, &offset)) {
                return mpq_cli__usage_error(program, command, "option requires a directory", token);
            }
            if (!argv[position][offset]) {
                return mpq_cli__usage_error(program, command, "empty directory", NULL);
            }
            directory = true;
            mpq_cli__operand(parsed, argv, position, offset, "destination", &parsed->directory);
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
        size_t offset;
        if (!mpq_cli__value(argc, argv, &position, &offset)) {
            return mpq_cli__usage_error(
                program, command, named ? "option requires a name" : "option requires an index",
                token
            );
        }

        const mpq_cli_char *value = argv[position] + offset;
        mpq_cli_selector_s selector = { .kind = named ? MPQ_CLI_NAME : MPQ_CLI_INDEX };
        if (named) {
            if (*value == '\0') {
                return mpq_cli__usage_error(program, command, "empty member name", token);
            }
        } else if (!mpq_cli__parse_index(value, &selector.value.index)) {
            return mpq_cli__usage_error(program, command, "invalid index", value);
        }

        /* Each remaining token contributes at most one selector, including attached forms. */
        if (parsed->selectors == NULL) {
            int remaining = argc - position;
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
        mpq_cli_selector_s *slot = &parsed->selectors[parsed->selector_count++];
        *slot = selector;
        if (named) {
            mpq_cli__operand(parsed, argv, position, offset, "member", &slot->value.name);
        }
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
    if (directory && !parsed->preserve_paths) {
        return mpq_cli__usage_error(
            program, command, "--directory requires --preserve-paths", NULL
        );
    }
    parsed->archive_count = (size_t)(argc - position);
#ifdef _WIN32
    if (parsed->archive_count > SIZE_MAX / sizeof(*parsed->archives) ||
        (parsed->archives = malloc(parsed->archive_count * sizeof(*parsed->archives))) == NULL) {
        fprintf(stderr, "%s: cannot allocate archive paths\n", program);
        return MPQ_CLI_FAILURE;
    }
    for (size_t i = 0; position < argc; ++position, ++i) {
        mpq_cli__operand(parsed, argv, position, 0, "archive", &parsed->archives[i]);
    }
    return mpq_cli__convert(program, argv, parsed);
#else
    parsed->archives = argv + position;
    return MPQ_CLI_SUCCESS;
#endif
}

/* Only libmpq archive opens use the separate Windows filesystem spelling. */
const char *
mpq_cli__archive_path(const mpq_cli_request_s *request, size_t index)
{
#ifdef _WIN32
    size_t first = request->operand_count - request->archive_count;
    const char *path = request->operands[first + index].archive_path;
    if (path != NULL) {
        return path;
    }
#endif
    return request->archives[index];
}

/* Release all request storage, including partially converted operands. */
static void
mpq_cli__clear(mpq_cli_request_s *request)
{
#ifdef _WIN32
    for (size_t i = 0; i < request->operand_count; ++i) {
        free(request->operands[i].archive_path);
        free(request->operands[i].bytes);
    }
    free(request->operands);
    free(request->archives);
#endif
    free(request->selectors);
    free(request->listfiles);
    *request = (mpq_cli_request_s){ 0 };
}

/*
 * Initialize the caller result before recognizing any control action.
 * The caller clears the request on every exit, including parse failures.
 */
static enum mpq_cli_status
mpq_cli__parse(
    const char *program, int argc, mpq_cli_char *const argv[], mpq_cli_request_s *request
)
{
    *request = (mpq_cli_request_s){ 0 };

    /* Recognize standalone global control actions before scanning ordinary options. */
    if (argc == 2 && (mpq_cli__is_help(argv[1]) || mpq_cli__is_version(argv[1]))) {
        request->action = mpq_cli__is_help(argv[1]) ? MPQ_CLI_HELP : MPQ_CLI_VERSION;
        return MPQ_CLI_SUCCESS;
    }

    int position = 1;
    for (; position < argc && mpq_cli__is_option(argv[position]); position++) {
        const mpq_cli_char *token = argv[position];
        if (mpq_cli__match(token, "--verbose", false)) {
            request->verbose = true;
        } else if (mpq_cli__is_help(token) || mpq_cli__is_version(token)) {
            return mpq_cli__usage_error(
                program, MPQ_CLI_NO_COMMAND, "option must stand alone", token
            );
        } else if (mpq_cli__is_quiet(token)) {
            return mpq_cli__usage_error(
                program, MPQ_CLI_NO_COMMAND, "option applies only to extract", token
            );
        } else if (mpq_cli__is_index(token) || mpq_cli__is_name(token) ||
                   mpq_cli__is_listfile(token) || mpq_cli__is_preserve_paths(token) ||
                   mpq_cli__is_directory(token)) {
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
        if (mpq_cli__match(argv[position], mpq_cli__command_name(command), false)) {
            request->command = command;
            break;
        }
    }
    if (request->command == MPQ_CLI_NO_COMMAND) {
        return mpq_cli__usage_error(program, MPQ_CLI_NO_COMMAND, "unknown command", argv[position]);
    }

    /* Each remaining token contributes at most one operand. */
#ifdef _WIN32
    size_t count = (size_t)(argc - position);
    if (count > SIZE_MAX / sizeof(*request->operands) ||
        (request->operands = malloc(count * sizeof(*request->operands))) == NULL) {
        fprintf(stderr, "%s: cannot allocate arguments\n", program);
        return MPQ_CLI_FAILURE;
    }
#endif
    return mpq_cli__parse_command(program, argc, argv, position + 1, request);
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
#ifdef _WIN32
int
wmain(int argc, wchar_t **argv)
#else
int
main(int argc, char **argv)
#endif
{
    const mpq_cli_char *name = mpq_cli__program_name(argc > 0 ? argv[0] : NULL);
    char *storage;
    const char *program = mpq_cli__label(name, &storage);
    if (program == NULL) {
        program = "mpq";
    }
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
    free(storage);
    return result;
}
