#ifndef NN_AUDIO_H
#define NN_AUDIO_H

#include "nn3d/mixer.h"

typedef struct audio_sound audio_sound_t;

typedef enum {
    AUDIO_OK = 0,
    AUDIO_ERR_ARG = -1,
    AUDIO_ERR_FILE = -2,
    AUDIO_ERR_DEVICE = -3,
    AUDIO_ERR_ALLOC = -4,
    AUDIO_ERR_STREAM = -5,
    AUDIO_ERR_FULL = -6,
    AUDIO_ERR_VOICE = -7
} audio_status_t;

/* Pending requests become started or rejected at the next stream callback.
 * Active counts live voices after rendering. Peak includes short-lived voices. */
typedef struct {
    size_t pending;
    size_t active;
    size_t peak;
    size_t largest_request_frames;
    uint64_t rendered_frames;
    uint64_t started;
    uint64_t rejected;
} audio_stats_t;

/* Call this module on the game thread. Load an owned WAV at the mix rate. Mono stays
 * mono, other layouts convert to stereo. No device is needed before playback.
 * NULL arguments give AUDIO_ERR_ARG. Invalid or oversized WAVs give AUDIO_ERR_FILE.
 * AUDIO_ERR_ALLOC reports insufficient storage. */
audio_status_t audio_sound_create(audio_sound_t **out_sound, const char *path);

/* Queue another voice of the live sound. Start playback from a browser user gesture.
 * NULL gives AUDIO_ERR_ARG. Device, stream and queue errors match audio_play. */
audio_status_t audio_sound_play(audio_sound_t *sound);

/* Borrow decoded samples until audio_sound_destroy. NULL gives an empty clip. */
mixer_clip_t audio_sound_clip(const audio_sound_t *sound);

/* Queue a copy of a borrowed request. Only unmodified views of live sounds are valid.
 * On success the optional id receives a nonzero handle, usable even before admission.
 * Pass NULL to discard it. AUDIO_OK means queued. Invalid requests give
 * AUDIO_ERR_ARG. Playback failures give AUDIO_ERR_DEVICE, AUDIO_ERR_STREAM or
 * AUDIO_ERR_FULL. Destroying a candidate cancels any queued request containing it. */
audio_status_t audio_play(uint64_t *id, const mixer_request_t *request);

/* Cancel a pending play or stop a live voice. Zero gives AUDIO_ERR_ARG. A rejected,
 * finished, stolen or stopped handle gives AUDIO_ERR_VOICE. Lock errors give AUDIO_ERR_STREAM. */
audio_status_t audio_stop(uint64_t id);

/* Update a queued or live positioned voice in world space. Invalid motion or a
 * non-positioned voice gives AUDIO_ERR_ARG. Other errors match audio_stop. */
audio_status_t audio_move(uint64_t id, vec3_t position_m, vec3_t velocity_mps);

/* Queue an ambience transition. The same ownership and errors as audio_play apply. */
audio_status_t audio_crossfade(const mixer_request_t *request, uint32_t frames);

/* Update the listener after loading a sound. Invalid state or geometry gives
 * AUDIO_ERR_ARG. Synchronization failure gives AUDIO_ERR_STREAM. */
audio_status_t audio_set_listener(mat4_t camera_world, vec3_t velocity_mps);

/* Update a bus after loading a sound. Invalid state, bus or gain gives AUDIO_ERR_ARG.
 * Synchronization failure gives AUDIO_ERR_STREAM. */
audio_status_t audio_set_volume(mixer_bus_t bus, float gain);

/* Copy playback counters to out. NULL gives AUDIO_ERR_ARG. Synchronization or callback
 * failure gives AUDIO_ERR_STREAM. */
audio_status_t audio_get_stats(audio_stats_t *out);

/* Stop voices using this owned sound. Release the stream after the last sound.
 * Safe on NULL. */
void audio_sound_destroy(audio_sound_t *sound);

#endif /* NN_AUDIO_H */
