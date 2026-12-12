/* Exact float PCM fixtures, no device or wall clock. */

#include <assert.h>
#include <math.h>
#include <string.h>

#include "nn3d/mixer.h"
#include "test.h"

static const float ONE[] = {1};
static const float RAMP[] = {0, 0.25f, 0.5f, 0.75f};
static const float NEGATIVE[] = {-1};
static const mixer_clip_t UNIT = {.samples = ONE, .frames = 1, .stereo = false};
static const mixer_clip_t FOUR = {.samples = RAMP, .frames = 4, .stereo = false};
/* L and R each lose one sample. Interpolate against silence at half speed. */
static const float DAMAGED[] = {0.5f, -0.5f, NAN, 0.25f, -0.25f, INFINITY};
static const float RECOVERED[] = {
    0.5f, -0.5f, 0.25f, -0.125f, 0, 0.25f, -0.125f, 0.125f, -0.25f, 0, 0.125f, -0.25f
};
static const float HALF_SPEED = 0.5f;
static const float TEST_MIXER_EPSILON = 0.00001f;

/* Exercise overlapping, fractional, looping and pitch-shifted playback. */
static void test_mixer_samples(mixer_t *mixer);
/* Exercise both channels through loop interpolation, panning and positional folding. */
static void test_mixer_stereo(mixer_t *mixer);
/* Test integer and fractional reads across damaged samples and the loop boundary. */
static void test_mixer_nonfinite(mixer_t *mixer);
/* Check that silent loops, fades and one-shots keep time across render calls. */
static void test_mixer_silence(mixer_t *mixer);
/* Compare a muted multi-wrap block with the next audible frame of continuous playback. */
static void test_mixer_resume(mixer_t *mixer);
/* Measure equal power, a camera-relative source and clamped radial Doppler. */
static void test_mixer_spatial(mixer_t *mixer);
/* Verify the approaching, receding and disabled Doppler cases. */
static void test_mixer_doppler(mixer_t *mixer);
/* Fill the pool, test both replacement rules and bound both output channels. */
static void test_mixer_pool(mixer_t *mixer);
/* Verify effective bus gain, priority and stable ties when choosing a victim. */
static void test_mixer_replacement(mixer_t *mixer);
/* Check event time and concurrency limits without consuming rejected draws. */
static void test_mixer_events(mixer_t *mixer);
/* Return the selected clip after checking admission against a seeded control. */
static const float *test_mixer_event_step(mixer_t *mixer, mixer_t *copy, mixer_request_t request,
                                    const float *previous);
/* Crossfade beds without changing the independent effects bus. */
static void test_mixer_beds(mixer_t *mixer);
/* Instant bed replacement can reuse an outgoing slot without stealing an effect. */
static void test_mixer_bed_cut(mixer_t *mixer);
/* Check linear weights and the final sample after a muted half-second. */
static void test_mixer_bed_ramp(mixer_t *mixer);

/* Reject requests before initialization without touching output or random state. */
static void test_mixer_storage(void);

void test_mixer_run(void)
{
    mixer_t mixer = {0};
    test_mixer_samples(&mixer);
    test_mixer_stereo(&mixer);
    test_mixer_nonfinite(&mixer);
    test_mixer_silence(&mixer);
    test_mixer_resume(&mixer);
    test_mixer_spatial(&mixer);
    test_mixer_doppler(&mixer);
    test_mixer_pool(&mixer);
    test_mixer_replacement(&mixer);
    test_mixer_events(&mixer);
    test_mixer_beds(&mixer);
    test_mixer_bed_cut(&mixer);
    test_mixer_bed_ramp(&mixer);
    test_mixer_storage();
}

static void test_mixer_samples(mixer_t *mixer)
{
    assert(mixer != NULL);
    float out[16] = {0};
    mixer_request_t request = mixer_request(FOUR);
    request.pan = -1;
    test_check(mixer_init(mixer, 1) == MIXER_OK && mixer_play(mixer, NULL, &request) == MIXER_OK &&
               mixer_play(mixer, NULL, &request) == MIXER_OK && mixer_active_count(mixer) == 2,
               "same clip overlaps");
    test_check(mixer_render(mixer, out, 4) == MIXER_OK && out[2] == 0.5f && out[3] == 0 &&
               out[4] == 1 && !mixer_active_count(mixer), "sum two left voices and finish");
    request.pitch = 2;
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK &&
               mixer_render(mixer, out, 2) == MIXER_OK &&
               out[2] == 0.5f && !mixer_active_count(mixer), "double pitch takes half the frames");
    request.pitch = 0.5f;
    request.loop = true;
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK &&
               mixer_render(mixer, out, 8) == MIXER_OK &&
               out[2] == 0.125f && out[14] == 0.375f, "interpolate through loop seam");
    test_check(mixer_render(mixer, out, 2) == MIXER_OK && out[0] == 0 && out[2] == 0.125f,
               "loop continues across block boundary");
    request.pitch = NAN;
    test_check(!mixer_is_valid(&request) && mixer_play(mixer, NULL, &request) == MIXER_ERR_ARG,
               "reject nonfinite pitch");
    test_check(mixer_render(mixer, out, SIZE_MAX) == MIXER_ERR_ARG, "reject byte count overflow");
}

static void test_mixer_stereo(mixer_t *mixer)
{
    assert(mixer != NULL);
    static const float pair[] = {0.5f, -0.5f, 0, 0.25f};
    static const float right[] = {0, 1};
    static const float full[] = {1, 1};
    float out[10] = {0};
    test_check(mixer_init(mixer, 1) == MIXER_OK, "mixer_init");
    mixer_clip_t pair_clip = {.samples = pair, .frames = 2, .stereo = true};
    mixer_request_t request = mixer_request(pair_clip);
    request.pitch = 0.5f;
    uint64_t bed = 0;
    test_check(mixer_crossfade(mixer, &bed, &request, 0) == MIXER_OK &&
               mixer_render(mixer, out, 3) == MIXER_OK &&
               mixer_render(mixer, out + 6, 2) == MIXER_OK &&
               out[0] == 0.5f && out[1] == -0.5f && out[2] == 0.25f && out[3] == -0.125f &&
               out[4] == 0 && out[5] == 0.25f && out[6] == out[2] && out[7] == out[3] &&
               out[8] == out[0] && out[9] == out[1] && mixer_stop(mixer, bed),
               "stereo bed interpolates both channels through the loop seam");
    request = mixer_request((mixer_clip_t){.samples = right, .frames = 1, .stereo = true});
    request.pan = -0.5f;
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK &&
               mixer_render(mixer, out, 1) == MIXER_OK &&
               out[0] == out[1] &&
               fabsf(out[0] * out[0] + out[1] * out[1] - 1) < TEST_MIXER_EPSILON,
               "right-only cue moves left with constant power");
    request.pan = -1;
    request.clips[0] = (mixer_clip_t){.samples = full, .frames = 1, .stereo = true};
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK &&
               mixer_render(mixer, out, 1) == MIXER_OK &&
               out[0] == 1 && out[1] == 0, "steered stereo sums saturate at the output");
    request.clips[0] = (mixer_clip_t){.samples = right, .frames = 1, .stereo = true};
    request.positioned = true;
    request.source = (mixer_source_t){.reference_m = 1, .maximum_m = 2, .position_m = {.x = 1}};
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK &&
               mixer_render(mixer, out, 1) == MIXER_OK &&
               out[0] == 0 && out[1] == 0.5f, "point source spatializes the stereo average");
}

static void test_mixer_nonfinite(mixer_t *mixer)
{
    assert(mixer != NULL);
    enum {
        INPUT_FRAMES = sizeof(DAMAGED) / sizeof(float) / MIXER_CHANNELS,
        OUTPUT_FLOATS = sizeof(RECOVERED) / sizeof(float)
    };
    float out[OUTPUT_FLOATS] = {0};
    mixer_clip_t clip = {.samples = DAMAGED, .frames = INPUT_FRAMES, .stereo = true};
    mixer_request_t request = mixer_request(clip);
    request.loop = true;
    request.pitch = HALF_SPEED;
    test_check(mixer_init(mixer, 1) == MIXER_OK, "init damaged stereo");
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK, "start damaged stereo");
    test_check(mixer_render(mixer, out, OUTPUT_FLOATS / MIXER_CHANNELS) == MIXER_OK,
               "render one damaged stereo cycle");
    for (size_t i = 0; i < OUTPUT_FLOATS; ++i) {
        test_check(out[i] == RECOVERED[i], "nonfinite PCM does not silence its neighbour");
    }
}

static void test_mixer_silence(mixer_t *mixer)
{
    assert(mixer != NULL);
    test_check(mixer_init(mixer, 1) == MIXER_OK, "mixer_init");
    float out[12] = {0};
    mixer_request_t request = mixer_request(UNIT);
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK &&
               mixer_crossfade(mixer, NULL, &request, 0) == MIXER_OK, "start effect and bed");
    request = mixer_request(FOUR);
    request.pan = -1;
    request.pitch = 1.5f;
    test_check(mixer_crossfade(mixer, NULL, &request, 4) == MIXER_OK &&
               mixer_set_volume(mixer, MIXER_MASTER, 0) == MIXER_OK &&
               mixer_render(mixer, out, 1) == MIXER_OK &&
               mixer_render(mixer, out + 2, 5) == MIXER_OK &&
               mixer_active_count(mixer) == 1 && mixer->frames == 6,
               "muted effect and outgoing bed finish");
    for (size_t i = 0; i < 12; ++i) {
        test_check(out[i] == 0, "master mute clears both channels");
    }
    test_check(mixer_set_volume(mixer, MIXER_MASTER, 1) == MIXER_OK &&
               mixer_render(mixer, out, 1) == MIXER_OK && out[0] == 0.25f && out[1] == 0,
               "unmute resumes at the current loop phase");
}

static void test_mixer_resume(mixer_t *mixer)
{
    assert(mixer != NULL);
    enum {
        QUIET_FRAMES = 257,
        FADE_FRAMES = QUIET_FRAMES + 3,
        AUDIBLE_FRAMES = 8
    };
    float scratch[QUIET_FRAMES * MIXER_CHANNELS] = {0};
    float resumed[AUDIBLE_FRAMES * MIXER_CHANNELS] = {0};
    test_check(mixer_init(mixer, 1) == MIXER_OK, "init mute comparison");
    mixer_request_t bed = mixer_request(FOUR);
    bed.pitch = 1.35f;
    bed.pan = -1;
    test_check(mixer_crossfade(mixer, NULL, &bed, 0) == MIXER_OK, "start left loop");
    bed.pitch = 0.7f;
    bed.pan = 1;
    test_check(mixer_crossfade(mixer, NULL, &bed, FADE_FRAMES) == MIXER_OK, "fade toward right");
    mixer_t reference = *mixer;
    test_check(mixer_set_volume(mixer, MIXER_AMBIENCE, 0) == MIXER_OK, "mute beds");
    test_check(mixer_render(mixer, scratch, QUIET_FRAMES) == MIXER_OK, "skip muted loops");
    test_check(mixer_render(&reference, scratch, QUIET_FRAMES) == MIXER_OK, "render live loops");
    test_check(mixer_set_volume(mixer, MIXER_AMBIENCE, 1) == MIXER_OK, "unmute beds");
    test_check(mixer_render(mixer, resumed, AUDIBLE_FRAMES) == MIXER_OK, "resume beds");
    test_check(mixer_render(&reference, scratch, AUDIBLE_FRAMES) == MIXER_OK, "render reference");
    test_check(memcmp(scratch, resumed, sizeof(resumed)) == 0 && mixer_active_count(mixer) == 1,
               "unmuted loop phase and remaining crossfade equal continuous playback");
}

static void test_mixer_spatial(mixer_t *mixer)
{
    assert(mixer != NULL);
    test_check(mixer_init(mixer, 1) == MIXER_OK, "mixer_init");
    float out[2] = {0};
    mixer_request_t request = mixer_request(UNIT);
    for (int32_t i = -10; i <= 10; ++i) {
        request.pan = (float)i / 10;
        test_check(mixer_play(mixer, NULL, &request) == MIXER_OK &&
                   mixer_render(mixer, out, 1) == MIXER_OK &&
                   fabsf(out[0] * out[0] + out[1] * out[1] - 1) < TEST_MIXER_EPSILON,
                   "constant pan power");
    }
    request.positioned = true;
    request.loop = true;
    request.source = (mixer_source_t){.reference_m = 1, .maximum_m = 3, .rolloff = 1,
                                .position_m = {.x = 1}, .doppler = 1};
    uint64_t id = 0;
    test_check(mixer_play(mixer, &id, &request) == MIXER_OK &&
               mixer_render(mixer, out, 1) == MIXER_OK &&
               out[0] == 0 && out[1] == 1, "reference distance");
    test_check(mixer_move(mixer, id, vec_make(2, 0, 0), vec_zero()) == MIXER_OK &&
               mixer_render(mixer, out, 1) == MIXER_OK && out[1] == 0.5f, "inverse distance");
    mat4_t camera = mat_rotate_y(3.14159265f);
    test_check(mixer_set_listener(mixer, camera, vec_zero()) == MIXER_OK &&
               mixer_render(mixer, out, 1) == MIXER_OK &&
               fabsf(out[0] - 0.5f) < TEST_MIXER_EPSILON &&
               out[1] < TEST_MIXER_EPSILON, "pan follows camera right");
    request.source.position_m.x = 4;
    test_check(mixer_play(mixer, NULL, &request) == MIXER_ERR_DISTANT &&
               mixer_active_count(mixer) == 1,
               "no distant start");
    test_check(mixer_stop(mixer, id) && !mixer_stop(mixer, id), "stop is generation checked");
}

static void test_mixer_doppler(mixer_t *mixer)
{
    assert(mixer != NULL);
    test_check(mixer_init(mixer, 1) == MIXER_OK, "init Doppler");
    mixer_request_t request = mixer_request(FOUR);
    request.positioned = true;
    request.loop = true;
    request.source = (mixer_source_t){.reference_m = 1, .maximum_m = 3, .rolloff = 1,
                                .position_m = {.x = 1}, .doppler = 1};
    float out[MIXER_CHANNELS] = {0};
    uint64_t id = 0;
    request.source.velocity_mps.x = -100;
    test_check(mixer_play(mixer, &id, &request) == MIXER_OK &&
               mixer_render(mixer, out, 1) == MIXER_OK &&
               mixer->voices[0].cursor > 1 && mixer->voices[0].cursor < 2, "approaching source");
    test_check(mixer_move(mixer, id, request.source.position_m, vec_make(-500, 0, 0)) == MIXER_OK,
               "update source velocity");
    double before = mixer->voices[0].cursor;
    test_check(mixer_render(mixer, out, 1) == MIXER_OK, "mixer_render");
    test_check(fabs(mixer->voices[0].cursor - before - 2) < TEST_MIXER_EPSILON,
               "upper Doppler limit");
    test_check(mixer_stop(mixer, id), "mixer_stop");
    request.source.velocity_mps.x = 500;
    test_check(mixer_play(mixer, &id, &request) == MIXER_OK, "mixer_play");
    test_check(mixer_render(mixer, out, 1) == MIXER_OK, "mixer_render");
    test_check(mixer->voices[0].cursor == 0.5, "lower Doppler limit");
    test_check(mixer_stop(mixer, id), "mixer_stop");
    request.source.doppler = 0;
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK, "mixer_play");
    test_check(mixer_render(mixer, out, 1) == MIXER_OK, "mixer_render");
    test_check(mixer->voices[0].cursor == 1, "disable Doppler");
}

static void test_mixer_pool(mixer_t *mixer)
{
    assert(mixer != NULL);
    test_check(mixer_init(mixer, 1) == MIXER_OK, "mixer_init");
    mixer_request_t request = mixer_request(UNIT);
    request.loop = true;
    uint64_t ids[MIXER_VOICES] = {0};
    for (size_t i = 0; i < MIXER_VOICES; ++i) {
        request.priority = i == 7 ? 0u : 1u;
        request.gain = i == 9 ? 0.01f : 1;
        test_check(mixer_play(mixer, &ids[i], &request) == MIXER_OK, "fill voice pool");
    }
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK && !mixer_stop(mixer, ids[7]),
               "voice 33 replaces lowest priority");
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK && !mixer_stop(mixer, ids[9]) &&
               mixer_active_count(mixer) == MIXER_VOICES, "quietest breaks priority tie");
    float out[16] = {0};
    test_check(mixer_render(mixer, out, 8) == MIXER_OK, "mixer_render");
    for (size_t i = 0; i < 16; ++i) {
        test_check(out[i] == 1, "all voices saturate at +1");
    }
    test_check(mixer_init(mixer, 1) == MIXER_OK, "mixer_init");
    request.clips[0] = (mixer_clip_t){.samples = NEGATIVE, .frames = 1, .stereo = false};
    for (size_t i = 0; i < MIXER_VOICES; ++i) {
        test_check(mixer_play(mixer, NULL, &request) == MIXER_OK, "fill with negative samples");
    }
    test_check(mixer_render(mixer, out, 8) == MIXER_OK, "mixer_render");
    for (size_t i = 0; i < 16; ++i) {
        test_check(out[i] == -1, "all voices saturate at -1");
    }
}

static void test_mixer_replacement(mixer_t *mixer)
{
    assert(mixer != NULL);
    enum { FIRST = MIXER_VOICES - 2, LAST = MIXER_VOICES - 1 };
    uint64_t ids[MIXER_VOICES] = {0};
    mixer_request_t request = mixer_request(UNIT);
    test_check(mixer_init(mixer, 1) == MIXER_OK, "init priority tie");
    for (size_t i = 0; i < MIXER_VOICES; ++i) {
        request.priority = i == 0 ? 1u : 0u;
        request.gain = i == 0 ? 0.0f : 1.0f;
        request.bus = i >= FIRST ? MIXER_AMBIENCE : MIXER_EFFECTS;
        test_check(mixer_play(mixer, &ids[i], &request) == MIXER_OK, "fill tied pool");
    }
    test_check(mixer_set_volume(mixer, MIXER_AMBIENCE, 0) == MIXER_OK,
               "mute ambience after admission");
    request.bus = MIXER_EFFECTS;
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK, "admit into full pool");
    test_check(!mixer_stop(mixer, ids[FIRST]), "earliest quiet voice loses equal priority tie");
    test_check(mixer_stop(mixer, ids[0]), "silent high priority voice survives");
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK, "admit into free slot");
    test_check(mixer_stop(mixer, ids[LAST]), "free slot wins over silent voice");
}

static void test_mixer_events(mixer_t *mixer)
{
    assert(mixer != NULL);
    mixer_t copy = {0};
    test_check(mixer_init(mixer, 17) == MIXER_OK, "mixer_init");
    test_check(mixer_init(&copy, 17) == MIXER_OK, "mixer_init");
    mixer_request_t request = mixer_request(UNIT);
    request.count = 3;
    request.clips[1] = FOUR;
    request.clips[2] = (mixer_clip_t){.samples = NEGATIVE, .frames = 1, .stereo = false};
    request.gain = 0.5f;
    request.gain_max = 1;
    request.pitch = 0.8f;
    request.pitch_max = 1.2f;
    request.max_instances = 1;
    request.retrigger_frames = 4;
    const float *previous = NULL;
    enum { EVENT_TRIALS = 100 };
    for (size_t i = 0; i < EVENT_TRIALS; ++i) {
        previous = test_mixer_event_step(mixer, &copy, request, previous);
    }
}

static const float *test_mixer_event_step(mixer_t *mixer, mixer_t *copy, mixer_request_t request,
                                    const float *previous)
{
    assert(mixer != NULL);
    assert(copy != NULL);
    float out[8] = {0};
    uint64_t id = 0;
    uint64_t other = 0;
    test_check(mixer_play(mixer, &id, &request) == MIXER_OK &&
               mixer_play(copy, &other, &request) == MIXER_OK, "play at exact interval");
    const mixer_voice_t *voice = &mixer->voices[0];
    const mixer_voice_t *twin = &copy->voices[0];
    test_check(voice->clip.samples != previous && voice->clip.samples == twin->clip.samples &&
               voice->gain == twin->gain && voice->gain >= 0.5f && voice->gain <= 1 &&
               voice->pitch == twin->pitch && voice->pitch >= 0.8f && voice->pitch <= 1.2f,
               "deterministic variation without immediate repeat");
    mixer_request_t immediate = request;
    immediate.retrigger_frames = 0;
    test_check(mixer_play(mixer, NULL, &immediate) == MIXER_ERR_LIMIT, "instance cap");
    test_check(mixer_stop(mixer, id), "mixer_stop");
    test_check(mixer_stop(copy, other), "mixer_stop");
    test_check(mixer_render(mixer, out, 3) == MIXER_OK, "mixer_render");
    test_check(mixer_play(mixer, NULL, &request) == MIXER_ERR_LIMIT &&
               mixer->random == copy->random,
               "early retrigger preserves random sequence");
    test_check(mixer_render(mixer, out, 1) == MIXER_OK, "mixer_render");
    test_check(mixer_render(copy, out, 4) == MIXER_OK, "mixer_render");
    return voice->clip.samples;
}

static void test_mixer_beds(mixer_t *mixer)
{
    assert(mixer != NULL);
    test_check(mixer_init(mixer, 1) == MIXER_OK, "mixer_init");
    mixer_request_t request = mixer_request(UNIT);
    request.pan = -1;
    float out[8] = {0};
    test_check(mixer_crossfade(mixer, NULL, &request, 0) == MIXER_OK, "first ambience bed");
    request.pan = 1;
    test_check(mixer_crossfade(mixer, NULL, &request, 4) == MIXER_OK, "crossfade ambience");
    test_check(mixer_set_volume(mixer, MIXER_AMBIENCE, 0.5f) == MIXER_OK, "mixer_set_volume");
    test_check(mixer_set_volume(mixer, MIXER_MASTER, 0.5f) == MIXER_OK, "mixer_set_volume");
    test_check(mixer_render(mixer, out, 4) == MIXER_OK, "mixer_render");
    test_check(out[0] == 0.1875f && out[1] == 0.0625f && out[6] == 0 && out[7] == 0.25f &&
               mixer_active_count(mixer) == 1, "old bed retires with no silence");
    request.pan = -1;
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK, "mixer_play");
    test_check(mixer_set_volume(mixer, MIXER_EFFECTS, 0.25f) == MIXER_OK, "mixer_set_volume");
    test_check(mixer_render(mixer, out, 1) == MIXER_OK, "mixer_render");
    test_check(out[0] == 0.125f && out[1] == 0.25f, "independent bus gains");
}

static void test_mixer_bed_cut(mixer_t *mixer)
{
    assert(mixer != NULL);
    test_check(mixer_init(mixer, 1) == MIXER_OK, "mixer_init");
    mixer_request_t request = mixer_request(UNIT);
    request.loop = true;
    uint64_t effects[MIXER_VOICES - 1] = {0};
    for (size_t i = 0; i < MIXER_VOICES - 1; ++i) {
        test_check(mixer_play(mixer, &effects[i], &request) == MIXER_OK, "reserve looping effect");
    }
    request.event = 1;
    request.priority = 1;
    uint64_t first = 0;
    uint64_t second = 0;
    test_check(mixer_crossfade(mixer, &first, &request, 0) == MIXER_OK &&
               mixer_crossfade(mixer, &second, &request, 0) == MIXER_OK &&
               mixer_active_count(mixer) == MIXER_VOICES && !mixer_stop(mixer, first),
               "bed switch reuses the last slot");
    bool survived = true;
    for (size_t i = 0; i < MIXER_VOICES - 1; ++i) {
        bool stopped = mixer_stop(mixer, effects[i]);
        survived = survived && stopped;
    }
    test_check(survived && mixer_active_count(mixer) == 1, "instant switch preserves every effect");

    request.max_instances = 1;
    request.retrigger_frames = 1;
    request.pitch_max = 2;
    uint32_t random = mixer->random;
    float out[MIXER_CHANNELS] = {0};
    test_check(mixer_crossfade(mixer, NULL, &request, 0) == MIXER_ERR_LIMIT &&
               mixer_render(mixer, out, 1) == MIXER_OK &&
               mixer_crossfade(mixer, NULL, &request, 1) == MIXER_ERR_LIMIT &&
               mixer->random == random && mixer_active_count(mixer) == 1,
               "early cut and overlapping fade respect event limits");
    test_check(mixer_crossfade(mixer, NULL, &request, 0) == MIXER_OK &&
               mixer_active_count(mixer) == 1 && !mixer_stop(mixer, second),
               "an instant replacement never overlaps the same event");
}

static void test_mixer_bed_ramp(mixer_t *mixer)
{
    assert(mixer != NULL);
    enum { BLOCK = 240 };
    float out[BLOCK * MIXER_CHANNELS] = {0};
    test_check(mixer_init(mixer, 1) == MIXER_OK, "mixer_init");
    mixer_request_t request = mixer_request(UNIT);
    request.pan = -1;
    test_check(mixer_crossfade(mixer, NULL, &request, 0) == MIXER_OK, "mixer_crossfade");
    request.pan = 1;
    test_check(mixer_crossfade(mixer, NULL, &request, MIXER_RATE) == MIXER_OK, "mixer_crossfade");
    test_check(mixer_set_volume(mixer, MIXER_MASTER, 0) == MIXER_OK, "mixer_set_volume");
    for (size_t i = 0; i < MIXER_RATE / 2; i += BLOCK) {
        test_check(mixer_render(mixer, out, BLOCK) == MIXER_OK, "advance muted fade");
    }
    test_check(mixer_set_volume(mixer, MIXER_MASTER, 1) == MIXER_OK, "mixer_set_volume");
    bool linear = true;
    for (size_t i = MIXER_RATE / 2; i < MIXER_RATE; i += BLOCK) {
        mixer_status_t status = mixer_render(mixer, out, BLOCK);
        test_check(status == MIXER_OK, "render fade block");
        if (status != MIXER_OK)
            return;
        float t = (float)(i + 1) / (float)MIXER_RATE;
        linear = linear && fabsf(out[0] - (1 - t)) < TEST_MIXER_EPSILON &&
                 fabsf(out[1] - t) < TEST_MIXER_EPSILON;
    }
    test_check(linear, "muted ramp resumes at the expected sample gain");
    test_check(out[BLOCK * MIXER_CHANNELS - 2] == 0 && out[BLOCK * MIXER_CHANNELS - 1] == 1 &&
               mixer_active_count(mixer) == 1, "outgoing bed stops on the last fade frame");
}

static void test_mixer_storage(void)
{
    mixer_t mixer = {0};
    mixer_request_t request = mixer_request(UNIT);
    uint64_t id = 91;
    float out[MIXER_CHANNELS] = {1, 1};
    mixer_status_t status = mixer_play(&mixer, &id, &request);
    test_check(status == MIXER_ERR_ARG && id == 91, "uninitialized pool refuses admission");
    status = mixer_render(&mixer, out, 1);
    test_check(status == MIXER_ERR_ARG && out[0] == 1 && out[1] == 1,
               "uninitialized pool preserves the output buffer");
    status = mixer_init(&mixer, 0);
    test_check(status == MIXER_OK && mixer.random != 0, "default nonzero generator state");
    request.count = MIXER_VARIANTS + 1;
    status = mixer_play(&mixer, &id, &request);
    test_check(status == MIXER_ERR_ARG && mixer_active_count(&mixer) == 0,
               "refuse an oversized variant array before reading clips");
    status = mixer_move(&mixer, id, vec_zero(), vec_zero());
    test_check(status == MIXER_ERR_ARG, "moving a stale voice fails");
    status = mixer_set_volume(&mixer, MIXER_BUSES, 1);
    test_check(status == MIXER_ERR_ARG, "reject an out of range bus");
}
