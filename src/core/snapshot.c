/* Fixed-layout snapshots. A delta replaces whole slots in one acknowledged state. */
#include <math.h>
#include <stdbool.h>
#include <string.h>

#include "nn3d/snapshot.h"

/* All multibyte header fields are little-endian. A full frame carries no change bitmap. */
enum {
    SNAP_FULL = 0,
    SNAP_DELTA = 1,
    SNAP_KIND = 0,
    SNAP_STRIDE = 1,
    SNAP_TYPE = 2,
    SNAP_COUNT = 4,
    SNAP_TICK = 6,
    SNAP_BASE = 10,
    SNAP_BYTE_BITS = 8,
    SNAP_HALF_BITS = 16
};

/* Read unaligned wire fields without relying on the host byte order. */
static uint16_t snapshot_read16(const uint8_t *src);
/* Read a tick from the validated header. */
static uint32_t snapshot_read32(const uint8_t *src);
/* Store the low-order byte first. */
static void snapshot_write16(uint8_t *dst, uint16_t value);
/* Store a tick as two little-endian halves. */
static void snapshot_write32(uint8_t *dst, uint32_t value);
/* Reject duplicates, older ticks and exactly half a wrap. */
static bool snapshot_forward(const snapshot_t *history, uint32_t tick);
/* Locate the caller-owned slot for a tick, irrespective of whether it is populated. */
static uint8_t *snapshot_slot(const snapshot_t *history, uint32_t tick);
/* Resolve only an actually retained tick strictly before the frame and inside its window. */
static const uint8_t *snapshot_base(const snapshot_t *history, uint32_t tick, uint32_t base);
/* Mark the completed slot valid and invalidate skipped or expired ticks. */
static void snapshot_commit(snapshot_t *history, uint32_t tick);
/* Return the bitmap size rounded up to whole bytes. */
static size_t snapshot_mask_bytes(snapshot_layout_t layout);
/* Write changed slots in ascending order, setting one low-bit-first flag per replacement. */
static void snapshot_delta(snapshot_layout_t layout, uint8_t *mask,
                           const uint8_t *base, const uint8_t *state);
/* Check the complete replacement list and all unused bits before touching the output slot. */
static bool snapshot_check_delta(snapshot_layout_t layout, const uint8_t *mask, size_t size);

size_t snapshot_storage_bytes(snapshot_layout_t layout)
{
    if (layout.stride == 0 || layout.count == 0 ||
        layout.count > SIZE_MAX / SNAPSHOT_HISTORY / layout.stride)
        return 0;
    return (size_t)layout.count * layout.stride * SNAPSHOT_HISTORY;
}

snapshot_status_t snapshot_init(snapshot_t *history, snapshot_layout_t layout,
                                uint8_t *storage, size_t capacity)
{
    size_t needed = snapshot_storage_bytes(layout);
    if (history == NULL || storage == NULL || needed == 0)
        return SNAPSHOT_ERR_ARG;
    if (capacity < needed)
        return SNAPSHOT_ERR_SPACE;
    *history = (snapshot_t){.layout = layout, .storage = storage,
                            .state_bytes = needed / SNAPSHOT_HISTORY};
    return SNAPSHOT_OK;
}

const uint8_t *snapshot_latest(const snapshot_t *history, uint32_t *out_tick)
{
    if (history == NULL || history->present == 0)
        return NULL;
    if (out_tick != NULL)
        *out_tick = history->latest;
    return snapshot_slot(history, history->latest);
}

snapshot_status_t snapshot_encode(snapshot_t *history, uint32_t tick, const uint32_t *ack,
                                  const uint8_t *state, size_t state_bytes,
                                  uint8_t *out, size_t capacity, size_t *out_size)
{
    if (history == NULL || history->storage == NULL || state == NULL || out == NULL ||
        out_size == NULL || state_bytes != history->state_bytes)
        return SNAPSHOT_ERR_ARG;
    if (!snapshot_forward(history, tick))
        return SNAPSHOT_ERR_ORDER;
    snapshot_layout_t layout = history->layout;
    const uint8_t *base = ack == NULL ? NULL : snapshot_base(history, tick, *ack);
    size_t body = state_bytes;
    if (base != NULL) {
        size_t delta = snapshot_mask_bytes(layout);
        for (size_t i = 0; i < state_bytes && delta < body; i += layout.stride) {
            if (memcmp(base + i, state + i, layout.stride) != 0)
                delta += layout.stride;
        }
        if (delta < body)
            body = delta;
        else
            base = NULL;
    }
    if (capacity < SNAPSHOT_HEADER_BYTES + body)
        return SNAPSHOT_ERR_SPACE;
    out[SNAP_KIND] = base == NULL ? SNAP_FULL : SNAP_DELTA;
    out[SNAP_STRIDE] = layout.stride;
    snapshot_write16(out + SNAP_TYPE, layout.type);
    snapshot_write16(out + SNAP_COUNT, layout.count);
    snapshot_write32(out + SNAP_TICK, tick);
    snapshot_write32(out + SNAP_BASE, base == NULL ? 0 : *ack);
    if (base == NULL)
        memcpy(out + SNAPSHOT_HEADER_BYTES, state, body);
    else
        snapshot_delta(layout, out + SNAPSHOT_HEADER_BYTES, base, state);
    memcpy(snapshot_slot(history, tick), state, state_bytes);
    snapshot_commit(history, tick);
    *out_size = SNAPSHOT_HEADER_BYTES + body;
    return SNAPSHOT_OK;
}

snapshot_status_t snapshot_decode(snapshot_t *history, const uint8_t *data, size_t size)
{
    return snapshot_decode_checked(history, data, size, NULL, 0, NULL, NULL);
}

snapshot_status_t snapshot_decode_checked(snapshot_t *history, const uint8_t *data, size_t size,
                                          uint8_t *scratch, size_t capacity,
                                          snapshot_check_t check, void *context)
{
    if (history == NULL || history->storage == NULL || data == NULL)
        return SNAPSHOT_ERR_ARG;
    if (check != NULL && scratch == NULL)
        return SNAPSHOT_ERR_ARG;
    if (check != NULL && capacity < history->state_bytes)
        return SNAPSHOT_ERR_SPACE;
    snapshot_layout_t layout = history->layout;
    if (size < SNAPSHOT_HEADER_BYTES || data[SNAP_KIND] > SNAP_DELTA ||
        data[SNAP_STRIDE] != layout.stride || snapshot_read16(data + SNAP_TYPE) != layout.type ||
        snapshot_read16(data + SNAP_COUNT) != layout.count)
        return SNAPSHOT_ERR_FORMAT;
    uint32_t tick = snapshot_read32(data + SNAP_TICK);
    uint32_t prior = snapshot_read32(data + SNAP_BASE);
    if (!snapshot_forward(history, tick))
        return SNAPSHOT_ERR_ORDER;
    const uint8_t *body = data + SNAPSHOT_HEADER_BYTES;
    size_t length = size - SNAPSHOT_HEADER_BYTES;
    uint8_t *dst = check == NULL ? snapshot_slot(history, tick) : scratch;
    if (data[SNAP_KIND] == SNAP_FULL) {
        if (prior != 0 || length != history->state_bytes)
            return SNAPSHOT_ERR_FORMAT;
        memcpy(dst, body, length);
    } else {
        if (length >= history->state_bytes || !snapshot_check_delta(layout, body, length))
            return SNAPSHOT_ERR_FORMAT;
        const uint8_t *base = snapshot_base(history, tick, prior);
        if (base == NULL)
            return SNAPSHOT_ERR_BASE;
        const uint8_t *next = body + snapshot_mask_bytes(layout);
        for (size_t i = 0; i < layout.count; i++) {
            bool changed = (body[i / SNAP_BYTE_BITS] & (1u << (i % SNAP_BYTE_BITS))) != 0;
            size_t offset = i * layout.stride;
            memcpy(dst + offset, changed ? next : base + offset, layout.stride);
            if (changed)
                next += layout.stride;
        }
    }
    if (check != NULL) {
        if (!check(dst, layout, context))
            return SNAPSHOT_ERR_FORMAT;
        memcpy(snapshot_slot(history, tick), dst, history->state_bytes);
    }
    snapshot_commit(history, tick);
    return SNAPSHOT_OK;
}

static uint16_t snapshot_read16(const uint8_t *src)
{
    return (uint16_t)(src[0] | (uint16_t)src[1] << SNAP_BYTE_BITS);
}

static uint32_t snapshot_read32(const uint8_t *src)
{
    return snapshot_read16(src) | ((uint32_t)snapshot_read16(src + sizeof(uint16_t))
                                   << SNAP_HALF_BITS);
}

static void snapshot_write16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> SNAP_BYTE_BITS);
}

static void snapshot_write32(uint8_t *dst, uint32_t value)
{
    snapshot_write16(dst, (uint16_t)value);
    snapshot_write16(dst + sizeof(uint16_t), (uint16_t)(value >> SNAP_HALF_BITS));
}

static bool snapshot_forward(const snapshot_t *history, uint32_t tick)
{
    uint32_t distance = tick - history->latest;
    return history->present == 0 || (distance != 0 && distance <= INT32_MAX);
}

static uint8_t *snapshot_slot(const snapshot_t *history, uint32_t tick)
{
    return history->storage + (tick % SNAPSHOT_HISTORY) * history->state_bytes;
}

static const uint8_t *snapshot_base(const snapshot_t *history, uint32_t tick, uint32_t base)
{
    uint32_t age = tick - base;
    uint32_t index = history->latest - base;
    if (age == 0 || age >= SNAPSHOT_HISTORY || index >= SNAPSHOT_HISTORY ||
        (history->present & (UINT32_C(1) << index)) == 0)
        return NULL;
    return snapshot_slot(history, base);
}

static void snapshot_commit(snapshot_t *history, uint32_t tick)
{
    uint32_t shift = tick - history->latest;
    history->present = shift < SNAPSHOT_HISTORY ? history->present << shift : 0;
    history->present |= 1;
    history->latest = tick;
}

static size_t snapshot_mask_bytes(snapshot_layout_t layout)
{
    return ((size_t)layout.count + SNAP_BYTE_BITS - 1) / SNAP_BYTE_BITS;
}

static void snapshot_delta(snapshot_layout_t layout, uint8_t *mask,
                           const uint8_t *base, const uint8_t *state)
{
    size_t bytes = snapshot_mask_bytes(layout);
    memset(mask, 0, bytes);
    uint8_t *next = mask + bytes;
    for (size_t i = 0; i < layout.count; i++) {
        size_t offset = i * layout.stride;
        if (memcmp(base + offset, state + offset, layout.stride) == 0)
            continue;
        mask[i / SNAP_BYTE_BITS] |= (uint8_t)(1u << (i % SNAP_BYTE_BITS));
        memcpy(next, state + offset, layout.stride);
        next += layout.stride;
    }
}

static bool snapshot_check_delta(snapshot_layout_t layout, const uint8_t *mask, size_t size)
{
    size_t bytes = snapshot_mask_bytes(layout);
    if (size < bytes)
        return false;
    unsigned tail = layout.count % SNAP_BYTE_BITS;
    if (tail != 0 && (mask[bytes - 1] >> tail) != 0)
        return false;
    size_t expected = bytes;
    for (size_t i = 0; i < layout.count; i++) {
        if ((mask[i / SNAP_BYTE_BITS] & (1u << (i % SNAP_BYTE_BITS))) != 0)
            expected += layout.stride;
    }
    return expected == size;
}

bool snapshot_count(snapshot_stats_t *stats, bool sending, const uint8_t *frame, size_t bytes,
                    size_t buffer_depth)
{
    if (stats == NULL || frame == NULL || bytes < SNAPSHOT_HEADER_BYTES ||
        frame[SNAP_KIND] > SNAP_DELTA)
        return false;
    uint64_t *total = sending ? &stats->sent : &stats->received;
    if (bytes > UINT64_MAX - *total)
        return false;
    *total += bytes;
    stats->last_bytes = bytes;
    stats->buffer_depth = buffer_depth;
    stats->baseline_age = frame[SNAP_KIND] == SNAP_FULL ? 0 :
        snapshot_read32(frame + SNAP_TICK) - snapshot_read32(frame + SNAP_BASE);
    return true;
}

bool snapshot_rates(snapshot_stats_t *stats, double seconds)
{
    if (stats == NULL || !isfinite(seconds) || seconds <= 0)
        return false;
    double sent = (double)stats->sent / seconds;
    double received = (double)stats->received / seconds;
    if (!isfinite(sent) || !isfinite(received))
        return false;
    stats->sent_per_second = sent;
    stats->received_per_second = received;
    stats->sent = stats->received = 0;
    return true;
}
