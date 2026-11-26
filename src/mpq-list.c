/*
 *  mpq-list.c -- archive member listing.
 *
 *  Listfile parsing copyright (c) 2026 Maik Broemme <mbroemme@libmpq.org>
 *  Member listing copyright (c) 2003-2008 Maik Broemme <mbroemme@libmpq.org>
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

#include "config.h"

#include "mpq-cli.h"
#include "mpq-extract.h"
#include "mpq-info.h"
#include "mpq-list.h"
#include "mpq-listfile.h"

#include <libmpq/mpq.h>

#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>

/* One row of validated public metadata, collected without reading its payload. */
typedef struct mpq_list_member
{
    mpq_info_sizes_s sizes;
    libmpq__off_t offset;
    uint32_t flags;
} mpq_list_member_s;

/* Summary counts describe displayed rows, including repeated selections. */
typedef struct mpq_list_totals
{
    mpq_info_sizes_s sizes;
    size_t listed;
    size_t resolved;
} mpq_list_totals_s;

/* Define the eight displayed flag positions. Unlisted bits are ignored. */
static const struct
{
    uint32_t mask;
    char letter;
} member_flags[] = {
    { LIBMPQ_FILE_FLAG_COMPRESS, 'C' },      { LIBMPQ_FILE_FLAG_IMPLODE, 'I' },
    { LIBMPQ_FILE_FLAG_ENCRYPTED, 'E' },     { LIBMPQ_FILE_FLAG_KEY, 'K' },
    { LIBMPQ_FILE_FLAG_SINGLE, 'S' },        { LIBMPQ_FILE_FLAG_PATCH_FILE, 'P' },
    { LIBMPQ_FILE_FLAG_DELETE_MARKER, 'D' }, { LIBMPQ_FILE_FLAG_SECTOR_CRC, 'R' },
};

/*
 * Fill each displayed position with its letter or a hyphen for an unset bit.
 * The caller provides one byte per position plus the terminating NUL.
 */
static void
mpq_list__format_flags(uint32_t flags, char *letters)
{
    for (size_t i = 0; i < sizeof(member_flags) / sizeof(*member_flags); i++) {
        letters[i] = (flags & member_flags[i].mask) ? member_flags[i].letter : '-';
    }
    letters[sizeof(member_flags) / sizeof(*member_flags)] = '\0';
}

/* Read one member's metadata and validate both aggregate additions before printing. */
static bool
mpq_list__read_member(
    const mpq_cli_context_s *context, mpq_archive_s *archive, const mpq_info_sizes_s *totals,
    mpq_list_member_s *member
)
{
    uint32_t index = *context->index;
    if (!mpq_cli__library_ok(
            context, "obtain member packed size",
            libmpq__file_size_packed(archive, index, &member->sizes.packed)
        ) ||
        !mpq_cli__library_ok(
            context, "obtain member unpacked size",
            libmpq__file_size_unpacked(archive, index, &member->sizes.unpacked)
        ) ||
        !mpq_cli__library_ok(
            context, "obtain member offset", libmpq__file_offset(archive, index, &member->offset)
        ) ||
        !mpq_cli__library_ok(
            context, "obtain member flags", libmpq__file_flags(archive, index, &member->flags)
        )) {
        return false;
    }

    /* The displayed byte counts are nonnegative, and both totals must remain representable. */
    if (member->offset < 0 || member->sizes.packed < 0 || member->sizes.unpacked < 0) {
        mpq_cli__error(context, "invalid negative member offset or size");
        return false;
    }
    if (member->sizes.packed > INT64_MAX - totals->packed ||
        member->sizes.unpacked > INT64_MAX - totals->unpacked) {
        mpq_cli__error(context, "listed member size totals exceed the supported range");
        return false;
    }
    return true;
}

/* Use the same rule beneath the column headings and after the final row. */
static const char table_separator[] =
    "----- ---------- ---------- ------------ ---------- -------- --------------";

/* Emit the shared listing header with the count of all members in the archive. */
static void
mpq_list__print_header(const char *path, uint32_t version, uint32_t count)
{
    fputs("Archive: ", stdout);
    mpq_cli__print_escaped(path);
    printf(
        "\n"
        "Format: MPQ v%" PRIu32 "\n"
        "Members: %" PRIu32 "\n\n"
        "%5s %10s %10s %12s %10s %-8s %s\n",
        version, count, "Index", "Offset (B)", "Packed (B)", "Unpacked (B)", "Savings", "Flags",
        "Filename"
    );
    puts(table_separator);
}

/* Write a validated row incrementally. Widths are minima, and the final filename is unbounded. */
static void
mpq_list__print_member(uint32_t index, const mpq_list_member_s *member, const char *filename)
{
    char savings[MPQ_INFO_SAVINGS_SIZE];
    char flags[sizeof(member_flags) / sizeof(*member_flags) + 1];
    mpq_info__savings(&member->sizes, savings);
    mpq_list__format_flags(member->flags, flags);

    printf(
        "%5" PRIu32 " %10" PRId64 " %10" PRId64 " %12" PRId64 " %10s %-8s ", index, member->offset,
        member->sizes.packed, member->sizes.unpacked, savings, flags
    );
    mpq_cli__print_escaped(filename);
    putchar('\n');
}

/*
 * Stream selections in request order, retaining duplicates. Print the header once the
 * first row is ready (or immediately for a valid empty archive).
 */
static bool
mpq_list__list_members(
    mpq_cli_context_s context, const mpq_cli_request_s *request, mpq_archive_s *archive,
    uint32_t version, uint32_t count, mpq_list_totals_s *totals, const mpq_listfile_s *names
)
{
    bool full = request->selector_count == 0;
    size_t selections = full ? count : request->selector_count;
    if (selections == 0) {
        mpq_list__print_header(context.archive, version, count);
    }

    for (size_t i = 0; i < selections; i++) {
        uint32_t index = full ? (uint32_t)i : request->selectors[i].value.index;
        context.index = &index;
        if (index >= count) {
            mpq_cli__error(&context, "out of range");
            return false;
        }
        if (request->verbose && !full) {
            fprintf(
                stderr, "%s list: '%s': listing member %" PRIu32 "\n", context.program,
                context.archive, index
            );
        }

        mpq_list_member_s member;
        if (!mpq_list__read_member(&context, archive, &totals->sizes, &member)) {
            return false;
        }

        /* Determine resolution from the mapping, even if its spelling matches the fallback. */
        mpq_listfile_match_s match;
        bool resolved = mpq_listfile__preferred(names, index, &match);
        char fallback[MPQ_GENERATED_FILENAME_SIZE];
        if (!resolved && !mpq_extract__file_name(index, fallback, sizeof(fallback))) {
            mpq_cli__error(&context, "cannot generate member filename");
            return false;
        }

        if (i == 0) {
            mpq_list__print_header(context.archive, version, count);
        }
        mpq_list__print_member(index, &member, resolved ? match.name : fallback);

        /* The counters never exceed selections. Both byte additions were checked above. */
        totals->listed = i + 1;
        if (resolved) {
            totals->resolved++;
        }
        totals->sizes.packed += member.sizes.packed;
        totals->sizes.unpacked += member.sizes.unpacked;
    }
    return true;
}

/* Close the table and report totals only after all rows and archive closure succeed. */
static void
mpq_list__print_summary(const mpq_list_totals_s *totals)
{
    char savings[MPQ_INFO_SAVINGS_SIZE];
    mpq_info__savings(&totals->sizes, savings);
    puts(table_separator);
    printf(
        "\n"
        "Summary: %zu members listed, %zu names resolved\n"
        "Storage: %" PRId64 " packed bytes, %" PRId64 " unpacked bytes, %s savings\n",
        totals->listed, totals->resolved, totals->sizes.packed, totals->sizes.unpacked, savings
    );
}

/*
 * Own archive and mapping, finish resolution before output, and close before success
 * totals.
 */
enum mpq_cli_status
mpq_list__run(const char *program, const mpq_cli_request_s *request)
{
    const char *path = request->archives[0];
    bool full = request->selector_count == 0;
    if (request->verbose) {
        fprintf(
            stderr, "%s list: '%s': listing %s members\n", program, path, full ? "all" : "selected"
        );
    }
    mpq_cli_context_s context = { program, request->command, path, NULL, false };
    mpq_archive_s *archive;
    if (!mpq_cli__library_ok(
            &context, "open archive",
            libmpq__archive_open(&archive, mpq_cli__archive_path(request, 0), -1)
        )) {
        return MPQ_CLI_FAILURE;
    }

    uint32_t count;
    uint32_t version;
    mpq_list_totals_s totals = { 0 };
    mpq_listfile_s *names = NULL;

    /* Finish external and internal listfile processing before printing any rows. */
    bool success =
        mpq_cli__library_ok(
            &context, "obtain archive version", libmpq__archive_version(archive, &version)
        ) &&
        mpq_cli__library_ok(
            &context, "obtain archive member count", libmpq__archive_files(archive, &count)
        ) &&
        mpq_listfile__open(
            &names, &context, archive, count, request->listfiles, request->listfile_count
        ) &&
        mpq_list__list_members(context, request, archive, version, count, &totals, names);
    mpq_listfile__close(names);
    int32_t close_status = libmpq__archive_close(archive);
    if (!success || !mpq_cli__library_ok(&context, "close archive", close_status)) {
        return MPQ_CLI_FAILURE;
    }

    mpq_list__print_summary(&totals);
    return MPQ_CLI_SUCCESS;
}
