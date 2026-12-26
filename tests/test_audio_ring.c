/* vr_audio_ring: circular PCM push-streaming helper, using the host backend
 * without a device so playback only advances via vr_audio_render. */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "vr/vr_audio_3d.h"
#include "vr/vr_audio_ring.h"

static int g_failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++;                                                    \
        }                                                                    \
    } while (0)

static int16_t g_out[8192 * 2];

static void test_null_and_invalid_args(void)
{
    vr_audio_ring_desc d;
    vr_audio_ring *ring = NULL;
    int16_t *seg1 = NULL, *seg2 = NULL;
    size_t seg1_frames = 0, seg2_frames = 0;
    int16_t buf[4] = { 0 };
    vr_play_params p;

    d.channels = 1; d.sample_rate = 48000; d.capacity_frames = 8;
    CHECK(vr_audio_ring_create(NULL, &ring) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_ring_create(&d, NULL) == VR_ERR_INVALID_ARG);

    d.channels = 0;
    CHECK(vr_audio_ring_create(&d, &ring) == VR_ERR_INVALID_ARG);
    d.channels = 3;
    CHECK(vr_audio_ring_create(&d, &ring) == VR_ERR_INVALID_ARG);
    d.channels = 1; d.sample_rate = 0;
    CHECK(vr_audio_ring_create(&d, &ring) == VR_ERR_INVALID_ARG);
    d.sample_rate = -1;
    CHECK(vr_audio_ring_create(&d, &ring) == VR_ERR_INVALID_ARG);
    d.sample_rate = 48000; d.capacity_frames = 0;
    CHECK(vr_audio_ring_create(&d, &ring) == VR_ERR_INVALID_ARG);
    d.channels = 2; d.capacity_frames = SIZE_MAX / 2; /* overflows capacity*channels*sizeof(int16_t) */
    CHECK(vr_audio_ring_create(&d, &ring) == VR_ERR_INVALID_ARG);
    CHECK(ring == NULL);

    /* NULL safety on the rest of the API. */
    vr_audio_ring_destroy(NULL);
    vr_audio_ring_stop(NULL);
    vr_audio_ring_set_paused(NULL, 1);
    CHECK(vr_audio_ring_is_playing(NULL) == 0);
    CHECK(vr_audio_ring_voice(NULL) == 0);
    CHECK(vr_audio_ring_capacity_frames(NULL) == 0);
    CHECK(vr_audio_ring_get_play_cursor_frames(NULL) == 0);
    CHECK(vr_audio_ring_play(NULL, NULL) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_ring_set_play_cursor_frames(NULL, 0) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_ring_lock(NULL, 0, 1, &seg1, &seg1_frames, &seg2, &seg2_frames) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_ring_unlock(NULL, 0) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_ring_write(NULL, 0, buf, 1) == VR_ERR_INVALID_ARG);

    d.channels = 1; d.sample_rate = 48000; d.capacity_frames = 8;
    CHECK(vr_audio_ring_create(&d, &ring) == VR_OK);
    CHECK(ring != NULL);

    /* lock: invalid ranges and NULL outputs. */
    CHECK(vr_audio_ring_lock(ring, 8, 1, &seg1, &seg1_frames, &seg2, &seg2_frames) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_ring_lock(ring, 0, 0, &seg1, &seg1_frames, &seg2, &seg2_frames) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_ring_lock(ring, 0, 9, &seg1, &seg1_frames, &seg2, &seg2_frames) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_ring_lock(ring, 0, 1, NULL, &seg1_frames, &seg2, &seg2_frames) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_ring_lock(ring, 0, 1, &seg1, NULL, &seg2, &seg2_frames) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_ring_lock(ring, 0, 1, &seg1, &seg1_frames, NULL, &seg2_frames) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_ring_lock(ring, 0, 1, &seg1, &seg1_frames, &seg2, NULL) == VR_ERR_INVALID_ARG);

    /* unlock: nothing locked yet. */
    CHECK(vr_audio_ring_unlock(ring, 0) == VR_ERR_INVALID_ARG);

    /* write: invalid ranges and NULL. */
    CHECK(vr_audio_ring_write(ring, 8, buf, 1) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_ring_write(ring, 0, buf, 9) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_ring_write(ring, 0, NULL, 1) == VR_ERR_INVALID_ARG);

    /* set_play_cursor_frames: out of range. */
    CHECK(vr_audio_ring_set_play_cursor_frames(ring, 8) == VR_ERR_INVALID_ARG);

    /* play: invalid pitch. */
    vr_play_params_default(&p);
    p.pitch = 0.0f;
    CHECK(vr_audio_ring_play(ring, &p) == VR_ERR_INVALID_ARG);
    p.pitch = -1.0f;
    CHECK(vr_audio_ring_play(ring, &p) == VR_ERR_INVALID_ARG);
    CHECK(!vr_audio_ring_is_playing(ring));

    vr_audio_ring_destroy(ring);
}

static void test_lock_unlock(void)
{
    vr_audio_ring_desc d = { 1, 48000, 8 };
    vr_audio_ring *ring = NULL;
    int16_t *seg1, *seg2;
    size_t seg1_frames, seg2_frames;
    int i;

    CHECK(vr_audio_ring_create(&d, &ring) == VR_OK);

    /* Linear lock: offset 2, count 3 (8 - 2 = 6 >= 3, no wrap). */
    CHECK(vr_audio_ring_lock(ring, 2, 3, &seg1, &seg1_frames, &seg2, &seg2_frames) == VR_OK);
    CHECK(seg1_frames == 3 && seg2 == NULL && seg2_frames == 0);
    for (i = 0; i < 3; i++)
        seg1[i] = (int16_t)(100 + i);
    CHECK(vr_audio_ring_unlock(ring, 3) == VR_OK);

    /* Read the whole ring back to confirm the linear write landed correctly. */
    CHECK(vr_audio_ring_lock(ring, 0, 8, &seg1, &seg1_frames, &seg2, &seg2_frames) == VR_OK);
    CHECK(seg1_frames == 8 && seg2 == NULL && seg2_frames == 0);
    CHECK(seg1[2] == 100 && seg1[3] == 101 && seg1[4] == 102);
    CHECK(vr_audio_ring_unlock(ring, 0) == VR_OK); /* read-only: nothing written */

    /* Wrapped lock: offset 6, count 4 (8 - 6 = 2 tail, 2 head). */
    CHECK(vr_audio_ring_lock(ring, 6, 4, &seg1, &seg1_frames, &seg2, &seg2_frames) == VR_OK);
    CHECK(seg1_frames == 2 && seg2_frames == 2 && seg2 != NULL);
    seg1[0] = 200; seg1[1] = 201;
    seg2[0] = 202; seg2[1] = 203;
    CHECK(vr_audio_ring_unlock(ring, 4) == VR_OK);

    /* Confirm the wrap landed at indices 6, 7, 0, 1. */
    CHECK(vr_audio_ring_lock(ring, 0, 8, &seg1, &seg1_frames, &seg2, &seg2_frames) == VR_OK);
    CHECK(seg1[6] == 200 && seg1[7] == 201 && seg1[0] == 202 && seg1[1] == 203);
    CHECK(vr_audio_ring_unlock(ring, 0) == VR_OK);

    vr_audio_ring_destroy(ring);
}

static void test_double_lock_and_bad_unlock(void)
{
    vr_audio_ring_desc d = { 1, 48000, 8 };
    vr_audio_ring *ring = NULL;
    int16_t *seg1, *seg2;
    size_t seg1_frames, seg2_frames;
    int16_t buf[1] = { 0 };

    CHECK(vr_audio_ring_create(&d, &ring) == VR_OK);

    CHECK(vr_audio_ring_lock(ring, 0, 4, &seg1, &seg1_frames, &seg2, &seg2_frames) == VR_OK);
    CHECK(vr_audio_ring_lock(ring, 1, 2, &seg1, &seg1_frames, &seg2, &seg2_frames) == VR_ERR_INVALID_ARG);

    /* written_frames > the locked count is rejected and the lock stays held. */
    CHECK(vr_audio_ring_unlock(ring, 5) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_ring_lock(ring, 1, 2, &seg1, &seg1_frames, &seg2, &seg2_frames) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_ring_write(ring, 0, buf, 1) == VR_ERR_INVALID_ARG);

    CHECK(vr_audio_ring_unlock(ring, 4) == VR_OK);
    CHECK(vr_audio_ring_unlock(ring, 0) == VR_ERR_INVALID_ARG); /* already unlocked */

    vr_audio_ring_destroy(ring);
}

static void test_write(void)
{
    vr_audio_ring_desc d = { 1, 48000, 6 };
    vr_audio_ring *ring = NULL;
    int16_t linear[3] = { 10, 20, 30 };
    int16_t wrap[4] = { 40, 50, 60, 70 };
    int16_t *seg1, *seg2;
    size_t seg1_frames, seg2_frames;

    CHECK(vr_audio_ring_create(&d, &ring) == VR_OK);

    CHECK(vr_audio_ring_write(ring, 1, linear, 3) == VR_OK); /* indices 1,2,3 */
    CHECK(vr_audio_ring_lock(ring, 0, 6, &seg1, &seg1_frames, &seg2, &seg2_frames) == VR_OK);
    CHECK(seg1[0] == 0 && seg1[1] == 10 && seg1[2] == 20 && seg1[3] == 30 && seg1[4] == 0);
    CHECK(vr_audio_ring_unlock(ring, 0) == VR_OK);

    CHECK(vr_audio_ring_write(ring, 4, wrap, 4) == VR_OK); /* indices 4,5,0,1 */
    CHECK(vr_audio_ring_lock(ring, 0, 6, &seg1, &seg1_frames, &seg2, &seg2_frames) == VR_OK);
    CHECK(seg1[4] == 40 && seg1[5] == 50 && seg1[0] == 60 && seg1[1] == 70);
    CHECK(vr_audio_ring_unlock(ring, 0) == VR_OK);

    vr_audio_ring_destroy(ring);
}

static void test_one_shot(void)
{
    vr_audio_desc ad = { 48000, 8 };
    vr_audio_ring_desc d = { 1, 48000, 4 };
    vr_audio_ring *ring = NULL;
    int16_t pcm[4] = { 1000, 2000, 3000, 4000 };
    vr_play_params p;

    vr_audio_shutdown();
    CHECK(vr_audio_init(&ad) == VR_OK);

    CHECK(vr_audio_ring_create(&d, &ring) == VR_OK);
    CHECK(vr_audio_ring_write(ring, 0, pcm, 4) == VR_OK);

    vr_play_params_default(&p);
    p.loop = 0;
    CHECK(vr_audio_ring_play(ring, &p) == VR_OK);
    CHECK(vr_audio_ring_is_playing(ring));
    CHECK(vr_audio_ring_voice(ring) != 0);

    vr_audio_render(g_out, 8); /* 4 valid frames, then 4 past the end */
    CHECK(g_out[0] == 1000 && g_out[1] == 1000);
    CHECK(g_out[2] == 2000 && g_out[3] == 2000);
    CHECK(g_out[4] == 3000 && g_out[5] == 3000);
    CHECK(g_out[6] == 4000 && g_out[7] == 4000);
    CHECK(g_out[8] == 0 && g_out[9] == 0 && g_out[14] == 0 && g_out[15] == 0);

    CHECK(!vr_audio_ring_is_playing(ring));
    CHECK(vr_audio_ring_voice(ring) == 0);
    CHECK(vr_audio_ring_get_play_cursor_frames(ring) == 0);

    vr_audio_ring_destroy(ring);
}

static void test_loop_case(size_t cap)
{
    vr_audio_desc ad = { 48000, 8 };
    vr_audio_ring_desc d = { 1, 48000, cap };
    vr_audio_ring *ring = NULL;
    int16_t *pcm = malloc(cap * sizeof(int16_t));
    vr_play_params p;
    size_t i, frames = cap * 3 + 2;

    for (i = 0; i < cap; i++)
        pcm[i] = (int16_t)(1000 + (int)i);

    vr_audio_shutdown();
    CHECK(vr_audio_init(&ad) == VR_OK);

    CHECK(vr_audio_ring_create(&d, &ring) == VR_OK);
    CHECK(vr_audio_ring_write(ring, 0, pcm, cap) == VR_OK);

    vr_play_params_default(&p);
    p.loop = 1;
    CHECK(vr_audio_ring_play(ring, &p) == VR_OK);

    vr_audio_render(g_out, frames);
    for (i = 0; i < frames; i++) {
        int16_t expect = (int16_t)(1000 + (int)(i % cap));
        CHECK(g_out[2 * i] == expect && g_out[2 * i + 1] == expect);
    }
    CHECK(vr_audio_ring_is_playing(ring));
    CHECK(vr_audio_ring_get_play_cursor_frames(ring) == frames % cap);

    vr_audio_ring_destroy(ring);
    free(pcm);
}

static void test_loop(void)
{
    test_loop_case(3);
    test_loop_case(5);
    test_loop_case(1024); /* longer than one 512-frame mix block */
}

/* Stereo frames keep their channels, across the wrap, from a non-zero start. */
static void test_stereo(void)
{
    vr_audio_desc ad = { 48000, 8 };
    vr_audio_ring_desc d = { 2, 48000, 3 };
    vr_audio_ring *ring = NULL;
    int16_t pcm[6] = { 10, -10, 20, -20, 30, -30 };
    vr_play_params p;
    int i;

    vr_audio_shutdown();
    CHECK(vr_audio_init(&ad) == VR_OK);
    CHECK(vr_audio_ring_create(&d, &ring) == VR_OK);
    CHECK(vr_audio_ring_write(ring, 0, pcm, 3) == VR_OK);
    CHECK(vr_audio_ring_set_play_cursor_frames(ring, 2) == VR_OK);
    vr_play_params_default(&p);
    p.loop = 1;
    CHECK(vr_audio_ring_play(ring, &p) == VR_OK);
    vr_audio_render(g_out, 7);
    for (i = 0; i < 7; i++) {
        int frame = (2 + i) % 3;
        CHECK(g_out[2 * i] == pcm[2 * frame] && g_out[2 * i + 1] == pcm[2 * frame + 1]);
    }
    vr_audio_ring_destroy(ring);
}

static void test_cursor_and_seek(void)
{
    vr_audio_desc ad = { 48000, 8 };
    vr_audio_ring_desc d = { 1, 48000, 5 };
    vr_audio_ring *ring = NULL;
    int16_t pcm[5] = { 10, 20, 30, 40, 50 };
    vr_play_params p;

    vr_audio_shutdown();
    CHECK(vr_audio_init(&ad) == VR_OK);
    CHECK(vr_audio_ring_create(&d, &ring) == VR_OK);
    CHECK(vr_audio_ring_write(ring, 0, pcm, 5) == VR_OK);

    /* Seek while stopped. */
    CHECK(vr_audio_ring_get_play_cursor_frames(ring) == 0);
    CHECK(vr_audio_ring_set_play_cursor_frames(ring, 3) == VR_OK);
    CHECK(vr_audio_ring_get_play_cursor_frames(ring) == 3);
    CHECK(!vr_audio_ring_is_playing(ring));

    /* Play from the seeked cursor, then watch it advance during render. */
    vr_play_params_default(&p);
    p.loop = 1;
    CHECK(vr_audio_ring_play(ring, &p) == VR_OK);
    CHECK(vr_audio_ring_get_play_cursor_frames(ring) == 3);
    vr_audio_render(g_out, 2); /* consumes ring[3], ring[4] */
    CHECK(g_out[0] == 40 && g_out[2] == 50);
    CHECK(vr_audio_ring_get_play_cursor_frames(ring) == 0); /* wrapped: 3+2=5 -> 0 */

    /* Seek while playing: the next rendered sample matches immediately. */
    CHECK(vr_audio_ring_set_play_cursor_frames(ring, 1) == VR_OK);
    CHECK(vr_audio_ring_get_play_cursor_frames(ring) == 1);
    vr_audio_render(g_out, 1);
    CHECK(g_out[0] == 20);
    CHECK(vr_audio_ring_get_play_cursor_frames(ring) == 2);

    /* Seek while paused: the cursor moves without producing output, and
     * resuming plays from the new position. */
    vr_audio_ring_set_paused(ring, 1);
    CHECK(vr_audio_ring_set_play_cursor_frames(ring, 4) == VR_OK);
    CHECK(vr_audio_ring_get_play_cursor_frames(ring) == 4);
    vr_audio_render(g_out, 1);
    CHECK(g_out[0] == 0);
    CHECK(vr_audio_ring_get_play_cursor_frames(ring) == 4);
    vr_audio_ring_set_paused(ring, 0);
    vr_audio_render(g_out, 1);
    CHECK(g_out[0] == 50);

    /* Out-of-range seek is rejected. */
    CHECK(vr_audio_ring_set_play_cursor_frames(ring, 5) == VR_ERR_INVALID_ARG);

    vr_audio_ring_destroy(ring);
}

static void test_pause_resume(void)
{
    vr_audio_desc ad = { 48000, 8 };
    vr_audio_ring_desc d = { 1, 48000, 4 };
    vr_audio_ring *ring = NULL;
    int16_t pcm[4] = { 5, 6, 7, 8 };
    vr_play_params p;
    int i;

    vr_audio_shutdown();
    CHECK(vr_audio_init(&ad) == VR_OK);
    CHECK(vr_audio_ring_create(&d, &ring) == VR_OK);
    CHECK(vr_audio_ring_write(ring, 0, pcm, 4) == VR_OK);

    vr_play_params_default(&p);
    p.loop = 1;
    CHECK(vr_audio_ring_play(ring, &p) == VR_OK);

    for (i = 0; i < 5; i++) {
        vr_audio_ring_set_paused(ring, 1);
        CHECK(vr_audio_ring_is_playing(ring)); /* paused still counts as active */
        vr_audio_render(g_out, 3);
        CHECK(g_out[0] == 0 && g_out[2] == 0 && g_out[4] == 0); /* no advance while paused */
        vr_audio_ring_set_paused(ring, 0);
    }
    CHECK(vr_audio_ring_get_play_cursor_frames(ring) == 0); /* never advanced */

    vr_audio_render(g_out, 1);
    CHECK(g_out[0] == 5);
    CHECK(vr_audio_ring_get_play_cursor_frames(ring) == 1);

    vr_audio_ring_destroy(ring);
}

static void test_live_refill(void)
{
    vr_audio_desc ad = { 48000, 8 };
    vr_audio_ring_desc d = { 1, 48000, 1040 };
    vr_audio_ring *ring = NULL;
    int16_t *pcm = malloc(1040 * sizeof(int16_t));
    int16_t refill[2] = { 9000, 9001 };
    vr_play_params p;
    size_t i;

    for (i = 0; i < 1040; i++)
        pcm[i] = (int16_t)i;

    vr_audio_shutdown();
    CHECK(vr_audio_init(&ad) == VR_OK);
    CHECK(vr_audio_ring_create(&d, &ring) == VR_OK);
    CHECK(vr_audio_ring_write(ring, 0, pcm, 1040) == VR_OK);

    vr_play_params_default(&p);
    p.loop = 1;
    CHECK(vr_audio_ring_play(ring, &p) == VR_OK);

    /* Play across several mix blocks, stopping just short of the frames
     * about to be replaced. */
    vr_audio_render(g_out, 1023);
    CHECK(vr_audio_ring_get_play_cursor_frames(ring) == 1023);

    /* Overwrite frames 1024-1025 ahead of the cursor, before they're read. */
    CHECK(vr_audio_ring_write(ring, 1024, refill, 2) == VR_OK);

    /* Playback picks up the fresh data. */
    vr_audio_render(g_out, 2);
    CHECK(g_out[0] == 1023);
    CHECK(g_out[2] == 9000);

    vr_audio_ring_destroy(ring);
    free(pcm);
}

/* The documented guarantee: anything written at or ahead of the play cursor
 * before the mixer gets there is heard, however close to the cursor. */
static void test_write_at_cursor_case(size_t cap, int loop, size_t ahead, int use_lock)
{
    vr_audio_desc ad = { 48000, 8 };
    vr_audio_ring_desc d = { 1, 48000, cap };
    vr_audio_ring *ring = NULL;
    int16_t pcm[8];
    int16_t *seg1, *seg2;
    size_t seg1_frames, seg2_frames, cursor, offset, i;
    vr_play_params p;

    for (i = 0; i < 8; i++)
        pcm[i] = (int16_t)(1000 + (int)i);

    vr_audio_shutdown();
    CHECK(vr_audio_init(&ad) == VR_OK);
    CHECK(vr_audio_ring_create(&d, &ring) == VR_OK);
    vr_play_params_default(&p);
    p.loop = loop;
    CHECK(vr_audio_ring_play(ring, &p) == VR_OK);
    vr_audio_render(g_out, 3); /* the ring is all silence so far */

    cursor = vr_audio_ring_get_play_cursor_frames(ring);
    CHECK(cursor == 3);
    offset = cursor + ahead;
    if (use_lock) {
        CHECK(vr_audio_ring_lock(ring, offset, 8, &seg1, &seg1_frames, &seg2, &seg2_frames) ==
              VR_OK);
        CHECK(seg1_frames == 8 && seg2_frames == 0);
        for (i = 0; i < 8; i++)
            seg1[i] = pcm[i];
        CHECK(vr_audio_ring_unlock(ring, 8) == VR_OK);
    } else {
        CHECK(vr_audio_ring_write(ring, offset, pcm, 8) == VR_OK);
    }

    vr_audio_render(g_out, ahead + 8);
    for (i = 0; i < ahead; i++)
        CHECK(g_out[2 * i] == 0);
    for (i = 0; i < 8; i++)
        CHECK(g_out[2 * (ahead + i)] == pcm[i]);

    vr_audio_ring_destroy(ring);
}

static void test_write_at_cursor(void)
{
    int loop, use_lock;

    for (loop = 0; loop <= 1; loop++)
        for (use_lock = 0; use_lock <= 1; use_lock++) {
            test_write_at_cursor_case(4096, loop, 0, use_lock);
            test_write_at_cursor_case(4096, loop, 100, use_lock);
            test_write_at_cursor_case(64, loop, 20, use_lock); /* a very small ring */
        }
}

static void *mix_until_done(void *arg)
{
    static int16_t out[64 * 2];
    int i;

    (void)arg;
    for (i = 0; i < 2000; i++)
        vr_audio_render(out, 64);
    return NULL;
}

/* The cursor is read while another thread mixes. Build with
 * -fsanitize=thread to check the accesses. */
static void test_cursor_while_mixing(void)
{
    vr_audio_desc ad = { 48000, 8 };
    vr_audio_ring_desc d = { 1, 48000, 1000 };
    vr_audio_ring *ring = NULL;
    vr_play_params p;
    pthread_t mixer;
    int i;

    vr_audio_shutdown();
    CHECK(vr_audio_init(&ad) == VR_OK);
    CHECK(vr_audio_ring_create(&d, &ring) == VR_OK);
    vr_play_params_default(&p);
    p.loop = 1;
    CHECK(vr_audio_ring_play(ring, &p) == VR_OK);
    CHECK(pthread_create(&mixer, NULL, mix_until_done, NULL) == 0);
    for (i = 0; i < 2000; i++)
        CHECK(vr_audio_ring_get_play_cursor_frames(ring) < 1000);
    CHECK(pthread_join(mixer, NULL) == 0);
    CHECK(vr_audio_ring_get_play_cursor_frames(ring) == 2000 * 64 % 1000);
    vr_audio_ring_destroy(ring);
}

static void test_voice_and_3d_apply(void)
{
    vr_audio_desc ad = { 48000, 8 };
    vr_audio_ring_desc d = { 1, 48000, 4 };
    vr_audio_ring *ring = NULL;
    int16_t pcm[4] = { 10000, 10000, 10000, 10000 };
    vr_audio_source_3d s;
    vr_play_params p;
    vr_voice v;

    vr_audio_shutdown();
    CHECK(vr_audio_init(&ad) == VR_OK);
    CHECK(vr_audio_ring_create(&d, &ring) == VR_OK);
    CHECK(vr_audio_ring_write(ring, 0, pcm, 4) == VR_OK);

    CHECK(vr_audio_ring_voice(ring) == 0); /* not playing yet */

    vr_play_params_default(&p);
    p.loop = 1;
    CHECK(vr_audio_ring_play(ring, &p) == VR_OK);

    v = vr_audio_ring_voice(ring);
    CHECK(v != 0);

    vr_audio_source_3d_default(&s);
    s.position.x = 5.0f; /* hard right */
    s.min_distance = 10.0f; /* isolate pan from distance attenuation */
    s.max_distance = 1000.0f;
    CHECK(vr_audio_3d_apply(v, NULL, &s, 1.0f, 1.0f) == VR_OK);

    vr_audio_render(g_out, 2);
    CHECK(g_out[0] == 0);   /* left: silent */
    CHECK(g_out[1] > 9000); /* right: near full */

    vr_audio_ring_stop(ring);
    CHECK(vr_audio_ring_voice(ring) == 0);

    vr_audio_ring_destroy(ring);
}

static void test_stop_and_destroy_while_playing(void)
{
    vr_audio_desc ad = { 48000, 8 };
    vr_audio_ring_desc d = { 1, 48000, 8 };
    vr_audio_ring *ring = NULL;
    int16_t pcm[8];
    vr_play_params p;
    int i;

    for (i = 0; i < 8; i++)
        pcm[i] = (int16_t)(100 * i);

    vr_audio_shutdown();
    CHECK(vr_audio_init(&ad) == VR_OK);

    CHECK(vr_audio_ring_create(&d, &ring) == VR_OK);
    CHECK(vr_audio_ring_write(ring, 0, pcm, 8) == VR_OK);
    vr_play_params_default(&p);
    p.loop = 1;
    CHECK(vr_audio_ring_play(ring, &p) == VR_OK);
    vr_audio_render(g_out, 3);
    CHECK(vr_audio_ring_is_playing(ring));

    vr_audio_ring_stop(ring);
    CHECK(!vr_audio_ring_is_playing(ring));
    CHECK(vr_audio_ring_get_play_cursor_frames(ring) == 0);
    vr_audio_render(g_out, 3); /* no crash with the voice already gone */
    CHECK(g_out[0] == 0);

    CHECK(vr_audio_ring_play(ring, &p) == VR_OK);
    vr_audio_render(g_out, 3);
    CHECK(vr_audio_ring_is_playing(ring));

    vr_audio_ring_destroy(ring); /* destroy while actively playing: no crash */

    vr_audio_render(g_out, 3); /* the mixer is still fine afterward */
}

int main(void)
{
    CHECK(vr_audio_init(NULL) == VR_OK);

    test_null_and_invalid_args();
    test_lock_unlock();
    test_double_lock_and_bad_unlock();
    test_write();
    test_one_shot();
    test_loop();
    test_stereo();
    test_cursor_and_seek();
    test_pause_resume();
    test_live_refill();
    test_write_at_cursor();
    test_cursor_while_mixing();
    test_voice_and_3d_apply();
    test_stop_and_destroy_while_playing();

    vr_audio_shutdown();

    if (g_failures) {
        fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    printf("all audio_ring tests passed\n");
    return 0;
}
