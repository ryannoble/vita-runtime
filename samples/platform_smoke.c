#include <stddef.h>
#include <string.h>

#include "vr/vr_fs.h"
#include "vr/vr_input.h"
#include "vr/vr_platform.h"

static int find_smoke_file(const vr_dir_entry *entry, void *user)
{
    if (!strcmp(entry->name, "smoke.txt"))
        *(int *)user = (int)entry->size;
    return 0;
}

/* Creates and deletes an empty folder, then writes, replaces, appends, reads
 * back, lists and deletes one small file in the writable folder. Returns
 * nonzero if every step behaved. */
static int save_round_trip(void)
{
    vr_file *file = NULL;
    char buf[16];
    size_t n = 0;
    int listed = -1;
    vr_result results[4];
    int ok;
    vr_result made, removed;

    if (vr_fs_set_writable_dir("save") != VR_OK)
        return 0;
    made = vr_dir_create("save/smoke-dir");
    removed = vr_dir_delete("save/smoke-dir");
    vr_log(VR_LOG_INFO, "save folder: create %d, delete %d", (int)made, (int)removed);
    results[0] = vr_file_write_all("save/smoke.txt", "first", 5);
    results[1] = vr_file_write_all("save/smoke.txt", "second", 6); /* replace */
    results[2] = vr_file_append("save/smoke.txt", "+more", 5);
    ok = vr_file_open("save/smoke.txt", &file) == VR_OK &&
         vr_file_read(file, buf, sizeof(buf), &n) == VR_OK && n == 11 &&
         !memcmp(buf, "second+more", 11);
    vr_file_close(file);
    vr_dir_list("save", find_smoke_file, &listed);
    results[3] = vr_file_delete("save/smoke.txt");
    vr_log(VR_LOG_INFO,
           "save round trip: write %d, replace %d, append %d, read %s, listed size %d, delete %d",
           (int)results[0], (int)results[1], (int)results[2], ok ? "ok" : "failed",
           listed, (int)results[3]);
    return ok && listed == 11 && made == VR_OK && removed == VR_OK &&
           results[0] == VR_OK && results[1] == VR_OK && results[2] == VR_OK &&
           results[3] == VR_OK;
}

/* Original API smoke sample: no game code or data required. */
int main(void)
{
    vr_platform_desc desc = { "vr-platform-smoke", NULL };
    vr_input_state input;
    vr_file *file = NULL;
    vr_result result;
    uint64_t start, elapsed;
    int saved;

    if (vr_platform_init(&desc) != VR_OK)
        return 1;
    start = vr_time_us();
    vr_sleep_us(2000);
    elapsed = vr_time_us() - start;
    vr_log(VR_LOG_INFO, "elapsed after 2000 us sleep: %llu us",
           (unsigned long long)elapsed);
    vr_input_set_deadzone(0.15f);
    vr_input_poll(&input);
    result = vr_file_open("missing.txt", &file);
    vr_log(VR_LOG_INFO, "file open result: %d; input buttons: %lu",
           (int)result, (unsigned long)input.buttons);
    vr_file_close(file);
    saved = save_round_trip();
    vr_platform_shutdown();
    return elapsed >= 2000 && saved ? 0 : 1;
}
