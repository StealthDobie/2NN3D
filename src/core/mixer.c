/* Allocation-free voice mixing. Only the rendering clock advances event timers. */
#include "nn3d/mixer.h"

#include <limits.h>
#include <math.h>
#include <string.h>

enum { SHIFT_A = 13, SHIFT_B = 17, SHIFT_C = 5, RANDOM_BITS = 24, RANDOM_DROP = 8 };
static const float SOUND_MPS = 343.0f;
static const float HALF = 0.5f;

typedef struct {
    float gain, pan, pitch;
} mixer_levels_t;

/* Coefficients for the two output channels, computed once per voice per block. */
typedef struct {
    float left, right, to_left, to_right;
} mixer_pan_t;

/* Reject a nonfinite position before any vector arithmetic. */
static bool mixer_finite(vec3_t v);
/* Require a finite min and an optional ordered upper bound. */
static bool mixer_range(float min, float high, float limit);
/* Advance this mixer's private nonzero xorshift state. */
static uint32_t mixer_draw(mixer_t *m);
/* Fixed values consume no variation draws. */
static float mixer_vary(mixer_t *m, float low, float high);
/* Map source and camera to attenuation, balance and a bounded Doppler ratio. */
static bool mixer_spatial(const mixer_t *m, const mixer_source_t *source, mixer_levels_t *out);
/* Combine spatial and bus gains independently of the per-sample fade. */
static mixer_levels_t mixer_levels(const mixer_t *m, const mixer_voice_t *voice);
/* Pick a free or retiring slot, otherwise the quietest among the lowest priorities. */
static mixer_voice_t *mixer_slot(mixer_t *m, bool cut_beds);
/* Admit a request before replacing anything. An instant cut ends all prior beds. */
static mixer_status_t mixer_start(mixer_t *m, const mixer_request_t *r, bool cut_beds,
                                  uint64_t *id);
/* Resolve a live identifier, ignoring stale stop and move commands. */
static mixer_voice_t *mixer_find(mixer_t *m, uint64_t id);
/* Advance one pending gain ramp. Return false when an outgoing bed becomes silent. */
static bool mixer_fade(mixer_voice_t *voice);
/* Pan a point source or steer a stereo image without collapsing it at centre. */
static mixer_pan_t mixer_pan(const mixer_voice_t *voice, mixer_levels_t levels);
/* Interpolate one PCM channel, silencing invalid samples. */
static float mixer_sample(const float *samples, size_t a, size_t b, float fraction);
/* Add one voice, retiring it at the exact end of a non-looping clip. */
static void mixer_mix(mixer_voice_t *voice, mixer_levels_t levels, float *out, size_t frames);

mixer_status_t mixer_init(mixer_t *m, uint32_t seed)
{
    if (!m)
        return MIXER_ERR_ARG;
    memset(m, 0, sizeof(*m));
    m->random = seed ? seed : 1;
    m->right = vec_make(1, 0, 0);
    for (unsigned i = 0; i < MIXER_BUSES; ++i)
        m->volume[i] = 1;
    return MIXER_OK;
}

mixer_request_t mixer_request(mixer_clip_t clip)
{
    return (mixer_request_t){.clips = {clip}, .count = 1, .gain = 1, .pitch = 1,
                             .bus = MIXER_EFFECTS};
}

static bool mixer_finite(vec3_t v)
{
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

static bool mixer_range(float min, float high, float limit)
{
    return min >= 0 && min <= limit && (high == 0 || (high >= min && high <= limit));
}

bool mixer_valid(const mixer_request_t *r)
{
    if (!r || !r->count || r->count > MIXER_VARIANTS || r->event >= MIXER_EVENTS ||
        r->max_instances > MIXER_VOICES || (r->bus != MIXER_EFFECTS && r->bus != MIXER_AMBIENCE) ||
        !mixer_range(r->gain, r->gain_max, 1) || !mixer_range(r->pitch, r->pitch_max,
                                                             MIXER_MAX_PITCH) ||
        r->pitch <= 0 || !isfinite(r->pan) || fabsf(r->pan) > 1)
        return false;
    for (unsigned i = 0; i < r->count; ++i) {
        mixer_clip_t clip = r->clips[i];
        size_t channels = clip.stereo ? MIXER_CHANNELS : 1;
        if (!clip.samples || !clip.frames || clip.frames > INT_MAX ||
            clip.frames > SIZE_MAX / channels / sizeof(float))
            return false;
    }
    const mixer_source_t *s = &r->source;
    return !r->positioned ||
           (mixer_finite(s->position_m) && mixer_finite(s->velocity_mps) &&
            s->reference_m > 0 && s->maximum_m >= s->reference_m && isfinite(s->maximum_m) &&
            s->doppler >= 0 && isfinite(s->doppler) && s->rolloff >= 0 && isfinite(s->rolloff));
}

mixer_status_t mixer_listener(mixer_t *m, mat4_t camera, vec3_t velocity)
{
    vec3_t eye = mat_translation(camera);
    vec3_t right = vec_normalize(mat_right(camera));
    if (!m || !mixer_finite(eye) || !mixer_finite(velocity) || !mixer_finite(right) ||
        vec_length(right) < HALF)
        return MIXER_ERR_ARG;
    m->listener_m = eye;
    m->listener_mps = velocity;
    m->right = right;
    return MIXER_OK;
}

mixer_status_t mixer_volume(mixer_t *m, mixer_bus_t bus, float gain)
{
    if (!m || (unsigned)bus >= MIXER_BUSES || !isfinite(gain) || gain < 0 || gain > 1)
        return MIXER_ERR_ARG;
    m->volume[bus] = gain;
    return MIXER_OK;
}

static uint32_t mixer_draw(mixer_t *m)
{
    uint32_t x = m->random;
    x ^= x << SHIFT_A;
    x ^= x >> SHIFT_B;
    x ^= x << SHIFT_C;
    m->random = x;
    return x;
}

static float mixer_vary(mixer_t *m, float low, float high)
{
    if (high <= low)
        return low;
    float unit = (float)(mixer_draw(m) >> RANDOM_DROP) / (float)(1u << RANDOM_BITS);
    return low + (high - low) * unit;
}

static bool mixer_spatial(const mixer_t *m, const mixer_source_t *s, mixer_levels_t *out)
{
    vec3_t offset = vec_sub(s->position_m, m->listener_m);
    float distance = vec_length(offset);
    if (!isfinite(distance) || distance > s->maximum_m) {
        out->gain = 0;
        return false;
    }
    if (distance > s->reference_m) {
        float extra = s->rolloff * (distance - s->reference_m);
        out->gain *= s->reference_m / (s->reference_m + extra);
    }
    vec3_t direction = vec_normalize(offset);
    out->pan = vec_clampf(vec_dot(direction, m->right), -1, 1);
    if (s->doppler > 0) {
        vec3_t relative = vec_sub(s->velocity_mps, m->listener_mps);
        float radial = vec_dot(relative, direction);
        if (isfinite(radial)) {
            float shifted = SOUND_MPS + s->doppler * radial;
            float rate = SOUND_MPS / fmaxf(shifted, SOUND_MPS * HALF);
            out->pitch *= fmaxf(rate, HALF);
        }
    }
    return true;
}

static mixer_levels_t mixer_levels(const mixer_t *m, const mixer_voice_t *v)
{
    float gain = v->gain * m->volume[MIXER_MASTER] * m->volume[v->bus];
    mixer_levels_t levels = {gain, v->pan, v->pitch};
    if (v->positioned)
        mixer_spatial(m, &v->source, &levels);
    return levels;
}

static mixer_voice_t *mixer_slot(mixer_t *m, bool cut_beds)
{
    mixer_voice_t *best = &m->voices[0];
    for (unsigned i = 0; i < MIXER_VOICES; ++i) {
        mixer_voice_t *v = &m->voices[i];
        if (!v->id || (cut_beds && v->bed))
            return v;
        if (v->priority < best->priority ||
            (v->priority == best->priority &&
             mixer_levels(m, v).gain * v->envelope < mixer_levels(m, best).gain * best->envelope))
            best = v;
    }
    return best;
}

mixer_status_t mixer_play(mixer_t *m, const mixer_request_t *r, uint64_t *id)
{
    return mixer_start(m, r, false, id);
}

static mixer_status_t mixer_start(mixer_t *m, const mixer_request_t *r, bool cut_beds,
                                  uint64_t *id)
{
    if (!m || !mixer_valid(r))
        return MIXER_ERR_ARG;
    mixer_event_t *history = &m->history[r->event];
    if (history->played && m->frames - history->last_frame < r->retrigger_frames)
        return MIXER_LIMIT;
    if (r->max_instances) {
        unsigned count = 0;
        for (unsigned i = 0; i < MIXER_VOICES; ++i) {
            const mixer_voice_t *v = &m->voices[i];
            if (cut_beds && v->bed)
                continue;
            if (v->id && v->event == r->event && ++count >= r->max_instances)
                return MIXER_LIMIT;
        }
    }
    mixer_levels_t check = {1, 0, 1};
    if (r->positioned && !mixer_spatial(m, &r->source, &check))
        return MIXER_DISTANT;

    unsigned index = 0;
    if (r->count > 1) {
        bool skip = history->played && history->last_slot < r->count;
        index = mixer_draw(m) % (r->count - (skip ? 1u : 0u));
        if (skip && index >= history->last_slot)
            ++index;
    }
    float gain = mixer_vary(m, r->gain, r->gain_max);
    float pitch = mixer_vary(m, r->pitch, r->pitch_max);
    mixer_voice_t *v = mixer_slot(m, cut_beds);
    if (++m->next_id == 0)
        ++m->next_id;
    *v = (mixer_voice_t){
        .id = m->next_id, .clip = r->clips[index], .gain = gain, .pitch = pitch,
        .pan = r->pan, .loop = r->loop, .priority = r->priority, .event = r->event,
        .source = r->source, .positioned = r->positioned, .bus = r->bus, .envelope = 1
    };
    *history = (mixer_event_t){.last_frame = m->frames, .last_slot = index, .played = true};
    if (id)
        *id = v->id;
    return MIXER_OK;
}

static mixer_voice_t *mixer_find(mixer_t *m, uint64_t id)
{
    if (m && id)
        for (unsigned i = 0; i < MIXER_VOICES; ++i)
            if (m->voices[i].id == id)
                return &m->voices[i];
    return NULL;
}

bool mixer_stop(mixer_t *m, uint64_t id)
{
    mixer_voice_t *voice = mixer_find(m, id);
    if (!voice)
        return false;
    voice->id = 0;
    return true;
}

bool mixer_move(mixer_t *m, uint64_t id, vec3_t position, vec3_t velocity)
{
    mixer_voice_t *v = mixer_find(m, id);
    if (!v || !v->positioned || !mixer_finite(position) || !mixer_finite(velocity))
        return false;
    v->source.position_m = position;
    v->source.velocity_mps = velocity;
    return true;
}

size_t mixer_active(const mixer_t *m)
{
    size_t count = 0;
    if (m)
        for (unsigned i = 0; i < MIXER_VOICES; ++i)
            if (m->voices[i].id)
                ++count;
    return count;
}

mixer_status_t mixer_crossfade(mixer_t *m, const mixer_request_t *request, uint32_t frames,
                               uint64_t *id)
{
    if (!request)
        return MIXER_ERR_ARG;
    mixer_request_t r = *request;
    r.loop = true;
    r.positioned = false;
    r.bus = MIXER_AMBIENCE;
    uint64_t next;
    mixer_status_t result = mixer_start(m, &r, frames == 0, &next);
    if (result != MIXER_OK)
        return result;
    for (unsigned i = 0; i < MIXER_VOICES; ++i) {
        mixer_voice_t *v = &m->voices[i];
        if (v->id == next) {
            v->bed = true;
            v->target = 1;
            v->envelope = frames ? 0.0f : 1.0f;
        } else if (v->id && v->bed) {
            v->target = 0;
            if (!frames)
                v->id = 0;
        } else {
            continue;
        }
        v->fade_left = frames;
        if (frames)
            v->fade_step = ((double)v->target - v->envelope) / frames;
    }
    if (id)
        *id = next;
    return MIXER_OK;
}

static bool mixer_fade(mixer_voice_t *v)
{
    /* Count down from the endpoint so rounding at one frame cannot skew the next. */
    --v->fade_left;
    v->envelope = (float)(v->target - v->fade_left * v->fade_step);
    if (!v->fade_left && v->target == 0) {
        v->id = 0;
        return false;
    }
    return true;
}

static mixer_pan_t mixer_pan(const mixer_voice_t *v, mixer_levels_t levels)
{
    float gain = levels.gain, pan = levels.pan;
    if (!v->clip.stereo || v->positioned)
        return (mixer_pan_t){gain * sqrtf((1 - pan) * HALF),
                             gain * sqrtf((1 + pan) * HALF), 0, 0};
    if (pan < 0)
        return (mixer_pan_t){gain, gain * sqrtf(1 + pan), gain * sqrtf(-pan), 0};
    return (mixer_pan_t){gain * sqrtf(1 - pan), gain, 0, gain * sqrtf(pan)};
}

static float mixer_sample(const float *samples, size_t a, size_t b, float fraction)
{
    float sample = samples[a] + (samples[b] - samples[a]) * fraction;
    return isfinite(sample) ? vec_clampf(sample, -1, 1) : 0;
}

static void mixer_mix(mixer_voice_t *v, mixer_levels_t levels, float *out, size_t frames)
{
    mixer_pan_t pan = mixer_pan(v, levels);
    const float *samples = v->clip.samples;
    double length = (double)v->clip.frames;
    double cursor = v->cursor;
    for (size_t i = 0; i < frames; ++i) {
        if (v->fade_left && !mixer_fade(v))
            break;
        /* Muted and distant voices keep their exact clock without touching PCM. */
        if (levels.gain > 0) {
            size_t a = (size_t)cursor;
            size_t b = a + 1 < v->clip.frames ? a + 1 : (v->loop ? 0 : a);
            float t = (float)(cursor - (double)a);
            float *frame = out + i * MIXER_CHANNELS;
            if (v->clip.stereo) {
                a *= MIXER_CHANNELS;
                b *= MIXER_CHANNELS;
                float l = mixer_sample(samples, a, b, t) * v->envelope;
                float r = mixer_sample(samples, a + 1, b + 1, t) * v->envelope;
                if (v->positioned)
                    l = r = (l + r) * HALF;
                frame[0] += l * pan.left + r * pan.to_left;
                frame[1] += r * pan.right + l * pan.to_right;
            } else {
                float sample = mixer_sample(samples, a, b, t) * v->envelope;
                frame[0] += sample * pan.left;
                frame[1] += sample * pan.right;
            }
        }
        cursor += levels.pitch;
        if (cursor >= length) {
            if (!v->loop) {
                v->id = 0;
                break;
            }
            do {
                cursor -= length;
            } while (cursor >= length);
        }
    }
    v->cursor = cursor;
}

mixer_status_t mixer_render(mixer_t *m, float *stereo, size_t frames)
{
    if (!m || !stereo || frames > SIZE_MAX / MIXER_CHANNELS / sizeof(float))
        return MIXER_ERR_ARG;
    size_t count = frames * MIXER_CHANNELS;
    memset(stereo, 0, count * sizeof(float));
    unsigned channels = 0;
    for (unsigned i = 0; i < MIXER_VOICES; ++i) {
        mixer_voice_t *v = &m->voices[i];
        if (v->id) {
            mixer_levels_t levels = mixer_levels(m, v);
            if (levels.gain > 0)
                channels += v->clip.stereo ? MIXER_CHANNELS : 1;
            mixer_mix(v, levels, stereo, frames);
        }
    }
    /* A single mono input is already bounded before its gain and pan. */
    if (channels > 1)
        for (size_t i = 0; i < count; ++i)
            stereo[i] = vec_clampf(stereo[i], -1, 1);
    m->frames += frames;
    return MIXER_OK;
}
