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

#ifndef MPQ_CLI_H
#define MPQ_CLI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

enum mpq_cli_command
{
    MPQ_CLI_NO_COMMAND,
    MPQ_CLI_INFO,
    MPQ_CLI_LIST,
    MPQ_CLI_EXTRACT
};

enum mpq_cli_action
{
    MPQ_CLI_RUN,
    MPQ_CLI_HELP,
    MPQ_CLI_VERSION
};

enum mpq_cli_status
{
    MPQ_CLI_SUCCESS = 0,
    MPQ_CLI_FAILURE = 1,
    MPQ_CLI_USAGE = 2
};

enum mpq_cli_selector_kind
{
    MPQ_CLI_INDEX,
    MPQ_CLI_NAME
};

/* A name borrows the original operand bytes or their lossless Windows encoding. */
typedef struct mpq_cli_selector
{
    enum mpq_cli_selector_kind kind;
    union
    {
        uint32_t index;
        const char *name;
    } value;
} mpq_cli_selector_s;

/*
 * The request owns both ordered vectors. Strings borrow argv on Unix.
 * On Windows the request also owns the encoded operands and archive vector.
 */
typedef struct mpq_cli_request
{
    enum mpq_cli_command command;
    enum mpq_cli_action action;
    bool quiet;
    bool preserve_paths;
    const char *directory; /* UTF-8 on Windows, original bytes elsewhere. */
    bool verbose;
#ifdef _WIN32
    struct mpq_cli_operand *operands;
    size_t operand_count;
    const char **archives;
#else
    char *const *archives;
#endif
    size_t archive_count;
    mpq_cli_selector_s *selectors;
    size_t selector_count;
    const char **listfiles;
    size_t listfile_count;
} mpq_cli_request_s;

/* Borrowed diagnostic context. A null index identifies an archive-level operation. */
typedef struct mpq_cli_context
{
    const char *program;
    enum mpq_cli_command command;
    const char *archive;
    const uint32_t *index;
    bool escape_paths;
} mpq_cli_context_s;

/* Borrow the libmpq pathname for a valid archive index until request cleanup. */
const char *mpq_cli__archive_path(const mpq_cli_request_s *request, size_t index);

/* Start a diagnostic line for the borrowed archive and optional member context. */
void mpq_cli__error_prefix(const mpq_cli_context_s *context);

/* Start a contextual diagnostic about an untrusted archive name, escaped on stderr. */
void mpq_cli__name_error_prefix(const mpq_cli_context_s *context, const char *name);

/* Write a complete diagnostic line to stderr. */
void mpq_cli__error(const mpq_cli_context_s *context, const char *message);

/* Report a failed libmpq call on stderr and return false. Zero status returns true. */
bool mpq_cli__library_ok(const mpq_cli_context_s *context, const char *operation, int32_t status);

/* Escape one borrowed path for presentation on the chosen stream. */
void mpq_cli__write_escaped(FILE *output, const char *label);

/* Write one borrowed display label to stdout without a trailing newline. */
void mpq_cli__print_escaped(const char *label);

#endif
