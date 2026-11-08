#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE 200809L

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "vr/vr_fs.h"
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
    int n;

    if (!out || !vr__path_is_safe(path))
        return VR_ERR_INVALID_ARG;
    n = snprintf(full, sizeof(full), "%s/%s", vr__data_root(), path);
    if (n < 0 || (size_t)n >= sizeof(full))
        return VR_ERR_INVALID_ARG;

    fp = fopen(full, "rb");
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
