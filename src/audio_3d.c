/* Generic 3D spatialization: turns listener/source geometry into the
 * volume/pan/pitch parameters vr_audio's voices already understand. */

#include <math.h>

#include "vr/vr_audio_3d.h"

#define VR_PI 3.14159265358979323846f

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static float sanitizef(float v, float fallback)
{
    return isfinite(v) ? v : fallback;
}

static int vec3_finite(vr_vec3 v)
{
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

static vr_vec3 vec3_sub(vr_vec3 a, vr_vec3 b)
{
    vr_vec3 r = { a.x - b.x, a.y - b.y, a.z - b.z };
    return r;
}

static float vec3_dot(vr_vec3 a, vr_vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static vr_vec3 vec3_cross(vr_vec3 a, vr_vec3 b)
{
    vr_vec3 r = { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
    return r;
}

static float vec3_length(vr_vec3 v)
{
    return sqrtf(vec3_dot(v, v));
}

/* Right-handed... no, left-handed basis: right = normalize(cross(up, forward)).
 * Falls back to the canonical basis on degenerate/non-finite/near-collinear input. */
static vr_vec3 basis_right(vr_vec3 forward_in, vr_vec3 up_in)
{
    static const vr_vec3 canonical_right = { 1.0f, 0.0f, 0.0f };
    vr_vec3 fwd, up, right;
    float flen, ulen, rlen;

    if (!vec3_finite(forward_in) || !vec3_finite(up_in))
        return canonical_right;
    flen = vec3_length(forward_in);
    ulen = vec3_length(up_in);
    if (!isfinite(flen) || !isfinite(ulen) || flen < 1e-6f || ulen < 1e-6f)
        return canonical_right;
    fwd.x = forward_in.x / flen; fwd.y = forward_in.y / flen; fwd.z = forward_in.z / flen;
    up.x = up_in.x / ulen;       up.y = up_in.y / ulen;       up.z = up_in.z / ulen;
    right = vec3_cross(up, fwd);
    rlen = vec3_length(right);
    if (!vec3_finite(right) || !isfinite(rlen) || rlen < 1e-6f)
        return canonical_right;
    right.x /= rlen; right.y /= rlen; right.z /= rlen;
    return right;
}

void vr_audio_listener_default(vr_audio_listener *listener)
{
    vr_vec3 zero = { 0.0f, 0.0f, 0.0f };
    vr_vec3 forward = { 0.0f, 0.0f, 1.0f };
    vr_vec3 up = { 0.0f, 1.0f, 0.0f };

    listener->position = zero;
    listener->velocity = zero;
    listener->forward = forward;
    listener->up = up;
    listener->distance_factor = 1.0f;
    listener->rolloff_factor = 1.0f;
    listener->doppler_factor = 1.0f;
    listener->speed_of_sound = 343.0f;
}

void vr_audio_source_3d_default(vr_audio_source_3d *source)
{
    vr_vec3 zero = { 0.0f, 0.0f, 0.0f };
    vr_vec3 forward = { 0.0f, 0.0f, 1.0f };

    source->position = zero;
    source->velocity = zero;
    source->cone_direction = forward;
    source->min_distance = 1.0f;
    source->max_distance = 1000.0f;
    source->inside_cone_deg = 360.0f;
    source->outside_cone_deg = 360.0f;
    source->cone_outside_volume = 1.0f;
    source->mode = VR_AUDIO_3D_NORMAL;
}

vr_result vr_audio_3d_compute(const vr_audio_listener *listener_in, const vr_audio_source_3d *source,
                              float base_volume, float base_pitch, vr_audio_3d_result *out)
{
    vr_audio_listener listener_default, listener;
    vr_vec3 rel_pos, right, unit_dir;
    float vol, dist, dist_att, min_d, max_d, rolloff, att;
    float inside_deg, outside_deg, outside_vol, cone_gain;
    float pan, pitch_out;

    if (!source || !out)
        return VR_ERR_INVALID_ARG;

    vol = clampf(sanitizef(base_volume, 0.0f), 0.0f, 1.0f);

    if (!isfinite(base_pitch) || !(base_pitch > 0.0f))
        return VR_ERR_INVALID_ARG;

    if (!listener_in) {
        vr_audio_listener_default(&listener_default);
        listener_in = &listener_default;
    }
    listener = *listener_in;

    if (source->mode == VR_AUDIO_3D_DISABLED) {
        out->volume = vol;
        out->pan = 0.0f;
        out->pitch = base_pitch;
        return VR_OK;
    }

    if (source->mode == VR_AUDIO_3D_HEAD_RELATIVE) {
        vr_vec3 zero = { 0.0f, 0.0f, 0.0f };
        listener.position = zero;
        listener.velocity = zero;
        listener.forward.x = 0.0f; listener.forward.y = 0.0f; listener.forward.z = 1.0f;
        listener.up.x = 0.0f;      listener.up.y = 1.0f;      listener.up.z = 0.0f;
    }

    right = basis_right(listener.forward, listener.up);

    rel_pos = vec3_sub(source->position, listener.position);
    if (!vec3_finite(rel_pos))
        rel_pos.x = rel_pos.y = rel_pos.z = 0.0f;

    dist = vec3_length(rel_pos);
    if (!isfinite(dist))
        dist = 0.0f;

    unit_dir = (dist < 1e-6f) ? right : (vr_vec3){ rel_pos.x / dist, rel_pos.y / dist, rel_pos.z / dist };

    /* ---- Distance attenuation ---- */
    min_d = (isfinite(source->min_distance) && source->min_distance > 0.0f) ? source->min_distance : 1.0f;
    max_d = (isfinite(source->max_distance) && source->max_distance >= min_d) ? source->max_distance : min_d;
    dist_att = clampf(dist, min_d, max_d);
    rolloff = (isfinite(listener.rolloff_factor) && listener.rolloff_factor >= 0.0f) ? listener.rolloff_factor : 1.0f;
    att = min_d / (min_d + rolloff * (dist_att - min_d));
    att = clampf(sanitizef(att, 1.0f), 0.0f, 1.0f);

    /* ---- Cone attenuation ---- */
    inside_deg = sanitizef(source->inside_cone_deg, 360.0f);
    outside_deg = sanitizef(source->outside_cone_deg, 360.0f);
    outside_vol = clampf(sanitizef(source->cone_outside_volume, 1.0f), 0.0f, 1.0f);
    cone_gain = 1.0f;
    if (inside_deg < 360.0f && dist >= 1e-6f && vec3_finite(source->cone_direction)) {
        float cone_len = vec3_length(source->cone_direction);
        if (isfinite(cone_len) && cone_len >= 1e-6f) {
            vr_vec3 cone_dir = { source->cone_direction.x / cone_len, source->cone_direction.y / cone_len,
                                  source->cone_direction.z / cone_len };
            vr_vec3 to_listener = { -unit_dir.x, -unit_dir.y, -unit_dir.z };
            float cos_angle = clampf(vec3_dot(cone_dir, to_listener), -1.0f, 1.0f);
            float angle_deg = acosf(cos_angle) * (180.0f / VR_PI);
            float in_half = clampf(inside_deg, 0.0f, 360.0f) * 0.5f;
            float out_half = clampf(outside_deg, in_half * 2.0f, 360.0f) * 0.5f;

            if (angle_deg <= in_half)
                cone_gain = 1.0f;
            else if (angle_deg >= out_half)
                cone_gain = outside_vol;
            else if (out_half > in_half)
                cone_gain = 1.0f + (outside_vol - 1.0f) * (angle_deg - in_half) / (out_half - in_half);
            else
                cone_gain = outside_vol;
        }
    }

    /* ---- Stereo pan ---- */
    pan = (dist < 1e-6f) ? 0.0f : clampf(vec3_dot(unit_dir, right), -1.0f, 1.0f);

    /* ---- Doppler pitch shift ---- */
    pitch_out = base_pitch;
    if (listener.doppler_factor > 0.0f && isfinite(listener.doppler_factor) &&
        listener.speed_of_sound > 0.0f && isfinite(listener.speed_of_sound) &&
        listener.distance_factor > 0.0f && isfinite(listener.distance_factor) &&
        dist >= 1e-6f && vec3_finite(listener.velocity) && vec3_finite(source->velocity)) {
        float c = listener.speed_of_sound;
        float scale = listener.distance_factor * listener.doppler_factor;
        float limit = 0.9f * c;
        float v_l = clampf(vec3_dot(listener.velocity, unit_dir) * scale, -limit, limit);
        float v_s = clampf(vec3_dot(source->velocity, unit_dir) * scale, -limit, limit);
        float doppler = sanitizef((c + v_l) / (c + v_s), 1.0f);

        doppler = clampf(doppler, 0.25f, 4.0f);
        pitch_out = base_pitch * doppler;
        if (!isfinite(pitch_out) || !(pitch_out > 0.0f))
            pitch_out = base_pitch;
    }

    out->volume = clampf(sanitizef(base_volume, 0.0f) * att * cone_gain, 0.0f, 1.0f);
    out->pan = pan;
    out->pitch = pitch_out;
    return VR_OK;
}

vr_result vr_audio_3d_apply(vr_voice voice, const vr_audio_listener *listener, const vr_audio_source_3d *source,
                            float base_volume, float base_pitch)
{
    vr_audio_3d_result result;
    vr_result rc = vr_audio_3d_compute(listener, source, base_volume, base_pitch, &result);

    if (rc != VR_OK)
        return rc;
    vr_voice_set_volume(voice, result.volume);
    vr_voice_set_pan(voice, result.pan);
    vr_voice_set_pitch(voice, result.pitch);
    return VR_OK;
}
