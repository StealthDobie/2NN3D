/* Fixed-width directional fields and per-peer wire accounting over caller-supplied time. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/packet_codec.h"

enum {
    BYTE_BITS = 8,
    AXIS_BITS = 10,
    AXIS_MAX = (1 << (AXIS_BITS - 1)) - 1,
    AXIS_MASK = (1 << AXIS_BITS) - 1,
    INDEX_BITS = 2,
    COMPONENTS = 4,
    W_INDEX = 3,
    Z_INDEX = 2,
    QUAT_SCALE_SQ = 2 * AXIS_MAX * AXIS_MAX,
    HALF_STEP_SCALE = 2,
    HALF_STEP_LIMIT = HALF_STEP_SCALE * HALF_STEP_SCALE * QUAT_SCALE_SQ
};
static const double UNIT_TOLERANCE = 0.0001;

_Static_assert(PACKET_UNIT_VECTOR_BITS == 2 * AXIS_BITS, "Two axes form one direction");
_Static_assert(PACKET_QUATERNION_BITS == INDEX_BITS + (COMPONENTS - 1) * AXIS_BITS,
               "Index and three axes form one quaternion");
_Static_assert(PACKET_BUDGET_ITEMS <= sizeof(uint64_t) * BYTE_BITS, "Selection mask too small");

/* A zero component lies on the positive side of an octahedron seam. */
static double codec_sign(double value);
/* Fold the hemisphere opposite +Z onto the four corners of a square. */
static bool codec_direction(vec3_t unit, uint32_t *word);
/* Reject reserved codes and duplicate edge representations, then recover a unit direction. */
static bool codec_unfold(uint32_t word, vec3_t *unit);
/* Pack in X,Y,Z,W order after making the component with greatest magnitude positive. */
static bool codec_rotation(quat_t unit, uint32_t *word);
/* Check whether any point in the three quantization bins can have this omitted component. */
static bool codec_restore(uint32_t word, quat_t *unit);
/* Subtract only expired charges, without changing the ledger during planning. */
static bool budget_current(const packet_budget_t *budget, uint64_t now_ms, uint32_t *used);
/* Arrange a bounded list by decreasing priority, retaining caller order on ties. */
static void budget_order(uint8_t *order, const packet_cost_t *items, size_t count);

bool packet_unit_vector(packet_stream_t *stream, vec3_t *value)
{
    if (stream == NULL || value == NULL)
        return false;
    packet_stream_t trial = *stream;
    uint32_t word = 0;
    if (trial.mode != PACKET_READ && !codec_direction(*value, &word))
        return false;
    if (!packet_bits(&trial, &word, PACKET_UNIT_VECTOR_BITS))
        return false;
    if (trial.mode == PACKET_READ && !codec_unfold(word, value))
        return false;
    *stream = trial;
    return true;
}

bool packet_quaternion(packet_stream_t *stream, quat_t *value)
{
    if (stream == NULL || value == NULL)
        return false;
    packet_stream_t trial = *stream;
    uint32_t word = 0;
    if (trial.mode != PACKET_READ && !codec_rotation(*value, &word))
        return false;
    if (!packet_bits(&trial, &word, PACKET_QUATERNION_BITS))
        return false;
    if (trial.mode == PACKET_READ && !codec_restore(word, value))
        return false;
    *stream = trial;
    return true;
}

static double codec_sign(double value)
{
    return value < 0 ? -1 : 1;
}

static bool codec_direction(vec3_t unit, uint32_t *word)
{
    double x = unit.x, y = unit.y, z = unit.z;
    double squared = x * x + y * y + z * z;
    if (!isfinite(squared) || fabs(squared - 1) > UNIT_TOLERANCE)
        return false;
    double sum = fabs(x) + fabs(y) + fabs(z);
    double u = x / sum, v = y / sum;
    if (z < 0) {
        u = codec_sign(x) * (1 - fabs(y) / sum);
        v = codec_sign(y) * (1 - fabs(x) / sum);
    }
    int a = (int)round(u * (double)AXIS_MAX);
    int b = (int)round(v * (double)AXIS_MAX);
    /* Rounding onto a boundary erases the other coordinate's sign on unfold. */
    if (abs(a) == AXIS_MAX)
        b = abs(b);
    if (abs(b) == AXIS_MAX)
        a = abs(a);
    *word = (uint32_t)(a + AXIS_MAX) | ((uint32_t)(b + AXIS_MAX) << AXIS_BITS);
    return true;
}

static bool codec_unfold(uint32_t word, vec3_t *unit)
{
    int a = (int)(word & AXIS_MASK) - AXIS_MAX;
    int b = (int)(word >> AXIS_BITS) - AXIS_MAX;
    if (a > AXIS_MAX || b > AXIS_MAX || (abs(a) == AXIS_MAX && b < 0) ||
        (abs(b) == AXIS_MAX && a < 0))
        return false;
    double x = a, y = b, z = AXIS_MAX - abs(a) - abs(b);
    if (z < 0) {
        x = codec_sign(a) * (AXIS_MAX - abs(b));
        y = codec_sign(b) * (AXIS_MAX - abs(a));
    }
    double scale = 1 / sqrt(x * x + y * y + z * z);
    *unit = vec_make((float)(x * scale), (float)(y * scale), (float)(z * scale));
    return true;
}

static bool codec_rotation(quat_t unit, uint32_t *word)
{
    const double q[] = {unit.imaginary.x, unit.imaginary.y, unit.imaginary.z, unit.w};
    unsigned omitted = 0;
    double squared = 0;
    for (unsigned i = 0; i < COMPONENTS; i++) {
        squared += q[i] * q[i];
        if (fabs(q[i]) > fabs(q[omitted]))
            omitted = i;
    }
    if (!isfinite(squared) || fabs(squared - 1) > UNIT_TOLERANCE)
        return false;
    /* The remaining components lie in [-1/sqrt(2), 1/sqrt(2)]. */
    double scale = codec_sign(q[omitted]) * sqrt((double)QUAT_SCALE_SQ / squared);
    *word = omitted;
    unsigned shift = INDEX_BITS;
    for (unsigned i = 0; i < COMPONENTS; i++) {
        if (i == omitted)
            continue;
        int code = (int)round(q[i] * scale) + AXIS_MAX;
        *word |= (uint32_t)code << shift;
        shift += AXIS_BITS;
    }
    return true;
}

static bool codec_restore(uint32_t word, quat_t *unit)
{
    unsigned omitted = word & (COMPONENTS - 1);
    word >>= INDEX_BITS;
    int sum = 0, minimum = 0, largest = 0;
    double scale = 1 / sqrt((double)QUAT_SCALE_SQ);
    float q[COMPONENTS];
    for (unsigned i = 0; i < COMPONENTS; i++) {
        if (i == omitted)
            continue;
        int code = (int)(word & AXIS_MASK) - AXIS_MAX;
        if (code > AXIS_MAX)
            return false;
        word >>= AXIS_BITS;
        q[i] = (float)(code * scale);
        sum += code * code;
        /* Use the inner edge of each bin in half-step units. Testing bin centres alone
         * would reject valid rotations near ties between the two largest components. */
        int inner = code == 0 ? 0 : HALF_STEP_SCALE * abs(code) - 1;
        int lower = inner * inner;
        minimum += lower;
        if (lower > largest)
            largest = lower;
    }
    if (sum >= QUAT_SCALE_SQ || minimum + largest > HALF_STEP_LIMIT)
        return false;
    q[omitted] = (float)(sqrt((double)(QUAT_SCALE_SQ - sum)) * scale);
    *unit = (quat_t){.imaginary = {q[0], q[1], q[Z_INDEX]}, .w = q[W_INDEX]};
    return true;
}

packet_status_t packet_budget_init(packet_budget_t *budget, uint32_t packet_bytes,
                                   uint32_t second_bytes)
{
    if (budget == NULL || packet_bytes == 0 || second_bytes == 0)
        return PACKET_INVALID;
    *budget = (packet_budget_t){.packet_bytes = packet_bytes, .second_bytes = second_bytes};
    return PACKET_OK;
}

static bool budget_current(const packet_budget_t *budget, uint64_t now_ms, uint32_t *used)
{
    if (budget == NULL || budget->packet_bytes == 0 || budget->second_bytes == 0 ||
        now_ms < budget->last_ms)
        return false;
    uint64_t elapsed = now_ms - budget->last_ms;
    *used = 0;
    if (elapsed >= PACKET_BUDGET_MS)
        return true;
    *used = budget->used;
    for (uint64_t ago = 0; ago < elapsed; ago++)
        *used -= budget->spent[(now_ms - ago) % PACKET_BUDGET_MS];
    return *used <= budget->second_bytes;
}

static void budget_order(uint8_t *order, const packet_cost_t *items, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        size_t j = i;
        while (j > 0 && items[order[j - 1]].priority < items[i].priority) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = (uint8_t)i;
    }
}

packet_status_t packet_budget_plan(const packet_budget_t *budget, uint64_t now_ms,
                                   size_t fixed_bits, const packet_cost_t *items,
                                   size_t count, packet_plan_t *out)
{
    uint32_t used;
    if (out == NULL || count > PACKET_BUDGET_ITEMS || (count != 0 && items == NULL) ||
        (count == 0 && fixed_bits == 0) || !budget_current(budget, now_ms, &used))
        return PACKET_INVALID;
    for (size_t i = 0; i < count; i++) {
        if (items[i].bits == 0)
            return PACKET_INVALID;
    }
    uint32_t available = budget->second_bytes - used;
    if (available > budget->packet_bytes)
        available = budget->packet_bytes;
    uint64_t limit = (uint64_t)available * BYTE_BITS;
    if (fixed_bits > limit)
        return PACKET_FULL;
    uint8_t order[PACKET_BUDGET_ITEMS];
    budget_order(order, items, count);
    packet_plan_t plan = {.bits = fixed_bits};
    for (size_t j = 0; j < count; j++) {
        size_t index = order[j];
        size_t cost = items[index].bits;
        if (cost > limit - plan.bits || cost > SIZE_MAX - plan.bits)
            continue;
        plan.selected |= UINT64_C(1) << index;
        plan.bits += cost;
    }
    if (count != 0 && plan.selected == 0)
        return PACKET_FULL;
    plan.bytes = plan.bits / BYTE_BITS + (plan.bits % BYTE_BITS != 0);
    *out = plan;
    return PACKET_OK;
}

packet_status_t packet_budget_charge(packet_budget_t *budget, uint64_t now_ms, size_t bytes)
{
    uint32_t used;
    if (bytes == 0 || !budget_current(budget, now_ms, &used))
        return PACKET_INVALID;
    if (bytes > budget->packet_bytes || bytes > budget->second_bytes - used)
        return PACKET_FULL;
    uint64_t elapsed = now_ms - budget->last_ms;
    if (elapsed >= PACKET_BUDGET_MS) {
        memset(budget->spent, 0, sizeof(budget->spent));
    } else {
        for (uint64_t ago = 0; ago < elapsed; ago++)
            budget->spent[(now_ms - ago) % PACKET_BUDGET_MS] = 0;
    }
    budget->spent[now_ms % PACKET_BUDGET_MS] += (uint32_t)bytes;
    budget->used = used + (uint32_t)bytes;
    budget->last_ms = now_ms;
    return PACKET_OK;
}
