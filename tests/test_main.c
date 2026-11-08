#include <stdio.h>
#include <math.h>
#include <string.h>
#include <unistd.h>

#include "vr/vr_fs.h"
#include "vr/vr_input.h"
#include "vr/vr_platform.h"
#include "internal.h"

static int g_failures;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__,      \
                    __LINE__, #cond);                                   \
            g_failures++;                                               \
        }                                                               \
    } while (0)

static void test_path_safety(void)
{
    CHECK(vr__path_is_safe("a.txt"));
    CHECK(vr__path_is_safe("dir/sub/a.txt"));
    CHECK(vr__path_is_safe("dir/..x"));
    CHECK(!vr__path_is_safe(""));
    CHECK(!vr__path_is_safe(NULL));
    CHECK(!vr__path_is_safe("/etc/passwd"));
    CHECK(!vr__path_is_safe(".."));
    CHECK(!vr__path_is_safe("dir/../x"));
    CHECK(!vr__path_is_safe("dir\\x"));
    CHECK(!vr__path_is_safe("ux0:data/x"));
}

static void test_file_read(void)
{
    vr_file *file = NULL;
    char buf[32] = { 0 };
    size_t n = 0;

    CHECK(vr_file_open("hello.txt", &file) == VR_OK);
    if (!file)
        return;
    CHECK(vr_file_size(file) == 11);
    CHECK(vr_file_read(file, buf, sizeof(buf), &n) == VR_OK);
    CHECK(n == 11);
    CHECK(memcmp(buf, "hello vita\n", 11) == 0);
    CHECK(vr_file_seek(file, 6, VR_SEEK_SET) == VR_OK);
    CHECK(vr_file_tell(file) == 6);
    CHECK(vr_file_read(file, buf, 4, &n) == VR_OK && n == 4);
    CHECK(memcmp(buf, "vita", 4) == 0);
    vr_file_close(file);

    CHECK(vr_file_open("missing.txt", &file) == VR_ERR_NOT_FOUND);
    CHECK(vr_file_open("../hello.txt", &file) == VR_ERR_INVALID_ARG);
}

static void test_nested_path_read(void)
{
    vr_file *file = NULL;
    char buf[32] = { 0 };
    size_t n = 0;

    CHECK(vr_file_open("subdir/nested.txt", &file) == VR_OK);
    if (!file)
        return;
    CHECK(vr_file_size(file) == 12);
    CHECK(vr_file_read(file, buf, sizeof(buf), &n) == VR_OK);
    CHECK(n == 12);
    CHECK(memcmp(buf, "nested file\n", 12) == 0);
    vr_file_close(file);
}

/* vr_fs is a read-only *file* API: opening a directory must fail rather
 * than silently succeed with meaningless size/read results. */
static void test_directory_open_rejected(void)
{
    vr_file *file = NULL;

    CHECK(vr_file_open("subdir", &file) == VR_ERR_NOT_FOUND);
    CHECK(file == NULL);
    CHECK(vr_file_open(".", &file) == VR_ERR_NOT_FOUND);
    CHECK(file == NULL);
}

/* A path with no ".." components can still escape the data root if it is,
 * or passes through, a symlink that points outside it. */
static void test_symlink_escape_rejected(void)
{
    vr_file *file = NULL;

    CHECK(vr_file_open("escape_link", &file) == VR_ERR_INVALID_ARG);
    CHECK(file == NULL);
}

static void test_fs_edge_cases(void)
{
    vr_file *file = NULL;
    char buf[16];
    size_t n = 99;
    vr_platform_desc empty_root = { "vr_tests", "" };

    CHECK(vr_file_open("hello.txt", NULL) == VR_ERR_INVALID_ARG);
    CHECK(vr_file_read(NULL, buf, sizeof(buf), &n) == VR_ERR_INVALID_ARG);
    CHECK(vr_file_seek(NULL, 0, VR_SEEK_SET) == VR_ERR_INVALID_ARG);
    CHECK(vr_file_tell(NULL) == -1);
    CHECK(vr_file_size(NULL) == -1);
    vr_file_close(NULL);
    CHECK(vr_platform_init(&empty_root) == VR_ERR_INVALID_ARG);

    CHECK(vr_file_open("hello.txt", &file) == VR_OK);
    if (!file)
        return;
    CHECK(vr_file_read(file, buf, 0, &n) == VR_OK);
    CHECK(n == 0);
    CHECK(vr_file_seek(file, 0, VR_SEEK_END) == VR_OK);
    n = 99;
    CHECK(vr_file_read(file, buf, sizeof(buf), &n) == VR_OK);
    CHECK(n == 0);
    CHECK(vr_file_seek(file, 2, VR_SEEK_SET) == VR_OK);
    CHECK(vr_file_seek(file, 3, VR_SEEK_CUR) == VR_OK);
    CHECK(vr_file_tell(file) == 5);
    CHECK(vr_file_seek(file, 4, VR_SEEK_SET) == VR_OK);
    CHECK(vr_file_size(file) == 11);
    CHECK(vr_file_tell(file) == 4);
    CHECK(vr_file_seek(file, 0, (vr_seek_origin)99) == VR_ERR_INVALID_ARG);
    vr_file_close(file);
}

static void test_time(void)
{
    uint64_t t0 = vr_time_us();
    vr_sleep_us(2000);
    CHECK(vr_time_us() >= t0 + 2000);
}

/* vr_platform_desc.app_name must be copied by vr_platform_init rather than
 * referenced: a caller may build it in a short-lived buffer (e.g. a
 * formatted per-run name) that it reuses or invalidates right after the
 * call returns. */
static void test_app_name_is_copied(void)
{
    char name[32];
    vr_platform_desc temp_desc;
    vr_platform_desc restore_desc = { "vr_tests", NULL };
    char buf[256];
    FILE *tmp;
    int saved_fd;
    long n;

    snprintf(name, sizeof(name), "temp-name");
    temp_desc.app_name = name;
    temp_desc.data_root = "tests/data";
    CHECK(vr_platform_init(&temp_desc) == VR_OK);
    memset(name, 'X', sizeof(name)); /* invalidate the source buffer */

    tmp = tmpfile();
    if (tmp) {
        fflush(stderr);
        saved_fd = dup(fileno(stderr));
        if (saved_fd >= 0) {
            dup2(fileno(tmp), fileno(stderr));
            vr_log(VR_LOG_INFO, "probe");
            fflush(stderr);
            dup2(saved_fd, fileno(stderr));
            close(saved_fd);

            rewind(tmp);
            n = (long)fread(buf, 1, sizeof(buf) - 1, tmp);
            if (n < 0)
                n = 0;
            buf[n] = '\0';

            CHECK(strstr(buf, "temp-name") != NULL);
            CHECK(strstr(buf, "XXXX") == NULL);
        }
        fclose(tmp);
    }

    vr_platform_init(&restore_desc);
}

/* Out-of-range levels (e.g. a value from outside the enum) must not index
 * past the level-name table; they should fall back to a safe label. */
static void test_log_bounds(void)
{
    char buf[256];
    FILE *tmp = tmpfile();
    int saved_fd;
    long n;

    if (!tmp)
        return;
    fflush(stderr);
    saved_fd = dup(fileno(stderr));
    if (saved_fd < 0) {
        fclose(tmp);
        return;
    }
    dup2(fileno(tmp), fileno(stderr));

    vr_log((vr_log_level)99, "out of range %d", 1);
    vr_log(VR_LOG_ERROR, "in range %d", 2);

    fflush(stderr);
    dup2(saved_fd, fileno(stderr));
    close(saved_fd);

    rewind(tmp);
    n = (long)fread(buf, 1, sizeof(buf) - 1, tmp);
    fclose(tmp);
    if (n < 0)
        n = 0;
    buf[n] = '\0';

    CHECK(strstr(buf, "UNKNOWN") != NULL);
    CHECK(strstr(buf, "ERROR") != NULL);
}

static void test_deadzone(void)
{
    const float inputs[][2] = {
        { 0.0f, 0.0f }, { 0.1f, 0.0f }, { 1.0f, 0.0f },
        { 0.0f, -1.0f }, { 0.6f, 0.8f }, { 2.0f, 0.0f },
        { 0.575f, 0.0f }
    };
    const float expected[][2] = {
        { 0.0f, 0.0f }, { 0.0f, 0.0f }, { 1.0f, 0.0f },
        { 0.0f, -1.0f }, { 0.6f, 0.8f }, { 1.0f, 0.0f },
        { 0.5f, 0.0f }
    };
    size_t i;

    CHECK(fabsf(vr__input_deadzone() - 0.15f) < 1e-4f);
    for (i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++) {
        float x = inputs[i][0], y = inputs[i][1];
        vr__apply_deadzone(&x, &y, 0.15f);
        CHECK(fabsf(x - expected[i][0]) < 1e-4f);
        CHECK(fabsf(y - expected[i][1]) < 1e-4f);
    }
    vr_input_set_deadzone(2.0f);
    CHECK(fabsf(vr__input_deadzone() - 0.9f) < 1e-4f);
    vr_input_set_deadzone(-1.0f);
    CHECK(vr__input_deadzone() == 0.0f);
    vr_input_set_deadzone(NAN);
    CHECK(fabsf(vr__input_deadzone() - 0.15f) < 1e-4f);
    vr_input_set_deadzone(0.15f);
}

static void test_input(void)
{
    vr_input_state state;
    memset(&state, 0xff, sizeof(state));
    vr_input_poll(&state);
    CHECK(state.buttons == 0 && state.front_count == 0);
}

int main(int argc, char **argv)
{
    vr_platform_desc desc = { "vr_tests", argc > 1 ? argv[1] : "tests/data" };

    if (vr_platform_init(&desc) != VR_OK) {
        fprintf(stderr, "vr_platform_init failed\n");
        return 1;
    }
    test_path_safety();
    test_file_read();
    test_fs_edge_cases();
    test_nested_path_read();
    test_directory_open_rejected();
    test_symlink_escape_rejected();
    test_time();
    test_deadzone();
    test_app_name_is_copied();
    test_log_bounds();
    test_input();
    vr_platform_shutdown();

    if (g_failures)
        fprintf(stderr, "%d check(s) failed\n", g_failures);
    else
        printf("all tests passed\n");
    return g_failures ? 1 : 0;
}
