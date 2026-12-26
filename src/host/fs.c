#define _FILE_OFFSET_BITS 64
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE /* O_NOFOLLOW and O_DIRECTORY on macOS */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "vr/vr_fs.h"
#include "../fs_internal.h"
#include "../internal.h"

struct vr_file {
    FILE *fp;
};

/* Confirms resolved_path (already realpath()-resolved) is real_root itself
 * or a descendant of it, rejecting a symlink inside the root that points
 * outside it. */
static int vr__path_within_root(const char *resolved_path, const char *real_root)
{
    size_t root_len = strlen(real_root);

    if (strncmp(resolved_path, real_root, root_len) != 0)
        return 0;
    return resolved_path[root_len] == '\0' || resolved_path[root_len] == '/';
}

vr_result vr_file_open(const char *path, vr_file **out)
{
    char full[VR_MAX_PATH];
    char real_path[PATH_MAX];
    char real_root[PATH_MAX];
    vr_file *file;
    FILE *fp;
    struct stat st;
    vr_result result;
    int locked;
    int n;

    if (!out || !vr__path_is_safe(path))
        return VR_ERR_INVALID_ARG;
    n = snprintf(full, sizeof(full), "%s/%s", vr__data_root(), path);
    if (n < 0 || (size_t)n >= sizeof(full))
        return VR_ERR_INVALID_ARG;
    result = vr__fs_open_begin(path, &locked);
    fp = result == VR_OK ? fopen(full, "rb") : NULL;
    vr__fs_open_end(locked);
    if (result != VR_OK)
        return result;
    if (!fp)
        return VR_ERR_NOT_FOUND;
    if (fstat(fileno(fp), &st) != 0 || !S_ISREG(st.st_mode)) {
        fclose(fp);
        return VR_ERR_NOT_FOUND;
    }
    if (!realpath(full, real_path) || !realpath(vr__data_root(), real_root)) {
        fclose(fp);
        return VR_ERR_NOT_FOUND;
    }
    if (!vr__path_within_root(real_path, real_root)) {
        fclose(fp);
        return VR_ERR_INVALID_ARG;
    }
    file = malloc(sizeof(*file));
    if (!file) {
        fclose(fp);
        return VR_ERR_NO_MEMORY;
    }
    file->fp = fp;
    *out = file;
    return VR_OK;
}

void vr_file_close(vr_file *file)
{
    if (!file)
        return;
    fclose(file->fp);
    free(file);
}

vr_result vr_file_read(vr_file *file, void *buf, size_t size, size_t *bytes_read)
{
    size_t n;

    if (!file || (!buf && size))
        return VR_ERR_INVALID_ARG;
    n = fread(buf, 1, size, file->fp);
    if (bytes_read)
        *bytes_read = n;
    return (n < size && ferror(file->fp)) ? VR_ERR_IO : VR_OK;
}

vr_result vr_file_seek(vr_file *file, int64_t offset, vr_seek_origin origin)
{
    static const int whence[] = { SEEK_SET, SEEK_CUR, SEEK_END };

    if (!file || (unsigned)origin > VR_SEEK_END)
        return VR_ERR_INVALID_ARG;
    return fseeko(file->fp, (off_t)offset, whence[origin]) == 0 ? VR_OK : VR_ERR_IO;
}

int64_t vr_file_tell(vr_file *file)
{
    return file ? (int64_t)ftello(file->fp) : -1;
}

int64_t vr_file_size(vr_file *file)
{
    off_t pos, end;

    if (!file)
        return -1;
    pos = ftello(file->fp);
    if (fseeko(file->fp, 0, SEEK_END) != 0)
        return -1;
    end = ftello(file->fp);
    fseeko(file->fp, pos, SEEK_SET);
    return (int64_t)end;
}

/* --- primitives for fs_write.c ------------------------------------------ */

/* Opens the folder holding rel's last component, one component at a time and
 * without following symbolic links, so nothing can redirect a change outside
 * the data root (which itself may be a link). Returns the descriptor and sets
 * *leaf, or returns -1: VR_OK in *result means a folder is missing. */
static int open_parent(const char *rel, const char **leaf, vr_result *result)
{
    char name[VR_MAX_PATH];
    const char *slash;
    int dir = open(vr__data_root(), O_RDONLY | O_DIRECTORY);

    *result = VR_OK;
    if (dir < 0) {
        if (errno != ENOENT)
            *result = VR_ERR_IO;
        return -1;
    }
    while ((slash = strchr(rel, '/')) != NULL) {
        size_t len = (size_t)(slash - rel);
        int next;

        if (len >= sizeof(name)) {
            *result = VR_ERR_INVALID_ARG;
            close(dir);
            return -1;
        }
        memcpy(name, rel, len);
        name[len] = '\0';
        next = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        if (next < 0) {
            int error = errno;
            struct stat st;

            if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode))
                *result = VR_ERR_INVALID_ARG;
            else if (error != ENOENT && error != ENOTDIR)
                *result = VR_ERR_IO;
            close(dir);
            return -1;
        }
        close(dir);
        dir = next;
        rel = slash + 1;
    }
    *leaf = rel;
    return dir;
}

vr_result vr__io_stat(const char *rel, vr__fs_kind *kind)
{
    const char *leaf;
    vr_result result;
    struct stat st;
    int dir = open_parent(rel, &leaf, &result);

    *kind = VR__FS_MISSING;
    if (dir < 0)
        return result;
    if (fstatat(dir, leaf, &st, AT_SYMLINK_NOFOLLOW) == 0)
        *kind = S_ISREG(st.st_mode)   ? VR__FS_FILE
                : S_ISDIR(st.st_mode) ? VR__FS_DIR
                                      : VR__FS_OTHER;
    else if (errno != ENOENT)
        result = VR_ERR_IO;
    close(dir);
    return result;
}

vr_result vr__io_mkdir(const char *rel)
{
    const char *leaf;
    vr_result result;
    int dir = open_parent(rel, &leaf, &result);

    if (dir < 0)
        return result != VR_OK ? result : VR_ERR_IO;
    if (mkdirat(dir, leaf, 0777) != 0 && errno != EEXIST)
        result = VR_ERR_IO;
    close(dir);
    return result;
}

vr_result vr__io_rename(const char *from, const char *to)
{
    const char *from_leaf, *to_leaf;
    vr_result result;
    struct stat st;
    int from_dir, to_dir;

    from_dir = open_parent(from, &from_leaf, &result);
    if (from_dir < 0)
        return result != VR_OK ? result : VR_ERR_IO;
    to_dir = open_parent(to, &to_leaf, &result);
    if (to_dir < 0) {
        close(from_dir);
        return result != VR_OK ? result : VR_ERR_IO;
    }
    /* Refuse to replace, like sceIoRename, so that tests on the host cannot
     * pass by relying on the POSIX behaviour. */
    if (fstatat(to_dir, to_leaf, &st, AT_SYMLINK_NOFOLLOW) == 0 ||
        renameat(from_dir, from_leaf, to_dir, to_leaf) != 0)
        result = VR_ERR_IO;
    close(from_dir);
    close(to_dir);
    return result;
}

vr_result vr__io_remove(const char *rel)
{
    const char *leaf;
    vr_result result;
    int dir = open_parent(rel, &leaf, &result);

    if (dir < 0)
        return result != VR_OK ? result : VR_ERR_IO;
    if (unlinkat(dir, leaf, 0) != 0)
        result = VR_ERR_IO;
    close(dir);
    return result;
}

vr_result vr__io_rmdir(const char *rel)
{
    const char *leaf;
    vr_result result;
    int dir = open_parent(rel, &leaf, &result);

    if (dir < 0)
        return result != VR_OK ? result : VR_ERR_IO;
    if (unlinkat(dir, leaf, AT_REMOVEDIR) != 0)
        result = errno == ENOTEMPTY || errno == EEXIST ? VR_ERR_INVALID_ARG : VR_ERR_IO;
    close(dir);
    return result;
}

void vr__io_commit(const char *rel)
{
    const char *leaf;
    vr_result result;
    int dir = open_parent(rel, &leaf, &result);

    if (dir < 0)
        return;
    (void)fsync(dir); /* not supported everywhere */
    close(dir);
}

static int open_leaf(const char *rel, int flags)
{
    const char *leaf;
    vr_result result;
    int dir = open_parent(rel, &leaf, &result);
    int fd;

    if (dir < 0)
        return -1;
    fd = openat(dir, leaf, flags | O_NOFOLLOW, 0666);
    close(dir);
    return fd;
}

int vr__io_create(const char *rel)
{
    return open_leaf(rel, O_WRONLY | O_CREAT | O_EXCL);
}

int vr__io_open_read(const char *rel)
{
    return open_leaf(rel, O_RDONLY);
}

int vr__io_write(int fd, const void *data, size_t size)
{
    const unsigned char *p = data;

    while (size) {
        ssize_t n = write(fd, p, size < (1u << 30) ? size : (1u << 30));

        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        p += n;
        size -= (size_t)n;
    }
    return 0;
}

long vr__io_read(int fd, void *buf, size_t size)
{
    ssize_t n;

    do
        n = read(fd, buf, size);
    while (n < 0 && errno == EINTR);
    return (long)n;
}

int vr__io_sync(int fd)
{
    return fsync(fd);
}

int vr__io_close(int fd)
{
    return close(fd);
}

/* Read-only, so links are followed like vr_file_open does: only while they
 * stay inside the data root. */
vr_result vr__io_list(const char *rel, vr__fs_emit emit, void *ctx)
{
    char full[VR_MAX_PATH];
    char child[PATH_MAX];
    char real_path[PATH_MAX];
    char real_target[PATH_MAX];
    char real_root[PATH_MAX];
    vr_result result = VR_OK;
    DIR *dir;
    int n;

    n = snprintf(full, sizeof(full), "%s%s%s", vr__data_root(), *rel ? "/" : "", rel);
    if (n < 0 || (size_t)n >= sizeof(full))
        return VR_ERR_INVALID_ARG;
    if (!realpath(full, real_path) || !realpath(vr__data_root(), real_root))
        return VR_ERR_NOT_FOUND;
    if (!vr__path_within_root(real_path, real_root))
        return VR_ERR_INVALID_ARG;
    dir = opendir(real_path);
    if (!dir)
        return errno == ENOENT || errno == ENOTDIR ? VR_ERR_NOT_FOUND : VR_ERR_IO;

    while (result == VR_OK) {
        struct dirent *entry;
        struct stat st;

        errno = 0;
        entry = readdir(dir);
        if (!entry) {
            if (errno)
                result = VR_ERR_IO;
            break;
        }
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
            continue;
        if (fstatat(dirfd(dir), entry->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0)
            continue; /* removed meanwhile */
        if (S_ISLNK(st.st_mode)) {
            n = snprintf(child, sizeof(child), "%s/%s", real_path, entry->d_name);
            if (n < 0 || (size_t)n >= sizeof(child) || !realpath(child, real_target) ||
                !vr__path_within_root(real_target, real_root) ||
                stat(real_target, &st) != 0)
                continue;
        }
        if (S_ISREG(st.st_mode) || S_ISDIR(st.st_mode))
            result = emit(ctx, entry->d_name, S_ISDIR(st.st_mode), (uint64_t)st.st_size);
    }
    closedir(dir);
    return result;
}
