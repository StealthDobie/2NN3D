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
    AUDIO_ERR_FULL = -6
} audio_status_t;

typedef struct {
    size_t pending, active, peak, largest_request_frames;
    uint64_t rendered_frames, started, rejected;
} audio_stats_t;

/* Loads a WAV at the mix rate. Mono stays mono, other layouts convert to stereo.
 * Returns AUDIO_ERR_FILE for an invalid or oversized WAV,
 * AUDIO_ERR_ALLOC for missing storage. No playback device is needed until play. */
audio_status_t audio_sound_create(audio_sound_t **out_sound, const char *path);

/* Game-thread calls only. All sounds share one lazy default playback stream.
 * Start playback from a browser user gesture. Replaying a sound overlaps it.
 * AUDIO_OK means queued. Admission limits are evaluated by the mixer. */
audio_status_t audio_sound_play(audio_sound_t *sound);

/* Borrow the decoded clip until audio_sound_destroy. Use only views obtained here
 * in device requests. Destroying any candidate cancels a still-queued request. */
mixer_clip_t audio_sound_clip(const audio_sound_t *sound);
audio_status_t audio_play(const mixer_request_t *request);
audio_status_t audio_crossfade(const mixer_request_t *request, uint32_t frames);

/* Call after loading the first sound. Updates and stats are serialized with playback. */
audio_status_t audio_listener(mat4_t camera_world, vec3_t velocity_mps);
audio_status_t audio_volume(mixer_bus_t bus, float gain);
audio_status_t audio_stats(audio_stats_t *out);

/* Stops this sound's voices. Destroying the last sound closes the stream. Safe on NULL. */
void audio_sound_destroy(audio_sound_t *sound);

#endif /* NN_AUDIO_H */
