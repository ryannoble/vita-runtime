#ifndef VR_FS_H
#define VR_FS_H

#include <stddef.h>
#include <stdint.h>

#include "vr_platform.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Paths are relative to the data root given to vr_platform_init and use '/'.
 * Absolute paths, ".." components, backslashes and ':' are rejected.
 *
 * Nothing is writable until vr_fs_set_writable_dir names one folder; see the
 * "Writing" section below. */

typedef struct vr_file vr_file;

typedef enum { VR_SEEK_SET, VR_SEEK_CUR, VR_SEEK_END } vr_seek_origin;

vr_result vr_file_open(const char *path, vr_file **out);
void      vr_file_close(vr_file *file);
vr_result vr_file_read(vr_file *file, void *buf, size_t size, size_t *bytes_read);
vr_result vr_file_seek(vr_file *file, int64_t offset, vr_seek_origin origin);
int64_t   vr_file_tell(vr_file *file);
int64_t   vr_file_size(vr_file *file);

/* --- Writing -------------------------------------------------------------
 *
 * The functions that change storage work only strictly inside the writable
 * folder. Everything else under the data root, such as user-supplied data,
 * stays read-only. They return:
 *
 *   VR_ERR_UNSUPPORTED  no writable folder is set
 *   VR_ERR_INVALID_ARG  the path is unsafe, not strictly inside the writable
 *                       folder, over-long, or goes through a symbolic link;
 *                       or it names the wrong kind of entry (a folder where a
 *                       file is needed, or the reverse)
 *   VR_ERR_IO           storage is full or an operation failed; an existing
 *                       file keeps its old contents
 *
 * Paths that are written must additionally have no "." or empty components,
 * no component ending in '.' or ' ', no component longer than 248 bytes, and
 * no component ending in ".vr-tmp" or ".vr-bak" (any letter case). Those two
 * suffixes name internal files. The writable folder prefix is compared case
 * sensitively.
 *
 * Interrupted writes: an application that is killed or loses power during a
 * write finds the complete old or the complete new file, never a truncated
 * one. Recovery happens when the file is next opened, written, deleted or
 * listed, or its folder deleted, while the writable folder is set, so set it
 * before reading save files. This is tested on the host by simulating every
 * interruption point; it has not been tested with real power loss on
 * hardware.
 *
 * Close read handles on a file before writing or deleting it. On the host a
 * handle that stays open keeps reading the old contents; what it sees on the
 * Vita, and whether the change then succeeds there, is untested.
 *
 * Calls that touch the writable folder are serialised internally. Set the
 * writable folder before other threads start using vr_fs. */

/* Names the writable folder, relative to the data root (for example "save").
 * It follows the rules for written paths, and is created when first needed.
 * NULL turns writing off. A rejected value leaves the setting unchanged.
 * vr_platform_init and vr_platform_shutdown also turn writing off. */
vr_result vr_fs_set_writable_dir(const char *dir);

/* Creates or replaces a file, creating missing parent folders. data may be
 * NULL if size is 0. */
vr_result vr_file_write_all(const char *path, const void *data, size_t size);

/* Like vr_file_write_all, but keeps the old contents and adds data after
 * them; a missing file is created. It has the same interruption guarantee,
 * which it gets by rewriting the whole file: the cost grows with the file's
 * size. */
vr_result vr_file_append(const char *path, const void *data, size_t size);

/* Deletes a file (not a folder). VR_ERR_NOT_FOUND if there is none. */
vr_result vr_file_delete(const char *path);

/* Creates a folder and any missing parents. VR_OK if it already exists. */
vr_result vr_dir_create(const char *path);

/* Deletes one empty folder; it is never recursive, and the writable folder
 * itself cannot be deleted. Interrupted writes inside the folder are
 * recovered first: a restored file counts as contents, a discarded temporary
 * file does not. VR_ERR_NOT_FOUND if there is no such folder.
 * VR_ERR_INVALID_ARG if the folder has anything in it (it is then kept, with
 * its contents), or if path is a file. VR_ERR_NO_MEMORY is possible, as the
 * contents are listed first. */
vr_result vr_dir_delete(const char *path);

/* --- Listing ------------------------------------------------------------- */

typedef struct {
    const char *name; /* without the folder; valid only during the callback */
    uint64_t size;    /* bytes; 0 for folders */
    int is_dir;
} vr_dir_entry;

/* Return 0 to continue, nonzero to stop. */
typedef int (*vr_dir_callback)(const vr_dir_entry *entry, void *user);

/* Calls callback once for each file and folder in path, in no particular
 * order. Works anywhere under the data root ("." is the root itself), with or
 * without a writable folder. Internal files are not reported. Stopping early
 * still returns VR_OK. VR_ERR_NOT_FOUND if path is not an existing folder.
 * The callback may call other vr_fs functions; changes it makes do not affect
 * the running listing. */
vr_result vr_dir_list(const char *path, vr_dir_callback callback, void *user);

#ifdef __cplusplus
}
#endif

#endif
