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
/* Exercise both channels through loop interpolation. */
static void test_mixer_stereo(mixer_t *mixer);
/* Check stereo steering in both directions before folding a point source to mono. */
static void test_mixer_stereo_pan(mixer_t *mixer);
/* Test integer and fractional reads across damaged samples and the loop boundary. */
static void test_mixer_nonfinite(mixer_t *mixer);
/* Check that silent loops, fades and one-shots keep time across render calls. */
static void test_mixer_silence(mixer_t *mixer);
/* Compare a muted multi-wrap block with the next audible frame of continuous playback. */
static void test_mixer_resume(mixer_t *mixer);
/* Build a looping fixture one metre to the right using the borrowed clip. */
static mixer_request_t test_mixer_point(mixer_clip_t clip);
/* Measure equal pan power relative to the camera. */
static void test_mixer_spatial(mixer_t *mixer);
/* Check attenuation at the inclusive distance limit. */
static void test_mixer_rolloff(mixer_t *mixer);
/* Reverse a partial fade for a moving listener in the required pool. */
static void test_mixer_range_reversal(mixer_t *mixer);
/* Check the first audible frame after leaving range before playback in the required pool. */
static void test_mixer_silent_start(mixer_t *mixer);
/* Preserve the moving listener's pose across rejected updates. */
static void test_mixer_listener(mixer_t *mixer);
/* Verify the approaching, receding and disabled Doppler cases. */
static void test_mixer_doppler(mixer_t *mixer);
/* Fill the pool, test both replacement rules and bound both output channels. */
static void test_mixer_pool(mixer_t *mixer);
/* Verify effective bus gain, priority and stable ties when choosing a victim. */
static void test_mixer_replacement(mixer_t *mixer);
/* Check the cross-channel handoff after reusing a playing slot in the required pool. */
static void test_mixer_steal_ramp(mixer_t *mixer);
/* Reserve every remaining slot after the required pool's first voice with silent loops. */
static void test_mixer_reserve_slots(mixer_t *mixer);
/* Check limiting across successive steals on one bus in the required pool. */
static void test_mixer_tails(mixer_t *mixer);
/* Pin the first five variation draws of a required seeded mixer. */
static void test_mixer_draws(mixer_t *mixer);
/* Pick a fading bed over a quieter base gain when the pool is full. */
static void test_mixer_fade_priority(mixer_t *mixer);
/* Check event time and concurrency limits without consuming rejected draws. */
static void test_mixer_events(mixer_t *mixer);
/* Snapshot the admitted voice from the live mixer against a seeded control.
 * The borrowed previous clip is NULL for the first draw. */
static mixer_voice_t test_mixer_event_step(mixer_t *mixer, mixer_t *copy, mixer_request_t request,
                                           const float *previous);
/* Crossfade beds without changing the independent effects bus. */
static void test_mixer_beds(mixer_t *mixer);
/* Instant bed replacement can reuse an outgoing slot without stealing an effect. */
static void test_mixer_bed_cut(mixer_t *mixer);
/* Check the first frame of an instant switch over an audible bed in the required pool. */
static void test_mixer_instant_bed(mixer_t *mixer);
/* Check linear weights and the final sample after a muted half-second. */
static void test_mixer_bed_ramp(mixer_t *mixer);
/* Reject invalid clip layouts or admission settings before indexing pool storage. */
static void test_mixer_admission_limits(void);
/* Reject invalid gain, pitch or pan on an otherwise valid voice. */
static void test_mixer_level_limits(void);
/* Reject invalid geometry on a positioned request. */
static void test_mixer_source_limits(void);
/* Reject invalid live updates without disturbing active voices. */
static void test_mixer_update_limits(mixer_t *mixer);
/* Reject requests before initialization without touching output or random state. */
static void test_mixer_storage(void);

void test_mixer_run(void)
{
    mixer_t mixer = {0};
    test_mixer_samples(&mixer);
    test_mixer_stereo(&mixer);
    test_mixer_stereo_pan(&mixer);
    test_mixer_nonfinite(&mixer);
    test_mixer_silence(&mixer);
    test_mixer_resume(&mixer);
    test_mixer_spatial(&mixer);
    test_mixer_rolloff(&mixer);
    test_mixer_range_reversal(&mixer);
    test_mixer_silent_start(&mixer);
    test_mixer_listener(&mixer);
    test_mixer_doppler(&mixer);
    test_mixer_pool(&mixer);
    test_mixer_replacement(&mixer);
    test_mixer_steal_ramp(&mixer);
    test_mixer_tails(&mixer);
    test_mixer_draws(&mixer);
    test_mixer_fade_priority(&mixer);
    test_mixer_events(&mixer);
    test_mixer_beds(&mixer);
    test_mixer_bed_cut(&mixer);
    test_mixer_instant_bed(&mixer);
    test_mixer_bed_ramp(&mixer);
    test_mixer_admission_limits();
    test_mixer_level_limits();
    test_mixer_source_limits();
    test_mixer_update_limits(&mixer);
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
    request.pitch = HALF_SPEED;
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK &&
               mixer_render(mixer, out, 8) == MIXER_OK &&
               out[12] == 0.75f && out[14] == 0.75f && mixer_active_count(mixer) == 0,
               "fractional one-shot holds the last sample until completion");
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
               out[8] == out[0] && out[9] == out[1] && mixer_stop(mixer, bed) == MIXER_OK,
               "stereo bed interpolates both channels through the loop seam");
}

static void test_mixer_stereo_pan(mixer_t *mixer)
{
    assert(mixer != NULL);
    static const float right[] = {0, 1};
    static const float left[] = {1, 0};
    static const float full[] = {1, 1};
    float out[MIXER_CHANNELS] = {0};
    test_check(mixer_init(mixer, 1) == MIXER_OK, "init stereo steering");
    mixer_clip_t right_clip = {.samples = right, .frames = 1, .stereo = true};
    mixer_request_t request = mixer_request(right_clip);
    request.pan = -0.5f;
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK &&
               mixer_render(mixer, out, 1) == MIXER_OK &&
               out[0] == out[1] &&
               fabsf(out[0] * out[0] + out[1] * out[1] - 1) < TEST_MIXER_EPSILON,
               "right-only cue moves left with constant power");
    request.pan = 0.75f;
    request.clips[0] = (mixer_clip_t){.samples = left, .frames = 1, .stereo = true};
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK &&
               mixer_render(mixer, out, 1) == MIXER_OK &&
               out[0] == 0.5f && out[1] > 0 &&
               fabsf(out[1] * out[1] - 0.75f) < TEST_MIXER_EPSILON,
               "left-only cue sends three quarters of its power to the right");
    request.pan = -1;
    request.clips[0] = (mixer_clip_t){.samples = full, .frames = 1, .stereo = true};
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK &&
               mixer_render(mixer, out, 1) == MIXER_OK &&
               out[0] == 1 && out[1] == 0, "steered stereo sums saturate at the output");
    request.clips[0] = right_clip;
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

static mixer_request_t test_mixer_point(mixer_clip_t clip)
{
    assert(clip.samples != NULL);
    assert(clip.frames > 0);
    mixer_request_t request = mixer_request(clip);
    request.positioned = true;
    request.loop = true;
    request.source = (mixer_source_t){.reference_m = 1, .maximum_m = 3, .rolloff = 1,
                                      .position_m = {.x = 1}, .doppler = 1};
    return request;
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
    request = test_mixer_point(UNIT);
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
    test_check(mixer_stop(mixer, id) == MIXER_OK, "stop the live voice");
    test_check(mixer_stop(mixer, id) == MIXER_ERR_VOICE, "stop is generation checked");
}

static void test_mixer_rolloff(mixer_t *mixer)
{
    assert(mixer != NULL);
    test_check(mixer_init(mixer, 1) == MIXER_OK, "init distance boundary");
    mixer_request_t request = test_mixer_point(UNIT);
    request.source.rolloff = 2;
    request.source.maximum_m = 2;
    request.source.position_m.x = request.source.maximum_m;
    uint64_t id = 0;
    float out[MIXER_RAMP_FRAMES * MIXER_CHANNELS] = {0};
    test_check(mixer_play(mixer, &id, &request) == MIXER_OK, "admit at maximum distance");
    test_check(mixer_render(mixer, out, 1) == MIXER_OK && out[0] == 0 &&
               fabsf(out[1] - 1.0f / 3) < TEST_MIXER_EPSILON,
               "rolloff two at twice reference distance gives one third gain");
    test_check(mixer_move(mixer, id, vec_make(3, 0, 0), vec_zero()) == MIXER_OK, "move beyond");
    test_check(mixer_render(mixer, out, 1) == MIXER_OK, "start distance fade");
    test_check(mixer_render(mixer, out + MIXER_CHANNELS, MIXER_RAMP_FRAMES - 1) == MIXER_OK,
               "continue distance fade in another block");
    for (size_t i = 0; i < MIXER_RAMP_FRAMES; ++i) {
        float weight = 1 - (float)(i + 1) / (float)MIXER_RAMP_FRAMES;
        size_t left = i * MIXER_CHANNELS;
        test_check(out[left] == 0 && test_near(out[left + 1], weight / 3),
                   "keep the last pan while fading to silence");
    }
    test_check(mixer_render(mixer, out, 1) == MIXER_OK && out[0] == 0 && out[1] == 0 &&
               mixer_active_count(mixer) == 1, "distant loop stays alive in silence");
    test_check(mixer_move(mixer, id, vec_make(-1, 0, 0), vec_zero()) == MIXER_OK, "return left");
    test_check(mixer_render(mixer, out, MIXER_RAMP_FRAMES) == MIXER_OK, "fade back into range");
    for (size_t i = 0; i < MIXER_RAMP_FRAMES; ++i) {
        size_t left = i * MIXER_CHANNELS;
        float weight = (float)(i + 1) / (float)MIXER_RAMP_FRAMES;
        test_check(test_near(out[left], weight) && out[left + 1] == 0, "fade in at the new pan");
    }
}

static void test_mixer_range_reversal(mixer_t *mixer)
{
    assert(mixer != NULL);
    enum { HALF = MIXER_RAMP_FRAMES / 2, LAST = HALF * MIXER_CHANNELS - 1 };
    float out[HALF * MIXER_CHANNELS] = {0};
    mixer_request_t request = test_mixer_point(UNIT);
    test_check(mixer_init(mixer, 1) == MIXER_OK, "init listener crossing");
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK, "start right loop");
    test_check(mixer_render(mixer, out, 1) == MIXER_OK && out[1] == 1, "start at full gain");
    mat4_t far = mat_translate(vec_make(-3, 0, 0));
    test_check(mixer_set_listener(mixer, far, vec_zero()) == MIXER_OK, "move listener away");
    test_check(mixer_render(mixer, out, HALF) == MIXER_OK && out[LAST] == 0.5f, "halfway out");
    test_check(mixer_set_listener(mixer, mat_identity(), vec_zero()) == MIXER_OK,
               "return listener early");
    test_check(mixer_render(mixer, out, HALF) == MIXER_OK && out[LAST] == 0.75f,
               "reverse from the current gain");
    test_check(mixer_render(mixer, out, HALF) == MIXER_OK && out[LAST] == 1, "complete return");
}

static void test_mixer_silent_start(mixer_t *mixer)
{
    assert(mixer != NULL);
    enum { HALF = MIXER_RAMP_FRAMES / 2 };
    float out[HALF * MIXER_CHANNELS] = {0};
    mixer_request_t request = test_mixer_point(UNIT);
    uint64_t id = 0;
    test_check(mixer_init(mixer, 1) == MIXER_OK, "init silent start");
    test_check(mixer_play(mixer, &id, &request) == MIXER_OK, "admit loop in range");
    vec3_t far = vec_make(request.source.maximum_m + 1, 0, 0);
    test_check(mixer_move(mixer, id, far, vec_zero()) == MIXER_OK, "leave before first render");
    test_check(mixer_render(mixer, out, HALF) == MIXER_OK, "render half a ramp out of range");
    for (size_t i = 0; i < HALF * MIXER_CHANNELS; ++i) {
        test_check(out[i] == 0, "no prior sound to fade out");
    }
    test_check(mixer_move(mixer, id, request.source.position_m, vec_zero()) == MIXER_OK,
               "return before the ramp ends");
    test_check(mixer_render(mixer, out, 1) == MIXER_OK && out[0] == 0 &&
               test_near(out[1], 1.0f / (float)MIXER_RAMP_FRAMES), "fade in from silence");
}

static void test_mixer_listener(mixer_t *mixer)
{
    assert(mixer != NULL);
    test_check(mixer_init(mixer, 1) == MIXER_OK, "init moving listener");
    vec3_t eye = vec_make(3, 0, 0);
    vec3_t velocity = vec_make(-100, 0, 0);
    mat4_t camera = mat_replace_translation(mat_scale(vec_make(-1, 1, -1)), eye);
    test_check(mixer_set_listener(mixer, camera, velocity) == MIXER_OK, "turn moving listener");
    vec3_t invalid = vec_make(NAN, 0, 0);
    test_check(mixer_set_listener(mixer, mat_translate(invalid), vec_zero()) == MIXER_ERR_ARG,
               "reject NaN listener eye");
    test_check(mixer_set_listener(mixer, mat_identity(), invalid) == MIXER_ERR_ARG,
               "reject NaN listener velocity");
    mat4_t collapsed = mat_scale(vec_make(0, 1, 1));
    test_check(mixer_set_listener(mixer, collapsed, vec_zero()) == MIXER_ERR_ARG,
               "reject zero listener right axis");
    test_check(vec_near(mixer->listener_m, eye, 0) &&
               vec_near(mixer->listener_mps, velocity, 0) &&
               vec_near(mixer->right, mat_right(camera), 0),
               "rejected listener updates preserve the previous pose");

    mixer_request_t request = test_mixer_point(FOUR);
    float out[2 * MIXER_CHANNELS] = {0};
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK &&
               mixer_render(mixer, out, 2) == MIXER_OK &&
               out[2] == 0 && out[3] > 0.125f && out[3] < 0.25f,
               "approaching listener raises pitch of a stationary ramp at half gain");
}

static void test_mixer_doppler(mixer_t *mixer)
{
    assert(mixer != NULL);
    test_check(mixer_init(mixer, 1) == MIXER_OK, "init Doppler");
    mixer_request_t request = test_mixer_point(FOUR);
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
    test_check(mixer_stop(mixer, id) == MIXER_OK, "mixer_stop");
    request.source.velocity_mps.x = 500;
    test_check(mixer_play(mixer, &id, &request) == MIXER_OK, "mixer_play");
    test_check(mixer_render(mixer, out, 1) == MIXER_OK, "mixer_render");
    test_check(mixer->voices[0].cursor == 0.5, "lower Doppler limit");
    test_check(mixer_stop(mixer, id) == MIXER_OK, "mixer_stop");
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
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK &&
               mixer_stop(mixer, ids[7]) == MIXER_ERR_VOICE,
               "voice 33 replaces lowest priority");
    request.priority = 0;
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK &&
               mixer_stop(mixer, ids[9]) == MIXER_ERR_VOICE &&
               mixer_active_count(mixer) == MIXER_VOICES,
               "lower priority newcomer replaces the quietest tied voice");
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
    test_check(mixer_stop(mixer, ids[FIRST]) == MIXER_ERR_VOICE,
               "earliest quiet voice loses equal priority tie");
    test_check(mixer_stop(mixer, ids[0]) == MIXER_OK, "silent high priority voice survives");
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK, "admit into free slot");
    test_check(mixer_stop(mixer, ids[LAST]) == MIXER_OK, "free slot wins over silent voice");
}

static void test_mixer_steal_ramp(mixer_t *mixer)
{
    assert(mixer != NULL);
    float sample = 1;
    mixer_clip_t clip = {.samples = &sample, .frames = 1};
    mixer_request_t request = mixer_request(clip);
    request.loop = true;
    request.pan = -1;
    request.bus = MIXER_AMBIENCE;
    uint64_t old = 0;
    float out[MIXER_RAMP_FRAMES * MIXER_CHANNELS] = {0};
    test_check(mixer_init(mixer, 1) == MIXER_OK, "init voice handoff");
    test_check(mixer_play(mixer, &old, &request) == MIXER_OK, "start outgoing left loop");
    test_mixer_reserve_slots(mixer);
    request = mixer_request(UNIT);
    request.loop = true;
    request.priority = 1;
    test_check(mixer_render(mixer, out, 1) == MIXER_OK && out[0] == 1, "audible before theft");
    request.pan = 1;
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK, "replace with right loop");
    test_check(mixer_stop(mixer, old) == MIXER_ERR_VOICE, "retire the stolen handle immediately");
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK, "reuse the slot before rendering");
    sample = -1;
    test_check(mixer_set_volume(mixer, MIXER_AMBIENCE, 0.5f) == MIXER_OK, "scale saved samples");
    test_check(mixer_render(mixer, out, 1) == MIXER_OK, "first handoff sample");
    test_check(mixer_render(mixer, out + MIXER_CHANNELS, MIXER_RAMP_FRAMES - 1) == MIXER_OK,
               "remaining handoff samples");
    for (size_t i = 0; i < MIXER_RAMP_FRAMES; ++i) {
        float weight = (float)(i + 1) / (float)MIXER_RAMP_FRAMES;
        size_t left = i * MIXER_CHANNELS;
        test_check(test_near(out[left], (1 - weight) * 0.5f) && test_near(out[left + 1], weight),
                   "fade the saved left channel under the new right channel");
    }
    test_check(mixer_render(mixer, out, 1) == MIXER_OK && out[0] == 0 && out[1] == 1,
               "only the replacement remains");
}

static void test_mixer_reserve_slots(mixer_t *mixer)
{
    assert(mixer != NULL);
    assert(mixer_active_count(mixer) == 1);
    mixer_request_t request = mixer_request(UNIT);
    request.loop = true;
    request.priority = 1;
    request.gain = 0;
    for (size_t i = 1; i < MIXER_VOICES; ++i) {
        test_check(mixer_play(mixer, NULL, &request) == MIXER_OK, "reserve higher priority");
    }
}

static void test_mixer_tails(mixer_t *mixer)
{
    assert(mixer != NULL);
    static const float pair[] = {1, 1};
    mixer_clip_t clip = {.samples = pair, .frames = 1, .stereo = true};
    mixer_request_t request = mixer_request(clip);
    request.loop = true;
    request.pan = -1;
    float out[MIXER_RAMP_FRAMES * MIXER_CHANNELS] = {0};
    test_check(mixer_init(mixer, 1) == MIXER_OK, "init successive steals");
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK, "pan both channels hard left");
    test_mixer_reserve_slots(mixer);
    test_check(mixer_render(mixer, out, 1) == MIXER_OK && out[0] == 1, "limit live stereo");

    /* Only the saved stereo tail can drive the left channel above full scale. */
    request = mixer_request(UNIT);
    request.loop = true;
    request.pan = 1;
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK, "replace stereo with mono");
    test_check(mixer_render(mixer, out, MIXER_RAMP_FRAMES) == MIXER_OK, "consume the first tail");
    float step = 1.0f / (float)MIXER_RAMP_FRAMES;
    test_check(out[0] == 1 && test_near(out[1], step), "limit the saved stereo sum");
    request.gain = 0;
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK, "replace mono with silence");
    test_check(mixer_render(mixer, out, 1) == MIXER_OK && out[0] == 0 &&
               test_near(out[1], 1 - step), "only the right loop remains in the second tail");
}

static void test_mixer_draws(mixer_t *mixer)
{
    assert(mixer != NULL);
    static const uint32_t expected[] = {
        0x00042021u, 0x04080601u, 0x9dcca8c5u, 0x1255994fu, 0x8ef917d1u
    };
    mixer_request_t request = mixer_request(UNIT);
    request.pitch_max = 2;
    test_check(mixer_init(mixer, 1) == MIXER_OK, "init xorshift sequence");
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i) {
        test_check(mixer_play(mixer, NULL, &request) == MIXER_OK, "vary only pitch");
        test_check(mixer->random == expected[i], "seeded xorshift draw");
    }
}

static void test_mixer_fade_priority(mixer_t *mixer)
{
    assert(mixer != NULL);
    test_check(mixer_init(mixer, 1) == MIXER_OK, "init fade tie");
    mixer_request_t request = mixer_request(UNIT);
    request.loop = true;
    request.gain = 0.5f;
    for (size_t i = 0; i < MIXER_VOICES - 2; ++i) {
        test_check(mixer_play(mixer, NULL, &request) == MIXER_OK, "reserve half-gain effect");
    }
    request.gain = 1;
    uint64_t outgoing = 0;
    uint64_t incoming = 0;
    float out[3 * MIXER_CHANNELS] = {0};
    test_check(mixer_crossfade(mixer, &outgoing, &request, 0) == MIXER_OK &&
               mixer_crossfade(mixer, &incoming, &request, 4) == MIXER_OK &&
               mixer_render(mixer, out, 3) == MIXER_OK &&
               mixer_active_count(mixer) == MIXER_VOICES, "fill last slots with a crossfade");
    test_check(mixer_play(mixer, NULL, &request) == MIXER_OK &&
               mixer_stop(mixer, outgoing) == MIXER_ERR_VOICE &&
               mixer_stop(mixer, incoming) == MIXER_OK,
               "quarter-gain fading bed loses to half-gain effects at equal priority");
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
    float min_gain = request.gain_max;
    float max_gain = request.gain;
    float min_pitch = request.pitch_max;
    float max_pitch = request.pitch;
    mixer_voice_t previous = {0};
    enum { EVENT_TRIALS = 100 };
    for (size_t i = 0; i < EVENT_TRIALS; ++i) {
        previous = test_mixer_event_step(mixer, &copy, request, previous.clip.samples);
        min_gain = fminf(min_gain, previous.gain);
        max_gain = fmaxf(max_gain, previous.gain);
        min_pitch = fminf(min_pitch, previous.pitch);
        max_pitch = fmaxf(max_pitch, previous.pitch);
    }
    test_check(min_gain < 0.6f && max_gain > 0.9f, "seeded gains span both ends of the range");
    test_check(min_pitch < 0.9f && max_pitch > 1.1f, "seeded pitches span both ends of the range");
}

static mixer_voice_t test_mixer_event_step(mixer_t *mixer, mixer_t *copy, mixer_request_t request,
                                           const float *previous)
{
    assert(mixer != NULL);
    assert(copy != NULL);
    float out[8] = {0};
    uint64_t id = 0;
    uint64_t other = 0;
    test_check(mixer_play(mixer, &id, &request) == MIXER_OK &&
               mixer_play(copy, &other, &request) == MIXER_OK, "play at exact interval");
    mixer_voice_t voice = mixer->voices[0];
    const mixer_voice_t *twin = &copy->voices[0];
    test_check(voice.clip.samples != previous && voice.clip.samples == twin->clip.samples &&
               voice.gain == twin->gain && voice.gain >= request.gain &&
               voice.gain <= request.gain_max && voice.pitch == twin->pitch &&
               voice.pitch >= request.pitch && voice.pitch <= request.pitch_max,
               "deterministic variation without immediate repeat");
    mixer_request_t immediate = request;
    immediate.retrigger_frames = 0;
    test_check(mixer_play(mixer, NULL, &immediate) == MIXER_ERR_LIMIT, "instance cap");
    test_check(mixer_stop(mixer, id) == MIXER_OK, "mixer_stop");
    test_check(mixer_stop(copy, other) == MIXER_OK, "mixer_stop");
    test_check(mixer_render(mixer, out, 3) == MIXER_OK, "mixer_render");
    test_check(mixer_play(mixer, NULL, &request) == MIXER_ERR_LIMIT &&
               mixer->random == copy->random,
               "early retrigger preserves random sequence");
    test_check(mixer_render(mixer, out, 1) == MIXER_OK, "mixer_render");
    test_check(mixer_render(copy, out, 4) == MIXER_OK, "mixer_render");
    return voice;
}

static void test_mixer_beds(mixer_t *mixer)
{
    assert(mixer != NULL);
    test_check(mixer_init(mixer, 1) == MIXER_OK, "mixer_init");
    mixer_request_t request = test_mixer_point(UNIT);
    request.pan = -1;
    float out[8] = {0};
    test_check(mixer_crossfade(mixer, NULL, &request, 0) == MIXER_OK &&
               mixer_render(mixer, out, 1) == MIXER_OK && out[0] == 1 && out[1] == 0,
               "crossfade ignores the source position in favour of bed pan");
    request.positioned = false;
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
               mixer_active_count(mixer) == MIXER_VOICES &&
               mixer_stop(mixer, first) == MIXER_ERR_VOICE,
               "bed switch reuses the last slot");
    bool survived = true;
    for (size_t i = 0; i < MIXER_VOICES - 1; ++i) {
        mixer_status_t stopped = mixer_stop(mixer, effects[i]);
        survived = survived && stopped == MIXER_OK;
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
               mixer_active_count(mixer) == 1 && mixer_stop(mixer, second) == MIXER_ERR_VOICE,
               "an instant replacement never overlaps the same event");
}

static void test_mixer_instant_bed(mixer_t *mixer)
{
    assert(mixer != NULL);
    float out[MIXER_CHANNELS] = {0};
    mixer_request_t request = mixer_request(UNIT);
    request.pan = -1;
    test_check(mixer_init(mixer, 1) == MIXER_OK, "init instant bed switch");
    test_check(mixer_crossfade(mixer, NULL, &request, 0) == MIXER_OK, "start left bed");
    test_check(mixer_render(mixer, out, 1) == MIXER_OK && out[0] == 1 && out[1] == 0,
               "left bed plays before the switch");
    request.pan = 1;
    test_check(mixer_crossfade(mixer, NULL, &request, 0) == MIXER_OK, "cut to right bed");
    test_check(mixer_render(mixer, out, 1) == MIXER_OK && out[0] == 0 && out[1] == 1,
               "instant switch plays only the new bed on its first frame");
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

static void test_mixer_admission_limits(void)
{
    test_check(!mixer_is_valid(NULL), "reject missing request");
    mixer_request_t request = mixer_request(UNIT);
    request.count = 0;
    test_check(!mixer_is_valid(&request), "reject empty variant list");
    request.count = 2;
    request.clips[1].frames = 1;
    test_check(!mixer_is_valid(&request), "reject missing samples after a valid variant");
    request.clips[1].samples = ONE;
    request.clips[1].frames = 0;
    test_check(!mixer_is_valid(&request), "reject empty clip");
    request.clips[1].frames = (size_t)INT32_MAX + 1;
    test_check(!mixer_is_valid(&request), "reject oversized clip");
    request.clips[1].stereo = true;
    request.clips[1].frames = SIZE_MAX / MIXER_CHANNELS / sizeof(float) + 1;
    test_check(!mixer_is_valid(&request), "reject overflowing stereo byte count");
    request.clips[1] = FOUR;
    request.event = MIXER_EVENTS;
    test_check(!mixer_is_valid(&request), "reject event outside the history table");
    request.event = MIXER_EVENTS - 1;
    request.max_instances = MIXER_VOICES + 1;
    test_check(!mixer_is_valid(&request), "reject instance limit larger than the pool");
    request.max_instances = MIXER_VOICES;
    request.bus = MIXER_MASTER;
    test_check(!mixer_is_valid(&request), "reject master as a voice bus");
    request.bus = MIXER_AMBIENCE;
    test_check(mixer_is_valid(&request), "accept last event with a full pool limit");
}

static void test_mixer_level_limits(void)
{
    mixer_request_t request = mixer_request(UNIT);
    request.pitch = 0;
    test_check(!mixer_is_valid(&request), "reject zero pitch that stalls playback");
    request.pitch = MIXER_MAX_PITCH + 1;
    test_check(!mixer_is_valid(&request), "reject excessive pitch");
    request.pitch = MIXER_MAX_PITCH;
    request.pitch_max = 1;
    test_check(!mixer_is_valid(&request), "reject reversed pitch range");
    request.pitch_max = 0;
    request.gain = -1;
    test_check(!mixer_is_valid(&request), "reject negative voice gain");
    request.gain = 2;
    test_check(!mixer_is_valid(&request), "reject voice gain above one");
    request.gain = 1;
    request.gain_max = 2;
    test_check(!mixer_is_valid(&request), "reject gain range above one");
    request.gain_max = 0;
    request.pan = NAN;
    test_check(!mixer_is_valid(&request), "reject NaN pan");
    request.pan = -2;
    test_check(!mixer_is_valid(&request), "reject pan beyond hard left");
    request.pan = 2;
    test_check(!mixer_is_valid(&request), "reject pan beyond hard right");
    request.pan = 1;
    test_check(mixer_is_valid(&request), "accept maximum pitch at hard right");
}

static void test_mixer_source_limits(void)
{
    mixer_request_t request = test_mixer_point(UNIT);
    mixer_source_t *source = &request.source;
    source->position_m.y = NAN;
    test_check(!mixer_is_valid(&request), "reject NaN source position");
    source->position_m.y = 0;
    source->velocity_mps.z = INFINITY;
    test_check(!mixer_is_valid(&request), "reject infinite source velocity");
    source->velocity_mps.z = 0;
    source->reference_m = 0;
    test_check(!mixer_is_valid(&request), "reject zero reference distance");
    source->reference_m = 1;
    source->maximum_m = 0.5f;
    test_check(!mixer_is_valid(&request), "reject maximum below reference distance");
    source->maximum_m = INFINITY;
    test_check(!mixer_is_valid(&request), "reject infinite maximum distance");
    source->maximum_m = source->reference_m;
    source->doppler = -1;
    test_check(!mixer_is_valid(&request), "reject negative Doppler scale");
    source->doppler = INFINITY;
    test_check(!mixer_is_valid(&request), "reject infinite Doppler scale");
    source->doppler = 0;
    source->rolloff = -1;
    test_check(!mixer_is_valid(&request), "reject negative rolloff");
    source->rolloff = INFINITY;
    test_check(!mixer_is_valid(&request), "reject infinite rolloff");
    source->rolloff = 0;
    test_check(mixer_is_valid(&request), "accept zero rolloff at equal distance limits");
}

static void test_mixer_update_limits(mixer_t *mixer)
{
    assert(mixer != NULL);
    test_check(mixer_init(mixer, 1) == MIXER_OK, "init update limits");
    test_check(mixer_set_volume(NULL, MIXER_MASTER, 1) == MIXER_ERR_ARG, "no pool for volume");
    test_check(mixer_set_volume(mixer, MIXER_MASTER, NAN) == MIXER_ERR_ARG, "reject NaN volume");
    test_check(mixer_set_volume(mixer, MIXER_MASTER, -1) == MIXER_ERR_ARG,
               "reject negative volume");
    test_check(mixer_set_volume(mixer, MIXER_MASTER, 2) == MIXER_ERR_ARG,
               "reject volume above one");
    test_check(mixer->volume[MIXER_MASTER] == 1, "failed updates preserve master volume");

    mixer_request_t request = test_mixer_point(UNIT);
    uint64_t id = 0;
    test_check(mixer_play(mixer, &id, &request) == MIXER_OK, "start movable voice");
    vec3_t invalid = vec_make(0, NAN, 0);
    vec3_t zero = vec_zero();
    test_check(mixer_move(NULL, id, zero, zero) == MIXER_ERR_ARG, "no pool for move");
    test_check(mixer_move(mixer, id, invalid, zero) == MIXER_ERR_ARG, "reject NaN move");
    test_check(mixer_move(mixer, id, zero, invalid) == MIXER_ERR_ARG, "reject NaN speed");
    test_check(mixer_stop(NULL, id) == MIXER_ERR_ARG, "reject stop without a mixer");
    test_check(mixer_stop(mixer, 0) == MIXER_ERR_ARG, "reject stop with the silent sentinel");
    test_check(mixer_stop(mixer, id) == MIXER_OK, "rejected move preserves active voice");
    test_check(mixer_move(mixer, 0, zero, zero) == MIXER_ERR_ARG, "reject retired slot id zero");
    request.positioned = false;
    test_check(mixer_play(mixer, &id, &request) == MIXER_OK &&
               mixer_move(mixer, id, zero, zero) == MIXER_ERR_ARG, "reject non-positioned move");
}

static void test_mixer_storage(void)
{
    mixer_t mixer = {0};
    mixer_request_t request = mixer_request(UNIT);
    uint64_t id = 91;
    float out[MIXER_CHANNELS] = {1, 1};
    mixer_status_t status = mixer_play(&mixer, &id, &request);
    test_check(mixer_stop(&mixer, id) == MIXER_ERR_ARG, "reject stop before initialization");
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
