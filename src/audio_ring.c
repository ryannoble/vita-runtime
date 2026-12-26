/* Generic circular PCM push-streaming helper, built on top of vr_audio's
 * stream voices (the mixer reads the ring directly). See include/vr/vr_audio_ring.h for the concurrency model. */

#include <stdlib.h>
#include <string.h>

#include "vr/vr_audio_ring.h"
#include "audio_internal.h"

struct vr_audio_ring {
    int      channels;
    int      sample_rate;
    size_t   capacity_frames;
    int16_t *data;

    /* The mixer reads data directly while holding vr__audio_lock. The fields
     * below are only written while holding that same lock. */
    vr_voice voice;        /* 0 when no stream is active */
    size_t   base_cursor;  /* ring index the active stream started reading from */
    size_t   cursor;       /* resting cursor, valid while voice == 0 */
    vr_play_params params; /* last-used play params, for restarts */

    /* vr_audio_ring_lock/unlock bookkeeping. Guarded by vr__audio_lock for
     * cleanliness, but the audio thread never reads these; only the
     * producer thread touches them, and only one at a time per contract. */
    int    locked;
    size_t lock_offset;
    size_t lock_count;
};

static vr_voice ring_start_voice(const vr_audio_ring *ring, size_t start,
                                 const vr_play_params *params)
{
    vr_stream_desc sd = { 0 };

    sd.channels = ring->channels;
    sd.sample_rate = ring->sample_rate;
    return vr__audio_play_ring(ring->data, ring->capacity_frames, start, &sd, params);
}

vr_result vr_audio_ring_create(const vr_audio_ring_desc *desc, vr_audio_ring **out)
{
    vr_audio_ring *ring;
    size_t bytes;

    if (!desc || !out || (desc->channels != 1 && desc->channels != 2) ||
        desc->sample_rate <= 0 || desc->capacity_frames == 0)
        return VR_ERR_INVALID_ARG;
    if (desc->capacity_frames > SIZE_MAX / (size_t)desc->channels / sizeof(int16_t))
        return VR_ERR_INVALID_ARG;
    bytes = desc->capacity_frames * (size_t)desc->channels * sizeof(int16_t);

    ring = calloc(1, sizeof(*ring));
    if (!ring)
        return VR_ERR_NO_MEMORY;
    ring->data = calloc(1, bytes);
    if (!ring->data) {
        free(ring);
        return VR_ERR_NO_MEMORY;
    }
    ring->channels = desc->channels;
    ring->sample_rate = desc->sample_rate;
    ring->capacity_frames = desc->capacity_frames;
    vr_play_params_default(&ring->params);
    *out = ring;
    return VR_OK;
}

void vr_audio_ring_destroy(vr_audio_ring *ring)
{
    vr_voice v;

    if (!ring)
        return;
    vr__audio_lock();
    v = ring->voice;
    ring->voice = 0;
    vr__audio_unlock();
    if (v)
        vr_voice_stop(v); /* synchronous: the fill callback can't run for this ring afterward */
    free(ring->data);
    free(ring);
}

vr_result vr_audio_ring_lock(vr_audio_ring *ring, size_t offset_frames, size_t frame_count,
                             int16_t **seg1, size_t *seg1_frames, int16_t **seg2,
                             size_t *seg2_frames)
{
    size_t cap, ch, to_end;
    int already_locked;

    if (!ring || !seg1 || !seg1_frames || !seg2 || !seg2_frames)
        return VR_ERR_INVALID_ARG;
    cap = ring->capacity_frames;
    if (offset_frames >= cap || frame_count == 0 || frame_count > cap)
        return VR_ERR_INVALID_ARG;

    vr__audio_lock();
    already_locked = ring->locked;
    if (!already_locked) {
        ring->locked = 1;
        ring->lock_offset = offset_frames;
        ring->lock_count = frame_count;
    }
    vr__audio_unlock();
    if (already_locked)
        return VR_ERR_INVALID_ARG;

    ch = (size_t)ring->channels;
    to_end = cap - offset_frames;
    if (frame_count <= to_end) {
        *seg1 = ring->data + offset_frames * ch;
        *seg1_frames = frame_count;
        *seg2 = NULL;
        *seg2_frames = 0;
    } else {
        *seg1 = ring->data + offset_frames * ch;
        *seg1_frames = to_end;
        *seg2 = ring->data;
        *seg2_frames = frame_count - to_end;
    }
    return VR_OK;
}

vr_result vr_audio_ring_unlock(vr_audio_ring *ring, size_t written_frames)
{
    int ok = 0;

    if (!ring)
        return VR_ERR_INVALID_ARG;
    vr__audio_lock();
    if (ring->locked && written_frames <= ring->lock_count) {
        ring->locked = 0;
        ok = 1;
    }
    vr__audio_unlock();
    return ok ? VR_OK : VR_ERR_INVALID_ARG;
}

vr_result vr_audio_ring_write(vr_audio_ring *ring, size_t offset_frames, const int16_t *frames,
                              size_t frame_count)
{
    size_t cap, ch, to_end;
    int locked;

    if (!ring || !frames)
        return VR_ERR_INVALID_ARG;
    cap = ring->capacity_frames;
    if (offset_frames >= cap || frame_count > cap)
        return VR_ERR_INVALID_ARG;

    ch = (size_t)ring->channels;
    vr__audio_lock();
    locked = ring->locked;
    if (!locked) {
        to_end = cap - offset_frames;
        if (frame_count <= to_end) {
            memcpy(ring->data + offset_frames * ch, frames, frame_count * ch * sizeof(int16_t));
        } else {
            memcpy(ring->data + offset_frames * ch, frames, to_end * ch * sizeof(int16_t));
            memcpy(ring->data, frames + to_end * ch, (frame_count - to_end) * ch * sizeof(int16_t));
        }
    }
    vr__audio_unlock();
    return locked ? VR_ERR_INVALID_ARG : VR_OK;
}

vr_result vr_audio_ring_play(vr_audio_ring *ring, const vr_play_params *params)
{
    vr_play_params p;
    vr_voice old, id;
    size_t cursor;

    if (!ring)
        return VR_ERR_INVALID_ARG;
    if (params)
        p = *params;
    else
        vr_play_params_default(&p);
    if (!(p.pitch > 0.0f))
        return VR_ERR_INVALID_ARG;

    cursor = vr_audio_ring_get_play_cursor_frames(ring);

    vr__audio_lock();
    old = ring->voice;
    ring->voice = 0;
    vr__audio_unlock();
    if (old)
        vr_voice_stop(old);

    vr__audio_lock();
    ring->base_cursor = cursor;
    ring->cursor = cursor;
    ring->params = p;
    vr__audio_unlock();

    id = ring_start_voice(ring, cursor, &p);
    if (!id)
        return VR_ERR_NO_MEMORY;

    vr__audio_lock();
    ring->voice = id;
    vr__audio_unlock();
    return VR_OK;
}

void vr_audio_ring_stop(vr_audio_ring *ring)
{
    vr_voice v;

    if (!ring)
        return;
    vr__audio_lock();
    v = ring->voice;
    ring->voice = 0;
    ring->cursor = 0;
    vr__audio_unlock();
    if (v)
        vr_voice_stop(v);
}

void vr_audio_ring_set_paused(vr_audio_ring *ring, int paused)
{
    vr_voice v;

    if (!ring)
        return;
    vr__audio_lock();
    ring->params.paused = paused != 0;
    v = ring->voice;
    vr__audio_unlock();
    if (v)
        vr_voice_set_paused(v, paused);
}

int vr_audio_ring_is_playing(const vr_audio_ring *ring)
{
    vr_voice v;

    if (!ring)
        return 0;
    vr__audio_lock();
    v = ring->voice;
    vr__audio_unlock();
    return v ? vr_voice_is_playing(v) : 0;
}

vr_voice vr_audio_ring_voice(const vr_audio_ring *ring)
{
    vr_voice v;

    if (!ring)
        return 0;
    vr__audio_lock();
    v = ring->voice;
    vr__audio_unlock();
    if (v && !vr_voice_is_playing(v))
        return 0;
    return v;
}

size_t vr_audio_ring_get_play_cursor_frames(const vr_audio_ring *ring)
{
    size_t cursor;
    uint64_t pos;

    if (!ring)
        return 0;
    /* One lock for all of it: the mixer must not end the voice in between. */
    vr__audio_lock();
    cursor = ring->cursor;
    if (ring->voice) {
        if (vr__audio_voice_position_locked(ring->voice, &pos))
            cursor = (size_t)((ring->base_cursor + (size_t)pos) % ring->capacity_frames);
        else
            cursor = 0; /* a one-shot always ends exactly at the wrap point */
    }
    vr__audio_unlock();
    return cursor;
}

vr_result vr_audio_ring_set_play_cursor_frames(vr_audio_ring *ring, size_t frame)
{
    vr_voice old, id;
    vr_play_params p;
    int was_playing;

    if (!ring || frame >= ring->capacity_frames)
        return VR_ERR_INVALID_ARG;

    vr__audio_lock();
    old = ring->voice;
    vr__audio_unlock();
    was_playing = old && vr_voice_is_playing(old);

    if (!was_playing) {
        vr__audio_lock();
        ring->voice = 0;
        ring->cursor = frame;
        vr__audio_unlock();
        return VR_OK;
    }

    vr_voice_stop(old);

    vr__audio_lock();
    p = ring->params;
    ring->base_cursor = frame;
    ring->cursor = frame;
    ring->voice = 0;
    vr__audio_unlock();

    id = ring_start_voice(ring, frame, &p);
    if (!id)
        return VR_ERR_NO_MEMORY;

    vr__audio_lock();
    ring->voice = id;
    vr__audio_unlock();
    return VR_OK;
}

size_t vr_audio_ring_capacity_frames(const vr_audio_ring *ring)
{
    return ring ? ring->capacity_frames : 0;
}
