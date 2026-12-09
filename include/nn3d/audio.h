#ifndef NN_AUDIO_H
#define NN_AUDIO_H

typedef struct audio_sound audio_sound_t;

typedef enum {
    AUDIO_OK = 0,
    AUDIO_ERR_ARG = -1,
    AUDIO_ERR_FILE = -2,
    AUDIO_ERR_DEVICE = -3,
    AUDIO_ERR_ALLOC = -4,
    AUDIO_ERR_STREAM = -5
} audio_status_t;

/* Loads an owned WAV clip. Returns AUDIO_ERR_FILE for an invalid or oversized WAV,
 * AUDIO_ERR_ALLOC for missing storage. No playback device is needed until play. */
audio_status_t audio_sound_create(audio_sound_t **out_sound, const char *path);

/* Starts or restarts this clip on the default output. Call after a browser user gesture.
 * Each sound owns one device stream. Replaying a sound replaces its queued samples,
 * so repeated calls cannot overlap the same clip. There is no engine mixer.
 * Returns AUDIO_ERR_ARG on NULL or AUDIO_ERR_DEVICE on device failure
 * or AUDIO_ERR_STREAM on buffer failure. */
audio_status_t audio_sound_play(audio_sound_t *sound);

/* Stops playback and releases clip storage. Safe on NULL. */
void audio_sound_destroy(audio_sound_t *sound);

#endif /* NN_AUDIO_H */
