/*
 *  mpq-info.c -- archive information.
 *
 *  Copyright (c) 2003-2007 Maik Broemme <mbroemme@libmpq.org>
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
#include "mpq-info.h"

#include <libmpq/mpq.h>

#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>

/*
 * Format savings for validated packed and unpacked totals in caller storage.
 * Subtract before conversion to retain small differences between large sizes.
 * Zero unpacked bytes use the existing N/A marker.
 */
void
mpq_info__savings(const mpq_info_sizes_s *sizes, char result[MPQ_INFO_SAVINGS_SIZE])
{
    if (sizes->unpacked == 0) {
        snprintf(result, MPQ_INFO_SAVINGS_SIZE, "N/A");
        return;
    }

    double savings = 100.0 * ((double)(sizes->unpacked - sizes->packed) / (double)sizes->unpacked);
    snprintf(result, MPQ_INFO_SAVINGS_SIZE, "%.2f%%", savings);
}

/* Collect and close before writing the archive block or the preceding blank line. */
static bool
mpq_info__archive_info(
    const mpq_cli_context_s *context, const char *path, size_t number, size_t count, bool separate
)
{
    mpq_info_sizes_s sizes = { 0 };
    libmpq__off_t offset;
    uint32_t version;
    uint32_t files;
    uint32_t raw_chunk_size = 0;
    mpq_archive_s *archive;

    if (!mpq_cli__library_ok(context, "open archive", libmpq__archive_open(&archive, path, -1))) {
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

    /* This getter reports v4 storage policy without reading or verifying checksums. */
    if (success && version == 4) {
        success = mpq_cli__library_ok(
            context, "obtain raw MD5 chunk size",
            libmpq__archive_raw_chunk_size_get(archive, &raw_chunk_size)
        );
    }

    /* Close the archive before printing its block and keep metadata failures authoritative. */
    int32_t close_status = libmpq__archive_close(archive);
    if (!success || !mpq_cli__library_ok(context, "close archive", close_status)) {
        return false;
    }

    /* Print one compact block for this archive after its successful close. */
    char savings[MPQ_INFO_SAVINGS_SIZE];
    mpq_info__savings(&sizes, savings);
    if (separate) {
        putchar('\n');
    }
    fputs("Archive: ", stdout);
    mpq_cli__write_escaped(stdout, context->archive);
    printf(
        " (%zu/%zu)\n"
        "Format: MPQ v%" PRIu32 ", offset %" PRId64 " bytes, %" PRIu32 " members\n"
        "Storage: %" PRId64 " packed bytes, %" PRId64 " unpacked bytes, %s savings\n",
        number, count, version, offset, files, sizes.packed, sizes.unpacked, savings
    );
    if (version == 4) {
        fputs("Raw MD5 chunk size: ", stdout);
        if (raw_chunk_size == 0) {
            puts("Disabled");
        } else {
            printf("%" PRIu32 " bytes\n", raw_chunk_size);
        }
    }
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
        mpq_cli_context_s context = { program, request->command, archive, NULL, false };
        if (request->verbose) {
            fprintf(stderr, "%s info: '%s': reading archive information\n", program, archive);
        }
        if (mpq_info__archive_info(
                &context, mpq_cli__archive_path(request, i), i + 1, request->archive_count, printed
            )) {
            printed = true;
        } else {
            result = MPQ_CLI_FAILURE;
        }
    }
    return result;
}
