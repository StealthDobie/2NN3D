/* Exercise the real stream and conversion path. The browser calls start from a click. */
#include <stdio.h>
#include <stdlib.h>

#ifndef __EMSCRIPTEN__
#include <time.h>
#if !defined(__STDC_NO_THREADS__) && !defined(__APPLE__)
#include <threads.h>
#endif
#endif

#include "nn3d/audio.h"

enum { FRAMES = 12000, PERIOD = 32, TWO_PLAYS = 2, TIMEOUT_S = 8 };
static const char PATH[] = "nn3d-mixer-test.wav";
static audio_sound_t *sound;
static uint64_t expected;
static uint64_t finished;

/* Generate half a second of mono unsigned 8-bit PCM at 24 kHz. */
static bool fixture(void);
/* Decode a stereo WAV with phase-opposed channels and an isolated right channel. */
static bool stereo_fixture(void);
/* The same four entry points run in the native test and browser harness. */
int device_start(void);
int device_repeat(void);
int device_poll(void);
void device_end(void);

static bool fixture(void)
{
    static const unsigned char header[] = {
        'R','I','F','F', 4,47,0,0, 'W','A','V','E', 'f','m','t',' ',
        16,0,0,0, 1,0,1,0, 192,93,0,0, 192,93,0,0, 1,0,8,0,
        'd','a','t','a', 224,46,0,0
    };
    enum { LOW = 120, HIGH = 136, HALF_PERIOD = PERIOD / 2 };
    FILE *file = fopen(PATH, "wbx");
    if (!file)
        return false;
    bool ok = fwrite(header, 1, sizeof(header), file) == sizeof(header);
    for (unsigned i = 0; i < FRAMES && ok; ++i)
        ok = fputc(i % PERIOD < HALF_PERIOD ? LOW : HIGH, file) != EOF;
    return fclose(file) == 0 && ok;
}

static bool stereo_fixture(void)
{
    static const unsigned char wav[] = {
        'R','I','F','F', 44,0,0,0, 'W','A','V','E', 'f','m','t',' ',
        16,0,0,0, 1,0,2,0, 128,187,0,0, 0,238,2,0, 4,0,16,0,
        'd','a','t','a', 8,0,0,0, 0,64,0,192, 0,0,0,32
    };
    FILE *file = fopen(PATH, "wbx");
    if (!file)
        return false;
    bool ok = fwrite(wav, 1, sizeof(wav), file) == sizeof(wav);
    audio_sound_t *pair = NULL;
    ok = fclose(file) == 0 && ok && audio_sound_create(&pair, PATH) == AUDIO_OK;
    remove(PATH);
    static mixer_t mixer;
    float out[4];
    mixer_request_t r = mixer_request(audio_sound_clip(pair));
    ok = ok && r.clips[0].frames == 2 && mixer_init(&mixer, 1) == MIXER_OK &&
         mixer_play(&mixer, &r, NULL) == MIXER_OK && mixer_render(&mixer, out, 2) == MIXER_OK &&
         out[0] == 0.5f && out[1] == -0.5f && out[2] == 0 && out[3] == 0.25f;
    audio_sound_destroy(pair);
    if (!ok)
        fputs("stereo WAV channel separation failed\n", stderr);
    return ok;
}

int device_start(void)
{
    if (sound || !stereo_fixture() || !fixture())
        return 0;
    audio_status_t status = audio_sound_create(&sound, PATH);
    remove(PATH);
    if (status != AUDIO_OK || audio_sound_clip(sound).frames != MIXER_RATE / TWO_PLAYS)
        return 0;
    expected = 0;
    return device_repeat();
}

int device_repeat(void)
{
    if (audio_sound_play(sound) != AUDIO_OK || audio_sound_play(sound) != AUDIO_OK)
        return 0;
    expected += TWO_PLAYS;
    finished = 0;
    return 1;
}

int device_poll(void)
{
    audio_stats_t stats;
    if (audio_stats(&stats) != AUDIO_OK || stats.rejected)
        return -1;
    if (stats.pending || stats.active || stats.started < expected)
        return 0;
    if (stats.peak < TWO_PLAYS || stats.started != expected)
        return -1;
    /* Allow a further device block after the callback rendered the final samples. */
    if (!finished)
        finished = stats.rendered_frames;
    if (stats.rendered_frames - finished < stats.largest_request_frames)
        return 0;
    printf("PASS started %llu peak %u active %u rendered %llu largest request %u frames\n",
           (unsigned long long)stats.started, (unsigned)stats.peak, (unsigned)stats.active,
           (unsigned long long)stats.rendered_frames, (unsigned)stats.largest_request_frames);
    return 1;
}

void device_end(void)
{
    audio_sound_destroy(sound);
    sound = NULL;
}

#ifndef __EMSCRIPTEN__
int main(void)
{
    int result = device_start() ? 0 : -1;
    time_t start = time(NULL);
    while (result == 0 && difftime(time(NULL), start) < TIMEOUT_S) {
        result = device_poll();
#if !defined(__STDC_NO_THREADS__) && !defined(__APPLE__)
        enum { POLL_NS = 5000000 };
        struct timespec delay = {0, POLL_NS};
        thrd_sleep(&delay, NULL);
#endif
    }
    device_end();
    if (result != 1)
        fputs("overlapping voices failed or timed out\n", stderr);
    return result == 1 ? EXIT_SUCCESS : EXIT_FAILURE;
}
#endif
