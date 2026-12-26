#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>

#include "vr/vr_fs.h"
#include "../fs_internal.h"
#include "../internal.h"

struct vr_file {
    SceUID fd;
};

vr_result vr_file_open(const char *path, vr_file **out)
{
    char full[VR_MAX_PATH];
    vr_file *file;
    SceUID fd;
    vr_result result;
    int locked;
    int n;

    if (!out || !vr__path_is_safe(path))
        return VR_ERR_INVALID_ARG;
    n = snprintf(full, sizeof(full), "%s/%s", vr__data_root(), path);
    if (n < 0 || (size_t)n >= sizeof(full))
        return VR_ERR_INVALID_ARG;
    result = vr__fs_open_begin(path, &locked);
    fd = result == VR_OK ? sceIoOpen(full, SCE_O_RDONLY, 0) : -1;
    vr__fs_open_end(locked);
    if (result != VR_OK)
        return result;
    if (fd < 0)
        return VR_ERR_NOT_FOUND;
    file = malloc(sizeof(*file));
    if (!file) {
        sceIoClose(fd);
        return VR_ERR_NO_MEMORY;
    }
    file->fd = fd;
    *out = file;
    return VR_OK;
}

void vr_file_close(vr_file *file)
{
    if (!file)
        return;
    sceIoClose(file->fd);
    free(file);
}

vr_result vr_file_read(vr_file *file, void *buf, size_t size, size_t *bytes_read)
{
    /* sceIoRead takes a 32-bit size; read in bounded chunks. */
    const size_t max_chunk = 1u << 30;
    unsigned char *dst = buf;
    size_t total = 0;
    vr_result result = VR_OK;

    if (!file || (!buf && size))
        return VR_ERR_INVALID_ARG;
    while (total < size) {
        size_t want = size - total;
        int got;

        if (want > max_chunk)
            want = max_chunk;
        got = sceIoRead(file->fd, dst + total, (SceSize)want);
        if (got < 0) {
            result = VR_ERR_IO;
            break;
        }
        if (got == 0)
            break; /* end of file */
        total += (size_t)got;
    }
    if (bytes_read)
        *bytes_read = total;
    return result;
}

vr_result vr_file_seek(vr_file *file, int64_t offset, vr_seek_origin origin)
{
    static const int whence[] = { SCE_SEEK_SET, SCE_SEEK_CUR, SCE_SEEK_END };

    if (!file || (unsigned)origin > VR_SEEK_END)
        return VR_ERR_INVALID_ARG;
    return sceIoLseek(file->fd, (SceOff)offset, whence[origin]) >= 0 ? VR_OK : VR_ERR_IO;
}

int64_t vr_file_tell(vr_file *file)
{
    SceOff pos;

    if (!file)
        return -1;
    pos = sceIoLseek(file->fd, 0, SCE_SEEK_CUR);
    return pos < 0 ? -1 : (int64_t)pos;
}

int64_t vr_file_size(vr_file *file)
{
    SceOff pos, end;

    if (!file)
        return -1;
    pos = sceIoLseek(file->fd, 0, SCE_SEEK_CUR);
    if (pos < 0)
        return -1;
    end = sceIoLseek(file->fd, 0, SCE_SEEK_END);
    sceIoLseek(file->fd, pos, SCE_SEEK_SET);
    return end < 0 ? -1 : (int64_t)end;
}

/* --- primitives for fs_write.c ------------------------------------------
 *
 * The Vita's filesystems have no symbolic links that an application can
 * create, so these use plain paths. */

/* sceIo errors carry an errno value in their low byte. */
#define VR_SCE_ENOENT  ((int)0x80010002)
#define VR_SCE_ENOTDIR ((int)0x80010014)

/* out has VR_MAX_PATH bytes; "" is the data root itself. */
static int full_path(const char *rel, char *out)
{
    int n = snprintf(out, VR_MAX_PATH, "%s%s%s", vr__data_root(), *rel ? "/" : "", rel);

    return n >= 0 && n < VR_MAX_PATH;
}

vr_result vr__io_stat(const char *rel, vr__fs_kind *kind)
{
    char full[VR_MAX_PATH];
    SceIoStat st;
    int error;

    *kind = VR__FS_MISSING;
    if (!full_path(rel, full))
        return VR_ERR_INVALID_ARG;
    memset(&st, 0, sizeof(st));
    error = sceIoGetstat(full, &st);
    if (error < 0)
        return error == VR_SCE_ENOENT || error == VR_SCE_ENOTDIR ? VR_OK : VR_ERR_IO;
    *kind = SCE_S_ISDIR(st.st_mode)   ? VR__FS_DIR
            : SCE_S_ISLNK(st.st_mode) ? VR__FS_OTHER
                                      : VR__FS_FILE;
    return VR_OK;
}

vr_result vr__io_mkdir(const char *rel)
{
    char full[VR_MAX_PATH];

    if (!full_path(rel, full))
        return VR_ERR_INVALID_ARG;
    return sceIoMkdir(full, 0777) < 0 ? VR_ERR_IO : VR_OK;
}

vr_result vr__io_rename(const char *from, const char *to)
{
    char full_from[VR_MAX_PATH];
    char full_to[VR_MAX_PATH];

    if (!full_path(from, full_from) || !full_path(to, full_to))
        return VR_ERR_INVALID_ARG;
    return sceIoRename(full_from, full_to) < 0 ? VR_ERR_IO : VR_OK;
}

vr_result vr__io_remove(const char *rel)
{
    char full[VR_MAX_PATH];

    if (!full_path(rel, full))
        return VR_ERR_INVALID_ARG;
    return sceIoRemove(full) < 0 ? VR_ERR_IO : VR_OK;
}

/* What sceIoRmdir returns for a folder that is not empty is not documented,
 * so every failure is VR_ERR_IO and fs_write.c looks before calling. */
vr_result vr__io_rmdir(const char *rel)
{
    char full[VR_MAX_PATH];

    if (!full_path(rel, full))
        return VR_ERR_INVALID_ARG;
    return sceIoRmdir(full) < 0 ? VR_ERR_IO : VR_OK;
}

void vr__io_commit(const char *rel)
{
    char full[VR_MAX_PATH];
    char *colon;

    /* sceIoSync takes a device such as "ux0:". */
    if (!full_path(rel, full))
        return;
    colon = strchr(full, ':');
    if (!colon)
        return;
    colon[1] = '\0';
    (void)sceIoSync(full, 0);
}

static int open_rel(const char *rel, int flags)
{
    char full[VR_MAX_PATH];

    return full_path(rel, full) ? sceIoOpen(full, flags, 0666) : -1;
}

int vr__io_create(const char *rel)
{
    return open_rel(rel, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC);
}

int vr__io_open_read(const char *rel)
{
    return open_rel(rel, SCE_O_RDONLY);
}

int vr__io_write(int fd, const void *data, size_t size)
{
    const unsigned char *p = data;

    while (size) {
        int n = sceIoWrite(fd, p, (SceSize)(size < (1u << 30) ? size : (1u << 30)));

        if (n <= 0)
            return -1;
        p += n;
        size -= (size_t)n;
    }
    return 0;
}

long vr__io_read(int fd, void *buf, size_t size)
{
    return (long)sceIoRead(fd, buf, (SceSize)size);
}

int vr__io_sync(int fd)
{
    return sceIoSyncByFd(fd, 0) < 0 ? -1 : 0;
}

int vr__io_close(int fd)
{
    return sceIoClose(fd) < 0 ? -1 : 0;
}

vr_result vr__io_list(const char *rel, vr__fs_emit emit, void *ctx)
{
    char full[VR_MAX_PATH];
    vr_result result = VR_OK;
    SceUID dir;

    if (!full_path(rel, full))
        return VR_ERR_INVALID_ARG;
    dir = sceIoDopen(full);
    if (dir < 0)
        return VR_ERR_NOT_FOUND;
    while (result == VR_OK) {
        SceIoDirent entry;
        int got;

        memset(&entry, 0, sizeof(entry));
        got = sceIoDread(dir, &entry);
        if (got == 0)
            break;
        if (got < 0) {
            result = VR_ERR_IO;
            break;
        }
        if (!strcmp(entry.d_name, ".") || !strcmp(entry.d_name, ".."))
            continue;
        result = emit(ctx, entry.d_name, SCE_S_ISDIR(entry.d_stat.st_mode),
                      (uint64_t)entry.d_stat.st_size);
    }
    sceIoDclose(dir);
    return result;
}
