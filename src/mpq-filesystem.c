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

#include "mpq-filesystem.h"

#include <errno.h>

/* Select the filesystem types eligible for resolved extraction on Linux. */
#define MPQ_FS_RELEASE_EXT4 1
#define MPQ_FS_RELEASE_TMPFS 1

/* Only qualified Linux builds need the native headers. Use the system statx type. */
#undef MPQ_FS_ENABLED
#if defined(__linux__) && defined(__has_include) && (MPQ_FS_RELEASE_EXT4 || MPQ_FS_RELEASE_TMPFS)
#if __has_include(<linux/openat2.h>) && __has_include(<sys/syscall.h>)
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/syscall.h>

#if defined(SYS_openat2) && defined(RESOLVE_NO_XDEV) && defined(SYS_statx) && \
    defined(STATX_MNT_ID) && defined(AT_EMPTY_PATH)
#define MPQ_FS_ENABLED 1
#endif
#endif
#endif
#ifndef MPQ_FS_ENABLED
#define MPQ_FS_ENABLED 0
#endif

#if MPQ_FS_ENABLED
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#endif

/* Availability is a build property independent of the destination. */
bool
mpq_filesystem__resolved_available(void)
{
    return MPQ_FS_ENABLED;
}

#if MPQ_FS_ENABLED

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

/*
 * Consume the output stream once. Only validated payload and successful
 * closure reach CLOSED. Keep the writer's signed result in its own domain.
 */
static void
mpq_filesystem__finish_output(
    mpq_filesystem_result_s *r, FILE *stream, mpq_filesystem_writer writer, void *context
)
{
    const enum mpq_filesystem_domain domain = MPQ_FS_POSIX;
    const char *write_op = "write payload", *close_op = "close output";
    r->phase = MPQ_FS_WRITING;
    int status = writer(stream, context);
    int stream_error = ferror(stream);
    if (status)
        mpq_filesystem__record_error(r, write_op, MPQ_FS_WRITER, (uint32_t)status);
    else if (stream_error)
        mpq_filesystem__record_error(r, "stream error", domain, EIO);
    if (fclose(stream))
        mpq_filesystem__record_error(r, close_op, domain, (uint32_t)errno);
    if (!r->primary.operation)
        r->phase = MPQ_FS_CLOSED;
}

struct mpq_filesystem_root
{
    int fd;
};

/* Consume a descriptor once. Never retry a failed close on a recycled number. */
static void
mpq_filesystem__release(mpq_filesystem_result_s *r, int fd)
{
    if (close(fd) < 0) {
        int error = errno;
        mpq_filesystem__record_error(r, "close descriptor", MPQ_FS_POSIX, error);
    }
}

/* Anchor each archive component to its parent and forbid all mount crossings. */
static int
mpq_filesystem__open_child(int parent, const char *name)
{
    struct open_how how = { .flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC,
                            .resolve = RESOLVE_NO_XDEV };
    return (int)(syscall)(SYS_openat2, parent, name, &how, sizeof(how));
}

/* The trusted root may cross mounts. Relative components, including reopens, may not. */
static int
mpq_filesystem__directory(mpq_filesystem_result_s *r, int parent, const char *name, bool create)
{
    int fd = parent == AT_FDCWD ? open(name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)
                                : mpq_filesystem__open_child(parent, name);
    if (fd < 0 && create && errno == ENOENT) {
        if (mkdirat(parent, name, 0700) < 0 && errno != EEXIST) {
            mpq_filesystem__record_error(r, "create directory", MPQ_FS_POSIX, errno);
            return -1;
        }
        fd = mpq_filesystem__open_child(parent, name);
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
    mpq_filesystem__release(r, fd);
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

/* Parse one unsigned decimal field, leaving the cursor at its delimiter. */
static bool
mpq_filesystem__number(const char **cursor, uint64_t *value)
{
    const char *p = *cursor;
    uint64_t n = 0;
    if (*p < '0' || *p > '9') {
        return false;
    }
    do {
        unsigned digit = (unsigned)(*p++ - '0');
        if (n > (UINT64_MAX - digit) / 10) {
            return false;
        }
        n = n * 10 + digit;
    } while (*p >= '0' && *p <= '9');
    *value = n;
    *cursor = p;
    return true;
}

/* Validate complete mountinfo fields. Only the descriptor's mount can authorize output. */
static bool
mpq_filesystem__mount_record(char *line, const struct statx *root, bool *found, bool *allowed)
{
    const char *p = line;
    uint64_t id, parent, major, minor;
    if (!mpq_filesystem__number(&p, &id) || *p++ != ' ' || !mpq_filesystem__number(&p, &parent) ||
        *p++ != ' ' || !mpq_filesystem__number(&p, &major) || *p++ != ':' ||
        !mpq_filesystem__number(&p, &minor) || *p++ != ' ') {
        return false;
    }

    /* Kernel path fields escape whitespace. Skip optional tags up to the separator. */
    char *fields = line + (p - line);
    char *subroot = strsep(&fields, " ");
    char *mountpoint = strsep(&fields, " ");
    char *options = strsep(&fields, " ");
    if (!*subroot || mountpoint == NULL || mountpoint[0] != '/' || options == NULL || !*options) {
        return false;
    }
    char *tag;
    do {
        tag = strsep(&fields, " ");
        if (tag == NULL || !*tag) {
            return false;
        }
    } while (strcmp(tag, "-") != 0);

    char *type = strsep(&fields, " ");
    char *source = strsep(&fields, " ");
    if (type == NULL || !*type || source == NULL || !*source || fields == NULL || !*fields ||
        (strchr)(fields, ' ') != NULL) {
        return false;
    }
    if (id == root->stx_mnt_id) {
        if (*found || major != root->stx_dev_major || minor != root->stx_dev_minor) {
            return false;
        }

        /* Local directory-backed candidates have absolute mount roots. */
        if (subroot[0] != '/' && (!strcmp(type, "ext4") || !strcmp(type, "tmpfs"))) {
            return false;
        }
        *found = true;
        *allowed = (MPQ_FS_RELEASE_EXT4 && strcmp(type, "ext4") == 0) ||
                   (MPQ_FS_RELEASE_TMPFS && strcmp(type, "tmpfs") == 0);
    }
    return true;
}

/* Read every complete record, including after a hit to detect inconsistent duplicates. */
static void
mpq_filesystem__qualify(mpq_filesystem_result_s *r, int fd)
{
    struct statx root;
    if ((syscall)(SYS_statx, fd, "", AT_EMPTY_PATH, STATX_MNT_ID, &root) != 0) {
        mpq_filesystem__record_error(r, "inspect root mount", MPQ_FS_POSIX, errno);
        return;
    }
    if (!(root.stx_mask & STATX_MNT_ID)) {
        mpq_filesystem__record_error(r, "root mount ID unavailable", MPQ_FS_POLICY, ENOTSUP);
        return;
    }
    FILE *mounts = fopen("/proc/self/mountinfo", "re");
    if (mounts == NULL) {
        mpq_filesystem__record_error(r, "open mountinfo", MPQ_FS_POSIX, errno);
        return;
    }
    bool found = false, allowed = false;
    char *line = NULL;
    size_t capacity = 0;
    for (;;) {
        errno = 0;
        ssize_t length = getline(&line, &capacity, mounts);
        if (length < 0) {
            int error = errno;
            if (ferror(mounts) || !feof(mounts)) {
                mpq_filesystem__record_error(
                    r, "read mountinfo", MPQ_FS_POSIX, error ? error : EIO
                );
            }
            break;
        }
        if (!length || line[length - 1] != '\n' || (memchr)(line, '\0', (size_t)length) != NULL) {
            mpq_filesystem__record_error(r, "incomplete mountinfo record", MPQ_FS_POLICY, EINVAL);
            break;
        }
        line[length - 1] = '\0';
        if (!mpq_filesystem__mount_record(line, &root, &found, &allowed)) {
            mpq_filesystem__record_error(r, "inconsistent mountinfo", MPQ_FS_POLICY, EINVAL);
            break;
        }
    }
    free(line);
    if (!r->primary.operation && (!found || !allowed)) {
        mpq_filesystem__record_error(
            r, found ? "unsupported root filesystem" : "missing root mount", MPQ_FS_POLICY, ENOTSUP
        );
    }
    if (fclose(mounts)) {
        mpq_filesystem__record_error(r, "close mountinfo", MPQ_FS_POSIX, errno);
    }
    if (!r->primary.operation) {
        int probe = mpq_filesystem__directory(r, fd, ".", false);
        if (probe >= 0) {
            mpq_filesystem__release(r, probe);
        }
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
        mpq_filesystem__qualify(&r, fd);
        if (r.primary.operation) {
            mpq_filesystem__release(&r, fd);
            return r;
        }
        *result = malloc(sizeof(**result));
        if (*result == NULL) {
            mpq_filesystem__record_error(&r, "allocate root", MPQ_FS_POSIX, errno);
            mpq_filesystem__release(&r, fd);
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
        mpq_filesystem__release(&r, root->fd);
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
            mpq_filesystem__release(r, *owned);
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
    mpq_filesystem__release(r, fd);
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
        r->residue = MPQ_FS_PRESENT;
        r->phase = MPQ_FS_TEMPORARY;
        FILE *stream = fdopen(fd, "wb");
        if (stream == NULL) {
            mpq_filesystem__record_error(r, "attach stream", MPQ_FS_POSIX, errno);
            mpq_filesystem__release(r, fd);
        }
        return stream;
    }
    mpq_filesystem__record_error(r, "temporary collisions", MPQ_FS_POSIX, EEXIST);
    return NULL;
}

/* Retain the completed leaf after a successful link, including on cleanup failure. */
static void
mpq_filesystem__publish_relative(
    mpq_filesystem_result_s *r, const mpq_filesystem_root_s *root, char *normalized,
    mpq_filesystem_writer writer, void *context
)
{
    int owned = -1;
    char *leaf = mpq_filesystem__walk(r, root->fd, normalized, &owned);
    int parent = owned < 0 ? root->fd : owned;
    FILE *stream = leaf == NULL ? NULL : mpq_filesystem__temporary(r, parent, leaf);
    if (stream != NULL) {
        mpq_filesystem__finish_output(r, stream, writer, context);
        if (r->phase == MPQ_FS_CLOSED) {
            if (linkat(parent, r->temporary, parent, leaf, 0) < 0) {
                mpq_filesystem__record_error(r, "publish", MPQ_FS_POSIX, errno);
            } else {
                r->phase = MPQ_FS_PUBLISHED;
            }
        }
    }
    if (r->residue == MPQ_FS_PRESENT) {
        if (unlinkat(parent, r->temporary, 0) == 0) {
            r->residue = MPQ_FS_NONE;
        } else {
            int error = errno;

            /*
             * Absence is conclusive. Treat I/O or interrupted cleanup as
             * uncertain, even when the publication itself succeeded.
             */
            if (error == ENOENT)
                r->residue = MPQ_FS_NONE;
            else if (error == EIO || error == EINTR)
                r->residue = MPQ_FS_UNCERTAIN;
            mpq_filesystem__record_error(r, "remove temporary", MPQ_FS_POSIX, error);
        }
    }
    if (owned >= 0) {
        mpq_filesystem__release(r, owned);
    }
}

/*
 * Validate the raw archive spelling before filesystem work. The platform
 * borrows the normalized allocation until its resource cleanup completes.
 */
mpq_filesystem_result_s
mpq_filesystem__publish(
    const mpq_filesystem_root_s *root, const unsigned char *name, size_t length,
    mpq_filesystem_writer writer, void *context
)
{
    mpq_filesystem_result_s r = { 0 };
    char *normalized;
    r.path_status = mpq_path__normalize(name, length, &normalized);
    if (r.path_status != MPQ_PATH_OK) {
        mpq_filesystem__record_error(&r, "normalize", MPQ_FS_POLICY, (uint32_t)r.path_status);
        return r;
    }
    mpq_filesystem__publish_relative(&r, root, normalized, writer, context);
    free(normalized);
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
    const mpq_filesystem_root_s *root, const unsigned char *name, size_t length,
    mpq_filesystem_writer writer, void *context
)
{
    (void)root;
    (void)name;
    (void)length;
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
