/* Presentation samples use simulation ticks, independent of the packet send rate. */
#include <float.h>
#include <math.h>

#include "nn3d/replica.h"

static const double CLOCK_HALF_RTT = 0.5;
static const double CLOCK_SLEW = 0.05;

/* Reject non-finite positions and velocities before recording them. */
static bool replica_vector_valid(vec3_t vector);
/* Blend finite endpoints without overflowing the subtraction of opposite large values. */
static vec3_t replica_mix(vec3_t a, vec3_t b, double alpha);

bool replica_observe(replica_clock_t *clock, uint32_t tick, double round_trip_ticks)
{
    if (clock == NULL || !isfinite(round_trip_ticks) || round_trip_ticks < 0 ||
        round_trip_ticks > INT32_MAX)
        return false;
    uint32_t advance = tick - clock->latest;
    if (clock->valid && (advance == 0 || advance > INT32_MAX))
        return false;
    clock->observed = clock->valid ? clock->observed + advance : tick;
    clock->latest = tick;
    double arrival = clock->observed + round_trip_ticks * CLOCK_HALF_RTT;
    /* Only skip ahead across a gap larger than the baseline history. A fast client
     * always slows down instead of reversing its presentation timeline. */
    if (!clock->valid || arrival - clock->estimate > (double)SNAPSHOT_HISTORY)
        clock->estimate = arrival;
    clock->correction = arrival - clock->estimate;
    clock->valid = true;
    return true;
}

bool replica_advance_clock(replica_clock_t *clock, double elapsed_ticks)
{
    if (clock == NULL || !clock->valid || !isfinite(elapsed_ticks) ||
        elapsed_ticks < 0 || elapsed_ticks > INT32_MAX)
        return false;
    double limit = CLOCK_SLEW * elapsed_ticks;
    double correction = fmax(-limit, fmin(limit, clock->correction));
    clock->estimate += elapsed_ticks + correction;
    clock->correction -= correction;
    return true;
}

static bool replica_vector_valid(vec3_t vector)
{
    return isfinite(vector.x) && isfinite(vector.y) && isfinite(vector.z);
}

static vec3_t replica_mix(vec3_t a, vec3_t b, double alpha)
{
    double beta = 1 - alpha;
    return vec_make((float)(beta * a.x + alpha * b.x),
                    (float)(beta * a.y + alpha * b.y),
                    (float)(beta * a.z + alpha * b.z));
}

bool replica_push(replica_track_t *track, double observed, const replica_pose_t *pose)
{
    if (track == NULL || pose == NULL || !isfinite(observed) || observed < 0 ||
        pose->teleport > 1 || !replica_vector_valid(pose->position) ||
        !replica_vector_valid(pose->velocity))
        return false;
    size_t prior = (track->next + SNAPSHOT_HISTORY - 1) % SNAPSHOT_HISTORY;
    if (track->count > 0 && observed <= track->samples[prior].tick)
        return false;
    replica_pose_t copy = *pose;
    if (quat_normalize(&copy.rotation, pose->rotation) != QUAT_OK)
        return false;
    track->samples[track->next] = (replica_sample_t){copy, observed};
    track->next = (track->next + 1) % SNAPSHOT_HISTORY;
    if (track->count < SNAPSHOT_HISTORY)
        track->count++;
    return true;
}

bool replica_sample(const replica_track_t *track, replica_playback_t playback,
                    double estimate, replica_pose_t *out)
{
    if (track == NULL || out == NULL || track->count == 0 || !isfinite(estimate) ||
        !isfinite(playback.delay_ticks) || playback.delay_ticks < 0 ||
        !isfinite(playback.ticks_per_second) || playback.ticks_per_second <= 0 ||
        !isfinite(playback.extrapolation_ticks) || playback.extrapolation_ticks < 0)
        return false;
    double target = estimate - playback.delay_ticks;
    const replica_sample_t *later = NULL;
    for (size_t age = 1; age <= track->count; age++) {
        size_t index = (track->next + SNAPSHOT_HISTORY - age) % SNAPSHOT_HISTORY;
        const replica_sample_t *earlier = &track->samples[index];
        if (earlier->tick > target) {
            later = earlier;
            continue;
        }
        replica_pose_t result = earlier->pose;
        double elapsed = target - earlier->tick;
        if (later == NULL) {
            double seconds = fmin(elapsed, playback.extrapolation_ticks) /
                             playback.ticks_per_second;
            if (seconds > FLT_MAX)
                return false;
            result.position = vec_add(result.position, vec_scale(result.velocity, (float)seconds));
            if (!replica_vector_valid(result.position))
                return false;
        } else if (!later->pose.teleport) {
            double alpha = elapsed / (later->tick - earlier->tick);
            result.position = replica_mix(result.position, later->pose.position, alpha);
            result.velocity = replica_mix(result.velocity, later->pose.velocity, alpha);
            result.rotation = quat_nlerp(result.rotation, later->pose.rotation, (float)alpha);
        }
        *out = result;
        return true;
    }
    *out = later->pose;
    return true;
}
