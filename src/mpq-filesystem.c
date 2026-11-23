/*
 *  mpq-filesystem.c -- mpq-tools directory-relative output.
 *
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

/* Request the Windows CRT rand_s declaration before the first system header. */
#if defined(_WIN32) && !defined(_CRT_RAND_S)
#define _CRT_RAND_S
#endif

#include "mpq-filesystem.h"
#include "mpq-path.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32

/* CRT stream ownership and Win32 destination operations. */
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <wchar.h>

#ifndef NOGDI
#define NOGDI
#endif
#include <windows.h>
#else

/* POSIX descriptor close and temporary path removal. */
#include <unistd.h>
#endif

/* Headers required for resolved extraction on Linux. */
#ifdef __linux__
#include <fcntl.h>
#include <sys/stat.h>
#endif

/* Availability is a build property independent of the destination. */
bool
mpq_filesystem__resolved_available(void)
{
#if defined(__linux__) || defined(_WIN32)
    return true;
#else
    return false;
#endif
}

/* Save failure at the call site before any cleanup can disturb its domain. */
static void
mpq_filesystem__record_error(
    mpq_filesystem_result_s *r, const char *op, enum mpq_filesystem_domain domain, uint32_t code
)
{
    mpq_filesystem_error_s error = { op, domain, code };
    if (!r->primary.operation)
        r->primary = error;
    else if (r->secondary_count < sizeof(r->secondary) / sizeof(r->secondary[0]))
        r->secondary[r->secondary_count++] = error;
    else
        r->secondary_truncated = true;
}

#ifdef _WIN32
#define MPQ_STREAM_DOMAIN MPQ_FS_CRT
#else
#define MPQ_STREAM_DOMAIN MPQ_FS_POSIX
#endif

/* Select stream checks and diagnostics only. Publication stays with the caller. */
enum mpq_filesystem_output
{
    MPQ_FS_GENERATED,
    MPQ_FS_RESOLVED
};

/* Consume a descriptor once. Never retry a failed close on a recycled number. */
static void
mpq_filesystem__release(mpq_filesystem_result_s *r, int fd, enum mpq_filesystem_output output)
{
    if (output == MPQ_FS_GENERATED) {
        errno = 0;
    }
#ifdef _WIN32
    int result = _close(fd);
#else
    int result = close(fd);
#endif
    if (result != 0) {
        int error = errno;
        const char *op =
            output == MPQ_FS_GENERATED ? "close temporary output descriptor" : "close descriptor";
        mpq_filesystem__record_error(r, op, MPQ_STREAM_DOMAIN, error);
    }
}

/* Exclusive creation transfers the name to the caller even if attachment fails. */
static FILE *
mpq_filesystem__attach(mpq_filesystem_result_s *r, int fd, enum mpq_filesystem_output output)
{
    r->phase = MPQ_FS_TEMPORARY;
    r->residue = MPQ_FS_PRESENT;
    if (output == MPQ_FS_GENERATED) {
        errno = 0;
    }
#ifdef _WIN32
    FILE *stream = _fdopen(fd, "wb");
#else
    FILE *stream = fdopen(fd, "wb");
#endif
    if (stream == NULL) {
        int error = errno;
        const char *op =
            output == MPQ_FS_GENERATED ? "attach temporary output stream to" : "attach stream";
        mpq_filesystem__record_error(r, op, MPQ_STREAM_DOMAIN, error);
        mpq_filesystem__release(r, fd, output);
    }
    return stream;
}

/* Lend the stream to the writer, then consume it even after payload failure. */
static void
mpq_filesystem__finish_output(
    mpq_filesystem_result_s *r, FILE *stream, mpq_filesystem_writer writer, void *context,
    enum mpq_filesystem_output output
)
{
    r->phase = MPQ_FS_WRITING;
    int status = writer(stream, context);
    bool stream_error = output == MPQ_FS_RESOLVED && ferror(stream);
    if (status != 0) {
        mpq_filesystem__record_error(r, "write payload", MPQ_FS_WRITER, (uint32_t)status);
    } else if (stream_error) {
        mpq_filesystem__record_error(r, "stream error", MPQ_STREAM_DOMAIN, EIO);
    }

    /* Generated output historically clears errno before checking closure. */
    if (output == MPQ_FS_GENERATED) {
        errno = 0;
    }
    if (fclose(stream) != 0) {
        int error = errno;
        const char *op = output == MPQ_FS_GENERATED ? "close temporary output" : "close output";
        mpq_filesystem__record_error(r, op, MPQ_STREAM_DOMAIN, error);
    }
    if (!r->primary.operation) {
        r->phase = MPQ_FS_CLOSED;
    }
}

/* Classify removal immediately. Absence is conclusive even after publication. */
static void
mpq_filesystem__removal(mpq_filesystem_result_s *r, int result, const char *operation)
{
    if (result == 0) {
        r->residue = MPQ_FS_NONE;
        return;
    }
    int error = errno;
    if (error == ENOENT) {
        r->residue = MPQ_FS_NONE;
    } else if (error == EIO || error == EINTR) {
        r->residue = MPQ_FS_UNCERTAIN;
    }
    mpq_filesystem__record_error(r, operation, MPQ_STREAM_DOMAIN, error);
}

/* Check the bounded spelling without formatting a second copy or reading past the array. */
static bool
mpq_filesystem__generated_name(const mpq_filesystem_generated_s *name)
{
    const char *base = name->basename;
    const char *end = (memchr)(base, '\0', sizeof(name->basename));
    const size_t minimum = sizeof("file000000.bin") - 1;
    size_t length = end ? (size_t)(end - base) : 0;
    if (length < minimum || memcmp(base, "file", 4) != 0 || memcmp(end - 4, ".bin", 4) != 0) {
        return false;
    }

    /* Six digits are padded. Longer numbers must be minimal and fit uint32_t. */
    if (length > minimum && base[4] == '0') {
        return false;
    }
    uint32_t value = 0;
    for (const char *p = base + 4; p < end - 4; ++p) {
        if (*p < '0' || *p > '9') {
            return false;
        }
        uint32_t digit = (uint32_t)(*p - '0');
        if (value > (UINT32_MAX - digit) / 10) {
            return false;
        }
        value = value * 10 + digit;
    }
    return true;
}

#ifdef _WIN32

/* Keep the temporary beside the destination and retry only on name collisions. */
static int
mpq_filesystem__create_generated(char *temp_name, size_t capacity)
{
    for (unsigned int attempt = 0; attempt < 16; attempt++) {
        unsigned int random[4];
        for (size_t i = 0; i < 4; i++) {
            int result = rand_s(&random[i]);
            if (result != 0) {
                errno = result;
                return -1;
            }
        }

        int length = snprintf(
            temp_name, capacity, ".mpq-extract-%08x%08x%08x%08x", random[0], random[1], random[2],
            random[3]
        );
        if (length < 0 || (size_t)length >= capacity) {
            errno = EINVAL;
            return -1;
        }
        int fd = _open(temp_name, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
        if (fd >= 0 || errno != EEXIST) {
            return fd;
        }
    }
    return -1;
}
#endif

/* Acquire a generated sibling in the working directory. */
static FILE *
mpq_filesystem__open_generated(mpq_filesystem_result_s *r)
{
    errno = 0;
#ifdef _WIN32
    int fd = mpq_filesystem__create_generated(r->temporary, sizeof(r->temporary));
#else
    memcpy(r->temporary, ".mpq-extract-XXXXXX", sizeof(".mpq-extract-XXXXXX"));
    int fd = mkstemp(r->temporary);
#endif
    if (fd < 0) {
        mpq_filesystem__record_error(r, "create temporary output for", MPQ_STREAM_DOMAIN, errno);
        return NULL;
    }

    return mpq_filesystem__attach(r, fd, MPQ_FS_GENERATED);
}

/* A successful replacement consumes the sibling name in the same operation. */
static void
mpq_filesystem__replace_generated(mpq_filesystem_result_s *r, const char *filename)
{
#ifdef _WIN32
    if (!MoveFileExA(r->temporary, filename, MOVEFILE_REPLACE_EXISTING)) {
        mpq_filesystem__record_error(r, "publish output", MPQ_FS_WIN32, GetLastError());
        return;
    }
#else
    errno = 0;
    if (rename(r->temporary, filename) != 0) {
        mpq_filesystem__record_error(r, "publish output", MPQ_FS_POSIX, errno);
        return;
    }
#endif
    r->phase = MPQ_FS_PUBLISHED;
    r->residue = MPQ_FS_NONE;
}

/* Remove only a sibling acquired by this invocation and preserve the primary failure. */
static void
mpq_filesystem__discard_generated(mpq_filesystem_result_s *r)
{
    errno = 0;
#ifdef _WIN32
    int result = _unlink(r->temporary);
#else
    int result = unlink(r->temporary);
#endif
    mpq_filesystem__removal(r, result, "remove temporary output");
}

/* Generated output uses the working directory and never needs a resolved root. */
mpq_filesystem_result_s
mpq_filesystem__publish_generated(
    const mpq_filesystem_generated_s *name, mpq_filesystem_writer writer, void *context
)
{
    mpq_filesystem_result_s r = { 0 };
    if (!mpq_filesystem__generated_name(name)) {
        mpq_filesystem__record_error(&r, "invalid generated basename", MPQ_FS_POLICY, EINVAL);
        return r;
    }

    FILE *stream = mpq_filesystem__open_generated(&r);
    if (stream != NULL) {
        mpq_filesystem__finish_output(&r, stream, writer, context, MPQ_FS_GENERATED);
        if (r.phase == MPQ_FS_CLOSED) {
            mpq_filesystem__replace_generated(&r, name->basename);
        }
    }
    if (r.residue == MPQ_FS_PRESENT) {
        mpq_filesystem__discard_generated(&r);
    }
    return r;
}

#ifdef __linux__

struct mpq_filesystem_root
{
    int fd;
};

/* Only the trusted root may contain multiple components. Never follow the final link. */
static int
mpq_filesystem__directory(mpq_filesystem_result_s *r, int parent, const char *name, bool create)
{
    const int flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    int fd = parent == AT_FDCWD ? open(name, flags) : openat(parent, name, flags);
    if (fd < 0 && create && errno == ENOENT) {
        if (mkdirat(parent, name, 0700) < 0 && errno != EEXIST) {
            mpq_filesystem__record_error(r, "create directory", MPQ_FS_POSIX, errno);
            return -1;
        }
        fd = openat(parent, name, flags);
    }
    if (fd < 0) {
        mpq_filesystem__record_error(r, "open directory", MPQ_FS_POSIX, errno);
        return -1;
    }
    struct stat status;
    if (fstat(fd, &status) < 0) {
        mpq_filesystem__record_error(r, "inspect directory", MPQ_FS_POSIX, errno);
    } else if (!S_ISDIR(status.st_mode)) {
        mpq_filesystem__record_error(r, "directory required", MPQ_FS_POSIX, ENOTDIR);
    } else {
        return fd;
    }
    mpq_filesystem__release(r, fd, MPQ_FS_RESOLVED);
    return -1;
}

/*
 * Remove final slash and /. suffixes so O_NOFOLLOW examines the selected entry.
 * Keep . itself and the implementation-defined exactly-two-slash root spelling.
 */
static void
mpq_filesystem__root_spelling(char *path)
{
    size_t n = strlen(path);
    bool double_root = n >= 2 && path[0] == '/' && path[1] == '/' && path[2] != '/';
    while (n > 1) {
        if (path[n - 1] == '/') {
            if (n == 2 && double_root) {
                break;
            }
        } else if (path[n - 1] != '.' || path[n - 2] != '/') {
            break;
        }
        path[--n] = '\0';
    }
}

/* The trusted root spelling may include intermediate symlinks. Never create it. */
mpq_filesystem_result_s
mpq_filesystem__open(const char *path, mpq_filesystem_root_s **result)
{
    mpq_filesystem_result_s r = { 0 };
    *result = NULL;
    char *copy = strdup(path);
    if (copy == NULL) {
        mpq_filesystem__record_error(&r, "copy root", MPQ_FS_POSIX, errno);
        return r;
    }
    mpq_filesystem__root_spelling(copy);
    int fd = mpq_filesystem__directory(&r, AT_FDCWD, copy, false);
    free(copy);
    if (fd >= 0) {
        *result = malloc(sizeof(**result));
        if (*result == NULL) {
            mpq_filesystem__record_error(&r, "allocate root", MPQ_FS_POSIX, errno);
            mpq_filesystem__release(&r, fd, MPQ_FS_RESOLVED);
        } else {
            (*result)->fd = fd;
        }
    }
    return r;
}

/* Consume the sole root owner; callers finish all borrowed operations first. */
mpq_filesystem_error_s
mpq_filesystem__close(mpq_filesystem_root_s *root)
{
    mpq_filesystem_result_s r = { 0 };
    if (root) {
        mpq_filesystem__release(&r, root->fd, MPQ_FS_RESOLVED);
        free(root);
    }
    return r.primary;
}

/*
 * Walk the normalized spelling once. Restore separators even on failure. The root
 * stays borrowed; only intermediate directory descriptors pass to the caller.
 */
static char *
mpq_filesystem__walk(mpq_filesystem_result_s *r, int root, char *path, int *owned)
{
    char *leaf = path;
    char *slash;
    while ((slash = (strchr)(leaf, '/')) != NULL) {
        *slash = '\0';
        int next = mpq_filesystem__directory(r, *owned < 0 ? root : *owned, leaf, true);
        *slash = '/';
        if (*owned >= 0) {
            mpq_filesystem__release(r, *owned, MPQ_FS_RESOLVED);
        }
        *owned = next;
        if (r->primary.operation != NULL) {
            return NULL;
        }
        leaf = slash + 1;
    }
    return leaf;
}

/*
 * Read system entropy without a library dependency. Fail closed on unavailable
 * entropy. The leading character differs from the intended leaf even under ASCII
 * case folding. No candidate can be the requested spelling itself.
 */
static bool
mpq_filesystem__name(mpq_filesystem_result_s *r, const char *leaf)
{
    unsigned char bytes[6];
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        mpq_filesystem__record_error(r, "open entropy", MPQ_FS_POSIX, errno);
        return false;
    }
    size_t used = 0;
    while (used < sizeof(bytes)) {
        ssize_t got = read(fd, bytes + used, sizeof(bytes) - used);
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got <= 0) {
            mpq_filesystem__record_error(r, "read entropy", MPQ_FS_POSIX, got == 0 ? EIO : errno);
            break;
        }
        used += (size_t)got;
    }
    mpq_filesystem__release(r, fd, MPQ_FS_RESOLVED);
    if (r->primary.operation != NULL) {
        return false;
    }
    static const char digits[] = "0123456789abcdef";
    r->temporary[0] = leaf[0] == '.' ? 't' : '.';
    r->temporary[1] = 'm';
    for (size_t i = 0; i < sizeof(bytes); ++i) {
        r->temporary[2 + 2 * i] = digits[bytes[i] >> 4];
        r->temporary[3 + 2 * i] = digits[bytes[i] & 15];
    }
    return true;
}

/* Only exclusive creation establishes ownership. Never remove a colliding entry. */
static FILE *
mpq_filesystem__temporary(mpq_filesystem_result_s *r, int parent, const char *leaf)
{
    for (unsigned int attempt = 0; attempt < 16; ++attempt) {
        if (!mpq_filesystem__name(r, leaf)) {
            return NULL;
        }
        int fd = openat(
            parent, r->temporary, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600
        );
        if (fd < 0) {
            if (errno == EEXIST) {
                continue;
            }
            mpq_filesystem__record_error(r, "create temporary", MPQ_FS_POSIX, errno);
            return NULL;
        }
        return mpq_filesystem__attach(r, fd, MPQ_FS_RESOLVED);
    }
    mpq_filesystem__record_error(r, "temporary collisions", MPQ_FS_POSIX, EEXIST);
    return NULL;
}

/* Recheck the planned path before traversal. A successful link survives cleanup errors. */
mpq_filesystem_result_s
mpq_filesystem__publish(
    const mpq_filesystem_root_s *root, char *path, mpq_filesystem_writer writer, void *context
)
{
    mpq_filesystem_result_s r = { 0 };
    enum mpq_path_status status = mpq_path__validate(path);
    if (status != MPQ_PATH_OK) {
        mpq_filesystem__record_error(&r, "normalize", MPQ_FS_POLICY, (uint32_t)status);
        return r;
    }

    int owned = -1;
    char *leaf = mpq_filesystem__walk(&r, root->fd, path, &owned);
    int parent = owned < 0 ? root->fd : owned;
    FILE *stream = leaf == NULL ? NULL : mpq_filesystem__temporary(&r, parent, leaf);
    if (stream != NULL) {
        mpq_filesystem__finish_output(&r, stream, writer, context, MPQ_FS_RESOLVED);
        if (r.phase == MPQ_FS_CLOSED) {
            if (linkat(parent, r.temporary, parent, leaf, 0) < 0) {
                mpq_filesystem__record_error(&r, "publish", MPQ_FS_POSIX, errno);
            } else {
                r.phase = MPQ_FS_PUBLISHED;
            }
        }
    }
    if (r.residue == MPQ_FS_PRESENT) {
        int result = unlinkat(parent, r.temporary, 0);
        mpq_filesystem__removal(&r, result, "remove temporary");
    }
    if (owned >= 0) {
        mpq_filesystem__release(&r, owned, MPQ_FS_RESOLVED);
    }
    return r;
}

#elif defined(_WIN32)

/* The trusted tree stays stable. A checked spelling does not anchor later opens. */
struct mpq_filesystem_root
{
    wchar_t path[MAX_PATH];
};

/* Inspect only the final entry of an already checked prefix. */
static HANDLE
mpq_filesystem__attributes(const wchar_t *path)
{
    return CreateFileW(
        path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL
    );
}

/* Release the native owner exactly once, including on inspection failure. */
static bool
mpq_filesystem__release_handle(mpq_filesystem_result_s *r, HANDLE handle)
{
    if (!CloseHandle(handle)) {
        mpq_filesystem__record_error(r, "close handle", MPQ_FS_WIN32, GetLastError());
        return false;
    }
    return true;
}

/* Require a usable disk identity. Callers apply their own directory requirements. */
static bool
mpq_filesystem__inspect(mpq_filesystem_result_s *r, HANDLE handle, BY_HANDLE_FILE_INFORMATION *id)
{
    SetLastError(ERROR_SUCCESS);
    DWORD type = GetFileType(handle);
    if (type != FILE_TYPE_DISK) {
        DWORD error = GetLastError();
        if (type == FILE_TYPE_UNKNOWN && error) {
            mpq_filesystem__record_error(r, "get file type", MPQ_FS_WIN32, error);
        } else {
            mpq_filesystem__record_error(r, "disk object required", MPQ_FS_POLICY, type);
        }
        return false;
    }
    DWORD flags;
    if (!GetHandleInformation(handle, &flags)) {
        mpq_filesystem__record_error(r, "inspect handle", MPQ_FS_WIN32, GetLastError());
        return false;
    }
    if (flags & HANDLE_FLAG_INHERIT) {
        mpq_filesystem__record_error(r, "inheritable handle", MPQ_FS_POLICY, flags);
        return false;
    }
    if (!GetFileInformationByHandle(handle, id)) {
        mpq_filesystem__record_error(r, "inspect entry", MPQ_FS_WIN32, GetLastError());
        return false;
    }
    if (id->dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        mpq_filesystem__record_error(r, "reparse point", MPQ_FS_POLICY, id->dwFileAttributes);
        return false;
    }
    if (!(id->nFileIndexHigh | id->nFileIndexLow)) {
        mpq_filesystem__record_error(r, "missing file identity", MPQ_FS_POLICY, EINVAL);
        return false;
    }
    return true;
}

/* File indices are comparable only on the same volume. */
static bool
mpq_filesystem__same(const BY_HANDLE_FILE_INFORMATION *a, const BY_HANDLE_FILE_INFORMATION *b)
{
    return a->dwVolumeSerialNumber == b->dwVolumeSerialNumber &&
           a->nFileIndexHigh == b->nFileIndexHigh && a->nFileIndexLow == b->nFileIndexLow;
}

/* Only a missing final member component permits creation. Always inspect the reopen. */
static bool
mpq_filesystem__directory(
    mpq_filesystem_result_s *r, const wchar_t *path, bool create, BY_HANDLE_FILE_INFORMATION *id
)
{
    HANDLE handle = mpq_filesystem__attributes(path);
    if (handle == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        if (!create || error != ERROR_FILE_NOT_FOUND) {
            mpq_filesystem__record_error(r, "open directory", MPQ_FS_WIN32, error);
            return false;
        }
        if (!CreateDirectoryW(path, NULL)) {
            error = GetLastError();
            if (error != ERROR_ALREADY_EXISTS) {
                mpq_filesystem__record_error(r, "create directory", MPQ_FS_WIN32, error);
                return false;
            }
        }
        handle = mpq_filesystem__attributes(path);
        if (handle == INVALID_HANDLE_VALUE) {
            mpq_filesystem__record_error(r, "reopen directory", MPQ_FS_WIN32, GetLastError());
            return false;
        }
    }
    if (mpq_filesystem__inspect(r, handle, id) &&
        !(id->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        mpq_filesystem__record_error(r, "directory required", MPQ_FS_POLICY, ENOTDIR);
    }
    mpq_filesystem__release_handle(r, handle);
    return !r->primary.operation;
}

/* Fold only the ASCII letters used by member names and DOS drive letters. */
static wchar_t
mpq_filesystem__upper(wchar_t c)
{
    return c >= L'a' && c <= L'z' ? (wchar_t)(c - L'a' + L'A') : c;
}

/* Check ordinary DOS input before GetFullPathNameW can erase ambiguous components. */
static bool
mpq_filesystem__root_spelling(const wchar_t *path)
{
    const wchar_t *p = path;
    if (!*p) {
        return false;
    }
    if (p[1] == L':') {
        wchar_t drive = mpq_filesystem__upper(p[0]);
        if (drive < L'A' || drive > L'Z' || (p[2] != L'\\' && p[2] != L'/')) {
            return false;
        }
        p += 3;
    }
    while (*p) {
        size_t n = wcscspn(p, L"\\/");
        if (!n) {
            return false;
        }
        if (n == 1 && *p == L'.') {
            if (p != path && p[n] && p[n + 1]) {
                return false;
            }
        } else {
            if (p[n - 1] == L'.' || p[n - 1] == L' ') {
                return false;
            }

            /* DOS also recognizes superscript digits in COM and LPT device names. */
            unsigned char part[MAX_PATH];
            for (size_t i = 0; i < n; ++i) {
                if (p[i] < 32 || wcschr(L":*?\"<>|", p[i])) {
                    return false;
                }
                if (wcschr(L"\x00b9\x00b2\x00b3", p[i])) {
                    part[i] = '1';
                } else {
                    part[i] = p[i] < 128 ? (unsigned char)p[i] : 127;
                }
            }
            if (mpq_path__device(part, n)) {
                return false;
            }
        }
        p += n;
        if (*p) {
            ++p;
        }
    }
    return true;
}

/* Decode the CLI destination independently of the ACP and verify even an empty plan. */
mpq_filesystem_result_s
mpq_filesystem__open(const char *path, mpq_filesystem_root_s **result)
{
    mpq_filesystem_result_s r = { 0 };
    *result = NULL;
    wchar_t input[MAX_PATH];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, input, MAX_PATH)) {
        mpq_filesystem__record_error(&r, "decode directory", MPQ_FS_WIN32, GetLastError());
        return r;
    }
    if (!mpq_filesystem__root_spelling(input)) {
        mpq_filesystem__record_error(&r, "invalid directory path", MPQ_FS_POLICY, EINVAL);
        return r;
    }
    mpq_filesystem_root_s *root = malloc(sizeof(*root));
    if (!root) {
        mpq_filesystem__record_error(&r, "allocate root", MPQ_FS_CRT, ENOMEM);
        return r;
    }
    DWORD n = GetFullPathNameW(input, MAX_PATH, root->path, NULL);
    if (!n) {
        mpq_filesystem__record_error(&r, "resolve directory", MPQ_FS_WIN32, GetLastError());
    } else if (n >= MAX_PATH || n < 3 || root->path[1] != L':' || root->path[2] != L'\\') {
        mpq_filesystem__record_error(&r, "unsupported directory path", MPQ_FS_POLICY, EINVAL);
    } else {
        while (n > 3 && root->path[n - 1] == L'\\') {
            root->path[--n] = L'\0';
        }
        BY_HANDLE_FILE_INFORMATION id;
        if (mpq_filesystem__directory(&r, root->path, false, &id)) {
            *result = root;
            return r;
        }
    }
    free(root);
    return r;
}

/* Inspection already consumed the handle. Only the absolute spelling remains. */
mpq_filesystem_error_s
mpq_filesystem__close(mpq_filesystem_root_s *root)
{
    free(root);
    return (mpq_filesystem_error_s){ 0 };
}

/* Bind the enumerated long name to the inspected entry. A literal tilde is ordinary. */
static bool
mpq_filesystem__component(mpq_filesystem_result_s *r, const wchar_t *path, size_t start)
{
    BY_HANDLE_FILE_INFORMATION id, actual;
    if (!mpq_filesystem__directory(r, path, true, &id)) {
        return false;
    }
    WIN32_FIND_DATAW data;
    HANDLE search = FindFirstFileW(path, &data);
    if (search == INVALID_HANDLE_VALUE) {
        mpq_filesystem__record_error(r, "find directory", MPQ_FS_WIN32, GetLastError());
        return false;
    }
    if (!FindClose(search)) {
        mpq_filesystem__record_error(r, "close directory search", MPQ_FS_WIN32, GetLastError());
        return false;
    }
    size_t n = wcslen(data.cFileName);
    if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || !n || n >= MAX_PATH - start) {
        mpq_filesystem__record_error(r, "invalid directory entry", MPQ_FS_POLICY, EINVAL);
        return false;
    }
    wchar_t full[MAX_PATH];
    wmemcpy(full, path, start);
    wmemcpy(full + start, data.cFileName, n + 1);
    if (!mpq_filesystem__directory(r, full, false, &actual)) {
        return false;
    }
    if (!mpq_filesystem__same(&id, &actual)) {
        mpq_filesystem__record_error(r, "directory identity mismatch", MPQ_FS_POLICY, EINVAL);
        return false;
    }
    const wchar_t *leaf = path + start;
    size_t i = 0;
    while (leaf[i] && mpq_filesystem__upper(leaf[i]) == mpq_filesystem__upper(data.cFileName[i])) {
        ++i;
    }
    if (leaf[i] || data.cFileName[i]) {
        mpq_filesystem__record_error(r, "directory spelling mismatch", MPQ_FS_POLICY, EINVAL);
        return false;
    }
    return true;
}

enum mpq_filesystem_lookup
{
    MPQ_FS_INCONCLUSIVE,
    MPQ_FS_ABSENT,
    MPQ_FS_OCCUPIED,
    MPQ_FS_SELF_ALIAS
};

/* Only a missing final entry establishes absence under the verified parent. */
static enum mpq_filesystem_lookup
mpq_filesystem__lookup(
    mpq_filesystem_result_s *r, const wchar_t *path, const BY_HANDLE_FILE_INFORMATION *stage
)
{
    HANDLE handle = mpq_filesystem__attributes(path);
    if (handle == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND) {
            return MPQ_FS_ABSENT;
        }
        mpq_filesystem__record_error(r, "inspect spelling", MPQ_FS_WIN32, error);
        return MPQ_FS_INCONCLUSIVE;
    }
    BY_HANDLE_FILE_INFORMATION found;
    enum mpq_filesystem_lookup state = MPQ_FS_INCONCLUSIVE;
    if (mpq_filesystem__inspect(r, handle, &found)) {
        if (stage->dwVolumeSerialNumber != found.dwVolumeSerialNumber) {
            mpq_filesystem__record_error(r, "volume mismatch", MPQ_FS_POLICY, EINVAL);
        } else {
            state = mpq_filesystem__same(stage, &found) ? MPQ_FS_SELF_ALIAS : MPQ_FS_OCCUPIED;
        }
    }
    return mpq_filesystem__release_handle(r, handle) ? state : MPQ_FS_INCONCLUSIVE;
}

/* Never delete through the destination or through an unverified temporary spelling. */
static void
mpq_filesystem__discard(
    mpq_filesystem_result_s *r, const wchar_t *temporary, const wchar_t *target,
    const BY_HANDLE_FILE_INFORMATION *stage, enum mpq_filesystem_lookup guard
)
{
    enum mpq_filesystem_lookup current = mpq_filesystem__lookup(r, temporary, stage);
    if (current != MPQ_FS_SELF_ALIAS) {
        mpq_filesystem__record_error(r, "temporary ownership unresolved", MPQ_FS_POLICY, EINVAL);
        r->residue = MPQ_FS_UNCERTAIN;
    } else {
        if (!DeleteFileW(temporary)) {
            mpq_filesystem__record_error(r, "remove temporary", MPQ_FS_WIN32, GetLastError());
        }
        current = mpq_filesystem__lookup(r, temporary, stage);
        if (current == MPQ_FS_ABSENT) {
            r->residue = MPQ_FS_NONE;
        } else {
            r->residue = current == MPQ_FS_SELF_ALIAS ? MPQ_FS_PRESENT : MPQ_FS_UNCERTAIN;
            mpq_filesystem__record_error(r, "verify temporary removal", MPQ_FS_POLICY, EIO);
        }
    }
    if (guard == MPQ_FS_SELF_ALIAS || (guard == MPQ_FS_INCONCLUSIVE && r->residue != MPQ_FS_NONE)) {
        enum mpq_filesystem_lookup visible = mpq_filesystem__lookup(r, target, stage);
        if (visible == MPQ_FS_SELF_ALIAS) {
            mpq_filesystem__record_error(r, "empty destination remains", MPQ_FS_POLICY, EEXIST);
        } else if (guard == MPQ_FS_SELF_ALIAS && visible == MPQ_FS_OCCUPIED) {
            mpq_filesystem__record_error(r, "destination identity changed", MPQ_FS_POLICY, EINVAL);
        }
    }
}

/* Use 40 random bits in a short-compatible sibling distinct under ASCII folding. */
static HANDLE
mpq_filesystem__temporary(
    mpq_filesystem_result_s *r, wchar_t *temporary, size_t start, wchar_t first
)
{
    for (unsigned attempt = 0; attempt < 16; ++attempt) {
        unsigned a = 0, b = 0;
        int error = rand_s(&a);
        if (!error) {
            error = rand_s(&b);
        }
        if (error) {
            mpq_filesystem__record_error(r, "temporary entropy", MPQ_FS_CRT, error);
            return INVALID_HANDLE_VALUE;
        }
        int n = snprintf(
            r->temporary, sizeof(r->temporary), "%c%07X.%03X",
            mpq_filesystem__upper(first) == L'W' ? 'Q' : 'W', a & 0xfffffff, b & 0xfff
        );
        if (n != 12) {
            mpq_filesystem__record_error(r, "format temporary", MPQ_FS_CRT, EINVAL);
            return INVALID_HANDLE_VALUE;
        }
        for (int i = 0; i <= n; ++i) {
            temporary[start + i] = (wchar_t)r->temporary[i];
        }
        HANDLE handle = CreateFileW(
            temporary, GENERIC_WRITE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ, NULL, CREATE_NEW,
            FILE_FLAG_OPEN_REPARSE_POINT, NULL
        );
        if (handle != INVALID_HANDLE_VALUE) {
            r->phase = MPQ_FS_TEMPORARY;
            r->residue = MPQ_FS_PRESENT;
            return handle;
        }
        DWORD code = GetLastError();
        if (code != ERROR_FILE_EXISTS && code != ERROR_ALREADY_EXISTS) {
            mpq_filesystem__record_error(r, "create temporary", MPQ_FS_WIN32, code);
            return INVALID_HANDLE_VALUE;
        }
    }
    mpq_filesystem__record_error(r, "temporary collisions", MPQ_FS_WIN32, ERROR_FILE_EXISTS);
    return INVALID_HANDLE_VALUE;
}

/* Consume the handle via its current owner, transferring it only on success. */
static FILE *
mpq_filesystem__stream(mpq_filesystem_result_s *r, HANDLE handle)
{
    int fd = _open_osfhandle((intptr_t)handle, _O_BINARY | _O_WRONLY | _O_NOINHERIT);
    if (fd < 0) {
        mpq_filesystem__record_error(r, "attach descriptor", MPQ_FS_CRT, errno);
        mpq_filesystem__release_handle(r, handle);
        return NULL;
    }
    return mpq_filesystem__attach(r, fd, MPQ_FS_RESOLVED);
}

/* Widen validated ASCII components and return the leaf offset, or zero on error. */
static size_t
mpq_filesystem__walk(
    mpq_filesystem_result_s *r, const mpq_filesystem_root_s *root, const char *path, wchar_t *target
)
{
    size_t n = wcslen(root->path);
    size_t start = n + (root->path[n - 1] != L'\\');
    size_t length = strlen(path);
    const char *slash = strrchr(path, '/');
    if (length >= MAX_PATH - start ||
        start + (slash ? (size_t)(slash + 1 - path) : 0) + 12 >= MAX_PATH) {
        mpq_filesystem__record_error(r, "destination too long", MPQ_FS_POLICY, ENAMETOOLONG);
        return 0;
    }
    wmemcpy(target, root->path, n);
    target[start - 1] = L'\\';
    n = start;
    for (const char *p = path; *p; ++p) {
        if (*p == '/') {
            target[n] = L'\0';
            if (!mpq_filesystem__component(r, target, start)) {
                return 0;
            }
            target[n++] = L'\\';
            start = n;
        } else {
            target[n++] = (wchar_t)*p;
        }
    }
    target[n] = L'\0';
    return start;
}

/* Only a complete, closed stream can be published, without replacing an occupant. */
mpq_filesystem_result_s
mpq_filesystem__publish(
    const mpq_filesystem_root_s *root, char *path, mpq_filesystem_writer writer, void *context
)
{
    mpq_filesystem_result_s r = { 0 };
    enum mpq_path_status status = mpq_path__validate(path);
    if (status != MPQ_PATH_OK) {
        mpq_filesystem__record_error(&r, "normalize", MPQ_FS_POLICY, (uint32_t)status);
        return r;
    }
    wchar_t target[MAX_PATH], temporary[MAX_PATH];
    size_t start = mpq_filesystem__walk(&r, root, path, target);
    if (!start) {
        return r;
    }
    wmemcpy(temporary, target, start);
    HANDLE handle = mpq_filesystem__temporary(&r, temporary, start, target[start]);
    if (handle == INVALID_HANDLE_VALUE) {
        return r;
    }
    BY_HANDLE_FILE_INFORMATION stage;
    if (!mpq_filesystem__inspect(&r, handle, &stage) ||
        (stage.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        if (!r.primary.operation) {
            mpq_filesystem__record_error(&r, "ordinary file required", MPQ_FS_POLICY, EINVAL);
        }
        mpq_filesystem__release_handle(&r, handle);
        r.residue = MPQ_FS_UNCERTAIN;
        return r;
    }

    /* NTFS tunneling can expose the empty sibling under the intended leaf. */
    enum mpq_filesystem_lookup guard = mpq_filesystem__lookup(&r, target, &stage);
    if (guard != MPQ_FS_ABSENT) {
        if (guard == MPQ_FS_OCCUPIED || guard == MPQ_FS_SELF_ALIAS) {
            const char *op =
                guard == MPQ_FS_OCCUPIED ? "destination exists" : "destination aliases temporary";
            mpq_filesystem__record_error(&r, op, MPQ_FS_POLICY, EEXIST);
        }
        mpq_filesystem__release_handle(&r, handle);
    } else {
        FILE *stream = mpq_filesystem__stream(&r, handle);
        if (stream) {
            mpq_filesystem__finish_output(&r, stream, writer, context, MPQ_FS_RESOLVED);
        }
    }
    if (r.phase == MPQ_FS_CLOSED) {
        if (MoveFileExW(temporary, target, 0)) {
            r.phase = MPQ_FS_PUBLISHED;
            r.residue = MPQ_FS_NONE;
            return r;
        }
        mpq_filesystem__record_error(&r, "publish", MPQ_FS_WIN32, GetLastError());
    }
    mpq_filesystem__discard(&r, temporary, target, &stage, guard);
    return r;
}

#else

/* No root or temporary can be acquired without the resolved backend. */
static const mpq_filesystem_result_s mpq_filesystem__unavailable = {
    .primary = { "resolved extraction unavailable", MPQ_FS_POLICY, ENOSYS }
};

/* Leave the caller without an owner even if the output slot was populated. */
mpq_filesystem_result_s
mpq_filesystem__open(const char *path, mpq_filesystem_root_s **result)
{
    (void)path;
    *result = NULL;
    return mpq_filesystem__unavailable;
}

/* Refuse before borrowing the output writer or consuming its context. */
mpq_filesystem_result_s
mpq_filesystem__publish(
    const mpq_filesystem_root_s *root, char *path, mpq_filesystem_writer writer, void *context
)
{
    (void)root;
    (void)path;
    (void)writer;
    (void)context;
    return mpq_filesystem__unavailable;
}

/* Only the empty owner can be released on this build. */
mpq_filesystem_error_s
mpq_filesystem__close(mpq_filesystem_root_s *root)
{
    return root ? mpq_filesystem__unavailable.primary : (mpq_filesystem_error_s){ 0 };
}

#endif
