/* Exact float PCM fixtures, no device or wall clock. */
#include <math.h>

#include "nn3d/mixer.h"
#include "test.h"

static const float ONE[] = {1};
static const float RAMP[] = {0, 0.25f, 0.5f, 0.75f};
static const float NEGATIVE[] = {-1};
static const mixer_clip_t UNIT = {ONE, 1, false};
static const mixer_clip_t FOUR = {RAMP, 4, false};
static const float EPS = 0.00001f;

/* Exercise overlapping, fractional, looping and pitch-shifted playback. */
static void test_samples(mixer_t *m);
/* Exercise both channels through loop interpolation, panning and positional folding. */
static void test_stereo(mixer_t *m);
/* Check that silent loops, fades and one-shots keep time across render calls. */
static void test_silence(mixer_t *m);
/* Measure equal power, a camera-relative source and clamped radial Doppler. */
static void test_spatial(mixer_t *m);
/* Fill the pool, test both replacement rules and bound both output channels. */
static void test_pool(mixer_t *m);
/* Check event time and concurrency limits without consuming rejected draws. */
static void test_events(mixer_t *m);
/* Crossfade beds without changing the independent effects bus. */
static void test_beds(mixer_t *m);
/* Instant bed replacement can reuse an outgoing slot without stealing an effect. */
static void test_bed_cut(mixer_t *m);
/* Check linear weights and the final sample after a muted half-second. */
static void test_bed_ramp(mixer_t *m);

void test_mixer_run(void)
{
    static mixer_t m;
    test_samples(&m);
    test_stereo(&m);
    test_silence(&m);
    test_spatial(&m);
    test_pool(&m);
    test_events(&m);
    test_beds(&m);
    test_bed_cut(&m);
    test_bed_ramp(&m);
}

static void test_samples(mixer_t *m)
{
    float out[16];
    mixer_request_t r = mixer_request(FOUR);
    r.pan = -1;
    test_check(mixer_init(m, 1) == MIXER_OK && mixer_play(m, &r, NULL) == MIXER_OK &&
               mixer_play(m, &r, NULL) == MIXER_OK && mixer_active(m) == 2, "same clip overlaps");
    test_check(mixer_render(m, out, 4) == MIXER_OK && out[2] == 0.5f && out[3] == 0 &&
               out[4] == 1 && !mixer_active(m), "sum two left voices and finish");
    r.pitch = 2;
    test_check(mixer_play(m, &r, NULL) == MIXER_OK && mixer_render(m, out, 2) == MIXER_OK &&
               out[2] == 0.5f && !mixer_active(m), "double pitch takes half the frames");
    r.pitch = 0.5f;
    r.loop = true;
    test_check(mixer_play(m, &r, NULL) == MIXER_OK && mixer_render(m, out, 8) == MIXER_OK &&
               out[2] == 0.125f && out[14] == 0.375f, "interpolate through loop seam");
    test_check(mixer_render(m, out, 2) == MIXER_OK && out[0] == 0 && out[2] == 0.125f,
               "loop continues across block boundary");
    r.pitch = NAN;
    test_check(!mixer_valid(&r) && mixer_play(m, &r, NULL) == MIXER_ERR_ARG,
               "reject nonfinite pitch");
    test_check(mixer_render(m, out, SIZE_MAX) == MIXER_ERR_ARG, "reject byte count overflow");
}

static void test_stereo(mixer_t *m)
{
    static const float pair[] = {0.5f, -0.5f, 0, 0.25f};
    static const float right[] = {0, 1};
    static const float full[] = {1, 1};
    float out[10];
    mixer_init(m, 1);
    mixer_request_t r = mixer_request((mixer_clip_t){pair, 2, true});
    r.pitch = 0.5f;
    uint64_t bed = 0;
    test_check(mixer_crossfade(m, &r, 0, &bed) == MIXER_OK &&
               mixer_render(m, out, 3) == MIXER_OK && mixer_render(m, out + 6, 2) == MIXER_OK &&
               out[0] == 0.5f && out[1] == -0.5f && out[2] == 0.25f && out[3] == -0.125f &&
               out[4] == 0 && out[5] == 0.25f && out[6] == out[2] && out[7] == out[3] &&
               out[8] == out[0] && out[9] == out[1] && mixer_stop(m, bed),
               "stereo bed interpolates both channels through the loop seam");
    r = mixer_request((mixer_clip_t){right, 1, true});
    r.pan = -0.5f;
    test_check(mixer_play(m, &r, NULL) == MIXER_OK && mixer_render(m, out, 1) == MIXER_OK &&
               out[0] == out[1] && fabsf(out[0] * out[0] + out[1] * out[1] - 1) < EPS,
               "right-only cue moves left with constant power");
    r.pan = -1;
    r.clips[0] = (mixer_clip_t){full, 1, true};
    test_check(mixer_play(m, &r, NULL) == MIXER_OK && mixer_render(m, out, 1) == MIXER_OK &&
               out[0] == 1 && out[1] == 0, "steered stereo sums saturate at the output");
    r.clips[0] = (mixer_clip_t){right, 1, true};
    r.positioned = true;
    r.source = (mixer_source_t){.reference_m = 1, .maximum_m = 2, .position_m = {1, 0, 0}};
    test_check(mixer_play(m, &r, NULL) == MIXER_OK && mixer_render(m, out, 1) == MIXER_OK &&
               out[0] == 0 && out[1] == 0.5f, "point source spatializes the stereo average");
}

static void test_silence(mixer_t *m)
{
    mixer_init(m, 1);
    float out[12];
    mixer_request_t r = mixer_request(UNIT);
    test_check(mixer_play(m, &r, NULL) == MIXER_OK &&
               mixer_crossfade(m, &r, 0, NULL) == MIXER_OK, "start effect and bed");
    r = mixer_request(FOUR);
    r.pan = -1;
    r.pitch = 1.5f;
    test_check(mixer_crossfade(m, &r, 4, NULL) == MIXER_OK &&
               mixer_volume(m, MIXER_MASTER, 0) == MIXER_OK &&
               mixer_render(m, out, 1) == MIXER_OK && mixer_render(m, out + 2, 5) == MIXER_OK &&
               mixer_active(m) == 1 && m->frames == 6, "muted effect and outgoing bed finish");
    for (size_t i = 0; i < 12; ++i)
        test_check(out[i] == 0, "master mute clears both channels");
    test_check(mixer_volume(m, MIXER_MASTER, 1) == MIXER_OK &&
               mixer_render(m, out, 1) == MIXER_OK && out[0] == 0.25f && out[1] == 0,
               "unmute resumes at the current loop phase");
}

static void test_spatial(mixer_t *m)
{
    mixer_init(m, 1);
    float out[2];
    mixer_request_t r = mixer_request(UNIT);
    for (int i = -10; i <= 10; ++i) {
        r.pan = (float)i / 10;
        test_check(mixer_play(m, &r, NULL) == MIXER_OK && mixer_render(m, out, 1) == MIXER_OK &&
                   fabsf(out[0] * out[0] + out[1] * out[1] - 1) < EPS, "constant pan power");
    }
    r.positioned = true;
    r.loop = true;
    r.source = (mixer_source_t){.reference_m = 1, .maximum_m = 3, .rolloff = 1,
                                .position_m = {1, 0, 0}, .doppler = 1};
    uint64_t id = 0;
    test_check(mixer_play(m, &r, &id) == MIXER_OK && mixer_render(m, out, 1) == MIXER_OK &&
               out[0] == 0 && out[1] == 1, "reference distance");
    test_check(mixer_move(m, id, vec_make(2, 0, 0), vec_zero()) &&
               mixer_render(m, out, 1) == MIXER_OK && out[1] == 0.5f, "inverse distance");
    mat4_t camera = mat_rotate_y(3.14159265f);
    test_check(mixer_listener(m, camera, vec_zero()) == MIXER_OK &&
               mixer_render(m, out, 1) == MIXER_OK && fabsf(out[0] - 0.5f) < EPS &&
               out[1] < EPS, "pan follows camera right");
    r.source.position_m.x = 4;
    test_check(mixer_play(m, &r, NULL) == MIXER_DISTANT && mixer_active(m) == 1,
               "no distant start");
    test_check(mixer_stop(m, id) && !mixer_stop(m, id), "stop is generation checked");
    r.clips[0] = FOUR;
    r.source.position_m.x = 1;
    r.source.velocity_mps.x = -100;
    test_check(mixer_play(m, &r, &id) == MIXER_OK && mixer_render(m, out, 1) == MIXER_OK &&
               m->voices[0].cursor > 1 && m->voices[0].cursor < 2, "approaching source");
    test_check(mixer_move(m, id, r.source.position_m, vec_make(-500, 0, 0)),
               "update source velocity");
    double before = m->voices[0].cursor;
    mixer_render(m, out, 1);
    test_check(fabs(m->voices[0].cursor - before - 2) < EPS, "upper Doppler limit");
    mixer_stop(m, id);
    r.source.velocity_mps.x = 500;
    mixer_play(m, &r, &id);
    mixer_render(m, out, 1);
    test_check(m->voices[0].cursor == 0.5, "lower Doppler limit");
    mixer_stop(m, id);
    r.source.doppler = 0;
    mixer_play(m, &r, NULL);
    mixer_render(m, out, 1);
    test_check(m->voices[0].cursor == 1, "disable Doppler");
}

static void test_pool(mixer_t *m)
{
    mixer_init(m, 1);
    mixer_request_t r = mixer_request(UNIT);
    r.loop = true;
    uint64_t ids[MIXER_VOICES] = {0};
    for (unsigned i = 0; i < MIXER_VOICES; ++i) {
        r.priority = i == 7 ? 0u : 1u;
        r.gain = i == 9 ? 0.01f : 1;
        test_check(mixer_play(m, &r, &ids[i]) == MIXER_OK, "fill voice pool");
    }
    test_check(mixer_play(m, &r, NULL) == MIXER_OK && !mixer_stop(m, ids[7]),
               "voice 33 replaces lowest priority");
    test_check(mixer_play(m, &r, NULL) == MIXER_OK && !mixer_stop(m, ids[9]) &&
               mixer_active(m) == MIXER_VOICES, "quietest breaks priority tie");
    float out[16];
    mixer_render(m, out, 8);
    for (size_t i = 0; i < 16; ++i)
        test_check(out[i] == 1, "all voices saturate at +1");
    mixer_init(m, 1);
    r.clips[0] = (mixer_clip_t){NEGATIVE, 1, false};
    for (unsigned i = 0; i < MIXER_VOICES; ++i)
        test_check(mixer_play(m, &r, NULL) == MIXER_OK, "fill with negative samples");
    mixer_render(m, out, 8);
    for (size_t i = 0; i < 16; ++i)
        test_check(out[i] == -1, "all voices saturate at -1");
}

static void test_events(mixer_t *m)
{
    static mixer_t copy;
    mixer_init(m, 17);
    mixer_init(&copy, 17);
    mixer_request_t r = mixer_request(UNIT);
    r.count = 3;
    r.clips[1] = FOUR;
    r.clips[2] = (mixer_clip_t){NEGATIVE, 1, false};
    r.gain = 0.5f;
    r.gain_max = 1;
    r.pitch = 0.8f;
    r.pitch_max = 1.2f;
    r.max_instances = 1;
    r.retrigger_frames = 4;
    const float *previous = NULL;
    float out[8];
    for (unsigned i = 0; i < 100; ++i) {
        uint64_t id = 0, other = 0;
        test_check(mixer_play(m, &r, &id) == MIXER_OK &&
                   mixer_play(&copy, &r, &other) == MIXER_OK, "play at exact interval");
        const mixer_voice_t *v = &m->voices[0], *w = &copy.voices[0];
        test_check(v->clip.samples != previous && v->clip.samples == w->clip.samples &&
                   v->gain == w->gain && v->gain >= 0.5f && v->gain <= 1 &&
                   v->pitch == w->pitch && v->pitch >= 0.8f && v->pitch <= 1.2f,
                   "deterministic variation without immediate repeat");
        previous = v->clip.samples;
        mixer_request_t immediate = r;
        immediate.retrigger_frames = 0;
        test_check(mixer_play(m, &immediate, NULL) == MIXER_LIMIT, "instance cap");
        mixer_stop(m, id);
        mixer_stop(&copy, other);
        mixer_render(m, out, 3);
        test_check(mixer_play(m, &r, NULL) == MIXER_LIMIT && m->random == copy.random,
                   "early retrigger preserves random sequence");
        mixer_render(m, out, 1);
        mixer_render(&copy, out, 4);
    }
}

static void test_beds(mixer_t *m)
{
    mixer_init(m, 1);
    mixer_request_t r = mixer_request(UNIT);
    r.pan = -1;
    float out[8];
    test_check(mixer_crossfade(m, &r, 0, NULL) == MIXER_OK, "first ambience bed");
    r.pan = 1;
    test_check(mixer_crossfade(m, &r, 4, NULL) == MIXER_OK, "crossfade ambience");
    mixer_volume(m, MIXER_AMBIENCE, 0.5f);
    mixer_volume(m, MIXER_MASTER, 0.5f);
    mixer_render(m, out, 4);
    test_check(out[0] == 0.1875f && out[1] == 0.0625f && out[6] == 0 && out[7] == 0.25f &&
               mixer_active(m) == 1, "old bed retires with no silence");
    r.pan = -1;
    mixer_play(m, &r, NULL);
    mixer_volume(m, MIXER_EFFECTS, 0.25f);
    mixer_render(m, out, 1);
    test_check(out[0] == 0.125f && out[1] == 0.25f, "independent bus gains");
}

static void test_bed_cut(mixer_t *m)
{
    mixer_init(m, 1);
    mixer_request_t r = mixer_request(UNIT);
    r.loop = true;
    uint64_t effects[MIXER_VOICES - 1] = {0};
    for (unsigned i = 0; i < MIXER_VOICES - 1; ++i)
        test_check(mixer_play(m, &r, &effects[i]) == MIXER_OK, "reserve looping effect");
    r.event = 1;
    r.priority = 1;
    uint64_t first = 0, second = 0;
    test_check(mixer_crossfade(m, &r, 0, &first) == MIXER_OK &&
               mixer_crossfade(m, &r, 0, &second) == MIXER_OK &&
               mixer_active(m) == MIXER_VOICES && !mixer_stop(m, first),
               "bed switch reuses the last slot");
    bool survived = true;
    for (unsigned i = 0; i < MIXER_VOICES - 1; ++i)
        if (!mixer_stop(m, effects[i]))
            survived = false;
    test_check(survived && mixer_active(m) == 1, "instant switch preserves every effect");

    r.max_instances = 1;
    r.retrigger_frames = 1;
    r.pitch_max = 2;
    uint32_t random = m->random;
    float out[MIXER_CHANNELS];
    test_check(mixer_crossfade(m, &r, 0, NULL) == MIXER_LIMIT &&
               mixer_render(m, out, 1) == MIXER_OK &&
               mixer_crossfade(m, &r, 1, NULL) == MIXER_LIMIT &&
               m->random == random && mixer_active(m) == 1,
               "early cut and overlapping fade respect event limits");
    test_check(mixer_crossfade(m, &r, 0, NULL) == MIXER_OK &&
               mixer_active(m) == 1 && !mixer_stop(m, second),
               "an instant replacement never overlaps the same event");
}

static void test_bed_ramp(mixer_t *m)
{
    enum { BLOCK = 240 };
    float out[BLOCK * MIXER_CHANNELS];
    mixer_init(m, 1);
    mixer_request_t r = mixer_request(UNIT);
    r.pan = -1;
    mixer_crossfade(m, &r, 0, NULL);
    r.pan = 1;
    mixer_crossfade(m, &r, MIXER_RATE, NULL);
    mixer_volume(m, MIXER_MASTER, 0);
    bool linear = true;
    for (unsigned i = 0; i < MIXER_RATE; i += BLOCK) {
        if (i == MIXER_RATE / 2)
            mixer_volume(m, MIXER_MASTER, 1);
        if (!test_check(mixer_render(m, out, BLOCK) == MIXER_OK, "render fade block"))
            return;
        if (i >= MIXER_RATE / 2) {
            float t = (float)(i + 1) / (float)MIXER_RATE;
            linear = linear && fabsf(out[0] - (1 - t)) < EPS && fabsf(out[1] - t) < EPS;
        }
    }
    test_check(linear, "muted ramp resumes at the expected sample gain");
    test_check(out[BLOCK * MIXER_CHANNELS - 2] == 0 && out[BLOCK * MIXER_CHANNELS - 1] == 1 &&
               mixer_active(m) == 1, "outgoing bed stops on the last fade frame");
}
