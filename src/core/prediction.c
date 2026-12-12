/* Fixed-size local prediction history and ordered server input buffering. */
#include <assert.h>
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
/* Read or write a little-endian pair at a byte address. */
static uint16_t read_pair(const uint8_t *p);
static void write_pair(uint8_t *p, uint16_t value);
/* Interpret a two's complement pair without a narrowing signed conversion. */
static int16_t read_signed(const uint8_t *p);
/* Locate the input an age in ticks before the latest pending input. */
static const prediction_command_t *pending(const prediction_t *client, unsigned age);
/* Measure the nonzero prefix needed by count pending inputs of a borrowed live client. */
static unsigned prediction_user_width(const prediction_t *client, unsigned count);
/* Ignore trailing zeros in the required borrowed user bytes down to the running width. */
static unsigned prediction_trim_tail(const uint8_t *user, unsigned width);
/* Write a command to borrowed space for one complete record. Both pointers are required. */
static void prediction_write_record(uint8_t *record, const prediction_command_t *command,
                                    unsigned width);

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
    buffer->synthesized = !buffer->present[index];
    if (!buffer->synthesized) {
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

enum {
    BYTE_BITS = 8, WORD_BITS = 16, TICK_SPACE = 65536,
    COUNT = 2, WIDTH = 3, STRAFE = 2, YAW = 4, PITCH = 6, BUTTON_LO = 8, BUTTON_HI = 10,
    USER = PREDICTION_COMMAND_BYTES - PREDICTION_USER_BYTES
};

static uint16_t read_pair(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << BYTE_BITS));
}

static void write_pair(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> BYTE_BITS);
}

static int16_t read_signed(const uint8_t *p)
{
    int32_t value = read_pair(p);
    return (int16_t)(value < HALF_RANGE ? value : value - TICK_SPACE);
}

static const prediction_command_t *pending(const prediction_t *client, unsigned age)
{
    uint16_t tick = (uint16_t)(client->latest - age);
    return &client->entries[tick % PREDICTION_WINDOW].command;
}

prediction_status_t prediction_pack(const prediction_t *client, prediction_output_t output,
                                    size_t *size, unsigned limit)
{
    if (!client || !client->config.step || !output.bytes || !size || !limit)
        return PREDICTION_INVALID;
    const unsigned available = distance(client->acknowledged, client->latest);
    if (!available) {
        *size = 0;
        return PREDICTION_OK;
    }
    const unsigned count = available < limit ? available : limit;
    const unsigned width = prediction_user_width(client, count);
    const size_t stride = USER + width;
    const size_t bytes = PREDICTION_HEADER_BYTES + count * stride;
    if (bytes > output.capacity)
        return PREDICTION_FULL;

    write_pair(output.bytes, client->latest);
    output.bytes[COUNT] = (uint8_t)count;
    output.bytes[WIDTH] = (uint8_t)width;
    uint8_t *record = output.bytes + PREDICTION_HEADER_BYTES;
    for (unsigned i = 0; i < count; ++i) {
        prediction_write_record(record, pending(client, i), width);
        record += stride;
    }
    *size = bytes;
    return PREDICTION_OK;
}

static unsigned prediction_user_width(const prediction_t *client, unsigned count)
{
    assert(client);
    assert(count && count < PREDICTION_WINDOW);
    unsigned width = 0;
    for (unsigned i = 0; i < count && width < PREDICTION_USER_BYTES; ++i) {
        const prediction_command_t *command = pending(client, i);
        width = prediction_trim_tail(command->user, width);
    }
    return width;
}

static unsigned prediction_trim_tail(const uint8_t *user, unsigned width)
{
    assert(user);
    assert(width < PREDICTION_USER_BYTES);
    unsigned end = PREDICTION_USER_BYTES;
    /* Skip zero tails a word at a time, independent of alignment and byte order. */
    while (end >= width + sizeof(uint64_t)) {
        uint64_t tail = 0;
        memcpy(&tail, user + end - sizeof(tail), sizeof(tail));
        if (tail)
            break;
        end -= (unsigned)sizeof(tail);
    }
    while (end > width && !user[end - 1]) {
        --end;
    }
    return end;
}

static void prediction_write_record(uint8_t *record, const prediction_command_t *command,
                                    unsigned width)
{
    assert(record && command);
    assert(width <= PREDICTION_USER_BYTES);
    write_pair(record, (uint16_t)command->forward);
    write_pair(record + STRAFE, (uint16_t)command->strafe);
    write_pair(record + YAW, (uint16_t)command->yaw);
    write_pair(record + PITCH, (uint16_t)command->pitch);
    write_pair(record + BUTTON_LO, (uint16_t)command->buttons);
    write_pair(record + BUTTON_HI, (uint16_t)(command->buttons >> WORD_BITS));
    memcpy(record + USER, command->user, width);
}

prediction_status_t prediction_buffer_receive(prediction_buffer_t *buffer,
                                              const uint8_t *src, size_t size)
{
    if (!buffer || !src || size < PREDICTION_HEADER_BYTES)
        return PREDICTION_INVALID;
    unsigned n = src[COUNT], width = src[WIDTH];
    size_t stride = USER + width;
    if (!n || n >= PREDICTION_WINDOW || width > PREDICTION_USER_BYTES ||
        size != PREDICTION_HEADER_BYTES + n * stride)
        return PREDICTION_INVALID;
    uint16_t newest = read_pair(src);
    unsigned gap = distance(buffer->last, newest);
    if (!gap || gap >= HALF_RANGE)
        return PREDICTION_STALE;
    if (gap > PREDICTION_WINDOW)
        return PREDICTION_FUTURE;
    const uint8_t *p = src + PREDICTION_HEADER_BYTES;
    prediction_status_t status = PREDICTION_STALE;
    for (unsigned i = 0; i < n && i < gap; ++i, p += stride) {
        /* The validated window maps each candidate tick to a distinct slot. */
        uint16_t tick = (uint16_t)(newest - i);
        size_t index = tick % PREDICTION_WINDOW;
        if (buffer->present[index])
            continue;
        prediction_command_t *cmd = &buffer->queue[index];
        cmd->tick = tick;
        cmd->forward = axis(read_signed(p));
        cmd->strafe = axis(read_signed(p + STRAFE));
        cmd->yaw = read_signed(p + YAW);
        cmd->pitch = read_signed(p + PITCH);
        cmd->buttons = read_pair(p + BUTTON_LO) | ((uint32_t)read_pair(p + BUTTON_HI) << WORD_BITS);
        memset(cmd->user, 0, sizeof(cmd->user));
        if (width)
            memcpy(cmd->user, p + USER, width);
        buffer->present[index] = true;
        status = PREDICTION_OK;
    }
    return status;
}

prediction_status_t prediction_sample(prediction_stats_t *stats, const prediction_t *client,
                                      const prediction_buffer_t *server, double elapsed_s)
{
    if (!stats || (!client && !server) || !isfinite(elapsed_s) || elapsed_s <= 0)
        return PREDICTION_INVALID;
    /* Server-only reads must not discard the client's last sampled totals. */
    uint64_t corrections = client ? client->corrections : stats->corrections;
    double total = client ? client->total_error : stats->total_error;
    if (!isfinite(total) || corrections < stats->corrections || total < stats->total_error)
        return PREDICTION_INVALID;
    double count = (double)(corrections - stats->corrections);
    double rate = count / elapsed_s;
    if (!isfinite(rate))
        return PREDICTION_INVALID;
    stats->mean_error = count > 0 ? (total - stats->total_error) / count : 0;
    stats->corrections_per_s = rate;
    stats->corrections = corrections;
    stats->total_error = total;
    stats->repeats = server ? server->repeats : 0;
    stats->has_client = client != NULL;
    stats->has_server = server != NULL;
    return PREDICTION_OK;
}
