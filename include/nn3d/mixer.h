#ifndef NN_MIXER_H
#define NN_MIXER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nn3d/mat.h"

enum {
    MIXER_RATE = 48000,
    MIXER_CHANNELS = 2,
    MIXER_RAMP_FRAMES = MIXER_RATE / 500, /* Two milliseconds at the output rate. */
    MIXER_VOICES = 32,
    MIXER_EVENTS = 64,
    MIXER_VARIANTS = 8,
    MIXER_MAX_PITCH = 8
};

typedef enum {
    MIXER_OK = 0,
    MIXER_ERR_ARG,
    MIXER_ERR_LIMIT,
    MIXER_ERR_DISTANT,
    MIXER_ERR_VOICE
} mixer_status_t;

typedef enum {
    MIXER_MASTER = 0,
    MIXER_EFFECTS,
    MIXER_AMBIENCE,
    MIXER_BUSES
} mixer_bus_t;

/* Borrowed floats at MIXER_RATE. Stereo frames contain a left, right pair.
 * Nonfinite channel values become silence before interpolation.
 * Keep the samples alive until all voices finish. */
typedef struct {
    const float *samples;
    size_t frames;
    bool stereo;
} mixer_clip_t;

/* Position and velocity share the listener's world axes. Attenuation starts at a
 * positive reference distance. The maximum must be at least that large. */
typedef struct {
    vec3_t position_m;
    vec3_t velocity_mps;
    float reference_m;
    float maximum_m;
    float rolloff;
    float doppler; /* Zero disables. One uses 343 m/s. */
} mixer_source_t;

/* Use mixer_request for defaults. Optional upper bounds enable independent uniform
 * variation. Keep variant order stable within an event. Zero limits are disabled.
 * The retrigger interval is measured in output frames, not game frames. */
typedef struct {
    mixer_clip_t clips[MIXER_VARIANTS];
    size_t count;
    size_t event;
    uint32_t priority;
    size_t max_instances;
    uint32_t retrigger_frames;
    float gain;
    float gain_max;
    float pitch;
    float pitch_max;
    /* -1 left to +1 right. Stereo at zero preserves both channels. Panning moves the
     * far channel toward the near one. Positioned voices pan a mono image instead. */
    float pan;
    mixer_bus_t bus;
    bool loop;
    bool positioned;
    mixer_source_t source;
} mixer_request_t;

/* The last audible source settings exclude bus volume and the sample envelope. */
typedef struct {
    float gain;
    float pan;
    float pitch;
} mixer_levels_t;

/* Public storage for a fixed pool. Treat the contents as read-only after init.
 * A nonzero id identifies a live voice until completion, theft or explicit stop. */
typedef struct {
    mixer_clip_t clip;
    mixer_source_t source;
    mixer_levels_t last;
    uint64_t id;
    double cursor;
    float gain;
    float pitch;
    float pan;
    float envelope;
    float target;
    uint32_t fade_left;
    size_t event;
    uint32_t priority;
    mixer_bus_t bus;
    bool loop;
    bool positioned;
    bool bed;
    double fade_step; /* Signed gain per output frame of the current ramp. */
} mixer_voice_t;

/* The last frame and slot are meaningful only after successful admission. */
typedef struct {
    uint64_t last_frame;
    size_t last_slot;
    bool played;
} mixer_event_t;

/* The caller owns this pool. Only mixer_init establishes the nonzero variation state.
 * API calls share this context. Serialize access when rendering on a separate thread. */
typedef struct {
    mixer_voice_t voices[MIXER_VOICES];
    mixer_event_t history[MIXER_EVENTS];
    float volume[MIXER_BUSES];
    /* Stolen voices leave only premixed PCM, never a borrowed clip. */
    float tails[MIXER_BUSES][MIXER_RAMP_FRAMES * MIXER_CHANNELS];
    size_t tail_frames;
    vec3_t listener_m;
    vec3_t listener_mps;
    vec3_t right;
    uint64_t frames;
    uint64_t next_id;
    uint32_t random;
} mixer_t;

/* Reset caller storage. NULL gives MIXER_ERR_ARG. No teardown or allocation.
 * The seed belongs only to this mixer's variations. A seed of zero selects one. */
mixer_status_t mixer_init(mixer_t *mixer, uint32_t seed);

/* Build a default effects request borrowing the clip. Validation occurs at play. */
mixer_request_t mixer_request(mixer_clip_t clip);

/* Inspect a borrowed request. NULL, malformed clips or invalid settings give false. */
bool mixer_is_valid(const mixer_request_t *request);

/* Supply a camera world matrix with a nonzero right axis to an initialized mixer.
 * NULL or invalid coordinates give MIXER_ERR_ARG. */
mixer_status_t mixer_set_listener(mixer_t *mixer, mat4_t camera_world, vec3_t velocity_mps);

/* Set a volume from zero to one. Invalid buses, gain or mixer give MIXER_ERR_ARG. */
mixer_status_t mixer_set_volume(mixer_t *mixer, mixer_bus_t bus, float gain);

/* Optional id receives the new voice on success. The mixer copies the request, borrowing
 * only its sample arrays. A full pool replaces an existing voice even if the new one
 * has lower priority. Lowest priority loses first, then quietest effective gain.
 * A stolen voice releases its clip immediately. Its final samples fade under the new voice.
 * MIXER_ERR_ARG reports invalid storage or settings. MIXER_ERR_LIMIT reports event limits.
 * MIXER_ERR_DISTANT rejects out-of-range starts. Rejection preserves random state. */
mixer_status_t mixer_play(mixer_t *mixer, uint64_t *id, const mixer_request_t *request);

/* Stop a live voice in the borrowed pool. A missing or uninitialized mixer or zero id
 * gives MIXER_ERR_ARG. A nonzero id with no live voice gives MIXER_ERR_VOICE. */
mixer_status_t mixer_stop(mixer_t *mixer, uint64_t id);

/* Update a live positioned voice. Crossing maximum_m ramps over MIXER_RAMP_FRAMES
 * without stopping playback. Missing mixer, invalid coordinates or an absent
 * positioned voice give MIXER_ERR_ARG. */
mixer_status_t mixer_move(mixer_t *mixer, uint64_t id, vec3_t position_m, vec3_t velocity_mps);

/* Count active voices in the borrowed pool. A missing pool gives zero. */
size_t mixer_active_count(const mixer_t *mixer);

/* Loop a non-positional ambience bed. Use mixer_play admission rules plus the same
 * optional id and borrowed sample lifetime. Fade linearly over the given frame count.
 * An instant switch can reuse any outgoing bed slot. Retiring beds do not count toward
 * the instance cap on an instant switch. Rejection preserves the old beds. */
mixer_status_t mixer_crossfade(mixer_t *mixer, uint64_t *id, const mixer_request_t *request,
                               uint32_t frames);

/* Overwrite the caller's stereo frames in [-1, 1]. Do not overlap clips or mixer storage.
 * Advance the clock during silence. Invalid mixer, output or size gives MIXER_ERR_ARG. */
mixer_status_t mixer_render(mixer_t *mixer, float *stereo, size_t frames);

#endif /* NN_MIXER_H */
