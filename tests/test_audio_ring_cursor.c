/* vr_audio_ring_get_play_cursor_frames while the mixer runs on another thread.
 *
 * This test is its own audio backend, so the host one is not linked: its
 * unlock can run the mixer at a chosen moment, which places a mixer block
 * between any two steps of a call without relying on thread timing. */

#include <stdio.h>

#include "vr/vr_audio_ring.h"
#include "audio_internal.h"

static int g_failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++;                                                    \
        }                                                                    \
    } while (0)

static int g_unlocks_left; /* run the mixer after this many more unlocks */
static int g_mixed;

void vr__audio_lock(void)
{
}

void vr__audio_unlock(void)
{
    int16_t out[16 * 2];

    if (g_unlocks_left && !--g_unlocks_left) {
        g_mixed = 1;
        vr_audio_render(out, 16);
    }
}

vr_result vr__audio_backend_start(int rate)
{
    (void)rate;
    return VR_OK;
}

void vr__audio_backend_stop(void)
{
}

/* A one-shot that ends while its cursor is being read reports where it was or
 * the resting cursor 0, never the frame it started from. */
static void test_end_during_read(void)
{
    vr_audio_ring_desc d = { 1, 48000, 8 };
    int16_t out[2 * 2];
    int after;

    for (after = 1; after <= 4; after++) {
        vr_audio_ring *ring = NULL;
        size_t cursor;

        CHECK(vr_audio_ring_create(&d, &ring) == VR_OK);
        CHECK(vr_audio_ring_set_play_cursor_frames(ring, 3) == VR_OK);
        CHECK(vr_audio_ring_play(ring, NULL) == VR_OK);
        vr_audio_render(out, 2);

        g_mixed = 0;
        g_unlocks_left = after;
        cursor = vr_audio_ring_get_play_cursor_frames(ring);
        g_unlocks_left = 0;

        if (cursor != 5 && cursor != 0)
            fprintf(stderr, "mixed after unlock %d: cursor %d\n", after, (int)cursor);
        CHECK(cursor == 5 || cursor == 0);
        CHECK(after > 1 || g_mixed);
        if (g_mixed)
            CHECK(vr_audio_ring_get_play_cursor_frames(ring) == 0);
        vr_audio_ring_destroy(ring);
    }
}

int main(void)
{
    CHECK(vr_audio_init(NULL) == VR_OK);
    test_end_during_read();
    vr_audio_shutdown();

    if (g_failures) {
        fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    printf("all audio_ring cursor tests passed\n");
    return 0;
}
