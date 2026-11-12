/*
 *  mpq-info.c -- archive information and member listing.
 *
 *  Copyright (c) 2003-2007 Maik Broemme <mbroemme@libmpq.org>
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

#include <inttypes.h>
#include <stdio.h>

#include <libmpq/mpq.h>

#include "mpq-listfile.h"

#define NOTICE(...) printf(__VA_ARGS__);

/* Sign, up to 21 digits for a percentage, decimal places, percent and NUL. */
#define SAVINGS_SIZE 32u

typedef struct mpq_info_sizes
{
    libmpq__off_t packed;
    libmpq__off_t unpacked;
} mpq_info_sizes_s;

/* Subtract validated nonnegative sizes before conversion to retain small differences. */
static void
mpq_info__savings(const mpq_info_sizes_s *sizes, char result[SAVINGS_SIZE])
{
    if (sizes->unpacked == 0) {
        snprintf(result, SAVINGS_SIZE, "N/A");
        return;
    }

    double savings = 100.0 * ((double)(sizes->unpacked - sizes->packed) / (double)sizes->unpacked);
    snprintf(result, SAVINGS_SIZE, "%.2f%%", savings);
}

/* Collect and close before writing anything for this archive, including its separator. */
static bool
mpq_info__archive_info(const mpq_cli_context_s *context, size_t number, size_t count, bool separate)
{
    mpq_info_sizes_s sizes = { 0 };
    libmpq__off_t offset;
    uint32_t version;
    uint32_t files;
    mpq_archive_s *archive;

    if (!mpq_cli__library_ok(
            context, "open archive", libmpq__archive_open(&archive, context->archive, -1)
        )) {
        return false;
    }

    /* The libmpq size getters add to the zero-initialized totals. */
    bool success =
        mpq_cli__library_ok(
            context, "obtain archive version", libmpq__archive_version(archive, &version)
        ) &&
        mpq_cli__library_ok(
            context, "obtain archive offset", libmpq__archive_offset(archive, &offset)
        ) &&
        mpq_cli__library_ok(
            context, "obtain archive member count", libmpq__archive_files(archive, &files)
        ) &&
        mpq_cli__library_ok(
            context, "obtain archive packed total",
            libmpq__archive_size_packed(archive, &sizes.packed)
        ) &&
        mpq_cli__library_ok(
            context, "obtain archive unpacked total",
            libmpq__archive_size_unpacked(archive, &sizes.unpacked)
        );
    if (success && (offset < 0 || sizes.packed < 0 || sizes.unpacked < 0)) {
        mpq_cli__error(context, "invalid negative archive offset or size");
        success = false;
    }
    int32_t close_status = libmpq__archive_close(archive);
    if (!success || !mpq_cli__library_ok(context, "close archive", close_status)) {
        return false;
    }

    if (separate) {
        NOTICE("\n-- next archive --\n\n");
    }
    NOTICE("archive number:\t\t\t%zu/%zu\n", number, count);
    NOTICE("archive name:\t\t\t%s\n", context->archive);
    NOTICE("archive version:\t\t%" PRIu32 "\n", version);
    NOTICE("archive offset:\t\t\t%" PRId64 " bytes\n", offset);
    NOTICE("archive files:\t\t\t%" PRIu32 "\n", files);
    NOTICE("total member packed size:\t%" PRId64 " bytes\n", sizes.packed);
    NOTICE("total member unpacked size:\t%" PRId64 " bytes\n", sizes.unpacked);
    char savings[SAVINGS_SIZE];
    mpq_info__savings(&sizes, savings);
    NOTICE("total member savings:\t\t%s\n", savings);
    return true;
}

/* Keep input ordinals and continue through failures while retaining a failed command status. */
enum mpq_cli_status
mpq_info__run(const char *program, const mpq_cli_request_s *request)
{
    enum mpq_cli_status result = MPQ_CLI_SUCCESS;
    bool printed = false;
    for (size_t i = 0; i < request->archive_count; i++) {
        const char *archive = request->archives[i];
        mpq_cli_context_s context = { program, request->command, archive, NULL };
        if (request->verbose) {
            fprintf(stderr, "%s info: '%s': reading archive information\n", program, archive);
        }
        if (mpq_info__archive_info(&context, i + 1, request->archive_count, printed)) {
            printed = true;
        } else {
            result = MPQ_CLI_FAILURE;
        }
    }
    return result;
}

/* Escape control and non-ASCII bytes without changing lookup bytes. */
static void
mpq_info__print_name(const char *name)
{
    if (name == NULL) {
        puts("-");
        return;
    }
    if (name[0] == '-' && name[1] == '\0') {
        printf("\\x%02X\n", (unsigned int)'-');
        return;
    }
    for (const unsigned char *byte = (const unsigned char *)name; *byte != 0; ++byte) {
        if (*byte == '\\') {
            fputs("\\\\", stdout);
        } else if (*byte < 0x20 || *byte > 0x7e) {
            printf("\\x%02X", (unsigned int)*byte);
        } else {
            putchar(*byte);
        }
    }
    putchar('\n');
}

/* Collect and add a member before printing its row or detail block. */
static bool
mpq_info__list_member(
    const mpq_cli_context_s *context, mpq_archive_s *archive, uint32_t count, bool full,
    bool separate, mpq_info_sizes_s *totals, const mpq_listfile_s *names
)
{
    mpq_info_sizes_s sizes;
    libmpq__off_t offset;
    uint32_t flags;
    char filename[MPQ_GENERATED_FILENAME_SIZE];
    uint32_t index = *context->index;

    if (!mpq_cli__library_ok(
            context, "obtain member packed size",
            libmpq__file_size_packed(archive, index, &sizes.packed)
        ) ||
        !mpq_cli__library_ok(
            context, "obtain member unpacked size",
            libmpq__file_size_unpacked(archive, index, &sizes.unpacked)
        ) ||
        !mpq_cli__library_ok(
            context, "obtain member offset", libmpq__file_offset(archive, index, &offset)
        ) ||
        !mpq_cli__library_ok(
            context, "obtain member flags", libmpq__file_flags(archive, index, &flags)
        )) {
        return false;
    }

    /* Check both additions before changing the totals or displaying this member. */
    if (offset < 0 || sizes.packed < 0 || sizes.unpacked < 0) {
        mpq_cli__error(context, "invalid negative member offset or size");
        return false;
    }
    if (sizes.packed > INT64_MAX - totals->packed ||
        sizes.unpacked > INT64_MAX - totals->unpacked) {
        mpq_cli__error(context, "listed member size totals exceed the supported range");
        return false;
    }
    if (!mpq_extract__file_name(index, filename, sizeof(filename))) {
        mpq_cli__error(context, "cannot generate member filename");
        return false;
    }

    totals->packed += sizes.packed;
    totals->unpacked += sizes.unpacked;
    char savings[SAVINGS_SIZE];
    mpq_info__savings(&sizes, savings);
    const char *compressed = (flags & LIBMPQ_FILE_FLAG_COMPRESS) ? "yes" : "no";
    const char *imploded = (flags & LIBMPQ_FILE_FLAG_IMPLODE) ? "yes" : "no";
    const char *encrypted = (flags & LIBMPQ_FILE_FLAG_ENCRYPTED) ? "yes" : "no";

    if (full) {
        NOTICE(
            "%10" PRIu32 " %12" PRId64 " %12" PRId64 " %12" PRId64 " %9s %4s %4s %4s  %-18s  ",
            index, offset, sizes.packed, sizes.unpacked, savings, compressed, imploded, encrypted,
            filename
        );
    } else {
        if (separate) {
            NOTICE("\n");
        }
        NOTICE("file number:\t\t\t%" PRIu32 "/%" PRIu32 "\n", index, count);
        NOTICE("file offset in archive:\t\t%" PRId64 " bytes\n", offset);
        NOTICE("file packed size:\t\t%" PRId64 " bytes\n", sizes.packed);
        NOTICE("file unpacked size:\t\t%" PRId64 " bytes\n", sizes.unpacked);
        NOTICE("file savings:\t\t\t%s\n", savings);
        NOTICE("file compressed:\t\t%s\n", compressed);
        NOTICE("file imploded:\t\t\t%s\n", imploded);
        NOTICE("file encrypted:\t\t\t%s\n", encrypted);
        NOTICE("file name:\t\t\t%s\n", filename);
        NOTICE("resolved name:\t\t\t");
    }
    mpq_info__print_name(mpq_listfile__name(names, index));
    return true;
}

/* Reuse the caller's archive handle for every selection, including repeated indexes. */
static bool
mpq_info__list_members(
    mpq_cli_context_s context, const mpq_cli_request_s *request, mpq_archive_s *archive,
    uint32_t count, mpq_info_sizes_s *totals, const mpq_listfile_s *names
)
{
    bool full = request->index_count == 0;
    if (full) {
        NOTICE(
            "%10s %12s %12s %12s %9s %4s %4s %4s  %-18s  %s\n", "Index", "Offset (B)", "Packed (B)",
            "Unpacked (B)", "Savings", "Cmp", "Imp", "Enc", "Filename", "Name"
        );
    }

    size_t selections = full ? count : request->index_count;
    for (size_t i = 0; i < selections; i++) {
        uint32_t index = full ? (uint32_t)i : request->indexes[i];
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
        if (!mpq_info__list_member(&context, archive, count, full, i != 0, totals, names)) {
            return false;
        }
    }
    return true;
}

enum mpq_cli_status
mpq_list__run(const char *program, const mpq_cli_request_s *request)
{
    const char *path = request->archives[0];
    bool full = request->index_count == 0;
    if (request->verbose) {
        fprintf(
            stderr, "%s list: '%s': listing %s members\n", program, path, full ? "all" : "selected"
        );
    }
    mpq_cli_context_s context = { program, request->command, path, NULL };
    mpq_archive_s *archive;
    if (!mpq_cli__library_ok(&context, "open archive", libmpq__archive_open(&archive, path, -1))) {
        return MPQ_CLI_FAILURE;
    }

    uint32_t count;
    mpq_info_sizes_s totals = { 0 };
    mpq_listfile_s *names = NULL;

    /* Finish external and internal listfile processing before printing any rows. */
    bool success =
        mpq_cli__library_ok(
            &context, "obtain archive member count", libmpq__archive_files(archive, &count)
        ) &&
        mpq_listfile__load(
            &names, &context, archive, count, request->listfiles, request->listfile_count
        ) &&
        mpq_info__list_members(context, request, archive, count, &totals, names);
    mpq_listfile__free(names);
    int32_t close_status = libmpq__archive_close(archive);
    if (!success || !mpq_cli__library_ok(&context, "close archive", close_status)) {
        return MPQ_CLI_FAILURE;
    }

    /* A successful listing totals exactly the rows printed, including repeated selections. */
    char savings[SAVINGS_SIZE];
    mpq_info__savings(&totals, savings);
    NOTICE(
        "\n%s totals: %zu listed, %" PRId64 " packed bytes, %" PRId64
        " unpacked bytes, %s savings\n",
        full ? "Archive member" : "Selection", full ? (size_t)count : request->index_count,
        totals.packed, totals.unpacked, savings
    );
    return MPQ_CLI_SUCCESS;
}
