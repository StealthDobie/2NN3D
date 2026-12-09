/* audio.c: owns decoded WAV clips and their lazily opened SDL playback streams. */

#include <SDL3/SDL.h>
#include <assert.h>
#include <limits.h>
#include <stdlib.h>

#include "nn3d/audio.h"

struct audio_sound {
    SDL_AudioSpec format;
    Uint8 *samples;
    Uint32 bytes;
    SDL_AudioStream *stream;
};

/* Opens a playback stream for the borrowed clip. Balances SDL audio on failure. */
static audio_status_t audio_open_stream(audio_sound_t *sound);

audio_status_t audio_sound_create(audio_sound_t **out_sound, const char *path)
{
    if (out_sound == NULL || path == NULL)
        return AUDIO_ERR_ARG;
    *out_sound = NULL;
    audio_sound_t *sound = calloc(1, sizeof(*sound));
    if (sound == NULL)
        return AUDIO_ERR_ALLOC;
    if (!SDL_LoadWAV(path, &sound->format, &sound->samples, &sound->bytes) ||
        sound->bytes == 0 || sound->bytes > INT_MAX) {
        audio_sound_destroy(sound);
        return AUDIO_ERR_FILE;
    }
    *out_sound = sound;
    return AUDIO_OK;
}

audio_status_t audio_play(audio_sound_t *sound)
{
    if (sound == NULL)
        return AUDIO_ERR_ARG;
    if (sound->stream == NULL) {
        audio_status_t status = audio_open_stream(sound);
        if (status != AUDIO_OK)
            return status;
    }
    if (!SDL_ClearAudioStream(sound->stream) ||
        !SDL_PutAudioStreamData(sound->stream, sound->samples, (int)sound->bytes) ||
        !SDL_FlushAudioStream(sound->stream) || !SDL_ResumeAudioStreamDevice(sound->stream))
        return AUDIO_ERR_DEVICE;
    return AUDIO_OK;
}

void audio_sound_destroy(audio_sound_t *sound)
{
    if (sound == NULL)
        return;
    if (sound->stream != NULL) {
        SDL_DestroyAudioStream(sound->stream);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
    SDL_free(sound->samples);
    free(sound);
}

static audio_status_t audio_open_stream(audio_sound_t *sound)
{
    assert(sound != NULL && sound->stream == NULL);
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
        return AUDIO_ERR_DEVICE;
    sound->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &sound->format,
                                              NULL, NULL);
    if (sound->stream == NULL) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return AUDIO_ERR_DEVICE;
    }
    return AUDIO_OK;
}
