/* vr_audio_3d: listener/source geometry to volume/pan/pitch, and degenerate
 * input handling. Uses the host backend without a device for the apply test. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "vr/vr_audio_3d.h"

static int g_failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++;                                                    \
        }                                                                    \
    } while (0)

#define CHECK_NEAR(a, b, eps)                                                \
    do {                                                                     \
        float _a = (a), _b = (b), _eps = (eps);                             \
        if (!(fabsf(_a - _b) <= _eps)) {                                     \
            fprintf(stderr, "%s:%d: CHECK_NEAR failed: %s (%f) vs %s (%f)\n", \
                    __FILE__, __LINE__, #a, (double)_a, #b, (double)_b);     \
            g_failures++;                                                    \
        }                                                                    \
    } while (0)

static int16_t g_out[4096 * 2];

static void test_defaults(void)
{
    vr_audio_listener l;
    vr_audio_source_3d s;

    vr_audio_listener_default(&l);
    CHECK(l.position.x == 0.0f && l.position.y == 0.0f && l.position.z == 0.0f);
    CHECK(l.velocity.x == 0.0f && l.velocity.y == 0.0f && l.velocity.z == 0.0f);
    CHECK(l.forward.x == 0.0f && l.forward.y == 0.0f && l.forward.z == 1.0f);
    CHECK(l.up.x == 0.0f && l.up.y == 1.0f && l.up.z == 0.0f);
    CHECK(l.distance_factor == 1.0f);
    CHECK(l.rolloff_factor == 1.0f);
    CHECK(l.doppler_factor == 1.0f);
    CHECK(l.speed_of_sound == 343.0f);

    vr_audio_source_3d_default(&s);
    CHECK(s.position.x == 0.0f && s.position.y == 0.0f && s.position.z == 0.0f);
    CHECK(s.velocity.x == 0.0f && s.velocity.y == 0.0f && s.velocity.z == 0.0f);
    CHECK(s.cone_direction.x == 0.0f && s.cone_direction.y == 0.0f && s.cone_direction.z == 1.0f);
    CHECK(s.min_distance == 1.0f);
    CHECK(s.max_distance == 1000.0f);
    CHECK(s.inside_cone_deg == 360.0f);
    CHECK(s.outside_cone_deg == 360.0f);
    CHECK(s.cone_outside_volume == 1.0f);
    CHECK(s.mode == VR_AUDIO_3D_NORMAL);
}

static void test_null_and_invalid_args(void)
{
    vr_audio_source_3d s;
    vr_audio_3d_result out;

    vr_audio_source_3d_default(&s);
    CHECK(vr_audio_3d_compute(NULL, NULL, 1.0f, 1.0f, &out) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_3d_compute(NULL, &s, 1.0f, 1.0f, NULL) == VR_ERR_INVALID_ARG);

    /* listener == NULL alone is fine; it behaves like the default listener. */
    CHECK(vr_audio_3d_compute(NULL, &s, 1.0f, 1.0f, &out) == VR_OK);

    CHECK(vr_audio_3d_compute(NULL, &s, 1.0f, 0.0f, &out) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_3d_compute(NULL, &s, 1.0f, -1.0f, &out) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_3d_compute(NULL, &s, 1.0f, NAN, &out) == VR_ERR_INVALID_ARG);
    CHECK(vr_audio_3d_compute(NULL, &s, 1.0f, INFINITY, &out) == VR_ERR_INVALID_ARG);
}

static void test_disabled_mode(void)
{
    vr_audio_source_3d s;
    vr_audio_3d_result out;

    vr_audio_source_3d_default(&s);
    s.mode = VR_AUDIO_3D_DISABLED;
    s.position.x = 1000.0f; /* geometry must be ignored entirely */

    CHECK(vr_audio_3d_compute(NULL, &s, 0.5f, 2.0f, &out) == VR_OK);
    CHECK(out.volume == 0.5f && out.pan == 0.0f && out.pitch == 2.0f);

    CHECK(vr_audio_3d_compute(NULL, &s, 1.5f, 1.0f, &out) == VR_OK);
    CHECK(out.volume == 1.0f); /* clamped */

    CHECK(vr_audio_3d_compute(NULL, &s, -3.0f, 1.0f, &out) == VR_OK);
    CHECK(out.volume == 0.0f); /* clamped */

    CHECK(vr_audio_3d_compute(NULL, &s, NAN, 1.0f, &out) == VR_OK);
    CHECK(out.volume == 0.0f); /* sanitized */
}

static void test_head_relative_ignores_world_transform(void)
{
    vr_audio_listener default_listener, weird_listener;
    vr_audio_source_3d s;
    vr_audio_3d_result out_a, out_b;

    vr_audio_listener_default(&default_listener);

    weird_listener = default_listener;
    weird_listener.position.x = 500.0f;
    weird_listener.position.y = -200.0f;
    weird_listener.position.z = 73.0f;
    weird_listener.velocity.x = 40.0f;
    weird_listener.forward.x = 1.0f; weird_listener.forward.y = 0.0f; weird_listener.forward.z = 0.0f;
    weird_listener.up.x = 0.0f; weird_listener.up.y = 0.0f; weird_listener.up.z = -1.0f;

    vr_audio_source_3d_default(&s);
    s.mode = VR_AUDIO_3D_HEAD_RELATIVE;
    s.position.x = 5.0f; /* 5 units "to the right", in head space */
    s.min_distance = 1.0f;
    s.max_distance = 1000.0f;

    CHECK(vr_audio_3d_compute(&default_listener, &s, 1.0f, 1.0f, &out_a) == VR_OK);
    CHECK(vr_audio_3d_compute(&weird_listener, &s, 1.0f, 1.0f, &out_b) == VR_OK);

    CHECK_NEAR(out_a.volume, out_b.volume, 1e-5f);
    CHECK_NEAR(out_a.pan, out_b.pan, 1e-5f);
    CHECK_NEAR(out_a.pitch, out_b.pitch, 1e-5f);
    CHECK_NEAR(out_a.pan, 1.0f, 1e-5f); /* canonical right is (1,0,0) */
}

static void test_distance_attenuation(void)
{
    vr_audio_source_3d s;
    vr_audio_listener l;
    vr_audio_3d_result out;

    vr_audio_listener_default(&l);
    vr_audio_source_3d_default(&s);
    s.min_distance = 1.0f;
    s.max_distance = 10.0f;
    l.rolloff_factor = 1.0f;

    /* d <= min: full attenuation (1.0). */
    s.position.x = 0.0f; s.position.y = 0.0f; s.position.z = 0.5f;
    CHECK(vr_audio_3d_compute(&l, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.volume, 1.0f, 1e-5f);

    /* d == 0: same as above (coincident). */
    s.position.z = 0.0f;
    CHECK(vr_audio_3d_compute(&l, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.volume, 1.0f, 1e-5f);

    /* d = 2 * min, rolloff = 1: att = min/(min + (d - min)) = 1/2. */
    s.position.z = 2.0f;
    CHECK(vr_audio_3d_compute(&l, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.volume, 0.5f, 1e-5f);

    /* d > max: clamps to max (10) before the curve -> 1/(1+1*(10-1)) = 0.1. */
    s.position.z = 500.0f;
    CHECK(vr_audio_3d_compute(&l, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.volume, 0.1f, 1e-5f);

    /* rolloff = 0: no falloff regardless of distance. */
    l.rolloff_factor = 0.0f;
    s.position.z = 900.0f;
    CHECK(vr_audio_3d_compute(&l, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.volume, 1.0f, 1e-5f);
}

static void test_pan_axes(void)
{
    vr_audio_source_3d s;
    vr_audio_3d_result out;

    vr_audio_source_3d_default(&s);
    s.min_distance = 1.0f;
    s.max_distance = 1000.0f;

    s.position.x = 5.0f; s.position.y = 0.0f; s.position.z = 0.0f;
    CHECK(vr_audio_3d_compute(NULL, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.pan, 1.0f, 1e-5f); /* right */

    s.position.x = -5.0f;
    CHECK(vr_audio_3d_compute(NULL, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.pan, -1.0f, 1e-5f); /* left */

    s.position.x = 0.0f; s.position.z = 5.0f;
    CHECK(vr_audio_3d_compute(NULL, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.pan, 0.0f, 1e-5f); /* front: centered */

    s.position.z = -5.0f;
    CHECK(vr_audio_3d_compute(NULL, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.pan, 0.0f, 1e-5f); /* behind: centered */

    s.position.x = 0.0f; s.position.y = 0.0f; s.position.z = 0.0f;
    CHECK(vr_audio_3d_compute(NULL, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.pan, 0.0f, 1e-5f); /* coincident with listener */
}

static void test_rotated_listener_orientation(void)
{
    vr_audio_listener l;
    vr_audio_source_3d s;
    vr_audio_3d_result out;

    vr_audio_listener_default(&l);
    l.forward.x = 1.0f; l.forward.y = 0.0f; l.forward.z = 0.0f; /* facing +X */
    l.up.x = 0.0f; l.up.y = 1.0f; l.up.z = 0.0f;

    vr_audio_source_3d_default(&s);
    s.position.x = 0.0f; s.position.y = 0.0f; s.position.z = 5.0f; /* world +Z */

    /* right = normalize(cross(up, forward)) = cross((0,1,0),(1,0,0)) = (0,0,-1). */
    CHECK(vr_audio_3d_compute(&l, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.pan, -1.0f, 1e-5f);
}

static void test_cone_attenuation(void)
{
    vr_audio_source_3d s;
    vr_audio_3d_result out;

    vr_audio_source_3d_default(&s);
    s.position.x = 0.0f; s.position.y = 0.0f; s.position.z = 5.0f;
    s.min_distance = 10.0f; /* d <= min_distance: distance attenuation is pinned to 1.0 */
    s.max_distance = 1000.0f;
    s.inside_cone_deg = 60.0f;
    s.outside_cone_deg = 120.0f;
    s.cone_outside_volume = 0.3f;

    /* Inside the cone: source faces back toward the listener. */
    s.cone_direction.x = 0.0f; s.cone_direction.y = 0.0f; s.cone_direction.z = -1.0f;
    CHECK(vr_audio_3d_compute(NULL, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.volume, 1.0f, 1e-4f);

    /* Outside the cone: source faces away from the listener (angle = 180deg). */
    s.cone_direction.x = 0.0f; s.cone_direction.y = 0.0f; s.cone_direction.z = 1.0f;
    CHECK(vr_audio_3d_compute(NULL, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.volume, 0.3f, 1e-4f);

    /* Interpolated: angle = 45deg, between in_half (30) and out_half (60). */
    s.cone_direction.x = 0.70710678f; s.cone_direction.y = 0.0f; s.cone_direction.z = -0.70710678f;
    CHECK(vr_audio_3d_compute(NULL, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.volume, 0.65f, 1e-3f);

    /* inside_cone_deg >= 360: cone is skipped entirely (full gain). */
    s.inside_cone_deg = 360.0f;
    CHECK(vr_audio_3d_compute(NULL, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.volume, 1.0f, 1e-5f);
}

static void test_doppler(void)
{
    vr_audio_listener l;
    vr_audio_source_3d s;
    vr_audio_3d_result out;
    const float c = 343.0f;

    vr_audio_listener_default(&l);
    vr_audio_source_3d_default(&s);
    s.min_distance = 1.0f;
    s.max_distance = 1000.0f;
    s.position.z = 10.0f; /* unit_dir (listener -> source) = (0,0,1) */

    /* Approaching: source moves toward the listener (-Z). Pitch goes up. */
    s.velocity.z = -34.3f;
    CHECK(vr_audio_3d_compute(&l, &s, 1.0f, 2.0f, &out) == VR_OK);
    CHECK_NEAR(out.pitch, 2.0f * (c / (c - 34.3f)), 1e-3f);
    CHECK(out.pitch > 2.0f);

    /* Receding: source moves away from the listener (+Z). Pitch goes down. */
    s.velocity.z = 34.3f;
    CHECK(vr_audio_3d_compute(&l, &s, 1.0f, 2.0f, &out) == VR_OK);
    CHECK_NEAR(out.pitch, 2.0f * (c / (c + 34.3f)), 1e-3f);
    CHECK(out.pitch < 2.0f);

    /* Listener moving toward a stationary source: pitch goes up. */
    s.velocity.z = 0.0f;
    l.velocity.z = 34.3f;
    CHECK(vr_audio_3d_compute(&l, &s, 1.0f, 2.0f, &out) == VR_OK);
    CHECK_NEAR(out.pitch, 2.0f * ((c + 34.3f) / c), 1e-3f);
    l.velocity.z = 0.0f;

    /* Extreme receding velocity: the source-side term clamps to 0.9c before
     * the division, keeping the ratio from collapsing toward zero. */
    s.velocity.z = 1.0e6f;
    CHECK(vr_audio_3d_compute(&l, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.pitch, c / (c + 0.9f * c), 1e-3f);

    /* Extreme approaching velocity: the raw ratio would be far above 4.0,
     * but the final doppler multiplier clamps to [0.25, 4.0]. */
    s.velocity.z = -1.0e6f;
    CHECK(vr_audio_3d_compute(&l, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.pitch, 4.0f, 1e-3f);
}

static void test_degenerate_vectors(void)
{
    vr_audio_listener l;
    vr_audio_source_3d s;
    vr_audio_3d_result out;

    /* Collinear forward/up: falls back to the canonical basis. */
    vr_audio_listener_default(&l);
    l.forward.x = 0.0f; l.forward.y = 0.0f; l.forward.z = 1.0f;
    l.up.x = 0.0f; l.up.y = 0.0f; l.up.z = 1.0f; /* parallel to forward */
    vr_audio_source_3d_default(&s);
    s.position.x = 5.0f;
    CHECK(vr_audio_3d_compute(&l, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.pan, 1.0f, 1e-5f);

    /* Zero-length forward vector: also falls back. */
    vr_audio_listener_default(&l);
    l.forward.x = 0.0f; l.forward.y = 0.0f; l.forward.z = 0.0f;
    CHECK(vr_audio_3d_compute(&l, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.pan, 1.0f, 1e-5f);

    /* NaN forward vector: falls back, and the result stays finite. */
    vr_audio_listener_default(&l);
    l.forward.x = NAN;
    CHECK(vr_audio_3d_compute(&l, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK(isfinite(out.pan) && isfinite(out.volume) && isfinite(out.pitch));
    CHECK_NEAR(out.pan, 1.0f, 1e-5f);

    /* NaN source position: sanitized to the origin (coincident). */
    vr_audio_listener_default(&l);
    vr_audio_source_3d_default(&s);
    s.position.x = NAN;
    CHECK(vr_audio_3d_compute(&l, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK(isfinite(out.pan) && isfinite(out.volume) && isfinite(out.pitch));
    CHECK_NEAR(out.pan, 0.0f, 1e-5f);
    CHECK_NEAR(out.volume, 1.0f, 1e-5f);

    /* NaN cone direction: cone attenuation is skipped (full gain). */
    vr_audio_source_3d_default(&s);
    s.position.z = 5.0f;
    s.min_distance = 10.0f; /* isolate cone gain from distance attenuation */
    s.inside_cone_deg = 10.0f;
    s.outside_cone_deg = 20.0f;
    s.cone_outside_volume = 0.0f;
    s.cone_direction.x = NAN;
    CHECK(vr_audio_3d_compute(NULL, &s, 1.0f, 1.0f, &out) == VR_OK);
    CHECK_NEAR(out.volume, 1.0f, 1e-5f);

    /* NaN velocities: Doppler is skipped and pitch passes through. */
    vr_audio_listener_default(&l);
    vr_audio_source_3d_default(&s);
    s.position.z = 5.0f;
    l.velocity.x = NAN;
    CHECK(vr_audio_3d_compute(&l, &s, 1.0f, 3.0f, &out) == VR_OK);
    CHECK(isfinite(out.pitch));
    CHECK_NEAR(out.pitch, 3.0f, 1e-5f);
}

static vr_sound *constant_sound(int16_t value, size_t frames, int rate)
{
    int16_t *pcm = malloc(frames * sizeof(int16_t));
    vr_sound_desc d = { 1, rate, frames, pcm };
    vr_sound *snd = NULL;
    size_t i;

    for (i = 0; i < frames; i++)
        pcm[i] = value;
    CHECK(vr_sound_create(&d, &snd) == VR_OK);
    free(pcm);
    return snd;
}

static void test_apply_to_voice(void)
{
    vr_audio_desc desc = { 48000, 4 };
    vr_audio_source_3d s;
    vr_sound *snd;
    vr_voice v;

    CHECK(vr_audio_init(&desc) == VR_OK);
    snd = constant_sound(10000, 100, 48000);
    v = vr_audio_play(snd, NULL);
    CHECK(v != 0);

    vr_audio_source_3d_default(&s);
    s.position.x = 5.0f; /* hard right */
    s.min_distance = 10.0f; /* d <= min_distance: isolate pan from attenuation */
    s.max_distance = 1000.0f;

    CHECK(vr_audio_3d_apply(v, NULL, &s, 1.0f, 1.0f) == VR_OK);
    vr_audio_render(g_out, 4);
    CHECK(g_out[0] == 0);     /* left: silent */
    CHECK(g_out[1] > 9000);   /* right: near full */

    vr_voice_stop(v);
    vr_sound_destroy(snd);
    vr_audio_shutdown();
}

int main(void)
{
    test_defaults();
    test_null_and_invalid_args();
    test_disabled_mode();
    test_head_relative_ignores_world_transform();
    test_distance_attenuation();
    test_pan_axes();
    test_rotated_listener_orientation();
    test_cone_attenuation();
    test_doppler();
    test_degenerate_vectors();
    test_apply_to_voice();

    if (g_failures) {
        fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    printf("all audio_3d tests passed\n");
    return 0;
}
