/* Write support for vr_fs: path rules, contents, failures, every
 * interruption point, symbolic links, listing and open handles. Works in a
 * temporary folder that is removed at the end. */

#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE /* mkdtemp on macOS */

#include <dirent.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include "vr/vr_fs.h"
#include "vr/vr_platform.h"
#include "fs_internal.h"

static int g_failures;
static char g_root[PATH_MAX];    /* data root */
static char g_outside[PATH_MAX]; /* must never change */

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__,      \
                    __LINE__, #cond);                                   \
            g_failures++;                                               \
        }                                                               \
    } while (0)

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* --- helpers that bypass the library ------------------------------------ */

static const char *host_path(const char *base, const char *rel)
{
    static char paths[4][PATH_MAX * 2];
    static int next;
    char *p = paths[next++ % 4];

    snprintf(p, sizeof(paths[0]), "%s/%s", base, rel);
    return p;
}

static const char *at(const char *rel)
{
    return host_path(g_root, rel);
}

static const char *outside(const char *rel)
{
    return host_path(g_outside, rel);
}

static int exists(const char *full)
{
    struct stat st;

    return lstat(full, &st) == 0;
}

static void put(const char *full, const char *text)
{
    FILE *fp = fopen(full, "wb");

    CHECK(fp != NULL);
    if (!fp)
        return;
    CHECK(fwrite(text, 1, strlen(text), fp) == strlen(text));
    CHECK(fclose(fp) == 0);
}

/* Whether the file holds exactly this. Reads with stdio, so no recovery. */
static int holds_bytes(const char *full, const void *data, size_t size)
{
    FILE *fp = fopen(full, "rb");
    char *buf = malloc(size + 1);
    int same = 0;

    if (fp && buf)
        same = fread(buf, 1, size + 1, fp) == size && !memcmp(buf, data, size);
    if (fp)
        fclose(fp);
    free(buf);
    return same;
}

static int holds(const char *full, const char *text)
{
    return holds_bytes(full, text, strlen(text));
}

static void remove_tree(const char *full)
{
    struct stat st;
    DIR *dir;
    struct dirent *entry;

    if (lstat(full, &st) != 0)
        return;
    if (!S_ISDIR(st.st_mode)) {
        unlink(full);
        return;
    }
    dir = opendir(full);
    if (dir) {
        while ((entry = readdir(dir)) != NULL) {
            char child[PATH_MAX * 2];

            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
                continue;
            snprintf(child, sizeof(child), "%s/%s", full, entry->d_name);
            remove_tree(child);
        }
        closedir(dir);
    }
    rmdir(full);
}

/* Temporary and backup files anywhere below full (links are not entered). */
static int strays(const char *full)
{
    DIR *dir = opendir(full);
    struct dirent *entry;
    int count = 0;

    if (!dir)
        return 0;
    while ((entry = readdir(dir)) != NULL) {
        char child[PATH_MAX * 2];
        struct stat st;

        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
            continue;
        if (strstr(entry->d_name, ".vr-tmp") || strstr(entry->d_name, ".vr-bak"))
            count++;
        snprintf(child, sizeof(child), "%s/%s", full, entry->d_name);
        if (lstat(child, &st) == 0 && S_ISDIR(st.st_mode))
            count += strays(child);
    }
    closedir(dir);
    return count;
}

/* An empty data root with "save" as the writable folder. */
static void reset(void)
{
    vr_platform_desc desc = { "vr_tests", NULL };

    remove_tree(g_root);
    remove_tree(g_outside);
    CHECK(mkdir(g_root, 0777) == 0);
    CHECK(mkdir(g_outside, 0777) == 0);
    desc.data_root = g_root;
    CHECK(vr_platform_init(&desc) == VR_OK);
    CHECK(vr_fs_set_writable_dir("save") == VR_OK);
    vr__fs_test_hook = NULL;
}

static vr_result put_string(const char *rel, const char *text)
{
    return vr_file_write_all(rel, text, strlen(text));
}

static int ignore_entry(const vr_dir_entry *entry, void *user)
{
    (void)entry;
    (void)user;
    return 0;
}

/* --- interruption and failure hook -------------------------------------- */

static vr__fs_step g_step;
static vr__fs_action g_action;
static int g_hits;

static vr__fs_action hook(vr__fs_step step)
{
    if (step != g_step)
        return VR__FS_CONTINUE;
    g_hits++;
    return g_action;
}

static void arm(vr__fs_step step, vr__fs_action action)
{
    g_step = step;
    g_action = action;
    g_hits = 0;
    vr__fs_test_hook = hook;
}

static void disarm(void)
{
    vr__fs_test_hook = NULL;
}

/* --- tests -------------------------------------------------------------- */

static void check_all_mutations(const char *path, vr_result expected)
{
    CHECK(vr_file_write_all(path, "x", 1) == expected);
    CHECK(vr_file_append(path, "x", 1) == expected);
    CHECK(vr_file_delete(path) == expected);
    CHECK(vr_dir_create(path) == expected);
    CHECK(vr_dir_delete(path) == expected);
}

static void test_writing_off(void)
{
    vr_platform_desc desc = { "vr_tests", NULL };

    reset();
    CHECK(mkdir(at("save"), 0777) == 0);
    put(at("save/keep"), "keep");

    CHECK(vr_fs_set_writable_dir(NULL) == VR_OK);
    check_all_mutations("save/keep", VR_ERR_UNSUPPORTED);
    check_all_mutations("../x", VR_ERR_UNSUPPORTED);
    CHECK(holds(at("save/keep"), "keep"));
    CHECK(vr_dir_list("save", ignore_entry, NULL) == VR_OK);

    /* A new platform session starts with nothing writable. */
    desc.data_root = g_root;
    CHECK(vr_fs_set_writable_dir("save") == VR_OK);
    CHECK(vr_platform_init(&desc) == VR_OK);
    CHECK(put_string("save/keep", "no") == VR_ERR_UNSUPPORTED);
    CHECK(vr_fs_set_writable_dir("save") == VR_OK);
    vr_platform_shutdown();
    CHECK(put_string("save/keep", "no") == VR_ERR_UNSUPPORTED);
    CHECK(holds(at("save/keep"), "keep"));
}

static void test_unsafe_writable_dir(void)
{
    static const char *bad[] = {
        "", ".", "..", "/", "/tmp", "../save", "save/..", "a/../b", "ux0:save",
        "C:/save", "a\\b", "save/", "a//b", "./save", "save.", "save ",
        "x.vr-tmp", "a/x.VR-BAK"
    };
    char longer[600];
    size_t i;

    reset();
    for (i = 0; i < COUNT(bad); i++) {
        CHECK(vr_fs_set_writable_dir(bad[i]) == VR_ERR_INVALID_ARG);
    }
    memset(longer, 'a', sizeof(longer) - 1);
    longer[sizeof(longer) - 1] = '\0';
    CHECK(vr_fs_set_writable_dir(longer) == VR_ERR_INVALID_ARG);
    /* Rejected values leave the previous folder in force. */
    CHECK(put_string("save/still", "yes") == VR_OK);
    CHECK(put_string("elsewhere", "no") == VR_ERR_INVALID_ARG);
}

static void test_unsafe_paths(void)
{
    static const char *bad[] = {
        "", ".", "..", "../x", "save/../x", "save/a/../../x", "/etc/x",
        "ux0:save/x", "ux0:data/x", "C:x", "save/x:y", "save\\x", "save/a\\..\\x",
        "save", "save/", "save/.", "save/./x", "save//x", "savegame", "savegame/x",
        "Save/x", "sav/x", "x", "other/x", "save/x.vr-tmp", "save/x.vr-bak",
        "save/X.VR-TMP", "save/a.vr-bak/b", "save/x.", "save/x ", "save/... /x"
    };
    char name[300];
    char longer[700];
    size_t i, used;

    reset();
    CHECK(mkdir(at("savegame"), 0777) == 0);
    put(at("savegame/x"), "data");
    put(at("x"), "data");
    for (i = 0; i < COUNT(bad); i++) {
        check_all_mutations(bad[i], VR_ERR_INVALID_ARG);
    }
    check_all_mutations(NULL, VR_ERR_INVALID_ARG);

    /* Over-long component: 248 bytes leaves room for the internal suffix. */
    memcpy(name, "save/", 5);
    memset(name + 5, 'n', 249);
    name[5 + 249] = '\0';
    check_all_mutations(name, VR_ERR_INVALID_ARG);

    /* Over-long whole path made of valid components. */
    used = (size_t)snprintf(longer, sizeof(longer), "save");
    while (used < 560)
        used += (size_t)snprintf(longer + used, sizeof(longer) - used, "/abcdefghij");
    check_all_mutations(longer, VR_ERR_INVALID_ARG);

    CHECK(!exists(at("save")));
    CHECK(holds(at("savegame/x"), "data"));
    CHECK(holds(at("x"), "data"));

    name[5 + 248] = '\0';
    CHECK(put_string(name, "long name") == VR_OK);
    CHECK(put_string(name, "replaced") == VR_OK);
    CHECK(holds(at(name), "replaced"));
    CHECK(put_string("save/..x", "dots") == VR_OK);
    CHECK(strays(g_root) == 0);
}

static void test_nested_writable_dir(void)
{
    reset();
    CHECK(vr_fs_set_writable_dir("user/save") == VR_OK);
    CHECK(put_string("user/save/a/b", "deep") == VR_OK);
    CHECK(holds(at("user/save/a/b"), "deep"));
    CHECK(put_string("user/x", "no") == VR_ERR_INVALID_ARG);
    CHECK(put_string("user/save", "no") == VR_ERR_INVALID_ARG);
}

static void test_contents(void)
{
    static unsigned char big[100000];
    vr_file *file = NULL;
    char buf[64];
    size_t n = 0, i;

    reset();
    CHECK(put_string("save/slot", "first version") == VR_OK);
    CHECK(holds(at("save/slot"), "first version"));
    CHECK(put_string("save/slot", "short") == VR_OK);
    CHECK(holds(at("save/slot"), "short"));
    CHECK(put_string("save/slot", "a considerably longer version") == VR_OK);
    CHECK(holds(at("save/slot"), "a considerably longer version"));
    CHECK(put_string("save/slot", "") == VR_OK);
    CHECK(holds(at("save/slot"), ""));
    CHECK(put_string("save/slot", "again") == VR_OK);
    CHECK(vr_file_write_all("save/slot", NULL, 0) == VR_OK);
    CHECK(holds(at("save/slot"), ""));
    CHECK(vr_file_write_all("save/null", NULL, 0) == VR_OK);
    CHECK(holds(at("save/null"), ""));
    CHECK(vr_file_write_all("save/slot", NULL, 1) == VR_ERR_INVALID_ARG);
    CHECK(vr_file_append("save/slot", NULL, 1) == VR_ERR_INVALID_ARG);

    CHECK(vr_file_append("save/logs/new", "one", 3) == VR_OK);
    CHECK(vr_file_append("save/logs/new", "two", 3) == VR_OK);
    CHECK(vr_file_append("save/logs/new", NULL, 0) == VR_OK);
    CHECK(holds(at("save/logs/new"), "onetwo"));
    CHECK(vr_file_append("save/empty", NULL, 0) == VR_OK);
    CHECK(holds(at("save/empty"), ""));

    /* Larger than the copy buffer append uses, and binary. */
    for (i = 0; i < sizeof(big); i++)
        big[i] = (unsigned char)(i * 7);
    CHECK(vr_file_write_all("save/big", big, 70000) == VR_OK);
    CHECK(vr_file_append("save/big", big + 70000, sizeof(big) - 70000) == VR_OK);
    CHECK(holds_bytes(at("save/big"), big, sizeof(big)));

    /* What is written can be read back through the library. */
    CHECK(put_string("save/a/b/c", "nested") == VR_OK);
    CHECK(vr_file_open("save/a/b/c", &file) == VR_OK);
    if (file) {
        CHECK(vr_file_read(file, buf, sizeof(buf), &n) == VR_OK);
        CHECK(n == 6 && !memcmp(buf, "nested", 6));
        vr_file_close(file);
    }

    CHECK(vr_file_delete("save/a/b/c") == VR_OK);
    CHECK(!exists(at("save/a/b/c")));
    CHECK(vr_file_delete("save/a/b/c") == VR_ERR_NOT_FOUND);
    CHECK(vr_file_delete("save/no/such/file") == VR_ERR_NOT_FOUND);
    CHECK(!exists(at("save/no")));
    CHECK(vr_file_delete("save/a/b") == VR_ERR_INVALID_ARG);
    CHECK(exists(at("save/a/b")));
    CHECK(strays(g_root) == 0);
}

static void test_folders(void)
{
    reset();
    CHECK(vr_dir_create("save/one/two/three") == VR_OK);
    CHECK(vr_dir_create("save/one/two/three") == VR_OK);
    CHECK(vr_dir_create("save/one") == VR_OK);
    CHECK(exists(at("save/one/two/three")));
    CHECK(put_string("save/file", "f") == VR_OK);
    CHECK(vr_dir_create("save/file") == VR_ERR_INVALID_ARG);
    CHECK(vr_dir_create("save/file/sub") == VR_ERR_INVALID_ARG);
    CHECK(put_string("save/file/sub", "x") == VR_ERR_INVALID_ARG);
    CHECK(vr_file_delete("save/file/sub") == VR_ERR_INVALID_ARG);
    CHECK(put_string("save/one", "x") == VR_ERR_INVALID_ARG);
    CHECK(vr_file_append("save/one", "x", 1) == VR_ERR_INVALID_ARG);
    CHECK(holds(at("save/file"), "f"));
    CHECK(exists(at("save/one/two/three")));
    CHECK(strays(g_root) == 0);
}

/* A real short write: the process file size limit stands in for a full disk. */
static void test_storage_full(void)
{
    static char big[65536];
    struct rlimit old_limit, small;

    reset();
    CHECK(put_string("save/slot", "old") == VR_OK);
    memset(big, 'b', sizeof(big));
    signal(SIGXFSZ, SIG_IGN);
    CHECK(getrlimit(RLIMIT_FSIZE, &old_limit) == 0);
    small = old_limit;
    small.rlim_cur = 4096;
    CHECK(setrlimit(RLIMIT_FSIZE, &small) == 0);

    CHECK(vr_file_write_all("save/slot", big, sizeof(big)) == VR_ERR_IO);
    CHECK(vr_file_append("save/slot", big, sizeof(big)) == VR_ERR_IO);
    CHECK(vr_file_write_all("save/new", big, sizeof(big)) == VR_ERR_IO);

    CHECK(setrlimit(RLIMIT_FSIZE, &old_limit) == 0);
    signal(SIGXFSZ, SIG_DFL);
    CHECK(holds(at("save/slot"), "old"));
    CHECK(!exists(at("save/new")));
    CHECK(strays(g_root) == 0);
}

static void test_handled_failures(void)
{
    static const vr__fs_step steps[] = {
        VR__FS_STEP_TEMP_CREATED, VR__FS_STEP_TEMP_PARTIAL,
        VR__FS_STEP_TEMP_SYNCED, VR__FS_STEP_OLD_MOVED
    };
    size_t i;

    for (i = 0; i < COUNT(steps); i++) {
        reset();
        CHECK(put_string("save/slot", "old") == VR_OK);

        arm(steps[i], VR__FS_FAIL);
        CHECK(put_string("save/slot", "new contents") == VR_ERR_IO);
        CHECK(g_hits == 1);
        CHECK(holds(at("save/slot"), "old"));
        CHECK(strays(g_root) == 0);

        CHECK(vr_file_append("save/slot", "+more", 5) == VR_ERR_IO);
        CHECK(holds(at("save/slot"), "old"));
        CHECK(put_string("save/fresh", "new contents") == VR_ERR_IO);
        CHECK(!exists(at("save/fresh")));
        CHECK(strays(g_root) == 0);
        disarm();
    }
}

typedef enum { OP_REPLACE, OP_CREATE, OP_APPEND, OP_COUNT } operation;
typedef enum {
    BY_OPEN, BY_WRITE, BY_APPEND, BY_DELETE, BY_LIST, BY_DIR_CREATE, BY_COUNT
} trigger;

static const char *contents_after(operation op, int done)
{
    if (op == OP_CREATE)
        return done ? "new contents" : NULL;
    if (!done)
        return "old";
    return op == OP_APPEND ? "old+more" : "new contents";
}

static void interrupt_file(const char *path, operation op, vr__fs_step step)
{
    reset();
    if (op != OP_CREATE)
        CHECK(put_string(path, "old") == VR_OK);
    arm(step, VR__FS_CRASH);
    if (op == OP_APPEND)
        CHECK(vr_file_append(path, "+more", 5) == VR_ERR_IO);
    else
        CHECK(put_string(path, "new contents") == VR_ERR_IO);
    CHECK(g_hits == 1);
    disarm();
}

static void interrupt(operation op, vr__fs_step step)
{
    interrupt_file("save/slot", op, step);
}

typedef struct {
    int slot;
    uint64_t size;
} seen_slot;

static int find_slot(const vr_dir_entry *entry, void *user)
{
    seen_slot *seen = user;

    if (!strcmp(entry->name, "slot")) {
        seen->slot++;
        seen->size = entry->size;
    }
    CHECK(!strstr(entry->name, ".vr-"));
    return 0;
}

/* Runs one operation that has to recover first, and checks that it saw the
 * expected file (NULL: none). */
static void recover_by(trigger by, const char *expected)
{
    vr_file *file = NULL;
    char buf[64];
    char appended[64];
    size_t n = 0;
    seen_slot seen = { 0, 0 };

    switch (by) {
    case BY_OPEN:
        CHECK(vr_file_open("save/slot", &file) == (expected ? VR_OK : VR_ERR_NOT_FOUND));
        if (file) {
            CHECK(vr_file_read(file, buf, sizeof(buf), &n) == VR_OK);
            CHECK(expected && n == strlen(expected) && !memcmp(buf, expected, n));
            vr_file_close(file);
        }
        break;
    case BY_WRITE:
        CHECK(put_string("save/slot", "later") == VR_OK);
        CHECK(holds(at("save/slot"), "later"));
        break;
    case BY_APPEND:
        CHECK(vr_file_append("save/slot", "!", 1) == VR_OK);
        snprintf(appended, sizeof(appended), "%s!", expected ? expected : "");
        CHECK(holds(at("save/slot"), appended));
        break;
    case BY_DELETE:
        CHECK(vr_file_delete("save/slot") == (expected ? VR_OK : VR_ERR_NOT_FOUND));
        CHECK(!exists(at("save/slot")));
        CHECK(vr_file_open("save/slot", &file) == VR_ERR_NOT_FOUND);
        break;
    case BY_LIST:
        CHECK(vr_dir_list("save", find_slot, &seen) == VR_OK);
        CHECK(seen.slot == (expected ? 1 : 0));
        if (expected) {
            CHECK(seen.size == strlen(expected));
            CHECK(holds(at("save/slot"), expected));
        }
        break;
    case BY_DIR_CREATE:
        /* The name belongs to a file if there is one to restore. */
        CHECK(vr_dir_create("save/slot") == (expected ? VR_ERR_INVALID_ARG : VR_OK));
        if (expected)
            CHECK(holds(at("save/slot"), expected));
        break;
    case BY_COUNT:
        break;
    }
    CHECK(strays(g_root) == 0);
}

static void test_interruptions(void)
{
    static const struct {
        vr__fs_step step;
        int done; /* the new file must be there after recovery */
    } points[] = {
        { VR__FS_STEP_TEMP_CREATED, 0 },
        { VR__FS_STEP_TEMP_PARTIAL, 0 },
        { VR__FS_STEP_TEMP_SYNCED, 0 },
        { VR__FS_STEP_OLD_MOVED, 0 },
        { VR__FS_STEP_NEW_IN_PLACE, 1 }
    };
    size_t i;
    int op, by;

    for (i = 0; i < COUNT(points); i++) {
        for (op = 0; op < OP_COUNT; op++) {
            for (by = 0; by < BY_COUNT; by++) {
                int before = g_failures;

                interrupt((operation)op, points[i].step);
                recover_by((trigger)by, contents_after((operation)op, points[i].done));
                if (g_failures != before)
                    fprintf(stderr, "  (step %d, operation %d, recovery by %d)\n",
                            (int)points[i].step, op, by);
            }
        }
    }
}

/* The states the interruptions leave behind, as recovery expects them. */
static void test_interrupted_states(void)
{
    interrupt(OP_REPLACE, VR__FS_STEP_TEMP_PARTIAL);
    CHECK(holds(at("save/slot"), "old"));
    CHECK(holds(at("save/slot.vr-tmp"), "new co")); /* truncated */
    CHECK(!exists(at("save/slot.vr-bak")));

    interrupt(OP_REPLACE, VR__FS_STEP_OLD_MOVED);
    CHECK(!exists(at("save/slot")));
    CHECK(holds(at("save/slot.vr-bak"), "old"));
    CHECK(holds(at("save/slot.vr-tmp"), "new contents"));

    interrupt(OP_REPLACE, VR__FS_STEP_NEW_IN_PLACE);
    CHECK(holds(at("save/slot"), "new contents"));
    CHECK(holds(at("save/slot.vr-bak"), "old"));
    CHECK(!exists(at("save/slot.vr-tmp")));
}

static void test_interrupted_recovery(void)
{
    vr_file *file = NULL;

    interrupt(OP_REPLACE, VR__FS_STEP_OLD_MOVED);
    arm(VR__FS_STEP_RESTORED, VR__FS_CRASH);
    CHECK(put_string("save/slot", "x") == VR_ERR_IO);
    CHECK(g_hits == 1);
    disarm();
    CHECK(holds(at("save/slot"), "old"));
    CHECK(exists(at("save/slot.vr-tmp")));
    CHECK(vr_file_open("save/slot", &file) == VR_OK);
    vr_file_close(file);
    CHECK(holds(at("save/slot"), "old"));
    CHECK(strays(g_root) == 0);
}

/* Recovery changes storage, so it needs the writable folder too. A save in a
 * nested folder is found again as well. */
static void test_recovery_scope(void)
{
    vr_file *file = NULL;
    seen_slot seen = { 0, 0 };

    interrupt(OP_REPLACE, VR__FS_STEP_OLD_MOVED);
    CHECK(vr_fs_set_writable_dir(NULL) == VR_OK);
    CHECK(vr_file_open("save/slot", &file) == VR_ERR_NOT_FOUND);
    CHECK(vr_dir_list("save", find_slot, &seen) == VR_OK);
    CHECK(seen.slot == 0);
    CHECK(exists(at("save/slot.vr-bak")));
    CHECK(vr_fs_set_writable_dir("save") == VR_OK);
    CHECK(vr_file_open("./save//slot", &file) == VR_OK);
    vr_file_close(file);
    CHECK(strays(g_root) == 0);

    reset();
    CHECK(put_string("save/dir/slot", "old") == VR_OK);
    arm(VR__FS_STEP_OLD_MOVED, VR__FS_CRASH);
    CHECK(put_string("save/dir/slot", "new") == VR_ERR_IO);
    disarm();
    CHECK(vr_dir_list("save/dir", find_slot, &seen) == VR_OK);
    CHECK(seen.slot == 1);
    CHECK(holds(at("save/dir/slot"), "old"));
    CHECK(strays(g_root) == 0);
}

/* A backup with no temporary file, as left when renaming the old file back
 * after a failure did not work either; then recovery that cannot run because
 * storage refuses changes. */
static void test_recovery_failures(void)
{
    vr_file *file = NULL;

    reset();
    CHECK(mkdir(at("save"), 0777) == 0);
    put(at("save/slot.vr-bak"), "old");
    CHECK(vr_file_open("save/slot", &file) == VR_OK);
    vr_file_close(file);
    file = NULL;
    CHECK(holds(at("save/slot"), "old"));
    CHECK(strays(g_root) == 0);

    if (geteuid() == 0)
        return; /* permissions do not stop root */

    interrupt(OP_REPLACE, VR__FS_STEP_OLD_MOVED);
    CHECK(chmod(at("save"), 0500) == 0);
    CHECK(vr_file_open("save/slot", &file) == VR_ERR_IO);
    CHECK(file == NULL);
    CHECK(put_string("save/slot", "x") == VR_ERR_IO);
    CHECK(vr_file_delete("save/slot") == VR_ERR_IO);
    CHECK(chmod(at("save"), 0700) == 0);
    CHECK(holds(at("save/slot.vr-bak"), "old"));
    CHECK(vr_file_open("save/slot", &file) == VR_OK);
    vr_file_close(file);
    file = NULL;
    CHECK(strays(g_root) == 0);

    /* A leftover that cannot be removed does not stop reading. */
    interrupt(OP_REPLACE, VR__FS_STEP_TEMP_SYNCED);
    CHECK(chmod(at("save"), 0500) == 0);
    CHECK(vr_file_open("save/slot", &file) == VR_OK);
    vr_file_close(file);
    CHECK(vr_file_delete("save/slot") == VR_ERR_IO);
    CHECK(chmod(at("save"), 0700) == 0);
    CHECK(holds(at("save/slot"), "old"));
}

static void check_outside_untouched(void)
{
    DIR *dir = opendir(g_outside);
    struct dirent *entry;
    int entries = 0;

    CHECK(dir != NULL);
    if (!dir)
        return;
    while ((entry = readdir(dir)) != NULL)
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, ".."))
            entries++;
    closedir(dir);
    CHECK(entries == 1);
    CHECK(holds(outside("victim"), "victim"));
}

static int no_links(const vr_dir_entry *entry, void *user)
{
    (void)user;
    CHECK(!strstr(entry->name, "out"));
    return 0;
}

static void test_symlinks(void)
{
    vr_file *file = NULL;

    reset();
    put(outside("victim"), "victim");
    CHECK(mkdir(at("save"), 0777) == 0);
    CHECK(symlink(g_outside, at("save/outdir")) == 0);
    CHECK(symlink(outside("victim"), at("save/outfile")) == 0);
    CHECK(symlink(outside("missing"), at("save/outdangling")) == 0);

    check_all_mutations("save/outdir", VR_ERR_INVALID_ARG);
    check_all_mutations("save/outfile", VR_ERR_INVALID_ARG);
    check_all_mutations("save/outdangling", VR_ERR_INVALID_ARG);
    /* The final components do not exist yet. */
    check_all_mutations("save/outdir/new", VR_ERR_INVALID_ARG);
    check_all_mutations("save/outdir/sub/new", VR_ERR_INVALID_ARG);
    check_all_mutations("save/outdir/victim", VR_ERR_INVALID_ARG);
    check_all_mutations("save/outdangling/new", VR_ERR_INVALID_ARG);
    check_outside_untouched();
    CHECK(exists(at("save/outfile"))); /* the link was not deleted either */

    CHECK(vr_dir_list("save/outdir", ignore_entry, NULL) == VR_ERR_INVALID_ARG);
    CHECK(vr_dir_list("save", no_links, NULL) == VR_OK);
    CHECK(vr_file_open("save/outfile", &file) == VR_ERR_INVALID_ARG);

    /* Links planted under the internal names are removed, not followed. */
    CHECK(symlink(outside("victim"), at("save/x.vr-tmp")) == 0);
    CHECK(put_string("save/x", "mine") == VR_OK);
    CHECK(holds(at("save/x"), "mine"));
    CHECK(symlink(outside("victim"), at("save/y.vr-bak")) == 0);
    CHECK(vr_file_open("save/y", &file) == VR_ERR_NOT_FOUND);
    CHECK(!exists(at("save/y")) && !exists(at("save/y.vr-bak")));
    CHECK(symlink(outside("victim"), at("save/x.vr-bak")) == 0);
    CHECK(put_string("save/x", "still mine") == VR_OK);
    CHECK(holds(at("save/x"), "still mine"));
    CHECK(strays(g_root) == 0);
    check_outside_untouched();

    /* A link that stays inside the root is not written through either. */
    CHECK(symlink("x", at("save/inside")) == 0);
    check_all_mutations("save/inside", VR_ERR_INVALID_ARG);
    CHECK(holds(at("save/x"), "still mine"));

    /* The writable folder, or a parent of it, being a link. */
    CHECK(symlink(g_outside, at("linked")) == 0);
    CHECK(vr_fs_set_writable_dir("linked") == VR_OK);
    check_all_mutations("linked/new", VR_ERR_INVALID_ARG);
    check_all_mutations("linked/victim", VR_ERR_INVALID_ARG);
    CHECK(vr_fs_set_writable_dir("linked/save") == VR_OK);
    check_all_mutations("linked/save/new", VR_ERR_INVALID_ARG);
    check_outside_untouched();
}

/* --- listing ------------------------------------------------------------ */

typedef struct {
    char name[8][32];
    uint64_t size[8];
    int is_dir[8];
    int count;
} entries;

static int record(const vr_dir_entry *entry, void *user)
{
    entries *list = user;

    if (list->count < 8) {
        snprintf(list->name[list->count], sizeof(list->name[0]), "%s", entry->name);
        list->size[list->count] = entry->size;
        list->is_dir[list->count] = entry->is_dir;
    }
    list->count++;
    return 0;
}

static int has_entry(const entries *list, const char *name, uint64_t size, int is_dir)
{
    int i;

    for (i = 0; i < list->count && i < 8; i++)
        if (!strcmp(list->name[i], name))
            return list->size[i] == size && list->is_dir[i] == is_dir;
    return 0;
}

static int stop_at_once(const vr_dir_entry *entry, void *user)
{
    (void)entry;
    (*(int *)user)++;
    return 1;
}

static int delete_each(const vr_dir_entry *entry, void *user)
{
    char path[64];

    (*(int *)user)++;
    snprintf(path, sizeof(path), "save/%s", entry->name);
    CHECK(vr_file_delete(path) == VR_OK);
    return 0;
}

static void test_listing(void)
{
    entries list;
    char longer[700];
    int calls = 0;

    reset();
    CHECK(vr_dir_list("save", record, &list) == VR_ERR_NOT_FOUND);
    CHECK(vr_dir_list("nope/deeper", record, &list) == VR_ERR_NOT_FOUND);

    CHECK(vr_dir_create("save/empty") == VR_OK);
    memset(&list, 0, sizeof(list));
    CHECK(vr_dir_list("save/empty", record, &list) == VR_OK);
    CHECK(list.count == 0);

    CHECK(put_string("save/a", "12345") == VR_OK);
    CHECK(put_string("save/b", "") == VR_OK);
    CHECK(put_string("save/nested/c", "cc") == VR_OK);
    memset(&list, 0, sizeof(list));
    CHECK(vr_dir_list("save", record, &list) == VR_OK);
    CHECK(list.count == 4);
    CHECK(has_entry(&list, "a", 5, 0));
    CHECK(has_entry(&list, "b", 0, 0));
    CHECK(has_entry(&list, "empty", 0, 1));
    CHECK(has_entry(&list, "nested", 0, 1));
    memset(&list, 0, sizeof(list));
    CHECK(vr_dir_list("save/nested/", record, &list) == VR_OK);
    CHECK(list.count == 1 && has_entry(&list, "c", 2, 0));
    CHECK(vr_dir_list("save/a", record, &list) == VR_ERR_NOT_FOUND);

    CHECK(vr_dir_list("save", stop_at_once, &calls) == VR_OK);
    CHECK(calls == 1);

    /* Read-only listing outside the writable folder, including the root. */
    CHECK(vr_fs_set_writable_dir(NULL) == VR_OK);
    put(at("asset"), "asset");
    put(at("asset.vr-tmp"), "x");
    put(at("asset.VR-BAK"), "x");
    memset(&list, 0, sizeof(list));
    CHECK(vr_dir_list(".", record, &list) == VR_OK);
    CHECK(list.count == 2);
    CHECK(has_entry(&list, "asset", 5, 0));
    CHECK(has_entry(&list, "save", 0, 1));
    CHECK(exists(at("asset.vr-tmp"))); /* listing did not touch them */
    CHECK(vr_fs_set_writable_dir("save") == VR_OK);
    memset(&list, 0, sizeof(list));
    CHECK(vr_dir_list(".", record, &list) == VR_OK);
    CHECK(exists(at("asset.vr-tmp")));

    CHECK(vr_dir_list(NULL, record, &list) == VR_ERR_INVALID_ARG);
    CHECK(vr_dir_list("", record, &list) == VR_ERR_INVALID_ARG);
    CHECK(vr_dir_list("..", record, &list) == VR_ERR_INVALID_ARG);
    CHECK(vr_dir_list("save/../..", record, &list) == VR_ERR_INVALID_ARG);
    CHECK(vr_dir_list("/", record, &list) == VR_ERR_INVALID_ARG);
    CHECK(vr_dir_list("ux0:data", record, &list) == VR_ERR_INVALID_ARG);
    CHECK(vr_dir_list("save", NULL, NULL) == VR_ERR_INVALID_ARG);
    memset(longer, 'a', sizeof(longer) - 1);
    longer[sizeof(longer) - 1] = '\0';
    CHECK(vr_dir_list(longer, record, &list) == VR_ERR_INVALID_ARG);

    /* The callback may change the folder being listed. */
    reset();
    CHECK(put_string("save/1", "1") == VR_OK);
    CHECK(put_string("save/2", "2") == VR_OK);
    CHECK(put_string("save/3", "3") == VR_OK);
    calls = 0;
    CHECK(vr_dir_list("save", delete_each, &calls) == VR_OK);
    CHECK(calls == 3);
    CHECK(!exists(at("save/1")) && !exists(at("save/2")) && !exists(at("save/3")));
}

/* --- deleting folders --------------------------------------------------- */

static void test_dir_delete(void)
{
    entries list;

    reset();
    /* Not even the writable folder exists yet. */
    CHECK(vr_dir_delete("save/none") == VR_ERR_NOT_FOUND);
    CHECK(!exists(at("save")));

    CHECK(vr_dir_create("save/a/b") == VR_OK);
    CHECK(vr_dir_delete("save/none") == VR_ERR_NOT_FOUND);
    CHECK(vr_dir_delete("save/no/such") == VR_ERR_NOT_FOUND);
    CHECK(!exists(at("save/no")));

    /* Only empty folders, one at a time. */
    CHECK(vr_dir_delete("save/a") == VR_ERR_INVALID_ARG);
    CHECK(exists(at("save/a/b")));
    CHECK(vr_dir_delete("save/a/b") == VR_OK);
    CHECK(!exists(at("save/a/b")) && exists(at("save/a")));
    CHECK(vr_dir_delete("save/a") == VR_OK);
    CHECK(!exists(at("save/a")) && exists(at("save")));
    CHECK(vr_dir_delete("save/a") == VR_ERR_NOT_FOUND);

    /* The last file of a slot, then its folder. */
    CHECK(put_string("save/slot/data", "d") == VR_OK);
    CHECK(vr_dir_delete("save/slot") == VR_ERR_INVALID_ARG);
    CHECK(holds(at("save/slot/data"), "d"));
    CHECK(vr_file_delete("save/slot/data") == VR_OK);
    CHECK(vr_dir_delete("save/slot") == VR_OK);
    CHECK(!exists(at("save/slot")));

    /* A file is not a folder. */
    CHECK(put_string("save/file", "f") == VR_OK);
    CHECK(vr_dir_delete("save/file") == VR_ERR_INVALID_ARG);
    CHECK(vr_dir_delete("save/file/sub") == VR_ERR_INVALID_ARG);
    CHECK(holds(at("save/file"), "f"));
    CHECK(vr_file_delete("save/file") == VR_OK);

    /* The writable folder stays, empty as it now is; so does everything
     * outside it, including a folder whose name starts the same way. */
    CHECK(mkdir(at("savegame"), 0777) == 0);
    CHECK(mkdir(at("savegame/empty"), 0777) == 0);
    CHECK(mkdir(at("other"), 0777) == 0);
    CHECK(vr_dir_delete("save") == VR_ERR_INVALID_ARG);
    CHECK(vr_dir_delete("savegame") == VR_ERR_INVALID_ARG);
    CHECK(vr_dir_delete("savegame/empty") == VR_ERR_INVALID_ARG);
    CHECK(vr_dir_delete("other") == VR_ERR_INVALID_ARG);
    CHECK(exists(at("save")) && exists(at("savegame/empty")) && exists(at("other")));

    CHECK(vr_dir_create("save/Slot") == VR_OK);
    CHECK(vr_dir_delete("save/Slot") == VR_OK);
    CHECK(vr_dir_create("save/slot") == VR_OK);
    memset(&list, 0, sizeof(list));
    CHECK(vr_dir_list("save", record, &list) == VR_OK);
    CHECK(list.count == 1 && has_entry(&list, "slot", 0, 1));
    CHECK(vr_dir_delete("save/slot") == VR_OK);
}

/* A stale temporary file does not keep a folder; a backup is a file. */
static void test_dir_delete_leftovers(void)
{
    reset();
    CHECK(vr_dir_create("save/dir") == VR_OK);
    put(at("save/dir/slot.vr-tmp"), "partial");
    put(at("save/dir/other.vr-tmp"), "partial");
    CHECK(vr_dir_delete("save/dir") == VR_OK);
    CHECK(!exists(at("save/dir")));

    CHECK(vr_dir_create("save/dir") == VR_OK);
    put(at("save/dir/slot.vr-bak"), "old");
    CHECK(vr_dir_delete("save/dir") == VR_ERR_INVALID_ARG);
    CHECK(holds(at("save/dir/slot"), "old"));
    CHECK(strays(g_root) == 0);

    /* A backup of a file that was to be where the folder is asked for. */
    reset();
    CHECK(mkdir(at("save"), 0777) == 0);
    put(at("save/slot.vr-bak"), "old");
    CHECK(vr_dir_delete("save/slot") == VR_ERR_INVALID_ARG);
    CHECK(holds(at("save/slot"), "old"));
    CHECK(strays(g_root) == 0);

    /* A folder under an internal name is content, not a leftover. */
    reset();
    CHECK(vr_dir_create("save/dir") == VR_OK);
    CHECK(mkdir(at("save/dir/x.vr-tmp"), 0777) == 0);
    CHECK(vr_dir_delete("save/dir") == VR_ERR_INVALID_ARG);
    CHECK(exists(at("save/dir/x.vr-tmp")));
}

/* An interrupted save is never lost by deleting its folder. */
static void test_dir_delete_interrupted(void)
{
    static const vr__fs_step steps[] = {
        VR__FS_STEP_TEMP_CREATED, VR__FS_STEP_TEMP_PARTIAL, VR__FS_STEP_TEMP_SYNCED,
        VR__FS_STEP_OLD_MOVED, VR__FS_STEP_NEW_IN_PLACE
    };
    size_t i;
    int op;

    for (i = 0; i < COUNT(steps); i++) {
        for (op = 0; op < OP_COUNT; op++) {
            const char *expected =
                contents_after((operation)op, steps[i] == VR__FS_STEP_NEW_IN_PLACE);
            int before = g_failures;

            interrupt_file("save/dir/slot", (operation)op, steps[i]);
            if (expected) {
                CHECK(vr_dir_delete("save/dir") == VR_ERR_INVALID_ARG);
                CHECK(holds(at("save/dir/slot"), expected));
            } else {
                CHECK(vr_dir_delete("save/dir") == VR_OK);
                CHECK(!exists(at("save/dir")));
            }
            CHECK(strays(g_root) == 0);
            if (g_failures != before)
                fprintf(stderr, "  (step %d, operation %d)\n", (int)steps[i], op);
        }
    }
}

static void test_dir_delete_links_and_failures(void)
{
    reset();
    put(outside("victim"), "victim");
    CHECK(vr_dir_create("save/dir") == VR_OK);

    /* Links that listing does not report still keep the folder. */
    CHECK(symlink(outside("victim"), at("save/dir/link")) == 0);
    CHECK(vr_dir_delete("save/dir") == VR_ERR_INVALID_ARG);
    CHECK(exists(at("save/dir/link")));
    CHECK(unlink(at("save/dir/link")) == 0);
    CHECK(symlink(outside("missing"), at("save/dir/dangling")) == 0);
    CHECK(vr_dir_delete("save/dir") == VR_ERR_INVALID_ARG);
    CHECK(exists(at("save/dir/dangling")));
    CHECK(unlink(at("save/dir/dangling")) == 0);
    check_outside_untouched();

    if (geteuid() == 0)
        return; /* permissions do not stop root */

    /* A leftover that cannot be discarded. */
    put(at("save/dir/slot.vr-tmp"), "partial");
    CHECK(chmod(at("save/dir"), 0500) == 0);
    CHECK(vr_dir_delete("save/dir") == VR_ERR_IO);
    CHECK(chmod(at("save/dir"), 0700) == 0);
    CHECK(exists(at("save/dir/slot.vr-tmp")));
    CHECK(vr_dir_delete("save/dir") == VR_OK);

    CHECK(vr_dir_create("save/dir") == VR_OK);
    CHECK(chmod(at("save"), 0500) == 0);
    CHECK(vr_dir_delete("save/dir") == VR_ERR_IO);
    CHECK(chmod(at("save"), 0700) == 0);
    CHECK(exists(at("save/dir")));
}

/* --- open handles and threads ------------------------------------------- */

static int reads_as(vr_file *file, const char *text)
{
    char buf[64];
    size_t n = 0;

    return vr_file_seek(file, 0, VR_SEEK_SET) == VR_OK &&
           vr_file_read(file, buf, sizeof(buf), &n) == VR_OK &&
           n == strlen(text) && !memcmp(buf, text, n) &&
           vr_file_size(file) == (int64_t)n;
}

/* Host behaviour only; see vr_fs.h. */
static void test_open_handle(void)
{
    vr_file *before = NULL, *after = NULL;

    reset();
    CHECK(put_string("save/slot", "old") == VR_OK);
    CHECK(vr_file_open("save/slot", &before) == VR_OK);
    CHECK(put_string("save/slot", "new contents") == VR_OK);
    CHECK(vr_file_open("save/slot", &after) == VR_OK);
    if (!before || !after)
        return;
    CHECK(reads_as(before, "old"));
    CHECK(reads_as(after, "new contents"));
    CHECK(vr_file_append("save/slot", "!", 1) == VR_OK);
    CHECK(reads_as(after, "new contents"));
    CHECK(vr_file_delete("save/slot") == VR_OK);
    CHECK(reads_as(before, "old"));
    CHECK(reads_as(after, "new contents"));
    CHECK(!exists(at("save/slot")));
    vr_file_close(before);
    vr_file_close(after);
    CHECK(strays(g_root) == 0);
}

#define ROUNDS 200

static void *writer(void *arg)
{
    int *errors = arg;
    int i;

    for (i = 0; i < ROUNDS; i++)
        if (put_string("save/slot", i & 1 ? "odd" : "even") != VR_OK)
            (*errors)++;
    return NULL;
}

/* A reader on another thread never finds the file missing or partial, and its
 * recovery does not disturb a write in progress. */
static void test_threads(void)
{
    pthread_t thread;
    int write_errors = 0, read_errors = 0;
    int i;

    reset();
    CHECK(put_string("save/slot", "even") == VR_OK);
    CHECK(pthread_create(&thread, NULL, writer, &write_errors) == 0);
    for (i = 0; i < ROUNDS; i++) {
        vr_file *file = NULL;
        char buf[8];
        size_t n = 0;

        if (vr_file_open("save/slot", &file) != VR_OK ||
            vr_file_read(file, buf, sizeof(buf), &n) != VR_OK ||
            !((n == 3 && !memcmp(buf, "odd", 3)) || (n == 4 && !memcmp(buf, "even", 4))))
            read_errors++;
        vr_file_close(file);
    }
    CHECK(pthread_join(thread, NULL) == 0);
    CHECK(write_errors == 0);
    CHECK(read_errors == 0);
    CHECK(strays(g_root) == 0);
}

int main(void)
{
    const char *base = getenv("TMPDIR");
    char temp[PATH_MAX];

    if (!base || !*base || strlen(base) > 200)
        base = "/tmp";
    snprintf(temp, sizeof(temp), "%s%svr_fs_XXXXXX", base,
             base[strlen(base) - 1] == '/' ? "" : "/");
    if (!mkdtemp(temp)) {
        perror("mkdtemp");
        return 1;
    }
    snprintf(g_root, sizeof(g_root), "%.1000s/root", temp);
    snprintf(g_outside, sizeof(g_outside), "%.1000s/outside", temp);

    test_writing_off();
    test_unsafe_writable_dir();
    test_unsafe_paths();
    test_nested_writable_dir();
    test_contents();
    test_folders();
    test_storage_full();
    test_handled_failures();
    test_interrupted_states();
    test_interruptions();
    test_interrupted_recovery();
    test_recovery_scope();
    test_recovery_failures();
    test_symlinks();
    test_listing();
    test_dir_delete();
    test_dir_delete_leftovers();
    test_dir_delete_interrupted();
    test_dir_delete_links_and_failures();
    test_open_handle();
    test_threads();
    vr_platform_shutdown();
    remove_tree(temp);

    if (g_failures)
        fprintf(stderr, "%d check(s) failed\n", g_failures);
    else
        printf("all tests passed\n");
    return g_failures ? 1 : 0;
}
