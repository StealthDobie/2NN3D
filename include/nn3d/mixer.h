#ifndef NN_MIXER_H
#define NN_MIXER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nn3d/mat.h"

enum {
    MIXER_RATE = 48000,
    MIXER_CHANNELS = 2,
    MIXER_VOICES = 32,
    MIXER_EVENTS = 64,
    MIXER_VARIANTS = 8,
    MIXER_MAX_PITCH = 8
};

typedef enum {
    MIXER_OK = 0,
    MIXER_ERR_ARG,
    MIXER_LIMIT,
    MIXER_DISTANT
} mixer_status_t;

typedef enum {
    MIXER_MASTER = 0,
    MIXER_EFFECTS,
    MIXER_AMBIENCE,
    MIXER_BUSES
} mixer_bus_t;

/* Borrowed floats at MIXER_RATE. Stereo frames contain a left, right pair.
 * Keep the samples alive until all voices finish. */
typedef struct {
    const float *samples;
    size_t frames;
    bool stereo;
} mixer_clip_t;

typedef struct {
    vec3_t position_m;
    vec3_t velocity_mps;
    float reference_m, maximum_m, rolloff;
    float doppler; /* Zero disables. One uses 343 m/s. */
} mixer_source_t;

/* Use mixer_request for defaults. Optional upper bounds enable independent uniform
 * variation. Keep variant order stable within an event. Zero limits are disabled.
 * The retrigger interval is measured in output frames, not game frames. */
typedef struct {
    mixer_clip_t clips[MIXER_VARIANTS];
    unsigned count, event, priority, max_instances;
    uint32_t retrigger_frames;
    float gain, gain_max;
    float pitch, pitch_max;
    /* -1 left to +1 right. Stereo at zero preserves both channels. Panning moves the
     * far channel toward the near one. Positioned voices pan a mono image instead. */
    float pan;
    mixer_bus_t bus;
    bool loop, positioned;
    mixer_source_t source;
} mixer_request_t;

/* Public storage for a fixed pool. Treat the contents as read-only after init.
 * A nonzero id identifies a live voice until completion, theft or explicit stop. */
typedef struct {
    mixer_clip_t clip;
    mixer_source_t source;
    uint64_t id;
    double cursor;
    float gain, pitch, pan;
    float envelope, target;
    uint32_t fade_left;
    unsigned event, priority;
    mixer_bus_t bus;
    bool loop, positioned, bed;
    double fade_step; /* Signed gain per output frame of the current ramp. */
} mixer_voice_t;

typedef struct {
    uint64_t last_frame;
    unsigned last_slot;
    bool played;
} mixer_event_t;

typedef struct {
    mixer_voice_t voices[MIXER_VOICES];
    mixer_event_t history[MIXER_EVENTS];
    float volume[MIXER_BUSES];
    vec3_t listener_m, listener_mps, right;
    uint64_t frames, next_id;
    uint32_t random;
} mixer_t;

/* No allocations or teardown. The seed belongs only to this mixer's variations. */
mixer_status_t mixer_init(mixer_t *mixer, uint32_t seed);
mixer_request_t mixer_request(mixer_clip_t clip);
bool mixer_valid(const mixer_request_t *request);

/* Supply a camera world matrix with a nonzero right axis. Volumes range from 0 to 1. */
mixer_status_t mixer_listener(mixer_t *mixer, mat4_t camera_world, vec3_t velocity_mps);
mixer_status_t mixer_volume(mixer_t *mixer, mixer_bus_t bus, float gain);

/* Optional id receives the new voice on success. Lowest priority loses first, then
 * quietest effective gain. A rejected play consumes neither random state nor a slot. */
mixer_status_t mixer_play(mixer_t *mixer, const mixer_request_t *request, uint64_t *id);
bool mixer_stop(mixer_t *mixer, uint64_t id);
bool mixer_move(mixer_t *mixer, uint64_t id, vec3_t position_m, vec3_t velocity_mps);
size_t mixer_active(const mixer_t *mixer);

/* Loop a non-positional ambience bed. Fade linearly from the current gains over
 * the requested frame count. An instant switch can reuse any outgoing bed slot.
 * Retiring beds do not count towards the instance cap on an instant switch.
 * Rejected requests leave the old beds and other voices unchanged. */
mixer_status_t mixer_crossfade(mixer_t *mixer, const mixer_request_t *request,
                               uint32_t frames, uint64_t *id);

/* Overwrite frames of interleaved stereo, bounded to [-1,1]. Output must not
 * overlap the mixer or any clip. Advance the audio clock even during silence. */
mixer_status_t mixer_render(mixer_t *mixer, float *stereo, size_t frames);

#endif
