#ifndef VR_AUDIO_INTERNAL_H
#define VR_AUDIO_INTERNAL_H

/* Contract between the shared mixer (audio_common.c) and an audio backend. */

#include <stddef.h>
#include <stdint.h>

#include "vr/vr_audio.h"

/* Backend: open the output device (or none) at rate Hz. The device thread
 * calls vr__audio_lock, vr__audio_mix_locked, vr__audio_unlock. */
vr_result vr__audio_backend_start(int rate);
void      vr__audio_backend_stop(void);
void      vr__audio_lock(void);
void      vr__audio_unlock(void);

/* Mixer: fills frames of interleaved stereo; the caller holds the lock. */
void vr__audio_mix_locked(int16_t *out, size_t frames);

/* Mixer: if the voice is active, stores its position in source frames and
 * returns nonzero. The caller holds the lock, so the answer is consistent with
 * anything else it reads under it. */
int vr__audio_voice_position_locked(vr_voice voice, uint64_t *frames);

/* Mixer: starts a stream voice that reads a caller-owned ring of interleaved
 * PCM directly, so a frame is read only when it is mixed (a vr_stream_fill
 * source is read ahead into a buffer). It plays from start_frame, wrapping if
 * params->loop is set and otherwise ending at the end of the ring. data must
 * stay valid until the voice ends or is stopped. Positions count frames from
 * the start, as for any stream. desc supplies channels and sample rate; its
 * fill and user are ignored. */
vr_voice vr__audio_play_ring(const int16_t *data, size_t ring_frames, size_t start_frame,
                             const vr_stream_desc *desc, const vr_play_params *params);

#endif
