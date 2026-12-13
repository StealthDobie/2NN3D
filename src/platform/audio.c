/* audio.c: one playback stream. Game-thread calls enqueue decoded clips outside the callback. */

#include <assert.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "nn3d/audio.h"

enum {
    AUDIO_BLOCK_FRAMES = 256,
    AUDIO_QUEUE = MIXER_VOICES
};

/* The game thread owns this list. clip borrows storage until audio_sound_destroy. */
struct audio_sound {
    mixer_clip_t clip;
    Uint8 *storage;
    audio_sound_t *next;
};

typedef struct {
    mixer_request_t request;
    uint64_t handle;
    uint32_t fade_frames;
    bool bed;
} audio_command_t;

/* The stream lock protects the mixer, pending commands, counters and callback failure.
 * Each live mixer slot inherits its command handle. next_handle survives device reopen.
 * Only game-thread code touches the owners list or opens and closes the stream. */
typedef struct {
    SDL_AudioStream *stream;
    mixer_t mixer;
    audio_command_t commands[AUDIO_QUEUE];
    uint64_t handles[MIXER_VOICES];
    uint64_t next_handle;
    audio_stats_t stats;
    float block[AUDIO_BLOCK_FRAMES * MIXER_CHANNELS];
    audio_sound_t *sounds;
    size_t owners;
    bool failed;
} audio_device_t;

/* The game API takes no device context. All live sounds share one output stream. */
static audio_device_t audio_output;
static const SDL_AudioSpec AUDIO_MONO = {
    .format = SDL_AUDIO_F32, .channels = 1, .freq = MIXER_RATE
};
static const SDL_AudioSpec AUDIO_STEREO = {
    .format = SDL_AUDIO_F32, .channels = MIXER_CHANNELS, .freq = MIXER_RATE
};

/* Load a required WAV into a new sound. Free partial conversion on file failure. */
static audio_status_t audio_decode(audio_sound_t *sound, const char *path);

/* Reject missing requests or views that the game thread cannot keep alive. */
static bool audio_is_request(const mixer_request_t *request);

/* Look up one exact borrowed view before taking the callback lock. */
static bool audio_has_clip(mixer_clip_t clip);

/* Append a checked, borrowed request. Publish an optional handle only on success.
 * Report device, stream or queue errors to the caller. */
static audio_status_t audio_enqueue(uint64_t *id, const mixer_request_t *request, bool bed,
                                    uint32_t frames);

/* Find a pending handle under the stream lock. The pending count means absent. */
static size_t audio_pending(uint64_t id);

/* Cancel one valid queued index under the stream lock, preserving admission order. */
static void audio_cancel(size_t index);

/* Update the required queued request under lock. Invalid motion gives AUDIO_ERR_ARG. */
static audio_status_t audio_move_pending(mixer_request_t *request, vec3_t position_m,
                                         vec3_t velocity_mps);

/* Resolve a locked handle to the current mixer id. A retired slot yields zero. */
static uint64_t audio_live_id(uint64_t id);

/* Open the shared device on demand. Balance subsystem ownership on failure. */
static audio_status_t audio_open(void);

/* Acquire the stream lock when active. A locking failure gives AUDIO_ERR_STREAM. */
static audio_status_t audio_lock(void);

/* Release an acquired stream lock. Unlock failure takes precedence over prior status. */
static audio_status_t audio_unlock(audio_status_t status);

/* Remove a required live owner from the game-thread list. A missing owner is ignored. */
static bool audio_unlink(const audio_sound_t *sound);

/* Under lock, discard queued requests borrowing the retiring sample buffer. */
static void audio_cancel_pending(const float *samples);

/* Under lock, stop live voices borrowing the retiring sample buffer. */
static void audio_stop_voices(const float *samples);

/* Check a required command for references to the retiring sample buffer. */
static bool audio_has_samples(const mixer_request_t *request, const float *samples);

/* Stop the callback before resetting shared state. Preserve the game-thread owners. */
static void audio_close(void);

/* Under SDL's lock, fill requested bytes. SDL fixes this callback's int byte counts. */
static void SDLCALL audio_fill(void *context, SDL_AudioStream *stream, int bytes, int total);

/* Admit pending plays at a block boundary of a locked device. */
static void audio_drain(audio_device_t *device);

/* Bind a required command's handle to its admitted slot on the locked device.
 * Return the mixer's rejection status unchanged. */
static mixer_status_t audio_admit(audio_device_t *device, const audio_command_t *command);

/* Render one bounded block into the required locked stream or report a stream fault. */
static audio_status_t audio_block(audio_device_t *device, SDL_AudioStream *stream, size_t frames);

audio_status_t audio_sound_create(audio_sound_t **out, const char *path)
{
    if (!out)
        return AUDIO_ERR_ARG;
    *out = NULL;
    if (!path)
        return AUDIO_ERR_ARG;
    if (!audio_output.owners) {
        mixer_status_t ready = mixer_init(&audio_output.mixer, 1);
        if (ready != MIXER_OK)
            return AUDIO_ERR_ARG;
    }
    audio_sound_t *sound = calloc(1, sizeof(*sound));
    if (!sound)
        return AUDIO_ERR_ALLOC;
    audio_status_t decoded = audio_decode(sound, path);
    if (decoded != AUDIO_OK) {
        free(sound);
        return decoded;
    }
    sound->next = audio_output.sounds;
    audio_output.sounds = sound;
    ++audio_output.owners;
    *out = sound;
    assert(sound->clip.samples != NULL);
    assert(audio_output.owners > 0);
    return AUDIO_OK;
}

audio_status_t audio_sound_play(audio_sound_t *sound)
{
    if (!sound)
        return AUDIO_ERR_ARG;
    mixer_request_t request = mixer_request(sound->clip);
    return audio_play(NULL, &request);
}

mixer_clip_t audio_sound_clip(const audio_sound_t *sound)
{
    return sound ? sound->clip : (mixer_clip_t){0};
}

audio_status_t audio_play(uint64_t *id, const mixer_request_t *request)
{
    if (!audio_is_request(request))
        return AUDIO_ERR_ARG;
    return audio_enqueue(id, request, false, 0);
}

audio_status_t audio_stop(uint64_t id)
{
    if (!id)
        return AUDIO_ERR_ARG;
    audio_status_t status = audio_lock();
    if (status != AUDIO_OK)
        return status;
    size_t index = audio_pending(id);
    if (index < audio_output.stats.pending) {
        audio_cancel(index);
        return audio_unlock(AUDIO_OK);
    }
    uint64_t live = audio_live_id(id);
    if (!live)
        return audio_unlock(AUDIO_ERR_VOICE);
    mixer_status_t stopped = mixer_stop(&audio_output.mixer, live);
    assert(stopped == MIXER_OK);
    audio_output.stats.active = mixer_active_count(&audio_output.mixer);
    return audio_unlock(stopped == MIXER_OK ? AUDIO_OK : AUDIO_ERR_VOICE);
}

audio_status_t audio_move(uint64_t id, vec3_t position_m, vec3_t velocity_mps)
{
    if (!id)
        return AUDIO_ERR_ARG;
    audio_status_t status = audio_lock();
    if (status != AUDIO_OK)
        return status;
    size_t index = audio_pending(id);
    if (index < audio_output.stats.pending) {
        mixer_request_t *request = &audio_output.commands[index].request;
        status = audio_move_pending(request, position_m, velocity_mps);
        return audio_unlock(status);
    }
    uint64_t live = audio_live_id(id);
    if (!live)
        return audio_unlock(AUDIO_ERR_VOICE);
    mixer_status_t moved = mixer_move(&audio_output.mixer, live, position_m, velocity_mps);
    return audio_unlock(moved == MIXER_OK ? AUDIO_OK : AUDIO_ERR_ARG);
}

audio_status_t audio_crossfade(const mixer_request_t *request, uint32_t frames)
{
    if (!audio_is_request(request))
        return AUDIO_ERR_ARG;
    return audio_enqueue(NULL, request, true, frames);
}

audio_status_t audio_set_listener(mat4_t camera_world, vec3_t velocity_mps)
{
    if (!audio_output.owners)
        return AUDIO_ERR_ARG;
    audio_status_t status = audio_lock();
    if (status != AUDIO_OK)
        return status;
    mixer_status_t result = mixer_set_listener(&audio_output.mixer, camera_world, velocity_mps);
    return audio_unlock(result == MIXER_OK ? AUDIO_OK : AUDIO_ERR_ARG);
}

audio_status_t audio_set_volume(mixer_bus_t bus, float gain)
{
    if (!audio_output.owners)
        return AUDIO_ERR_ARG;
    audio_status_t status = audio_lock();
    if (status != AUDIO_OK)
        return status;
    mixer_status_t result = mixer_set_volume(&audio_output.mixer, bus, gain);
    return audio_unlock(result == MIXER_OK ? AUDIO_OK : AUDIO_ERR_ARG);
}

audio_status_t audio_get_stats(audio_stats_t *out)
{
    if (!out)
        return AUDIO_ERR_ARG;
    audio_status_t status = audio_lock();
    if (status != AUDIO_OK)
        return status;
    *out = audio_output.stats;
    assert(out->pending <= AUDIO_QUEUE);
    assert(out->active <= MIXER_VOICES);
    return audio_unlock(audio_output.failed ? AUDIO_ERR_STREAM : AUDIO_OK);
}

void audio_sound_destroy(audio_sound_t *sound)
{
    if (!sound)
        return;
    bool owned = audio_unlink(sound);
    if (!owned)
        return;
    if (audio_output.owners) {
        audio_status_t status = audio_lock();
        if (status == AUDIO_OK) {
            audio_cancel_pending(sound->clip.samples);
            audio_stop_voices(sound->clip.samples);
            status = audio_unlock(AUDIO_OK);
        }
        /* The existing void destructor cannot report a lock error. Stop the callback
         * before releasing any referenced samples, even if this silences other clips. */
        if (status != AUDIO_OK) {
            audio_close();
        }
    } else {
        audio_close();
    }
    SDL_free(sound->storage);
    free(sound);
}

static audio_status_t audio_decode(audio_sound_t *sound, const char *path)
{
    assert(sound != NULL);
    assert(path != NULL);
    SDL_AudioSpec input = {0};
    Uint8 *data = NULL;
    Uint32 bytes = 0;
    bool loaded = SDL_LoadWAV(path, &input, &data, &bytes);
    if (!loaded || !bytes || bytes > INT_MAX) {
        SDL_free(data);
        return AUDIO_ERR_FILE;
    }
    /* SDL_ConvertAudioSamples uses int for both byte counts. */
    int size = 0;
    const SDL_AudioSpec *format = input.channels == 1 ? &AUDIO_MONO : &AUDIO_STEREO;
    bool decoded = SDL_ConvertAudioSamples(&input, data, (int)bytes, format,
                                            &sound->storage, &size);
    SDL_free(data);
    size_t stride = (size_t)format->channels * sizeof(float);
    if (!decoded || size <= 0 || (size_t)size % stride) {
        SDL_free(sound->storage);
        return AUDIO_ERR_FILE;
    }
    sound->clip = (mixer_clip_t){
        .samples = (const float *)sound->storage,
        .frames = (size_t)size / stride,
        .stereo = format == &AUDIO_STEREO
    };
    return AUDIO_OK;
}

static bool audio_is_request(const mixer_request_t *request)
{
    if (!audio_output.owners || !mixer_is_valid(request))
        return false;
    for (size_t i = 0; i < request->count; ++i) {
        if (!audio_has_clip(request->clips[i]))
            return false;
    }
    return true;
}

static bool audio_has_clip(mixer_clip_t clip)
{
    assert(clip.samples != NULL);
    assert(clip.frames > 0);
    const audio_sound_t *sound = audio_output.sounds;
    for (size_t i = 0; i < audio_output.owners; ++i) {
        assert(sound != NULL);
        mixer_clip_t owned = sound->clip;
        if (owned.samples == clip.samples)
            return owned.frames == clip.frames && owned.stereo == clip.stereo;
        sound = sound->next;
    }
    return false;
}

static audio_status_t audio_enqueue(uint64_t *id, const mixer_request_t *request, bool bed,
                                    uint32_t frames)
{
    assert(request != NULL);
    assert(audio_output.owners > 0);
    audio_status_t status = audio_open();
    if (status != AUDIO_OK)
        return status;
    status = audio_lock();
    if (status != AUDIO_OK)
        return status;
    if (audio_output.failed)
        return audio_unlock(AUDIO_ERR_STREAM);
    if (audio_output.stats.pending == AUDIO_QUEUE)
        return audio_unlock(AUDIO_ERR_FULL);
    uint64_t handle = 0;
    if (id) {
        if (audio_output.next_handle == UINT64_MAX)
            return audio_unlock(AUDIO_ERR_FULL);
        handle = ++audio_output.next_handle;
    }
    size_t index = audio_output.stats.pending;
    audio_output.commands[index] = (audio_command_t){
        .request = *request, .handle = handle, .fade_frames = frames, .bed = bed
    };
    ++audio_output.stats.pending;
    status = audio_unlock(AUDIO_OK);
    if (status == AUDIO_OK && id) {
        *id = handle;
    }
    return status;
}

static size_t audio_pending(uint64_t id)
{
    assert(id != 0);
    assert(audio_output.stats.pending <= AUDIO_QUEUE);
    for (size_t i = 0; i < audio_output.stats.pending; ++i) {
        if (audio_output.commands[i].handle == id)
            return i;
    }
    return audio_output.stats.pending;
}

static void audio_cancel(size_t index)
{
    assert(index < audio_output.stats.pending);
    assert(audio_output.stats.pending <= AUDIO_QUEUE);
    --audio_output.stats.pending;
    size_t remaining = audio_output.stats.pending - index;
    audio_command_t *slot = &audio_output.commands[index];
    memmove(slot, slot + 1, remaining * sizeof(*slot));
}

static audio_status_t audio_move_pending(mixer_request_t *request, vec3_t position_m,
                                         vec3_t velocity_mps)
{
    assert(request != NULL);
    if (!request->positioned)
        return AUDIO_ERR_ARG;
    mixer_request_t moved = *request;
    moved.source.position_m = position_m;
    moved.source.velocity_mps = velocity_mps;
    if (!mixer_is_valid(&moved))
        return AUDIO_ERR_ARG;
    request->source = moved.source;
    return AUDIO_OK;
}

static uint64_t audio_live_id(uint64_t id)
{
    assert(id != 0);
    for (size_t i = 0; i < MIXER_VOICES; ++i) {
        if (audio_output.handles[i] == id)
            return audio_output.mixer.voices[i].id;
    }
    return 0;
}

static audio_status_t audio_open(void)
{
    assert(audio_output.owners > 0);
    if (audio_output.stream)
        return AUDIO_OK;
    bool ready = SDL_InitSubSystem(SDL_INIT_AUDIO);
    if (!ready)
        return AUDIO_ERR_DEVICE;
    audio_output.stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
                                                      &AUDIO_STEREO, audio_fill, &audio_output);
    if (!audio_output.stream) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return AUDIO_ERR_DEVICE;
    }
    bool resumed = SDL_ResumeAudioStreamDevice(audio_output.stream);
    if (!resumed) {
        audio_close();
        return AUDIO_ERR_DEVICE;
    }
    assert(audio_output.stream != NULL);
    return AUDIO_OK;
}

static audio_status_t audio_lock(void)
{
    if (!audio_output.stream)
        return AUDIO_OK;
    bool locked = SDL_LockAudioStream(audio_output.stream);
    return locked ? AUDIO_OK : AUDIO_ERR_STREAM;
}

static audio_status_t audio_unlock(audio_status_t status)
{
    if (!audio_output.stream)
        return status;
    bool unlocked = SDL_UnlockAudioStream(audio_output.stream);
    return unlocked ? status : AUDIO_ERR_STREAM;
}

static bool audio_unlink(const audio_sound_t *sound)
{
    assert(sound != NULL);
    audio_sound_t **link = &audio_output.sounds;
    for (size_t i = 0; i < audio_output.owners; ++i) {
        audio_sound_t *current = *link;
        assert(current != NULL);
        if (current == sound) {
            *link = current->next;
            --audio_output.owners;
            return true;
        }
        link = &current->next;
    }
    return false;
}

static void audio_cancel_pending(const float *samples)
{
    assert(samples != NULL);
    assert(audio_output.stats.pending <= AUDIO_QUEUE);
    size_t keep = 0;
    for (size_t i = 0; i < audio_output.stats.pending; ++i) {
        const audio_command_t *command = &audio_output.commands[i];
        if (audio_has_samples(&command->request, samples))
            continue;
        audio_output.commands[keep] = *command;
        ++keep;
    }
    audio_output.stats.pending = keep;
}

static void audio_stop_voices(const float *samples)
{
    assert(samples != NULL);
    mixer_t *mixer = &audio_output.mixer;
    for (size_t i = 0; i < MIXER_VOICES; ++i) {
        const mixer_voice_t *voice = &mixer->voices[i];
        if (voice->id && voice->clip.samples == samples) {
            mixer_status_t stopped = mixer_stop(mixer, voice->id);
            assert(stopped == MIXER_OK);
            (void)stopped;
        }
    }
    audio_output.stats.active = mixer_active_count(mixer);
    assert(audio_output.stats.active <= MIXER_VOICES);
}

static bool audio_has_samples(const mixer_request_t *request, const float *samples)
{
    assert(request != NULL);
    assert(samples != NULL);
    for (size_t i = 0; i < request->count; ++i) {
        if (request->clips[i].samples == samples)
            return true;
    }
    return false;
}

static void audio_close(void)
{
    if (audio_output.stream) {
        SDL_DestroyAudioStream(audio_output.stream);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        audio_output.stream = NULL;
    }
    audio_output.stats = (audio_stats_t){0};
    mixer_status_t status = mixer_init(&audio_output.mixer, 1);
    audio_output.failed = status != MIXER_OK;
    assert(audio_output.stats.pending == 0);
    assert(audio_output.stream == NULL);
}

static void SDLCALL audio_fill(void *context, SDL_AudioStream *stream, int bytes, int total)
{
    (void)total;
    assert(context != NULL);
    assert(stream != NULL);
    audio_device_t *device = context;
    if (bytes <= 0 || device->failed)
        return;
    const size_t stride = MIXER_CHANNELS * sizeof(float);
    size_t remaining = ((size_t)bytes + stride - 1) / stride;
    if (remaining > device->stats.largest_request_frames) {
        device->stats.largest_request_frames = remaining;
    }
    if (device->stats.pending) {
        audio_drain(device);
    }
    /* Every successful iteration removes at least one frame from this byte request. */
    while (remaining) {
        size_t frames = remaining > AUDIO_BLOCK_FRAMES ? AUDIO_BLOCK_FRAMES : remaining;
        audio_status_t status = audio_block(device, stream, frames);
        if (status != AUDIO_OK) {
            device->failed = true;
            break;
        }
        remaining -= frames;
    }
    device->stats.active = mixer_active_count(&device->mixer);
    device->stats.rendered_frames = device->mixer.frames;
}

static void audio_drain(audio_device_t *device)
{
    assert(device != NULL);
    assert(device->stats.pending <= AUDIO_QUEUE);
    for (size_t i = 0; i < device->stats.pending; ++i) {
        const audio_command_t *command = &device->commands[i];
        mixer_status_t result = audio_admit(device, command);
        if (result == MIXER_OK) {
            ++device->stats.started;
        } else {
            ++device->stats.rejected;
        }
    }
    device->stats.pending = 0;
    size_t active = mixer_active_count(&device->mixer);
    if (active > device->stats.peak) {
        device->stats.peak = active;
    }
}

static mixer_status_t audio_admit(audio_device_t *device, const audio_command_t *command)
{
    assert(device != NULL);
    assert(command != NULL);
    mixer_t *mixer = &device->mixer;
    uint64_t live = 0;
    mixer_status_t status = MIXER_OK;
    if (command->bed) {
        status = mixer_crossfade(mixer, &live, &command->request, command->fade_frames);
    } else {
        status = mixer_play(mixer, &live, &command->request);
    }
    if (status != MIXER_OK)
        return status;
    for (size_t i = 0; i < MIXER_VOICES; ++i) {
        if (mixer->voices[i].id == live) {
            device->handles[i] = command->handle;
            return MIXER_OK;
        }
    }
    return MIXER_ERR_VOICE;
}

static audio_status_t audio_block(audio_device_t *device, SDL_AudioStream *stream, size_t frames)
{
    assert(device && stream);
    assert(frames > 0 && frames <= AUDIO_BLOCK_FRAMES);
    mixer_status_t status = mixer_render(&device->mixer, device->block, frames);
    if (status != MIXER_OK)
        return AUDIO_ERR_STREAM;
    /* SDL_PutAudioStreamData takes a signed int byte count. */
    int bytes = (int)(frames * MIXER_CHANNELS * sizeof(float));
    bool queued = SDL_PutAudioStreamData(stream, device->block, bytes);
    return queued ? AUDIO_OK : AUDIO_ERR_STREAM;
}
