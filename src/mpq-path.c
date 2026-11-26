/*
 *  mpq-path.c -- mpq-tools portable destination path validation.
 *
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

#include "mpq-path.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Convert only the ASCII letters needed for device and drive comparisons. */
static unsigned char
mpq_path__upper(unsigned char byte)
{
    return byte >= 'a' && byte <= 'z' ? (unsigned char)(byte - 'a' + 'A') : byte;
}

/* Compare a bounded candidate stem to an uppercase ASCII device name. */
static bool
mpq_path__equal(const unsigned char *stem, size_t length, const char *device)
{
    if (length != strlen(device)) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        if (mpq_path__upper(stem[i]) != (unsigned char)device[i]) {
            return false;
        }
    }
    return true;
}

/* Examine only the stem before the first dot, ignoring its trailing ASCII spaces. */
bool
mpq_path__device(const unsigned char *part, size_t length)
{
    size_t stem = 0;
    while (stem < length && part[stem] != '.') {
        ++stem;
    }
    while (stem > 0 && part[stem - 1] == ' ') {
        --stem;
    }
    if (stem == 4 && part[3] >= '0' && part[3] <= '9') {
        return mpq_path__equal(part, 3, "COM") || mpq_path__equal(part, 3, "LPT");
    }
    return mpq_path__equal(part, stem, "CON") || mpq_path__equal(part, stem, "PRN") ||
           mpq_path__equal(part, stem, "AUX") || mpq_path__equal(part, stem, "NUL") ||
           mpq_path__equal(part, stem, "CONIN$") || mpq_path__equal(part, stem, "CONOUT$");
}

/* Check component boundaries after all its ordinary bytes have passed validation. */
static enum mpq_path_status
mpq_path__component(const unsigned char *part, size_t length)
{
    if (!length) {
        return MPQ_PATH_EMPTY_COMPONENT;
    }
    if ((length == 1 && part[0] == '.') || (length == 2 && part[0] == '.' && part[1] == '.')) {
        return MPQ_PATH_NAVIGATION;
    }
    if (part[length - 1] == '.' || part[length - 1] == ' ') {
        return MPQ_PATH_TRAILING;
    }
    return mpq_path__device(part, length) ? MPQ_PATH_DEVICE : MPQ_PATH_OK;
}

/* Only original archive spellings may use backslashes as separators. */
static enum mpq_path_status
mpq_path__scan(const unsigned char *name, size_t length, bool canonical)
{
    if (length == SIZE_MAX) {
        return MPQ_PATH_OVERFLOW;
    }
    if (!length) {
        return MPQ_PATH_EMPTY_COMPONENT;
    }
    unsigned char first = mpq_path__upper(name[0]);
    if (name[0] == '/' || name[0] == '\\' ||
        (length >= 2 && first >= 'A' && first <= 'Z' && name[1] == ':')) {
        return MPQ_PATH_ROOTED;
    }

    /* The end sentinel closes the last component without inspecting name[length]. */
    size_t start = 0;
    for (size_t i = 0;; ++i) {
        if (i == length || name[i] == '/' || name[i] == '\\') {
            enum mpq_path_status status = mpq_path__component(name + start, i - start);
            if (status != MPQ_PATH_OK) {
                return status;
            }
            if (i == length) {
                break;
            }
            if (canonical && name[i] == '\\') {
                return MPQ_PATH_PUNCTUATION;
            }
            start = i + 1;
        } else if (name[i] < 0x20 || name[i] > 0x7e) {
            return MPQ_PATH_INVALID_BYTE;
        } else if (strchr("<>:\"|?*", name[i]) != NULL) {
            return MPQ_PATH_PUNCTUATION;
        }
    }
    return MPQ_PATH_OK;
}

/* Recheck the plan's NUL-terminated spelling without allocating a copy. */
enum mpq_path_status
mpq_path__validate(const char *path)
{
    return mpq_path__scan((const unsigned char *)path, strlen(path), true);
}

/* Validate all components before allocating and publishing a normalized spelling. */
enum mpq_path_status
mpq_path__normalize(const unsigned char *name, size_t length, char **result)
{
    *result = NULL;
    enum mpq_path_status status = mpq_path__scan(name, length, false);
    if (status != MPQ_PATH_OK) {
        return status;
    }

    /* Separator substitution preserves length. Only the final NUL needs extra space. */
    char *path = malloc(length + 1);
    if (path == NULL) {
        return MPQ_PATH_NOMEM;
    }
    for (size_t i = 0; i < length; ++i) {
        path[i] = name[i] == '\\' ? '/' : (char)name[i];
    }
    path[length] = '\0';
    *result = path;
    return MPQ_PATH_OK;
}
