/* Write support for vr_fs, shared by all backends: path rules, the replace
 * sequence, recovery after an interruption, and folder listing.
 *
 * A file is replaced in these steps, where T is the target, N is T.vr-tmp and
 * B is T.vr-bak:
 *
 *   1. write N and flush it to storage
 *   2. rename T to B       (skipped if T does not exist)
 *   3. rename N to T
 *   4. remove B
 *
 * The rename never has to replace a file. recover() undoes or finishes an
 * interrupted sequence:
 *
 *   B exists, T missing   stopped between 2 and 3: rename B back to T
 *   B and T exist         stopped between 3 and 4: remove B
 *   N exists              never trusted (it may be incomplete): remove N */

#include <stdlib.h>
#include <string.h>

#include "vr/vr_fs.h"
#include "fs_internal.h"
#include "internal.h"

#define SUFFIX_TMP ".vr-tmp"
#define SUFFIX_BAK ".vr-bak"
#define SUFFIX_LEN 7
#define MAX_NAME   (255 - SUFFIX_LEN) /* leaves room for the suffixes */
#define COPY_CHUNK (16u * 1024u)

vr__fs_action (*vr__fs_test_hook)(vr__fs_step step);

static char g_writable[VR_MAX_PATH]; /* empty: nothing is writable */
static volatile int g_lock;

/* Serialises everything that may rename or remove, so that one thread's
 * recovery cannot mistake another thread's write for an interrupted one. */
static void fs_lock(void)
{
    while (__sync_lock_test_and_set(&g_lock, 1))
        vr_sleep_us(500);
}

static void fs_unlock(void)
{
    __sync_lock_release(&g_lock);
}

static vr__fs_action step(vr__fs_step at)
{
    return vr__fs_test_hook ? vr__fs_test_hook(at) : VR__FS_CONTINUE;
}

/* --- paths -------------------------------------------------------------- */

/* Case-insensitive, as the filesystems this runs on may be. */
static int has_suffix(const char *name, size_t len, const char *suffix)
{
    size_t i;

    if (len < SUFFIX_LEN)
        return 0;
    for (i = 0; i < SUFFIX_LEN; i++) {
        char c = name[len - SUFFIX_LEN + i];

        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        if (c != suffix[i])
            return 0;
    }
    return 1;
}

static int is_internal_name(const char *name, size_t len)
{
    return has_suffix(name, len, SUFFIX_TMP) || has_suffix(name, len, SUFFIX_BAK);
}

/* Whether "<root>/<rel><suffix>" fits in a path buffer. */
static int fits(const char *rel)
{
    return strlen(vr__data_root()) + 1 + strlen(rel) + SUFFIX_LEN < VR_MAX_PATH;
}

/* The rules for anything that is written, on top of vr__path_is_safe: no "."
 * or empty components, no trailing dot or space (FAT drops them, which would
 * alias another name), no internal names, no over-long names. */
static int path_is_strict(const char *path)
{
    const char *p = path;

    if (!vr__path_is_safe(path) || !fits(path))
        return 0;
    for (;;) {
        const char *end = strchr(p, '/');
        size_t len = end ? (size_t)(end - p) : strlen(p);

        if (len == 0 || len > MAX_NAME || p[len - 1] == '.' || p[len - 1] == ' ' ||
            is_internal_name(p, len))
            return 0;
        if (!end)
            return 1;
        p = end + 1;
    }
}

/* Drops "." and empty components of a safe path. out has VR_MAX_PATH bytes. */
static int normalize(const char *path, char *out)
{
    const char *p = path;
    size_t used = 0;

    if (!vr__path_is_safe(path) || !fits(path))
        return 0;
    while (*p) {
        size_t len = strcspn(p, "/");

        if (len && !(len == 1 && p[0] == '.')) {
            if (used)
                out[used++] = '/';
            memcpy(out + used, p, len);
            used += len;
        }
        p += len;
        if (*p == '/')
            p++;
    }
    out[used] = '\0';
    return 1;
}

static int inside_writable(const char *rel)
{
    size_t n = strlen(g_writable);

    return n && !strncmp(rel, g_writable, n) && rel[n] == '/';
}

static vr_result check_target(const char *path)
{
    if (!g_writable[0])
        return VR_ERR_UNSUPPORTED;
    if (!path_is_strict(path) || !inside_writable(path))
        return VR_ERR_INVALID_ARG;
    return VR_OK;
}

/* out has VR_MAX_PATH bytes; fits() has already been checked. */
static void side_path(char *out, const char *rel, const char *suffix)
{
    size_t len = strlen(rel);

    memcpy(out, rel, len);
    memcpy(out + len, suffix, SUFFIX_LEN + 1);
}

vr_result vr_fs_set_writable_dir(const char *dir)
{
    vr_result result = VR_OK;

    fs_lock();
    if (!dir)
        g_writable[0] = '\0';
    else if (path_is_strict(dir))
        memcpy(g_writable, dir, strlen(dir) + 1);
    else
        result = VR_ERR_INVALID_ARG;
    fs_unlock();
    return result;
}

void vr__fs_reset(void)
{
    vr_fs_set_writable_dir(NULL);
}

/* --- recovery and folders ----------------------------------------------- */

static vr_result recover(const char *rel)
{
    char tmp[VR_MAX_PATH], bak[VR_MAX_PATH];
    vr__fs_kind target, backup, temp;
    vr_result result;

    side_path(tmp, rel, SUFFIX_TMP);
    side_path(bak, rel, SUFFIX_BAK);

    result = vr__io_stat(bak, &backup);
    if (result != VR_OK)
        return result;
    if (backup != VR__FS_MISSING) {
        result = vr__io_stat(rel, &target);
        if (result != VR_OK)
            return result;
        if (target == VR__FS_MISSING && backup == VR__FS_FILE) {
            result = vr__io_rename(bak, rel);
            if (result != VR_OK)
                return result;
            vr__io_commit(rel);
            if (step(VR__FS_STEP_RESTORED) != VR__FS_CONTINUE)
                return VR_ERR_IO;
        } else if (target == VR__FS_FILE || backup == VR__FS_OTHER) {
            result = vr__io_remove(bak);
            if (result != VR_OK)
                return result;
        }
    }

    result = vr__io_stat(tmp, &temp);
    if (result != VR_OK)
        return result;
    return temp == VR__FS_MISSING ? VR_OK : vr__io_remove(tmp);
}

/* Confirms that rel is a real folder, creating it if asked to. */
static vr_result check_dir(const char *rel, int create)
{
    vr__fs_kind kind;
    vr_result result = vr__io_stat(rel, &kind);

    /* A file waiting to be restored must not be mistaken for a free name. */
    if (result == VR_OK && (kind == VR__FS_MISSING || kind == VR__FS_FILE) &&
        inside_writable(rel)) {
        result = recover(rel);
        if (result == VR_OK)
            result = vr__io_stat(rel, &kind);
    }
    if (result != VR_OK)
        return result;
    if (kind == VR__FS_DIR)
        return VR_OK;
    if (kind != VR__FS_MISSING)
        return VR_ERR_INVALID_ARG;
    if (!create)
        return VR_ERR_NOT_FOUND;
    result = vr__io_mkdir(rel);
    if (result == VR_OK)
        vr__io_commit(rel);
    return result;
}

/* check_dir on every folder above rel, starting at the data root. */
static vr_result check_parents(const char *rel, int create)
{
    char part[VR_MAX_PATH];
    const char *slash;

    for (slash = strchr(rel, '/'); slash; slash = strchr(slash + 1, '/')) {
        size_t len = (size_t)(slash - rel);
        vr_result result;

        memcpy(part, rel, len);
        part[len] = '\0';
        result = check_dir(part, create);
        if (result != VR_OK)
            return result;
    }
    return VR_OK;
}

vr_result vr__fs_open_begin(const char *path, int *locked)
{
    char rel[VR_MAX_PATH];
    vr__fs_kind kind;

    *locked = 0;
    if (!g_writable[0] || !normalize(path, rel) || !inside_writable(rel))
        return VR_OK;
    fs_lock();
    *locked = 1;
    if (check_target(rel) == VR_OK && check_parents(rel, 0) == VR_OK &&
        recover(rel) != VR_OK && vr__io_stat(rel, &kind) == VR_OK &&
        kind == VR__FS_MISSING)
        return VR_ERR_IO;
    return VR_OK;
}

void vr__fs_open_end(int locked)
{
    if (locked)
        fs_unlock();
}

/* --- writing ------------------------------------------------------------ */

static vr_result copy_contents(int out, const char *rel)
{
    unsigned char *buf = malloc(COPY_CHUNK);
    vr_result result = VR_OK;
    int in;

    if (!buf)
        return VR_ERR_NO_MEMORY;
    in = vr__io_open_read(rel);
    if (in < 0) {
        free(buf);
        return VR_ERR_IO;
    }
    for (;;) {
        long n = vr__io_read(in, buf, COPY_CHUNK);

        if (n == 0)
            break;
        if (n < 0 || vr__io_write(out, buf, (size_t)n) != 0) {
            result = VR_ERR_IO;
            break;
        }
    }
    vr__io_close(in);
    free(buf);
    return result;
}

/* Replaces or creates rel. With keep_old the new file starts with the old
 * contents. */
static vr_result replace(const char *rel, int have_old, int keep_old,
                         const void *data, size_t size)
{
    char tmp[VR_MAX_PATH], bak[VR_MAX_PATH];
    const unsigned char *bytes = size ? data : (const unsigned char *)"";
    size_t half = size / 2;
    vr__fs_action action;
    vr_result result = VR_ERR_IO;
    int moved = 0;
    int fd;

    side_path(tmp, rel, SUFFIX_TMP);
    side_path(bak, rel, SUFFIX_BAK);

    fd = vr__io_create(tmp);
    if (fd < 0)
        return VR_ERR_IO;
    if ((action = step(VR__FS_STEP_TEMP_CREATED)) != VR__FS_CONTINUE)
        goto stop;
    if (keep_old) {
        vr_result copied = copy_contents(fd, rel);

        if (copied != VR_OK) {
            result = copied;
            goto fail;
        }
    }
    if (vr__io_write(fd, bytes, half) != 0)
        goto fail;
    if ((action = step(VR__FS_STEP_TEMP_PARTIAL)) != VR__FS_CONTINUE)
        goto stop;
    if (vr__io_write(fd, bytes + half, size - half) != 0 || vr__io_sync(fd) != 0)
        goto fail;
    if (vr__io_close(fd) != 0) {
        fd = -1;
        goto fail;
    }
    fd = -1;
    if ((action = step(VR__FS_STEP_TEMP_SYNCED)) != VR__FS_CONTINUE)
        goto stop;

    if (have_old) {
        if (vr__io_rename(rel, bak) != VR_OK)
            goto fail;
        moved = 1;
    }
    if ((action = step(VR__FS_STEP_OLD_MOVED)) != VR__FS_CONTINUE)
        goto stop;
    if (vr__io_rename(tmp, rel) != VR_OK)
        goto fail;
    vr__io_commit(rel); /* before the backup goes away */
    if (step(VR__FS_STEP_NEW_IN_PLACE) == VR__FS_CRASH)
        return VR_ERR_IO;
    /* The write has succeeded; recovery removes a backup left behind here. */
    if (moved)
        (void)vr__io_remove(bak);
    return VR_OK;

stop:
    if (action == VR__FS_CRASH) {
        if (fd >= 0)
            vr__io_close(fd);
        return VR_ERR_IO;
    }
fail:
    if (fd >= 0)
        vr__io_close(fd);
    /* If the old file cannot be renamed back now, recovery does it later. */
    if (moved)
        (void)vr__io_rename(bak, rel);
    (void)vr__io_remove(tmp);
    return result;
}

static vr_result write_file(const char *path, const void *data, size_t size, int append)
{
    vr__fs_kind kind = VR__FS_MISSING;
    vr_result result;

    fs_lock();
    result = check_target(path);
    if (result == VR_OK && !data && size)
        result = VR_ERR_INVALID_ARG;
    if (result == VR_OK)
        result = check_parents(path, 1);
    if (result == VR_OK)
        result = recover(path);
    if (result == VR_OK)
        result = vr__io_stat(path, &kind);
    if (result == VR_OK && kind != VR__FS_MISSING && kind != VR__FS_FILE)
        result = VR_ERR_INVALID_ARG;
    if (result == VR_OK && !(append && !size && kind == VR__FS_FILE))
        result = replace(path, kind == VR__FS_FILE,
                         append && kind == VR__FS_FILE, data, size);
    fs_unlock();
    return result;
}

vr_result vr_file_write_all(const char *path, const void *data, size_t size)
{
    return write_file(path, data, size, 0);
}

vr_result vr_file_append(const char *path, const void *data, size_t size)
{
    return write_file(path, data, size, 1);
}

vr_result vr_file_delete(const char *path)
{
    vr__fs_kind kind = VR__FS_MISSING;
    vr_result result;

    fs_lock();
    result = check_target(path);
    if (result == VR_OK)
        result = check_parents(path, 0);
    /* Recovery first: a leftover backup would bring the file back. */
    if (result == VR_OK)
        result = recover(path);
    if (result == VR_OK)
        result = vr__io_stat(path, &kind);
    if (result == VR_OK && kind == VR__FS_MISSING)
        result = VR_ERR_NOT_FOUND;
    else if (result == VR_OK && kind != VR__FS_FILE)
        result = VR_ERR_INVALID_ARG;
    if (result == VR_OK) {
        result = vr__io_remove(path);
        if (result == VR_OK)
            vr__io_commit(path);
    }
    fs_unlock();
    return result;
}

vr_result vr_dir_create(const char *path)
{
    vr_result result;

    fs_lock();
    result = check_target(path);
    if (result == VR_OK)
        result = check_parents(path, 1);
    if (result == VR_OK)
        result = check_dir(path, 1);
    fs_unlock();
    return result;
}

/* --- listing and deleting folders --------------------------------------- */

typedef struct {
    char *name;
    uint64_t size;
    int is_dir;
} listed;

typedef struct {
    listed *items;
    size_t count, capacity;
} listing;

static vr_result collect(void *ctx, const char *name, int is_dir, uint64_t size)
{
    listing *list = ctx;
    size_t len = strlen(name) + 1;
    listed *item;

    if (list->count == list->capacity) {
        size_t capacity = list->capacity ? list->capacity * 2 : 16;
        listed *items = realloc(list->items, capacity * sizeof(*items));

        if (!items)
            return VR_ERR_NO_MEMORY;
        list->items = items;
        list->capacity = capacity;
    }
    item = &list->items[list->count];
    item->name = malloc(len);
    if (!item->name)
        return VR_ERR_NO_MEMORY;
    memcpy(item->name, name, len);
    item->is_dir = is_dir;
    item->size = is_dir ? 0 : size;
    list->count++;
    return VR_OK;
}

static void free_listing(listing *list)
{
    size_t i;

    for (i = 0; i < list->count; i++)
        free(list->items[i].name);
    free(list->items);
    memset(list, 0, sizeof(*list));
}

static int hidden(const listed *item)
{
    return !item->is_dir && is_internal_name(item->name, strlen(item->name));
}

/* Recovers every file in folder rel that has a temporary or backup file.
 * Returns nonzero if there was any. *failed keeps its value unless a
 * recovery fails. */
static int recover_listed(const char *rel, const listing *list, vr_result *failed)
{
    char child[VR_MAX_PATH];
    size_t dir_len = strlen(rel);
    size_t i;
    int found = 0;

    for (i = 0; i < list->count; i++) {
        size_t base;

        if (!hidden(&list->items[i]))
            continue;
        base = strlen(list->items[i].name) - SUFFIX_LEN;
        if (dir_len + 1 + base >= sizeof(child))
            continue;
        memcpy(child, rel, dir_len);
        child[dir_len] = '/';
        memcpy(child + dir_len + 1, list->items[i].name, base);
        child[dir_len + 1 + base] = '\0';
        if (check_target(child) == VR_OK) {
            vr_result result = recover(child);

            if (result != VR_OK)
                *failed = result;
            found = 1;
        }
    }
    return found;
}

vr_result vr_dir_list(const char *path, vr_dir_callback callback, void *user)
{
    char rel[VR_MAX_PATH];
    listing list = { NULL, 0, 0 };
    vr_result result;
    vr_result ignored = VR_OK; /* a failed recovery does not stop a listing */
    size_t i;

    if (!callback || !normalize(path, rel))
        return VR_ERR_INVALID_ARG;

    /* The callbacks run on a snapshot without the lock, so they may call
     * any vr_fs function, including ones that change this folder. */
    fs_lock();
    result = vr__io_list(rel, collect, &list);
    /* Without this, a file whose replacement stopped between the two renames
     * would be missing from the listing and might never be opened again. */
    if (result == VR_OK && g_writable[0] &&
        (!strcmp(rel, g_writable) || inside_writable(rel)) &&
        recover_listed(rel, &list, &ignored)) {
        free_listing(&list);
        result = vr__io_list(rel, collect, &list);
    }
    fs_unlock();

    if (result == VR_OK) {
        for (i = 0; i < list.count; i++) {
            vr_dir_entry entry;

            if (hidden(&list.items[i]))
                continue;
            entry.name = list.items[i].name;
            entry.size = list.items[i].size;
            entry.is_dir = list.items[i].is_dir;
            if (callback(&entry, user))
                break;
        }
    }
    free_listing(&list);
    return result;
}

/* VR_OK if folder rel has no entries once its interrupted writes have been
 * recovered, VR_ERR_INVALID_ARG if it has some. */
static vr_result check_empty(const char *rel)
{
    listing list = { NULL, 0, 0 };
    vr_result failed = VR_OK;
    vr_result result = vr__io_list(rel, collect, &list);

    if (result == VR_OK && recover_listed(rel, &list, &failed)) {
        free_listing(&list);
        result = failed != VR_OK ? failed : vr__io_list(rel, collect, &list);
    }
    if (result == VR_OK && list.count)
        result = VR_ERR_INVALID_ARG;
    free_listing(&list);
    return result;
}

vr_result vr_dir_delete(const char *path)
{
    vr_result result;

    fs_lock();
    result = check_target(path);
    if (result == VR_OK)
        result = check_parents(path, 0);
    /* Also restores a file that is waiting to get this name back. */
    if (result == VR_OK)
        result = check_dir(path, 0);
    if (result == VR_OK)
        result = check_empty(path);
    if (result == VR_OK) {
        result = vr__io_rmdir(path);
        if (result == VR_OK)
            vr__io_commit(path);
    }
    fs_unlock();
    return result;
}
