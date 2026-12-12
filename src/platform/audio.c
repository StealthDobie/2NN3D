/* A single default playback device. Only the game thread loads or frees clips.
 * SDL holds the stream lock during the callback. Playback requests cross a bounded
 * queue under that lock. File I/O and decoding always happen outside it. */
#include <SDL3/SDL.h>
#include <limits.h>
#include <stdlib.h>

#include "nn3d/audio.h"

enum { AUDIO_BLOCK_FRAMES = 256, AUDIO_QUEUE = MIXER_VOICES };

struct audio_sound {
    mixer_clip_t clip;
    Uint8 *storage;
};

typedef struct {
    mixer_request_t request;
    uint32_t fade_frames;
    bool bed;
} audio_command_t;

typedef struct {
    SDL_AudioStream *stream;
    mixer_t mixer;
    audio_command_t commands[AUDIO_QUEUE];
    audio_stats_t stats;
    float block[AUDIO_BLOCK_FRAMES * MIXER_CHANNELS];
    size_t owners;
    bool failed;
} audio_device_t;

static audio_device_t output;
static const SDL_AudioSpec MONO = {SDL_AUDIO_F32, 1, MIXER_RATE};
static const SDL_AudioSpec STEREO = {SDL_AUDIO_F32, MIXER_CHANNELS, MIXER_RATE};

/* Open and start the shared output on demand. Balance subsystem ownership on failure. */
static audio_status_t audio_open(void);
/* Stop the callback before dropping the final clip or resetting shared state. */
static void audio_close(void);
/* Lock the live stream, or succeed immediately before the first play. */
static bool audio_lock(void);
/* Release a successful audio_lock. */
static void audio_unlock(void);
/* Validate and append a request without holding the lock during device setup. */
static audio_status_t audio_enqueue(const mixer_request_t *request, bool bed, uint32_t frames);
/* Fill the requested input bytes in fixed scratch blocks. SDL owns the callback lock. */
static void SDLCALL audio_fill(void *context, SDL_AudioStream *stream, int bytes, int total);
/* Admit pending plays at a block boundary with the stream lock held. */
static void audio_drain(audio_device_t *device);
/* Remove all pending references to a clip and stop its playing voices under lock. */
static void audio_cancel(const float *samples);

audio_status_t audio_sound_create(audio_sound_t **out, const char *path)
{
    if (!out || !path)
        return AUDIO_ERR_ARG;
    *out = NULL;
    SDL_AudioSpec input;
    Uint8 *data = NULL;
    Uint32 bytes = 0;
    if (!SDL_LoadWAV(path, &input, &data, &bytes) || !bytes || bytes > INT_MAX) {
        SDL_free(data);
        return AUDIO_ERR_FILE;
    }
    Uint8 *samples = NULL;
    int size = 0;
    const SDL_AudioSpec *format = input.channels == 1 ? &MONO : &STEREO;
    size_t stride = (size_t)format->channels * sizeof(float);
    bool decoded = SDL_ConvertAudioSamples(&input, data, (int)bytes, format, &samples, &size);
    SDL_free(data);
    if (!decoded || size <= 0 || (size_t)size % stride) {
        SDL_free(samples);
        return AUDIO_ERR_FILE;
    }
    audio_sound_t *sound = malloc(sizeof(*sound));
    if (!sound) {
        SDL_free(samples);
        return AUDIO_ERR_ALLOC;
    }
    sound->storage = samples;
    sound->clip = (mixer_clip_t){(const float *)samples, (size_t)size / stride, format == &STEREO};
    if (!output.owners)
        mixer_init(&output.mixer, 1);
    ++output.owners;
    *out = sound;
    return AUDIO_OK;
}

mixer_clip_t audio_sound_clip(const audio_sound_t *sound)
{
    return sound ? sound->clip : (mixer_clip_t){0};
}

audio_status_t audio_sound_play(audio_sound_t *sound)
{
    mixer_request_t request = mixer_request(audio_sound_clip(sound));
    return audio_play(&request);
}

audio_status_t audio_play(const mixer_request_t *request)
{
    return audio_enqueue(request, false, 0);
}

audio_status_t audio_crossfade(const mixer_request_t *request, uint32_t frames)
{
    return audio_enqueue(request, true, frames);
}

audio_status_t audio_listener(mat4_t camera, vec3_t velocity)
{
    if (!output.owners)
        return AUDIO_ERR_ARG;
    if (!audio_lock())
        return AUDIO_ERR_STREAM;
    mixer_status_t result = mixer_listener(&output.mixer, camera, velocity);
    audio_unlock();
    return result == MIXER_OK ? AUDIO_OK : AUDIO_ERR_ARG;
}

audio_status_t audio_volume(mixer_bus_t bus, float gain)
{
    if (!output.owners)
        return AUDIO_ERR_ARG;
    if (!audio_lock())
        return AUDIO_ERR_STREAM;
    mixer_status_t result = mixer_volume(&output.mixer, bus, gain);
    audio_unlock();
    return result == MIXER_OK ? AUDIO_OK : AUDIO_ERR_ARG;
}

audio_status_t audio_stats(audio_stats_t *out)
{
    if (!out)
        return AUDIO_ERR_ARG;
    if (!audio_lock())
        return AUDIO_ERR_STREAM;
    *out = output.stats;
    bool failed = output.failed;
    audio_unlock();
    return failed ? AUDIO_ERR_STREAM : AUDIO_OK;
}

void audio_sound_destroy(audio_sound_t *sound)
{
    if (!sound)
        return;
    --output.owners;
    if (!output.owners || !audio_lock()) {
        audio_close();
    } else {
        audio_cancel(sound->clip.samples);
        audio_unlock();
    }
    SDL_free(sound->storage);
    free(sound);
}

static bool audio_lock(void)
{
    return !output.stream || SDL_LockAudioStream(output.stream);
}

static void audio_unlock(void)
{
    if (output.stream)
        SDL_UnlockAudioStream(output.stream);
}

static void audio_close(void)
{
    if (output.stream) {
        SDL_DestroyAudioStream(output.stream);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        output.stream = NULL;
    }
    output.stats = (audio_stats_t){0};
    output.failed = false;
    mixer_init(&output.mixer, 1);
}

static audio_status_t audio_open(void)
{
    if (output.stream)
        return AUDIO_OK;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
        return AUDIO_ERR_DEVICE;
    output.stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &STEREO,
                                               audio_fill, &output);
    if (!output.stream) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return AUDIO_ERR_DEVICE;
    }
    if (!SDL_ResumeAudioStreamDevice(output.stream)) {
        audio_close();
        return AUDIO_ERR_DEVICE;
    }
    return AUDIO_OK;
}

static audio_status_t audio_enqueue(const mixer_request_t *request, bool bed, uint32_t frames)
{
    if (!output.owners || !mixer_valid(request))
        return AUDIO_ERR_ARG;
    audio_status_t status = audio_open();
    if (status != AUDIO_OK)
        return status;
    if (!audio_lock())
        return AUDIO_ERR_STREAM;
    if (output.failed)
        status = AUDIO_ERR_STREAM;
    else if (output.stats.pending == AUDIO_QUEUE)
        status = AUDIO_ERR_FULL;
    else
        output.commands[output.stats.pending++] = (audio_command_t){*request, frames, bed};
    audio_unlock();
    return status;
}

static void audio_cancel(const float *samples)
{
    size_t keep = 0;
    for (size_t i = 0; i < output.stats.pending; ++i) {
        const mixer_request_t *request = &output.commands[i].request;
        bool discard = false;
        for (unsigned j = 0; j < request->count; ++j)
            if (request->clips[j].samples == samples)
                discard = true;
        if (!discard)
            output.commands[keep++] = output.commands[i];
    }
    output.stats.pending = keep;
    for (unsigned i = 0; i < MIXER_VOICES; ++i) {
        mixer_voice_t *v = &output.mixer.voices[i];
        if (v->id && v->clip.samples == samples)
            v->id = 0;
    }
    output.stats.active = mixer_active(&output.mixer);
}

static void audio_drain(audio_device_t *device)
{
    for (size_t i = 0; i < device->stats.pending; ++i) {
        const audio_command_t *cmd = &device->commands[i];
        mixer_status_t result = cmd->bed
            ? mixer_crossfade(&device->mixer, &cmd->request, cmd->fade_frames, NULL)
            : mixer_play(&device->mixer, &cmd->request, NULL);
        if (result == MIXER_OK)
            ++device->stats.started;
        else
            ++device->stats.rejected;
    }
    device->stats.pending = 0;
    size_t active = mixer_active(&device->mixer);
    if (active > device->stats.peak)
        device->stats.peak = active;
}

static void SDLCALL audio_fill(void *context, SDL_AudioStream *stream, int bytes, int total)
{
    (void)total;
    audio_device_t *device = context;
    if (bytes <= 0 || device->failed)
        return;
    const size_t stride = MIXER_CHANNELS * sizeof(float);
    size_t remaining = ((size_t)bytes + stride - 1) / stride;
    if (remaining > device->stats.largest_request_frames)
        device->stats.largest_request_frames = remaining;
    audio_drain(device);
    while (remaining) {
        size_t frames = remaining > AUDIO_BLOCK_FRAMES ? AUDIO_BLOCK_FRAMES : remaining;
        mixer_render(&device->mixer, device->block, frames);
        if (!SDL_PutAudioStreamData(stream, device->block, (int)(frames * stride))) {
            device->failed = true;
            break;
        }
        remaining -= frames;
    }
    device->stats.active = mixer_active(&device->mixer);
    device->stats.rendered_frames = device->mixer.frames;
}
