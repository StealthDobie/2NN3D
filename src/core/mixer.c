/* mixer.c: render a fixed pool of voices. Only rendered frames advance event timers. */

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <string.h>

#include "nn3d/mixer.h"

enum {
    MIXER_SHIFT_A = 13,
    MIXER_SHIFT_B = 17,
    MIXER_SHIFT_C = 5,
    MIXER_RANDOM_BITS = 24,
    MIXER_RANDOM_DROP = sizeof(uint32_t) * CHAR_BIT - MIXER_RANDOM_BITS
};
static const float MIXER_SOUND_MPS = 343.0f;
static const float MIXER_DOPPLER_MIN_RATIO = 0.5f;
static const float MIXER_DOPPLER_MAX_RATIO = 2.0f;
static const float MIXER_HALF = 0.5f;

/* Gains for one output block. The cross terms only apply to stereo images. */
typedef struct {
    float left;
    float right;
    float to_left;
    float to_right;
} mixer_pan_t;

/* Check the optional pool for the seed established by mixer_init. */
static bool mixer_is_ready(const mixer_t *mixer);

/* Require a finite lower bound with an optional ordered upper bound. */
static bool mixer_is_range(float low, float high, float limit);

/* Check spatial settings of a required positioned request. */
static bool mixer_is_source(const mixer_source_t *source);

/* Reject nonfinite vectors before computing relative motion. */
static bool mixer_is_finite(vec3_t value);

/* Admit a valid request without consuming random draws on rejection. The id is optional. */
static mixer_status_t mixer_start(mixer_t *mixer, uint64_t *id, const mixer_request_t *request,
                                  bool cut_beds);

/* Report event limits or distance rejection for a required valid request before any draw. */
static mixer_status_t mixer_check_start(const mixer_t *mixer, const mixer_request_t *request,
                                        bool cut_beds);

/* Check the live event limit after any instant ambience cut. */
static bool mixer_has_capacity(const mixer_t *mixer, const mixer_request_t *request, bool cut_beds);

/* Apply the required listener and source to the live output levels. False means distant. */
static bool mixer_spatial(const mixer_t *mixer, mixer_levels_t *out, const mixer_source_t *source);

/* Draw one variant of a valid request, excluding the last slot when possible. */
static size_t mixer_pick_clip(mixer_t *mixer, const mixer_request_t *request);

/* Advance the initialized pool's private xorshift generator. */
static uint32_t mixer_draw(mixer_t *mixer);

/* Fixed settings consume no variation draws from the initialized pool. */
static float mixer_vary(mixer_t *mixer, float low, float high);

/* Find a free or retiring slot before computing any replacement gains. */
static mixer_voice_t *mixer_slot(mixer_t *mixer, bool cut_beds);

/* Choose the quietest live slot at an existing priority in a full pool. */
static mixer_voice_t *mixer_quietest(mixer_t *mixer, uint32_t priority);

/* Compute pre-bus levels for a required live voice in the borrowed pool. */
static mixer_levels_t mixer_levels(const mixer_t *mixer, const mixer_voice_t *voice);

/* Scale a voice or its saved tail by both volume controls in the required pool. */
static float mixer_bus_gain(const mixer_t *mixer, mixer_bus_t bus);

/* Preserve the outgoing slot's next samples before returning its clip to the caller.
 * Both arguments are required. True selects a matching attack for the replacement. */
static bool mixer_save_tail(mixer_t *mixer, mixer_voice_t *voice);

/* Reserve an id other than the silent sentinel in a required pool. */
static uint64_t mixer_next_id(mixer_t *mixer);

/* Look up a nonzero id. A stale id has no live slot. */
static mixer_voice_t *mixer_find(mixer_t *mixer, uint64_t id);

/* Set the endpoint of a required slot. An immediate cut retires old beds. */
static void mixer_set_fade(mixer_voice_t *voice, uint64_t next, uint32_t frames);

/* Retarget a required voice from its current envelope over the next output frames. */
static void mixer_ramp(mixer_voice_t *voice, float target, uint32_t frames);

/* Consume the beginning of each saved bus tail into required, cleared stereo storage. */
static void mixer_render_tails(mixer_t *mixer, float *stereo, size_t frames);

/* Add the next frames of a required live slot to borrowed output. Return its channel count. */
static size_t mixer_render_voice(const mixer_t *mixer, mixer_voice_t *voice, float *stereo,
                                 size_t frames);

/* Update a required source's distance ramp, preserving its last pan during a fade out. */
static void mixer_update_range(mixer_voice_t *voice, mixer_levels_t levels);

/* Mix a live voice into borrowed stereo storage while advancing its playback clock. */
static void mixer_mix(mixer_voice_t *voice, float *out, size_t frames, mixer_levels_t levels);

/* Pan a live point source or steer a stereo image without collapsing it at centre. */
static mixer_pan_t mixer_pan(const mixer_voice_t *voice, mixer_levels_t levels);

/* Advance a silent voice across the block without touching PCM or the mix buffer. */
static void mixer_skip(mixer_voice_t *voice, size_t frames, float pitch);

/* Advance a required voice's ramp by at most its remaining frames. */
static void mixer_fade(mixer_voice_t *voice, size_t frames);

/* Accumulate one live voice into a writable stereo frame. */
static void mixer_add_frame(const mixer_voice_t *voice, float *frame, mixer_pan_t pan,
                            double cursor);

/* Interpolate a required sample pair with independent silence for invalid values. */
static float mixer_sample(const float *samples, size_t index, size_t next, float fraction);

/* Bound a finite PCM sample or a sum of at most MIXER_VOICES stereo images. */
static float mixer_limit(float sample);

/* Wrap a live loop or retire a one-shot at its end. */
static double mixer_advance(mixer_voice_t *voice, double cursor, float pitch);

mixer_status_t mixer_init(mixer_t *mixer, uint32_t seed)
{
    if (!mixer)
        return MIXER_ERR_ARG;
    *mixer = (mixer_t){.random = seed ? seed : 1, .right = {.x = 1}};
    for (size_t i = 0; i < MIXER_BUSES; ++i) {
        mixer->volume[i] = 1;
    }
    assert(mixer->random != 0);
    assert(mixer->frames == 0);
    return MIXER_OK;
}

mixer_request_t mixer_request(mixer_clip_t clip)
{
    return (mixer_request_t){.clips = {clip}, .count = 1, .gain = 1, .pitch = 1,
                             .bus = MIXER_EFFECTS};
}

bool mixer_is_valid(const mixer_request_t *request)
{
    if (!request || !request->count || request->count > MIXER_VARIANTS ||
        request->event >= MIXER_EVENTS || request->max_instances > MIXER_VOICES ||
        (request->bus != MIXER_EFFECTS && request->bus != MIXER_AMBIENCE))
        return false;
    if (!mixer_is_range(request->gain, request->gain_max, 1) || request->pitch <= 0 ||
        !mixer_is_range(request->pitch, request->pitch_max, MIXER_MAX_PITCH) ||
        !isfinite(request->pan) || fabsf(request->pan) > 1)
        return false;
    for (size_t i = 0; i < request->count; ++i) {
        mixer_clip_t clip = request->clips[i];
        size_t channels = clip.stereo ? MIXER_CHANNELS : 1;
        if (!clip.samples || !clip.frames || clip.frames > INT32_MAX ||
            clip.frames > SIZE_MAX / channels / sizeof(float))
            return false;
    }
    return !request->positioned || mixer_is_source(&request->source);
}

mixer_status_t mixer_set_listener(mixer_t *mixer, mat4_t camera_world, vec3_t velocity_mps)
{
    if (!mixer_is_ready(mixer) || !mixer_is_finite(velocity_mps))
        return MIXER_ERR_ARG;
    vec3_t eye = mat_translation(camera_world);
    vec3_t right = vec_normalize(mat_right(camera_world));
    if (!mixer_is_finite(eye) || !mixer_is_finite(right) || vec_length(right) < MIXER_HALF)
        return MIXER_ERR_ARG;
    mixer->listener_m = eye;
    mixer->listener_mps = velocity_mps;
    mixer->right = right;
    assert(mixer_is_finite(mixer->right));
    assert(mixer_is_finite(mixer->listener_m));
    return MIXER_OK;
}

mixer_status_t mixer_set_volume(mixer_t *mixer, mixer_bus_t bus, float gain)
{
    if (!mixer_is_ready(mixer) || (size_t)bus >= MIXER_BUSES || !isfinite(gain) ||
        gain < 0 || gain > 1)
        return MIXER_ERR_ARG;
    mixer->volume[bus] = gain;
    assert(mixer->volume[bus] >= 0);
    assert(mixer->volume[bus] <= 1);
    return MIXER_OK;
}

mixer_status_t mixer_play(mixer_t *mixer, uint64_t *id, const mixer_request_t *request)
{
    if (!mixer_is_ready(mixer) || !mixer_is_valid(request))
        return MIXER_ERR_ARG;
    return mixer_start(mixer, id, request, false);
}

mixer_status_t mixer_stop(mixer_t *mixer, uint64_t id)
{
    if (!mixer_is_ready(mixer) || !id)
        return MIXER_ERR_ARG;
    mixer_voice_t *voice = mixer_find(mixer, id);
    if (!voice)
        return MIXER_ERR_VOICE;
    assert(voice->id == id);
    assert(voice->clip.samples != NULL);
    voice->id = 0;
    return MIXER_OK;
}

mixer_status_t mixer_move(mixer_t *mixer, uint64_t id, vec3_t position_m, vec3_t velocity_mps)
{
    if (!mixer_is_ready(mixer) || !id ||
        !mixer_is_finite(position_m) || !mixer_is_finite(velocity_mps))
        return MIXER_ERR_ARG;
    mixer_voice_t *voice = mixer_find(mixer, id);
    if (!voice || !voice->positioned)
        return MIXER_ERR_ARG;
    assert(voice->id == id);
    assert(voice->clip.samples != NULL);
    voice->source.position_m = position_m;
    voice->source.velocity_mps = velocity_mps;
    return MIXER_OK;
}

size_t mixer_active_count(const mixer_t *mixer)
{
    if (!mixer_is_ready(mixer))
        return 0;
    size_t count = 0;
    for (size_t i = 0; i < MIXER_VOICES; ++i) {
        if (mixer->voices[i].id) {
            ++count;
        }
    }
    return count;
}

mixer_status_t mixer_crossfade(mixer_t *mixer, uint64_t *id, const mixer_request_t *request,
                               uint32_t frames)
{
    if (!mixer_is_ready(mixer) || !request)
        return MIXER_ERR_ARG;
    mixer_request_t bed = *request;
    bed.loop = true;
    bed.positioned = false;
    bed.bus = MIXER_AMBIENCE;
    if (!mixer_is_valid(&bed))
        return MIXER_ERR_ARG;
    uint64_t next = 0;
    mixer_status_t result = mixer_start(mixer, &next, &bed, frames == 0);
    if (result != MIXER_OK)
        return result;
    assert(next != 0);
    for (size_t i = 0; i < MIXER_VOICES; ++i) {
        mixer_set_fade(&mixer->voices[i], next, frames);
    }
    if (id) {
        *id = next;
    }
    return MIXER_OK;
}

mixer_status_t mixer_render(mixer_t *mixer, float *stereo, size_t frames)
{
    if (!mixer_is_ready(mixer) || !stereo || frames > SIZE_MAX / MIXER_CHANNELS / sizeof(float))
        return MIXER_ERR_ARG;
    if (!frames)
        return MIXER_OK;
    size_t samples = frames * MIXER_CHANNELS;
    memset(stereo, 0, samples * sizeof(float));
    size_t channels = 0;
    if (mixer->tail_frames) {
        mixer_render_tails(mixer, stereo, frames);
        channels = MIXER_CHANNELS;
    }
    for (size_t i = 0; i < MIXER_VOICES; ++i) {
        mixer_voice_t *voice = &mixer->voices[i];
        if (!voice->id)
            continue;
        channels += mixer_render_voice(mixer, voice, stereo, frames);
    }
    /* One mono input is already bounded before gain and pan. */
    if (channels > 1) {
        for (size_t i = 0; i < samples; ++i) {
            stereo[i] = mixer_limit(stereo[i]);
        }
    }
    mixer->frames += frames;
    return MIXER_OK;
}

static bool mixer_is_ready(const mixer_t *mixer)
{
    return mixer && mixer->random;
}

static bool mixer_is_range(float low, float high, float limit)
{
    return low >= 0 && low <= limit && (high == 0 || (high >= low && high <= limit));
}

static bool mixer_is_source(const mixer_source_t *source)
{
    assert(source != NULL);
    return mixer_is_finite(source->position_m) && mixer_is_finite(source->velocity_mps) &&
           source->reference_m > 0 && source->maximum_m >= source->reference_m &&
           isfinite(source->maximum_m) && source->doppler >= 0 && isfinite(source->doppler) &&
           source->rolloff >= 0 && isfinite(source->rolloff);
}

static bool mixer_is_finite(vec3_t value)
{
    return isfinite(value.x) && isfinite(value.y) && isfinite(value.z);
}

static mixer_status_t mixer_start(mixer_t *mixer, uint64_t *id, const mixer_request_t *request,
                                  bool cut_beds)
{
    assert(mixer_is_ready(mixer));
    assert(request != NULL);
    mixer_status_t status = mixer_check_start(mixer, request, cut_beds);
    if (status != MIXER_OK)
        return status;
    size_t index = mixer_pick_clip(mixer, request);
    float gain = mixer_vary(mixer, request->gain, request->gain_max);
    float pitch = mixer_vary(mixer, request->pitch, request->pitch_max);
    mixer_voice_t *voice = mixer_slot(mixer, cut_beds);
    bool steal = voice->id && !(cut_beds && voice->bed);
    bool attack = false;
    if (steal) {
        attack = mixer_save_tail(mixer, voice);
    }
    uint64_t next = mixer_next_id(mixer);
    *voice = (mixer_voice_t){
        .id = next, .clip = request->clips[index], .gain = gain, .pitch = pitch,
        .pan = request->pan, .loop = request->loop, .priority = request->priority,
        .event = request->event, .source = request->source, .positioned = request->positioned,
        .bus = request->bus, .envelope = attack ? 0.0f : 1.0f, .target = 1
    };
    if (attack) {
        mixer_ramp(voice, 1, MIXER_RAMP_FRAMES);
    }
    mixer_event_t *history = &mixer->history[request->event];
    *history = (mixer_event_t){.last_frame = mixer->frames, .last_slot = index, .played = true};
    if (id) {
        *id = next;
    }
    return MIXER_OK;
}

static mixer_status_t mixer_check_start(const mixer_t *mixer, const mixer_request_t *request,
                                        bool cut_beds)
{
    assert(mixer_is_ready(mixer));
    assert(request != NULL);
    const mixer_event_t *history = &mixer->history[request->event];
    bool early = history->played && mixer->frames - history->last_frame < request->retrigger_frames;
    if (early || !mixer_has_capacity(mixer, request, cut_beds))
        return MIXER_ERR_LIMIT;
    if (!request->positioned)
        return MIXER_OK;
    mixer_levels_t check = {.gain = 1, .pitch = 1};
    bool audible = mixer_spatial(mixer, &check, &request->source);
    return audible ? MIXER_OK : MIXER_ERR_DISTANT;
}

static bool mixer_has_capacity(const mixer_t *mixer, const mixer_request_t *request, bool cut_beds)
{
    assert(mixer != NULL);
    assert(request != NULL);
    if (!request->max_instances)
        return true;
    size_t count = 0;
    for (size_t i = 0; i < MIXER_VOICES; ++i) {
        const mixer_voice_t *voice = &mixer->voices[i];
        if (cut_beds && voice->bed)
            continue;
        if (voice->id && voice->event == request->event) {
            ++count;
        }
        if (count >= request->max_instances)
            return false;
    }
    return true;
}

static bool mixer_spatial(const mixer_t *mixer, mixer_levels_t *out, const mixer_source_t *source)
{
    assert(mixer && out);
    assert(source != NULL);
    vec3_t offset = vec_sub(source->position_m, mixer->listener_m);
    float distance = vec_length(offset);
    if (!isfinite(distance) || distance > source->maximum_m)
        return false;
    if (distance > source->reference_m) {
        float extra = source->rolloff * (distance - source->reference_m);
        out->gain *= source->reference_m / (source->reference_m + extra);
    }
    vec3_t direction = vec_normalize(offset);
    out->pan = vec_clampf(vec_dot(direction, mixer->right), -1, 1);
    if (source->doppler > 0) {
        vec3_t relative = vec_sub(source->velocity_mps, mixer->listener_mps);
        float radial = vec_dot(relative, direction);
        if (isfinite(radial)) {
            float shifted = MIXER_SOUND_MPS + source->doppler * radial;
            float minimum = MIXER_SOUND_MPS / MIXER_DOPPLER_MAX_RATIO;
            float rate = MIXER_SOUND_MPS / fmaxf(shifted, minimum);
            out->pitch *= fmaxf(rate, MIXER_DOPPLER_MIN_RATIO);
        }
    }
    return true;
}

static size_t mixer_pick_clip(mixer_t *mixer, const mixer_request_t *request)
{
    assert(mixer != NULL);
    assert(request && request->count > 0);
    if (request->count == 1)
        return 0;
    const mixer_event_t *history = &mixer->history[request->event];
    bool skip = history->played && history->last_slot < request->count;
    size_t available = request->count - (skip ? 1u : 0u);
    size_t index = mixer_draw(mixer) % available;
    if (skip && index >= history->last_slot) {
        ++index;
    }
    return index;
}

static uint32_t mixer_draw(mixer_t *mixer)
{
    assert(mixer_is_ready(mixer));
    uint32_t next = mixer->random;
    next ^= next << MIXER_SHIFT_A;
    next ^= next >> MIXER_SHIFT_B;
    next ^= next << MIXER_SHIFT_C;
    assert(next != 0);
    mixer->random = next;
    return next;
}

static float mixer_vary(mixer_t *mixer, float low, float high)
{
    assert(mixer_is_ready(mixer));
    assert(low >= 0);
    if (high <= low)
        return low;
    uint32_t bits = mixer_draw(mixer) >> MIXER_RANDOM_DROP;
    float unit = (float)bits / (float)(1u << MIXER_RANDOM_BITS);
    return low + (high - low) * unit;
}

static mixer_voice_t *mixer_slot(mixer_t *mixer, bool cut_beds)
{
    assert(mixer_is_ready(mixer));
    uint32_t priority = mixer->voices[0].priority;
    for (size_t i = 0; i < MIXER_VOICES; ++i) {
        mixer_voice_t *voice = &mixer->voices[i];
        if (!voice->id || (cut_beds && voice->bed))
            return voice;
        if (voice->priority < priority) {
            priority = voice->priority;
        }
    }
    return mixer_quietest(mixer, priority);
}

static mixer_voice_t *mixer_quietest(mixer_t *mixer, uint32_t priority)
{
    assert(mixer_is_ready(mixer));
    mixer_voice_t *best = NULL;
    float quietest = 0;
    for (size_t i = 0; i < MIXER_VOICES; ++i) {
        mixer_voice_t *voice = &mixer->voices[i];
        if (voice->priority != priority)
            continue;
        float volume = mixer_bus_gain(mixer, voice->bus);
        float gain = mixer_levels(mixer, voice).gain * volume * voice->envelope;
        if (!best || gain < quietest) {
            best = voice;
            quietest = gain;
        }
    }
    assert(best != NULL);
    return best;
}

static mixer_levels_t mixer_levels(const mixer_t *mixer, const mixer_voice_t *voice)
{
    assert(mixer_is_ready(mixer));
    assert(voice && voice->id);
    mixer_levels_t levels = {.gain = voice->gain, .pan = voice->pan, .pitch = voice->pitch};
    if (voice->positioned) {
        bool audible = mixer_spatial(mixer, &levels, &voice->source);
        if (!audible) {
            levels.gain = 0;
        }
    }
    return levels;
}

static float mixer_bus_gain(const mixer_t *mixer, mixer_bus_t bus)
{
    assert(mixer != NULL);
    assert(bus == MIXER_EFFECTS || bus == MIXER_AMBIENCE);
    return mixer->volume[MIXER_MASTER] * mixer->volume[bus];
}

static bool mixer_save_tail(mixer_t *mixer, mixer_voice_t *voice)
{
    assert(mixer != NULL);
    assert(voice && voice->id);
    /* Several plays can reuse this slot before the next block. Keep the attack
     * over the original tail even if the intermediate voice never made a sound. */
    if (voice->last.gain == 0 || voice->envelope == 0)
        return voice->fade_left > 0 && voice->target == 1;
    mixer_ramp(voice, 0, MIXER_RAMP_FRAMES);
    mixer_mix(voice, mixer->tails[voice->bus], MIXER_RAMP_FRAMES, voice->last);
    mixer->tail_frames = MIXER_RAMP_FRAMES;
    return true;
}

static uint64_t mixer_next_id(mixer_t *mixer)
{
    assert(mixer_is_ready(mixer));
    ++mixer->next_id;
    if (!mixer->next_id) {
        ++mixer->next_id;
    }
    assert(mixer->next_id != 0);
    return mixer->next_id;
}

static mixer_voice_t *mixer_find(mixer_t *mixer, uint64_t id)
{
    assert(mixer_is_ready(mixer));
    assert(id != 0);
    for (size_t i = 0; i < MIXER_VOICES; ++i) {
        if (mixer->voices[i].id == id)
            return &mixer->voices[i];
    }
    return NULL;
}

static void mixer_set_fade(mixer_voice_t *voice, uint64_t next, uint32_t frames)
{
    assert(voice != NULL);
    assert(next != 0);
    bool incoming = voice->id == next;
    if (!voice->id || (!incoming && !voice->bed))
        return;
    if (incoming) {
        voice->bed = true;
        if (frames) {
            voice->envelope = 0;
        }
    } else if (!frames) {
        voice->id = 0;
    }
    if (frames) {
        mixer_ramp(voice, incoming ? 1.0f : 0.0f, frames);
    }
}

static void mixer_ramp(mixer_voice_t *voice, float target, uint32_t frames)
{
    assert(voice && voice->id);
    assert(frames > 0);
    voice->target = target;
    voice->fade_left = frames;
    voice->fade_step = ((double)target - voice->envelope) / frames;
}

static void mixer_render_tails(mixer_t *mixer, float *stereo, size_t frames)
{
    assert(mixer && stereo);
    assert(mixer->tail_frames <= MIXER_RAMP_FRAMES);
    size_t take = frames < mixer->tail_frames ? frames : mixer->tail_frames;
    mixer->tail_frames -= take;
    size_t samples = take * MIXER_CHANNELS;
    size_t keep = mixer->tail_frames * MIXER_CHANNELS;
    for (mixer_bus_t bus = MIXER_EFFECTS; bus < MIXER_BUSES; ++bus) {
        float *tail = mixer->tails[bus];
        float gain = mixer_bus_gain(mixer, bus);
        for (size_t i = 0; i < samples; ++i) {
            stereo[i] += tail[i] * gain;
        }
        memmove(tail, tail + samples, keep * sizeof(float));
        memset(tail + keep, 0, samples * sizeof(float));
    }
}

static size_t mixer_render_voice(const mixer_t *mixer, mixer_voice_t *voice, float *stereo,
                                 size_t frames)
{
    assert(mixer && voice && voice->id);
    assert(stereo && frames > 0);
    mixer_levels_t levels = mixer_levels(mixer, voice);
    mixer_update_range(voice, levels);
    if (voice->positioned && voice->fade_left && voice->target == 0) {
        levels.gain = voice->last.gain;
        levels.pan = voice->last.pan;
    }
    levels.gain *= mixer_bus_gain(mixer, voice->bus);
    if (levels.gain == 0) {
        mixer_skip(voice, frames, levels.pitch);
        return 0;
    }
    mixer_mix(voice, stereo, frames, levels);
    return voice->clip.stereo ? MIXER_CHANNELS : 1;
}

static void mixer_update_range(mixer_voice_t *voice, mixer_levels_t levels)
{
    assert(voice && voice->id);
    assert(levels.gain >= 0);
    if (levels.gain > 0) {
        voice->last = levels;
    }
    if (!voice->positioned)
        return;
    float target = levels.gain > 0 ? 1.0f : 0.0f;
    if (target == voice->target)
        return;
    if (voice->last.gain == 0) {
        voice->envelope = 0;
    }
    mixer_ramp(voice, target, MIXER_RAMP_FRAMES);
}

static void mixer_mix(mixer_voice_t *voice, float *out, size_t frames, mixer_levels_t levels)
{
    assert(voice && voice->id);
    assert(out && levels.gain > 0);
    mixer_pan_t pan = mixer_pan(voice, levels);
    double cursor = voice->cursor;
    for (size_t i = 0; i < frames && voice->id; ++i) {
        if (voice->fade_left) {
            mixer_fade(voice, 1);
        }
        if (!voice->id)
            break;
        mixer_add_frame(voice, out + i * MIXER_CHANNELS, pan, cursor);
        cursor = mixer_advance(voice, cursor, levels.pitch);
    }
    voice->cursor = cursor;
}

static mixer_pan_t mixer_pan(const mixer_voice_t *voice, mixer_levels_t levels)
{
    assert(voice != NULL);
    assert(fabsf(levels.pan) <= 1);
    float gain = levels.gain;
    float pan = levels.pan;
    if (!voice->clip.stereo || voice->positioned)
        return (mixer_pan_t){.left = gain * sqrtf((1 - pan) * MIXER_HALF),
                             .right = gain * sqrtf((1 + pan) * MIXER_HALF)};
    if (pan < 0)
        return (mixer_pan_t){.left = gain, .right = gain * sqrtf(1 + pan),
                             .to_left = gain * sqrtf(-pan)};
    return (mixer_pan_t){.left = gain * sqrtf(1 - pan), .right = gain,
                         .to_right = gain * sqrtf(pan)};
}

static void mixer_skip(mixer_voice_t *voice, size_t frames, float pitch)
{
    assert(voice && voice->id);
    assert(voice->clip.frames > 0);
    if (voice->fade_left) {
        mixer_fade(voice, frames);
    }
    if (!voice->id)
        return;
    double end = voice->cursor + (double)frames * pitch;
    double length = (double)voice->clip.frames;
    if (end < length) {
        voice->cursor = end;
    } else if (voice->loop) {
        voice->cursor = fmod(end, length);
    } else {
        voice->id = 0;
    }
}

static void mixer_fade(mixer_voice_t *voice, size_t frames)
{
    assert(voice != NULL);
    assert(voice->fade_left > 0);
    /* Work from the endpoint so rounding at one frame cannot skew the next. */
    voice->fade_left = frames >= voice->fade_left ? 0 : voice->fade_left - (uint32_t)frames;
    voice->envelope = (float)(voice->target - voice->fade_left * voice->fade_step);
    if (voice->bed && !voice->fade_left && voice->target == 0) {
        voice->id = 0;
    }
}

static void mixer_add_frame(const mixer_voice_t *voice, float *frame, mixer_pan_t pan,
                            double cursor)
{
    assert(voice && frame);
    assert(cursor >= 0 && cursor < (double)voice->clip.frames);
    const float *samples = voice->clip.samples;
    size_t index = (size_t)cursor;
    size_t next = index + 1;
    if (next == voice->clip.frames) {
        next = voice->loop ? 0 : index;
    }
    float fraction = (float)(cursor - (double)index);
    if (!voice->clip.stereo) {
        float sample = mixer_sample(samples, index, next, fraction) * voice->envelope;
        frame[0] += sample * pan.left;
        frame[1] += sample * pan.right;
        return;
    }
    index *= MIXER_CHANNELS;
    next *= MIXER_CHANNELS;
    float left = mixer_sample(samples, index, next, fraction) * voice->envelope;
    float right = mixer_sample(samples, index + 1, next + 1, fraction) * voice->envelope;
    if (voice->positioned) {
        left = (left + right) * MIXER_HALF;
        right = left;
    }
    frame[0] += left * pan.left + right * pan.to_left;
    frame[1] += right * pan.right + left * pan.to_right;
}

static float mixer_sample(const float *samples, size_t index, size_t next, float fraction)
{
    assert(samples != NULL);
    assert(fraction >= 0 && fraction <= 1);
    float first = samples[index];
    if (!isfinite(first)) {
        first = 0;
    }
    if (fraction == 0)
        return mixer_limit(first);
    float second = samples[next];
    if (!isfinite(second)) {
        second = 0;
    }
    float sample = first + (second - first) * fraction;
    return isfinite(sample) ? mixer_limit(sample) : 0;
}

static float mixer_limit(float sample)
{
    assert(isfinite(sample));
    return fmaxf(-1, fminf(1, sample));
}

static double mixer_advance(mixer_voice_t *voice, double cursor, float pitch)
{
    assert(voice != NULL);
    assert(voice->clip.frames > 0);
    cursor += pitch;
    double length = (double)voice->clip.frames;
    if (cursor < length)
        return cursor;
    if (!voice->loop) {
        voice->id = 0;
        return cursor;
    }
    /* Pitch and Doppler bound the loop to sixteen passes for a one-frame clip. */
    do {
        cursor -= length;
    } while (cursor >= length);
    return cursor;
}
