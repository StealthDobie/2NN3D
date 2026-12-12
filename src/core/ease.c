/* ease.c: curves and closed-form motion toward a fixed target. */

#include <math.h>

#include "nn3d/ease.h"

#define EASE_TURN_RAD 6.28318530717958647693

/* Rows map displacement and velocity to their values at the end of a step. */
typedef struct {
    double xx, xv;
    double vx, vv;
    double approach; /* 1 - xx, computed directly for very small displacements. */
} spring_step_t;

typedef struct {
    double keep, approach;
} ease_weights_t;

/* Evaluates successive parabolic arcs of decreasing height. */
static float ease_bounce(float t);

/* Fractions retained from the old value and taken from the target. */
static ease_weights_t ease_weights(float half_life_s, float dt_s);

/* Blends in double precision to preserve the endpoints for large inputs. */
static float ease_mix(float value, float target, ease_weights_t weights);

/* Keep angular calculations in double precision until the final state is returned. */
static double ease_wrap(double angle);

/* Computes one transition matrix for all axes of the spring. */
static spring_step_t spring_step(ease_spring_tuning_t tuning, double dt_s);

/* Oscillatory solution below critical damping, including free motion. */
static spring_step_t spring_underdamped(ease_spring_tuning_t tuning, double omega, double dt_s);

/* Repeated-root solution at critical damping. */
static spring_step_t spring_critical(double omega, double dt_s);

/* Two decaying modes above critical damping. */
static spring_step_t spring_overdamped(ease_spring_tuning_t tuning, double omega, double dt_s);

/* Applies the transition to one component, measuring displacement from target. */
static ease_spring_t spring_axis(spring_step_t step, float value, float velocity, float target);

float ease_eval(ease_kind_t kind, float t)
{
    const float half = 0.5f;
    const float twice = 2.0f;
    const float cubic_scale = 4.0f;
    const double smooth_scale = 3.0;
    const float overshoot = 1.70158f;
    const float elastic_decay = 10.0f;
    const float elastic_period = 0.3f;

    if (t <= 0)
        return 0;
    if (t >= 1)
        return 1;
    float u = 1 - t;
    switch (kind) {
    case EASE_QUAD_IN:
        return t * t;
    case EASE_QUAD_OUT:
        return 1 - u * u;
    case EASE_QUAD_IN_OUT:
        return t < half ? twice * t * t : 1 - twice * u * u;
    case EASE_CUBIC_IN:
        return t * t * t;
    case EASE_CUBIC_OUT:
        return 1 - u * u * u;
    case EASE_CUBIC_IN_OUT:
        return t < half ? cubic_scale * t * t * t : 1 - cubic_scale * u * u * u;
    case EASE_SMOOTHSTEP:
        return (float)((double)t * t * (smooth_scale - twice * t));
    case EASE_BACK_OUT:
        return 1 + u * u * (overshoot - (overshoot + 1) * u);
    case EASE_ELASTIC_OUT:
        return 1 - exp2f(-elastic_decay * t) * cosf((float)EASE_TURN_RAD * t / elastic_period);
    case EASE_BOUNCE_OUT:
        return ease_bounce(t);
    case EASE_LINEAR:
    default:
        return t;
    }
}

float ease_damp(float value, float target, float half_life_s, float dt_s)
{
    return ease_mix(value, target, ease_weights(half_life_s, dt_s));
}

vec3_t ease_damp_vec(vec3_t value, vec3_t target, float half_life_s, float dt_s)
{
    ease_weights_t weights = ease_weights(half_life_s, dt_s);
    return vec_make(ease_mix(value.x, target.x, weights),
                    ease_mix(value.y, target.y, weights),
                    ease_mix(value.z, target.z, weights));
}

float ease_damp_angle(float value_rad, float target_rad, float half_life_s, float dt_s)
{
    if (!(dt_s > 0))
        return value_rad;
    ease_weights_t weights = ease_weights(half_life_s, dt_s);
    double value = ease_wrap(value_rad), target = ease_wrap(target_rad);
    double gap = ease_wrap(value - target);
    double angle = weights.keep < weights.approach ? target + gap * weights.keep
                                                  : value - gap * weights.approach;
    return (float)ease_wrap(angle);
}

ease_spring_t ease_spring(ease_spring_t state, float target,
                          ease_spring_tuning_t tuning, float dt_s)
{
    spring_step_t step = spring_step(tuning, dt_s);
    return spring_axis(step, state.value, state.velocity, target);
}

ease_spring_vec_t ease_spring_vec(ease_spring_vec_t state, vec3_t target,
                                  ease_spring_tuning_t tuning, float dt_s)
{
    spring_step_t step = spring_step(tuning, dt_s);
    ease_spring_t x = spring_axis(step, state.value.x, state.velocity.x, target.x);
    ease_spring_t y = spring_axis(step, state.value.y, state.velocity.y, target.y);
    ease_spring_t z = spring_axis(step, state.value.z, state.velocity.z, target.z);
    return (ease_spring_vec_t){
        .value = vec_make(x.value, y.value, z.value),
        .velocity = vec_make(x.velocity, y.velocity, z.velocity)
    };
}

ease_spring_t ease_spring_angle(ease_spring_t state, float target_rad,
                                ease_spring_tuning_t tuning, float dt_s)
{
    if (!(dt_s > 0 && tuning.frequency_hz > 0 && tuning.damping_ratio >= 0))
        return state;
    spring_step_t step = spring_step(tuning, dt_s);
    double value = ease_wrap(state.value), target = ease_wrap(target_rad);
    double gap = ease_wrap(value - target);
    double angle = step.xx < step.approach ? target + gap * step.xx
                                          : value - gap * step.approach;
    return (ease_spring_t){
        .value = (float)ease_wrap(angle + step.xv * state.velocity),
        .velocity = (float)(step.vx * gap + step.vv * state.velocity)
    };
}

static float ease_bounce(float t)
{
    const float span = 2.75f;
    const float second_end = 2.0f;
    const float third_end = 2.5f;
    const float second_center = 1.5f;
    const float third_center = 2.25f;
    const float last_center = 2.625f;
    const float second_floor = 0.75f;
    const float third_floor = 0.9375f;
    const float last_floor = 0.984375f;

    float x = span * t;
    if (x < 1)
        return x * x;
    if (x < second_end) {
        x -= second_center;
        return x * x + second_floor;
    }
    if (x < third_end) {
        x -= third_center;
        return x * x + third_floor;
    }
    x -= last_center;
    return x * x + last_floor;
}

static ease_weights_t ease_weights(float half_life_s, float dt_s)
{
    const double ln_two = 0.69314718055994530942;
    if (!(dt_s > 0))
        return (ease_weights_t){ .keep = 1 };
    if (half_life_s <= 0)
        return (ease_weights_t){ .approach = 1 };
    /* Compute the smaller weight directly. Subtracting it from one can lose all
     * of its bits, even when multiplying it by the input would be significant. */
    if (dt_s >= half_life_s) {
        double keep = exp2(-(double)dt_s / half_life_s);
        return (ease_weights_t){ .keep = keep, .approach = 1 - keep };
    }
    double approach = -expm1(-ln_two * dt_s / half_life_s);
    return (ease_weights_t){ .keep = 1 - approach, .approach = approach };
}

static float ease_mix(float value, float target, ease_weights_t weights)
{
    return (float)(weights.keep * value + weights.approach * target);
}

static double ease_wrap(double angle)
{
    const double half_turn = EASE_TURN_RAD / 2;
    if (fabs(angle) <= half_turn)
        return angle;
    if (fabs(angle) <= EASE_TURN_RAD)
        return angle - copysign(EASE_TURN_RAD, angle);
    /* Let libm reduce large arguments rather than dividing by a rounded turn. */
    return atan2(sin(angle), cos(angle));
}

static spring_step_t spring_step(ease_spring_tuning_t tuning, double dt_s)
{
    double ratio = tuning.damping_ratio;
    if (!(dt_s > 0 && tuning.frequency_hz > 0 && ratio >= 0))
        return (spring_step_t){ .xx = 1, .vv = 1 };

    /* x'' + 2 ratio omega x' + omega^2 x = 0. Double intermediates keep
     * products finite even when a long frame underflows the decay to zero. */
    double omega = EASE_TURN_RAD * tuning.frequency_hz;
    spring_step_t step;
    if (ratio < 1)
        step = spring_underdamped(tuning, omega, dt_s);
    else if (ratio > 1)
        step = spring_overdamped(tuning, omega, dt_s);
    else
        step = spring_critical(omega, dt_s);

    /* Near rest, 1 - xx can lose every bit. The first two nonzero Taylor terms
     * have relative error below float precision when both products are small. */
    const double small = 1e-4, half = 0.5, third = 1.0 / 3.0;
    double x = omega * dt_s, y = ratio * omega * dt_s;
    if (x < small && y < small)
        step.approach = x * x * (half - third * y);
    return step;
}

static spring_step_t spring_underdamped(ease_spring_tuning_t tuning, double omega, double dt_s)
{
    const double half = 0.5, quarter = 0.25;
    double ratio = tuning.damping_ratio;
    double decay = ratio * omega;
    double envelope = exp(-decay * dt_s);
    double factor = sqrt(1 - ratio * ratio);
    double turns = tuning.frequency_hz * dt_s;
    double phase = turns * factor;
    /* Float inputs give an exact turn count in double. For long, lightly
     * damped steps reduce it first, then subtract the small frequency shift
     * using 1 - factor = ratio^2 / (1 + factor). */
    if (turns >= half && ratio < half)
        phase = remainder(turns, 1) - turns * ratio * ratio / (1 + factor);
    double angle = EASE_TURN_RAD * phase;
    double c = fabs(phase) == quarter ? 0 : envelope * cos(angle);
    double s = fabs(phase) == half ? 0 : envelope * sin(angle) / (omega * factor);
    double xx = c + decay * s;
    return (spring_step_t){
        .xx = xx, .xv = s, .vx = -omega * omega * s, .vv = c - decay * s,
        .approach = 1 - xx
    };
}

static spring_step_t spring_critical(double omega, double dt_s)
{
    double envelope = exp(-omega * dt_s);
    double s = envelope * dt_s;
    double xx = envelope + omega * s;
    return (spring_step_t){
        .xx = xx, .xv = s, .vx = -omega * omega * s, .vv = envelope - omega * s,
        .approach = 1 - xx
    };
}

static spring_step_t spring_overdamped(ease_spring_tuning_t tuning, double omega, double dt_s)
{
    /* Avoid subtracting nearly equal roots at high damping and avoid
     * growing hyperbolic terms multiplied by a vanishing exponential. */
    double ratio = tuning.damping_ratio;
    double factor = ratio + sqrt(ratio * ratio - 1);
    double slow = omega / factor;
    double fast = omega * factor;
    double tail = exp(-slow * dt_s);
    double s = -tail * expm1(-(fast - slow) * dt_s) / (fast - slow);
    return (spring_step_t){
        .xx = tail + slow * s, .xv = s,
        .vx = -omega * omega * s, .vv = exp(-fast * dt_s) - slow * s,
        .approach = -expm1(-slow * dt_s) - slow * s
    };
}

static ease_spring_t spring_axis(spring_step_t step, float value, float velocity, float target)
{
    double offset = (double)value - target;
    return (ease_spring_t){
        .value = (float)(step.xx * value + step.approach * target + step.xv * velocity),
        .velocity = (float)(step.vx * offset + step.vv * velocity)
    };
}
