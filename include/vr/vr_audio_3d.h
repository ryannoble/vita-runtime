#ifndef VR_AUDIO_3D_H
#define VR_AUDIO_3D_H

#include "vr_audio.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Generic 3D positional audio helper, built on top of vr_audio's voice
 * volume/pan/pitch controls. Coordinates are left-handed: +X right,
 * +Y up, +Z forward. Engine- and game-agnostic. */

typedef struct {
    float x, y, z;
} vr_vec3;

typedef enum {
    VR_AUDIO_3D_NORMAL = 0,       /* positioned relative to the listener */
    VR_AUDIO_3D_HEAD_RELATIVE = 1, /* listener treated as origin, facing +Z */
    VR_AUDIO_3D_DISABLED = 2       /* passes base_volume/base_pitch through unspatialized */
} vr_audio_3d_mode;

typedef struct {
    vr_vec3 position;
    vr_vec3 velocity;
    vr_vec3 forward;
    vr_vec3 up;
    float   distance_factor; /* world units per meter, for Doppler */
    float   rolloff_factor;
    float   doppler_factor;
    float   speed_of_sound; /* world units/second */
} vr_audio_listener;

typedef struct {
    vr_vec3           position;
    vr_vec3           velocity;
    vr_vec3           cone_direction;
    float             min_distance;
    float             max_distance;
    float             inside_cone_deg;
    float             outside_cone_deg;
    float             cone_outside_volume; /* 0..1 */
    vr_audio_3d_mode  mode;
} vr_audio_source_3d;

typedef struct {
    float volume; /* 0..1 */
    float pan;    /* -1..1 */
    float pitch;  /* > 0 */
} vr_audio_3d_result;

void vr_audio_listener_default(vr_audio_listener *listener);
void vr_audio_source_3d_default(vr_audio_source_3d *source);

/* Computes the volume/pan/pitch a source should play at for the given
 * listener, without touching any voice. listener may be NULL to use
 * vr_audio_listener_default. */
vr_result vr_audio_3d_compute(const vr_audio_listener *listener, const vr_audio_source_3d *source,
                              float base_volume, float base_pitch, vr_audio_3d_result *out);

/* Computes and applies the result to voice via vr_voice_set_volume/pan/pitch. */
vr_result vr_audio_3d_apply(vr_voice voice, const vr_audio_listener *listener,
                            const vr_audio_source_3d *source, float base_volume, float base_pitch);

#ifdef __cplusplus
}
#endif

#endif
