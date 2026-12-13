/* Exercise real SDL conversion and stream overlap from one browser gesture or native main. */

#include <assert.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#ifndef __EMSCRIPTEN__
#include <time.h>
#if !defined(__STDC_NO_THREADS__) && !defined(__APPLE__)
#include <threads.h>
#endif
#endif

#include "nn3d/audio.h"

enum {
    DEVICE_FRAMES = 12000,
    DEVICE_PERIOD = 32,
    DEVICE_HALF_PERIOD = DEVICE_PERIOD / 2,
    DEVICE_LOW = 120,
    DEVICE_HIGH = 136,
    DEVICE_PLAYS = 2,
    DEVICE_POLL_NS = 5000000,
    DEVICE_FAILED = -1,
    DEVICE_WAIT = 0,
    DEVICE_DONE = 1
};
#ifndef __EMSCRIPTEN__
static const double DEVICE_TIMEOUT_S = 8.0;
#endif
static const char DEVICE_PATH[] = "nn3d-mixer-test.wav";

/* The browser exports take no context, so one page owns a shared playback session.
 * Native main uses the same lifecycle. */
static audio_sound_t *device_sound;
static uint64_t device_expected;
static uint64_t device_finished;
static uint64_t device_loop;
static uint64_t device_distant;

/* The browser test reads int flags for start/repeat and a signed result for poll. */
/* Start two voices after conversion checks. Return zero on failure. */
int device_start(void);
/* Repeat the pair on focus return. Return zero on playback error. */
int device_repeat(void);
/* Wait for completion. Return DEVICE_FAILED on error or DEVICE_DONE on success. */
int device_poll(void);
/* Release any active session including partially started playback. */
void device_end(void);

/* Decode phase-opposed stereo samples to check channel separation. */
static bool device_test_stereo(void);

/* Close the required private file. Always remove it after the decode attempt. */
static bool device_load_file(audio_sound_t **out, FILE *file, bool written);

/* Check the decoded channels directly, leaving mixer behaviour to the core suite. */
static bool device_is_stereo(mixer_clip_t clip);

/* Decode half a second of mono unsigned 8-bit PCM at 24 kHz. */
static bool device_load_tone(void);

/* Reject borrowed buffers or altered dimensions before any callback can consume them. */
static bool device_test_views(void);

/* Exercise immediate edits before the first callback on the browser main thread. */
static bool device_queue_controls(void);

/* Finish the silent controls once admission has run. Fail on any stale handle mismatch. */
static int32_t device_poll_controls(audio_stats_t stats);

#ifndef __EMSCRIPTEN__
/* Yield while the native callback drains. Propagate a failed system sleep. */
static bool device_wait(void);
#endif

int device_start(void)
{
    if (device_sound)
        return 0;
    bool stereo = device_test_stereo();
    if (!stereo)
        return 0;
    bool loaded = device_load_tone();
    if (!loaded)
        return 0;
    bool views = device_test_views();
    if (!views)
        return 0;
    return device_queue_controls() ? 1 : 0;
}

int device_repeat(void)
{
    if (!device_sound || device_loop)
        return 0;
    for (size_t i = 0; i < DEVICE_PLAYS; ++i) {
        audio_status_t status = audio_sound_play(device_sound);
        if (status != AUDIO_OK)
            return 0;
    }
    device_expected += DEVICE_PLAYS;
    device_finished = 0;
    assert(device_expected >= DEVICE_PLAYS);
    return 1;
}

int device_poll(void)
{
    if (!device_sound)
        return DEVICE_FAILED;
    audio_stats_t stats = {0};
    audio_status_t status = audio_get_stats(&stats);
    if (status != AUDIO_OK)
        return DEVICE_FAILED;
    if (device_loop)
        return device_poll_controls(stats);
    if (!device_expected || stats.rejected != 1)
        return DEVICE_FAILED;
    if (stats.pending || stats.active || stats.started < device_expected)
        return DEVICE_WAIT;
    if (stats.peak < DEVICE_PLAYS || stats.started != device_expected)
        return DEVICE_FAILED;
    /* Await one further device block after the final samples. */
    if (!device_finished) {
        device_finished = stats.rendered_frames;
    }
    if (stats.rendered_frames - device_finished < stats.largest_request_frames)
        return DEVICE_WAIT;
    printf("PASS started %" PRIu64 " peak %zu active %zu rendered %" PRIu64
           " largest request %zu frames\n", stats.started, stats.peak, stats.active,
           stats.rendered_frames, stats.largest_request_frames);
    return DEVICE_DONE;
}

void device_end(void)
{
    audio_sound_destroy(device_sound);
    device_sound = NULL;
    device_finished = 0;
    device_expected = 0;
    device_loop = 0;
    device_distant = 0;
    assert(!device_sound);
}

#ifndef __EMSCRIPTEN__
int main(void)
{
    int started = device_start();
    int result = started ? DEVICE_WAIT : DEVICE_FAILED;
    time_t start = time(NULL);
    while (result == DEVICE_WAIT && difftime(time(NULL), start) < DEVICE_TIMEOUT_S) {
        result = device_poll();
        if (result != DEVICE_WAIT)
            break;
        bool waited = device_wait();
        if (!waited)
            break;
    }
    device_end();
    if (result != DEVICE_DONE) {
        fputs("overlapping voices failed or timed out\n", stderr);
    }
    return result == DEVICE_DONE ? EXIT_SUCCESS : EXIT_FAILURE;
}

static bool device_wait(void)
{
#if defined(__APPLE__) || !defined(__STDC_NO_THREADS__)
    const struct timespec delay = {.tv_nsec = DEVICE_POLL_NS};
#if defined(__APPLE__)
    /* Apple provides POSIX sleep but no C11 threads.h. */
    return nanosleep(&delay, NULL) == 0;
#else
    return thrd_sleep(&delay, NULL) == 0;
#endif
#else
    /* Platforms without either sleep API still have the bounded wall-clock check. */
    return true;
#endif
}
#endif

static bool device_test_stereo(void)
{
    static const unsigned char wav[] = {
        'R','I','F','F', 44,0,0,0, 'W','A','V','E', 'f','m','t',' ',
        16,0,0,0, 1,0,2,0, 128,187,0,0, 0,238,2,0, 4,0,16,0,
        'd','a','t','a', 8,0,0,0, 0,64,0,192, 0,0,0,32
    };
    FILE *file = fopen(DEVICE_PATH, "wbx");
    if (!file)
        return false;
    bool written = fwrite(wav, 1, sizeof(wav), file) == sizeof(wav);
    audio_sound_t *pair = NULL;
    bool loaded = device_load_file(&pair, file, written);
    bool separated = loaded && device_is_stereo(audio_sound_clip(pair));
    audio_sound_destroy(pair);
    if (!separated) {
        fputs("stereo WAV channel separation failed\n", stderr);
    }
    return separated;
}

static bool device_load_file(audio_sound_t **out, FILE *file, bool written)
{
    assert(out != NULL);
    assert(file != NULL);
    bool closed = fclose(file) == 0;
    audio_status_t status = AUDIO_ERR_FILE;
    if (closed && written) {
        status = audio_sound_create(out, DEVICE_PATH);
    }
    bool removed = remove(DEVICE_PATH) == 0;
    return status == AUDIO_OK && removed;
}

static bool device_is_stereo(mixer_clip_t clip)
{
    if (!clip.stereo || clip.frames != 2 || !clip.samples)
        return false;
    const float *samples = clip.samples;
    return samples[0] == 0.5f && samples[1] == -0.5f && samples[2] == 0 && samples[3] == 0.25f;
}

static bool device_load_tone(void)
{
    static const unsigned char header[] = {
        'R','I','F','F', 4,47,0,0, 'W','A','V','E', 'f','m','t',' ',
        16,0,0,0, 1,0,1,0, 192,93,0,0, 192,93,0,0, 1,0,8,0,
        'd','a','t','a', 224,46,0,0
    };
    FILE *file = fopen(DEVICE_PATH, "wbx");
    if (!file)
        return false;
    bool written = fwrite(header, 1, sizeof(header), file) == sizeof(header);
    for (size_t i = 0; i < DEVICE_FRAMES && written; ++i) {
        int sample = i % DEVICE_PERIOD < DEVICE_HALF_PERIOD ? DEVICE_LOW : DEVICE_HIGH;
        written = fputc(sample, file) != EOF;
    }
    bool loaded = device_load_file(&device_sound, file, written);
    return loaded && audio_sound_clip(device_sound).frames == MIXER_RATE / 2;
}

static bool device_test_views(void)
{
    assert(device_sound != NULL);
    mixer_clip_t clip = audio_sound_clip(device_sound);
    assert(clip.frames > 0);
    mixer_request_t request = mixer_request(clip);
    ++request.clips[0].frames;
    uint64_t handle = 1;
    audio_status_t longer = audio_play(&handle, &request);
    request.clips[0] = clip;
    request.clips[0].stereo = true;
    audio_status_t channels = audio_crossfade(&request, 0);
    static const float other[] = {0};
    request.clips[0] = clip;
    request.clips[1] = (mixer_clip_t){.samples = other, .frames = 1};
    request.count = 2;
    audio_status_t borrowed = audio_play(NULL, &request);
    audio_stats_t stats = {0};
    audio_status_t status = audio_get_stats(&stats);
    bool rejected = longer == AUDIO_ERR_ARG && channels == AUDIO_ERR_ARG &&
                    borrowed == AUDIO_ERR_ARG && status == AUDIO_OK;
    bool untouched = handle == 1 && !stats.pending && !stats.started && !stats.rendered_frames;
    if (!rejected || !untouched)
        return false;
    puts("PASS invalid device views rejected before opening playback");
    return true;
}

static bool device_queue_controls(void)
{
    assert(device_sound && !device_loop);
    vec3_t zero = vec_zero();
    audio_status_t missing = audio_stop(0);
    audio_status_t invalid = audio_move(0, zero, zero);
    if (missing != AUDIO_ERR_ARG || invalid != AUDIO_ERR_ARG)
        return false;
    mixer_request_t request = mixer_request(audio_sound_clip(device_sound));
    request.loop = true;
    request.gain = 0;
    uint64_t flat = 0;
    audio_status_t queued = audio_play(&flat, &request);
    if (queued != AUDIO_OK || !flat)
        return false;
    audio_status_t fixed = audio_move(flat, zero, zero);
    audio_status_t stopped = audio_stop(flat);
    if (fixed != AUDIO_ERR_ARG || stopped != AUDIO_OK)
        return false;
    request.positioned = true;
    request.source = (mixer_source_t){.reference_m = 1, .maximum_m = 1};
#ifdef __EMSCRIPTEN__
    /* The browser callback cannot run until we return. Only the queued move
     * brings this loop into range before admission. Native callbacks run concurrently. */
    request.source.position_m.y = 2;
#endif
    queued = audio_play(&device_loop, &request);
    if (queued != AUDIO_OK || !device_loop || device_loop == flat)
        return false;
    audio_status_t stale = audio_stop(flat);
    audio_status_t moved = audio_move(device_loop, vec_up(), zero);
    invalid = audio_move(device_loop, vec_make(NAN, 0, 0), zero);
    if (stale != AUDIO_ERR_VOICE || moved != AUDIO_OK || invalid != AUDIO_ERR_ARG)
        return false;
    request.source.position_m.y = 2;
    queued = audio_play(&device_distant, &request);
    return queued == AUDIO_OK && device_distant && device_distant != device_loop;
}

static int32_t device_poll_controls(audio_stats_t stats)
{
    assert(device_loop && device_distant);
    if (stats.pending)
        return DEVICE_WAIT;
    if (stats.active != 1 || stats.rejected != 1)
        return DEVICE_FAILED;
    audio_status_t rejected = audio_stop(device_distant);
    audio_status_t moved = audio_move(device_loop, vec_zero(), vec_up());
    audio_status_t stopped = audio_stop(device_loop);
    if (rejected != AUDIO_ERR_VOICE || moved != AUDIO_OK || stopped != AUDIO_OK)
        return DEVICE_FAILED;
    audio_status_t stale = audio_move(device_loop, vec_zero(), vec_zero());
    audio_status_t again = audio_stop(device_loop);
    audio_status_t status = audio_get_stats(&stats);
    if (stale != AUDIO_ERR_VOICE || again != AUDIO_ERR_VOICE || status != AUDIO_OK || stats.active)
        return DEVICE_FAILED;
    device_loop = 0;
    device_expected = stats.started;
    puts("PASS queued, live, rejected and retired voice handles");
    int started = device_repeat();
    return started ? DEVICE_WAIT : DEVICE_FAILED;
}
