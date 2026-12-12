/* Fixed-size local prediction history and ordered server input buffering. */
#include <math.h>
#include <string.h>

#include "nn3d/prediction.h"

enum { HALF_RANGE = 32768 };
_Static_assert(UINT16_MAX % PREDICTION_WINDOW == PREDICTION_WINDOW - 1,
               "The ring must divide the tick space");
_Static_assert((unsigned)PREDICTION_WINDOW < HALF_RANGE, "Unambiguous pending ticks required");

/* Return forward distance modulo the tick space. */
static unsigned distance(uint16_t from, uint16_t to);
/* Clamp an untrusted signed axis before either side simulates it. */
static int32_t axis(int32_t value);
/* Run one retained input and refresh its resulting state. */
static void simulate(prediction_t *client, prediction_entry_t *entry);

static unsigned distance(uint16_t from, uint16_t to)
{
    return (uint16_t)(to - from);
}

static int32_t axis(int32_t value)
{
    if (value > PREDICTION_AXIS_MAX)
        return PREDICTION_AXIS_MAX;
    if (value < -PREDICTION_AXIS_MAX)
        return -PREDICTION_AXIS_MAX;
    return value;
}

static void simulate(prediction_t *client, prediction_entry_t *entry)
{
    const prediction_config_t *config = &client->config;
    config->step(config->state, &entry->command, config->context);
    memcpy(entry->state, config->state, config->bytes);
}

prediction_status_t prediction_init(prediction_t *client, const prediction_config_t *config,
                                    uint16_t last_tick)
{
    if (!client || !config || !config->state || !config->bytes ||
        config->bytes > PREDICTION_STATE_BYTES || !config->step || !config->error ||
        !isfinite(config->threshold) || config->threshold < 0)
        return PREDICTION_INVALID;
    prediction_config_t copy = *config;
    *client = (prediction_t){.config = copy, .latest = last_tick, .acknowledged = last_tick};
    memcpy(client->entries[last_tick % PREDICTION_WINDOW].state, copy.state, copy.bytes);
    return PREDICTION_OK;
}

prediction_status_t prediction_push(prediction_t *client, prediction_command_t command)
{
    if (!client || !client->config.step)
        return PREDICTION_INVALID;
    unsigned gap = distance(client->latest, command.tick);
    if (!gap || gap >= HALF_RANGE)
        return PREDICTION_STALE;
    if (gap > 1)
        return PREDICTION_FUTURE;
    if (distance(client->acknowledged, command.tick) >= PREDICTION_WINDOW)
        return PREDICTION_FULL;

    command.forward = axis(command.forward);
    command.strafe = axis(command.strafe);
    prediction_entry_t *entry = &client->entries[command.tick % PREDICTION_WINDOW];
    entry->command = command;
    simulate(client, entry);
    client->latest = command.tick;
    return PREDICTION_OK;
}

size_t prediction_recent(const prediction_t *client, prediction_command_t *out, size_t capacity)
{
    if (!client || !out)
        return 0;
    size_t n = distance(client->acknowledged, client->latest);
    if (n > capacity)
        n = capacity;
    for (size_t i = 0; i < n; ++i) {
        uint16_t tick = (uint16_t)(client->latest - i);
        out[i] = client->entries[tick % PREDICTION_WINDOW].command;
    }
    return n;
}

prediction_status_t prediction_reconcile(prediction_t *client, uint16_t snapshot, uint16_t ack,
                                         const void *authority)
{
    if (!client || !client->config.error || !authority)
        return PREDICTION_INVALID;
    unsigned age = distance(client->snapshot, snapshot);
    unsigned accepted = distance(client->acknowledged, ack);
    if ((client->has_snapshot && (!age || age >= HALF_RANGE)) || accepted >= HALF_RANGE)
        return PREDICTION_STALE;
    if (accepted > distance(client->acknowledged, client->latest))
        return PREDICTION_FUTURE;

    const prediction_config_t *config = &client->config;
    uint8_t *saved = client->entries[ack % PREDICTION_WINDOW].state;
    double error = config->error(saved, authority, config->context);
    if (!isfinite(error) || error < 0)
        return PREDICTION_INVALID;
    if (error > config->threshold) {
        memcpy(saved, authority, config->bytes);
        memcpy(config->state, authority, config->bytes);
        client->corrections++;
        client->total_error += error;
        uint16_t tick = ack;
        while (tick != client->latest) {
            tick++;
            simulate(client, &client->entries[tick % PREDICTION_WINDOW]);
            client->replayed++;
        }
    }
    client->acknowledged = ack;
    client->has_snapshot = true;
    client->snapshot = snapshot;
    return PREDICTION_OK;
}

prediction_status_t prediction_buffer_init(prediction_buffer_t *buffer, uint16_t last_tick,
                                           unsigned hold)
{
    if (!buffer || hold > PREDICTION_WINDOW)
        return PREDICTION_INVALID;
    *buffer = (prediction_buffer_t){.last = last_tick, .hold = hold};
    return PREDICTION_OK;
}

prediction_status_t prediction_buffer_put(prediction_buffer_t *buffer,
                                          prediction_command_t command)
{
    if (!buffer)
        return PREDICTION_INVALID;
    unsigned gap = distance(buffer->last, command.tick);
    if (!gap || gap >= HALF_RANGE)
        return PREDICTION_STALE;
    if (gap > PREDICTION_WINDOW)
        return PREDICTION_FUTURE;
    size_t index = command.tick % PREDICTION_WINDOW;
    if (buffer->present[index])
        return PREDICTION_STALE;
    command.forward = axis(command.forward);
    command.strafe = axis(command.strafe);
    buffer->queue[index] = command;
    buffer->present[index] = true;
    return PREDICTION_OK;
}

prediction_status_t prediction_buffer_take(prediction_buffer_t *buffer, prediction_command_t *out)
{
    if (!buffer || !out)
        return PREDICTION_INVALID;
    buffer->last++;
    size_t index = buffer->last % PREDICTION_WINDOW;
    if (buffer->present[index]) {
        buffer->previous = buffer->queue[index];
        buffer->present[index] = false;
        buffer->remaining = buffer->hold;
    } else {
        buffer->missing++;
        if (buffer->remaining) {
            buffer->remaining--;
            buffer->repeats++;
        } else {
            buffer->previous = (prediction_command_t){0};
        }
    }
    *out = buffer->previous;
    out->tick = buffer->last;
    return PREDICTION_OK;
}
