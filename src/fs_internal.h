#ifndef VR_FS_INTERNAL_H
#define VR_FS_INTERNAL_H

/* Split between the shared write support (fs_write.c) and each backend's
 * fs.c; not part of the public API. */

#include <stddef.h>
#include <stdint.h>

#include "vr/vr_platform.h"

/* --- implemented by each backend ----------------------------------------
 *
 * "rel" is a path below the data root without ".", ".." or empty components.
 * Except for vr__io_list, no function follows a symbolic link in any
 * component of rel. */

typedef enum {
    VR__FS_MISSING,
    VR__FS_FILE,
    VR__FS_DIR,
    VR__FS_OTHER /* symbolic link or special file */
} vr__fs_kind;

/* A missing entry is VR_OK with VR__FS_MISSING. */
vr_result vr__io_stat(const char *rel, vr__fs_kind *kind);
vr_result vr__io_mkdir(const char *rel);
/* Fails if "to" exists: the Vita cannot replace a file by renaming, so no
 * backend may, and the shared code never relies on it. */
vr_result vr__io_rename(const char *from, const char *to);
vr_result vr__io_remove(const char *rel); /* files only */
/* For a folder the caller has found empty; not every backend's OS call is
 * known to refuse one that is not. VR_ERR_INVALID_ARG if it does refuse. */
vr_result vr__io_rmdir(const char *rel);
/* Best effort: push the folder change that affected rel to storage. */
void vr__io_commit(const char *rel);

/* Handles are >= 0; a negative value is a failure. */
int  vr__io_create(const char *rel); /* new or truncated, write only */
int  vr__io_open_read(const char *rel);
int  vr__io_write(int fd, const void *data, size_t size); /* 0 if all written */
long vr__io_read(int fd, void *buf, size_t size);         /* 0 at end of file */
int  vr__io_sync(int fd);
int  vr__io_close(int fd);

/* Calls emit for every entry of a folder ("" is the data root) until it
 * returns something other than VR_OK, which is then returned. */
typedef vr_result (*vr__fs_emit)(void *ctx, const char *name, int is_dir, uint64_t size);
vr_result vr__io_list(const char *rel, vr__fs_emit emit, void *ctx);

/* --- implemented by fs_write.c ------------------------------------------ */

/* Turns writing off. */
void vr__fs_reset(void);

/* vr_file_open calls these around the backend's own open. For a path in the
 * writable folder, begin finishes recovery of an interrupted write and keeps
 * writers out until end, so the open cannot fall between the two renames of a
 * replacement. It fails only if the file exists as a backup and cannot be
 * restored. Always pair the calls, passing *locked through. */
vr_result vr__fs_open_begin(const char *path, int *locked);
void      vr__fs_open_end(int locked);

/* --- test hook ---------------------------------------------------------- */

typedef enum {
    VR__FS_STEP_TEMP_CREATED, /* temporary file exists and is empty */
    VR__FS_STEP_TEMP_PARTIAL, /* temporary file holds part of the data */
    VR__FS_STEP_TEMP_SYNCED,  /* temporary file is complete and closed */
    VR__FS_STEP_OLD_MOVED,    /* old file renamed to the backup name */
    VR__FS_STEP_NEW_IN_PLACE, /* new file has its name, backup still exists */
    VR__FS_STEP_RESTORED      /* recovery renamed the backup back */
} vr__fs_step;

typedef enum {
    VR__FS_CONTINUE,
    VR__FS_CRASH, /* stop at once without cleaning up, like a power loss */
    VR__FS_FAIL   /* behave as if the next operation failed */
} vr__fs_action;

/* NULL outside tests. Must not call back into vr_fs. */
extern vr__fs_action (*vr__fs_test_hook)(vr__fs_step step);

#endif
