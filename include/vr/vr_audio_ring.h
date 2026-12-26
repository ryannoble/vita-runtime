#ifndef VR_AUDIO_RING_H
#define VR_AUDIO_RING_H

#include <stddef.h>
#include <stdint.h>

#include "vr_audio.h"
#include "vr_platform.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Generic circular PCM push-streaming helper, built on top of vr_audio's
 * stream voices. Engine- and game-agnostic: the caller owns a fixed-size ring
 * of interleaved int16 PCM and pushes new audio into it (e.g. decoded network
 * packets, a synthesized waveform) ahead of the read ("play") cursor, while a
 * background stream voice reads behind it.
 *
 * What is heard: the mixer reads a frame from the ring when it mixes it and
 * never reads ahead into a buffer of its own. Data written at or ahead of the
 * play cursor (vr_audio_ring_get_play_cursor_frames) before the mixer reaches
 * it is what plays.
 *
 * The mixer can run between reading the cursor and writing. With an audio
 * device (the Vita, or SDL2 on the host) it runs on its own thread and
 * advances the cursor a block at a time: 512 output frames, which is about
 * 512 * pitch * sample_rate / output_rate ring frames. Frames it passed
 * before a write completes keep what they played. So write at least one block
 * ahead of the cursor, plus the time the write takes to happen. Without a
 * device the cursor only moves inside vr_audio_render, so writing right at
 * the cursor is safe between calls.
 *
 * Threading model: a single producer thread is expected to call the
 * mutating API (create/destroy/lock/unlock/write/play/stop/set_paused/
 * set_play_cursor_frames) for a given ring; none of it is safe to call
 * concurrently with itself from multiple threads. vr_audio_ring_write copies
 * while holding the mixer's lock (vr__audio_lock), so the mixer sees either
 * none or all of it. vr_audio_ring_lock/unlock does not hold that lock, so a
 * caller may take arbitrary time between the two; if the mixer reaches the
 * locked region in the meantime it may play a mix of old and new samples, so
 * keep locked regions far enough ahead of the cursor. */

typedef struct vr_audio_ring vr_audio_ring;

typedef struct {
    int    channels;        /* 1 or 2 */
    int    sample_rate;
    size_t capacity_frames; /* ring size in frames; > 0 */
} vr_audio_ring_desc;

/* Allocates a ring and zero-fills its PCM storage, so any region that has
 * not been written yet plays back as silence. */
vr_result vr_audio_ring_create(const vr_audio_ring_desc *desc, vr_audio_ring **out);

/* Stops any active voice before freeing the ring, so the audio callback can
 * never touch freed memory. Safe to call with NULL. */
void vr_audio_ring_destroy(vr_audio_ring *ring);

/* Locks a contiguous logical region of frame_count frames starting at
 * offset_frames (offset_frames < capacity_frames, 0 < frame_count <=
 * capacity_frames) for the caller to fill directly. If the region wraps
 * past the end of the ring, seg1/seg1_frames cover the tail and
 * seg2/seg2_frames cover the wrapped head starting at frame 0; otherwise
 * *seg2 is NULL and *seg2_frames is 0. Each segment holds seg*_frames *
 * channels interleaved int16 samples.
 *
 * Only one region may be locked at a time per ring. Returns
 * VR_ERR_INVALID_ARG for NULL arguments, an invalid range, or if the ring
 * is already locked (vr_platform.h has no dedicated "bad state" error, so
 * this case also reports VR_ERR_INVALID_ARG).
 *
 * While locked: do not call vr_audio_ring_write, vr_audio_ring_destroy, or
 * vr_audio_ring_lock again on this ring until vr_audio_ring_unlock. Writing
 * into seg1/seg2 does not require vr__audio_lock; write only frames ahead of
 * the play cursor (see "What is heard" and "Threading model" above). */
vr_result vr_audio_ring_lock(vr_audio_ring *ring, size_t offset_frames, size_t frame_count,
                             int16_t **seg1, size_t *seg1_frames, int16_t **seg2,
                             size_t *seg2_frames);

/* Ends a vr_audio_ring_lock region, confirming written_frames (<=
 * frame_count passed to lock) were written into seg1/seg2. Returns
 * VR_ERR_INVALID_ARG, leaving the lock held, if the ring was not locked or
 * written_frames is out of range; call it again with a valid count. */
vr_result vr_audio_ring_unlock(vr_audio_ring *ring, size_t written_frames);

/* Convenience one-shot write: copies frame_count interleaved int16 frames
 * into the ring starting at offset_frames, handling wrap-around, while
 * holding vr__audio_lock for the duration of the copy. Returns
 * VR_ERR_INVALID_ARG for NULL arguments, offset_frames >= capacity_frames,
 * frame_count > capacity_frames, or while a vr_audio_ring_lock region is
 * held. */
vr_result vr_audio_ring_write(vr_audio_ring *ring, size_t offset_frames, const int16_t *frames,
                              size_t frame_count);

/* Starts or restarts playback from the current play cursor
 * (vr_audio_ring_get_play_cursor_frames) via vr_audio_play_stream. params
 * may be NULL to use vr_play_params_default. Rejects a non-positive pitch.
 * When params->loop is nonzero, playback wraps modulo capacity_frames
 * forever; otherwise it plays from the cursor to the end of the ring
 * (capacity_frames - cursor frames) and then ends on its own, after which
 * vr_audio_ring_is_playing becomes 0 and the cursor rests at 0.
 *
 * params (volume, pan, pitch, loop, paused) are remembered so
 * vr_audio_ring_set_play_cursor_frames can restart cleanly while active;
 * volume/pan/pitch changes made directly on vr_audio_ring_voice are not
 * tracked and are lost if the stream is later restarted. */
vr_result vr_audio_ring_play(vr_audio_ring *ring, const vr_play_params *params);

/* Stops the active voice, if any, and resets the play cursor to 0. Safe to
 * call with NULL or when already stopped. */
void vr_audio_ring_stop(vr_audio_ring *ring);

/* Pauses or resumes the active voice and remembers the paused flag for the
 * next restart. Safe to call with NULL or when stopped. */
void vr_audio_ring_set_paused(vr_audio_ring *ring, int paused);

/* Nonzero while a voice is active, including while paused. 0 for NULL or a
 * stopped/finished ring. */
int vr_audio_ring_is_playing(const vr_audio_ring *ring);

/* Returns the active vr_voice handle, so a caller can apply
 * vr_voice_set_volume/pan/pitch or vr_audio_3d_apply directly, or 0 if
 * stopped or finished. NULL-safe. */
vr_voice vr_audio_ring_voice(const vr_audio_ring *ring);

/* Returns the current read cursor in [0, capacity_frames): the first frame
 * the mixer has not finished with. Nothing from it onwards has been copied
 * out of the ring, so see "What is heard" above for how to use it when
 * writing. 0 for NULL, stopped, or a one-shot that has already ended. */
size_t vr_audio_ring_get_play_cursor_frames(const vr_audio_ring *ring);

/* Seeks the play cursor to frame (< capacity_frames). Works whether the
 * ring is stopped, paused, or actively playing; if active, the underlying
 * stream voice is restarted from the new cursor using the last play()
 * params, and the next rendered sample reflects the new position
 * immediately. Returns VR_ERR_INVALID_ARG for NULL or frame out of range. */
vr_result vr_audio_ring_set_play_cursor_frames(vr_audio_ring *ring, size_t frame);

/* Returns the ring's capacity in frames, or 0 for NULL. */
size_t vr_audio_ring_capacity_frames(const vr_audio_ring *ring);

#ifdef __cplusplus
}
#endif

#endif
