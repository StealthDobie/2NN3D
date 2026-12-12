#ifndef NN_PREDICTION_H
#define NN_PREDICTION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    PREDICTION_WINDOW = 64,
    PREDICTION_STATE_BYTES = 256,
    PREDICTION_USER_BYTES = 16,
    PREDICTION_AXIS_MAX = 32767,
    PREDICTION_HEADER_BYTES = 4,
    PREDICTION_COMMAND_BYTES = 12 + PREDICTION_USER_BYTES
};

typedef enum {
    PREDICTION_OK = 0,
    PREDICTION_INVALID,
    PREDICTION_STALE,
    PREDICTION_FUTURE,
    PREDICTION_FULL
} prediction_status_t;

/* Local representation only. Serialize fields explicitly for the wire. Axes are
 * signed fixed point. Buttons are held state. The game validates buttons, look
 * units and extra payload. Put one-shot presses in user and gate them on receipt. */
typedef struct {
    uint16_t tick;
    int32_t forward, strafe;
    int16_t yaw, pitch;
    uint32_t buttons;
    uint8_t user[PREDICTION_USER_BYTES];
} prediction_command_t;

/* One deterministic fixed step. Mutate only state. Keep one-shot effects and local
 * pauses in presentation, since a correction can invoke this callback again. */
typedef void (*prediction_step_fn)(void *state, const prediction_command_t *command,
                                   const void *context);
/* The saved bytes need not be aligned. Use memcpy into a local typed value.
 * Return a finite nonnegative distance in the same units as threshold. */
typedef double (*prediction_error_fn)(const uint8_t *saved, const void *authority,
                                      const void *context);

typedef struct {
    void *state;
    size_t bytes;
    const void *context;
    prediction_step_fn step;
    prediction_error_fn error;
    double threshold;
} prediction_config_t;

typedef struct {
    prediction_command_t command;
    uint8_t state[PREDICTION_STATE_BYTES];
} prediction_entry_t;

/* One ring slot retains the acknowledged state. The rest hold pending inputs. */
typedef struct {
    prediction_config_t config;
    prediction_entry_t entries[PREDICTION_WINDOW];
    uint16_t latest, acknowledged, snapshot;
    bool has_snapshot;
    uint64_t corrections, replayed;
    double total_error;
} prediction_t;

/* Initialize or resync from a complete, byte-copyable game state after last_tick.
 * State and context remain caller-owned and separate from this object. No teardown.
 * Keep sequence spans below half the uint16_t range. */
prediction_status_t prediction_init(prediction_t *client, const prediction_config_t *config,
                                    uint16_t last_tick);

/* Apply exactly the next input now. FULL leaves everything intact. Wait for an
 * acknowledgment or resync from an authoritative state before advancing further. */
prediction_status_t prediction_push(prediction_t *client, prediction_command_t command);

/* Copy up to capacity pending commands, newest first, for redundant delivery. */
size_t prediction_recent(const prediction_t *client, prediction_command_t *out, size_t capacity);

/* Compare at ack, the last input tick simulated by the server. A newer server
 * snapshot can carry the same ack. Above threshold, replace that state and replay
 * every pending input. Authority must not alias the prediction object or live state. */
prediction_status_t prediction_reconcile(prediction_t *client, uint16_t snapshot, uint16_t ack,
                                         const void *authority);

typedef struct {
    prediction_command_t queue[PREDICTION_WINDOW], previous;
    bool present[PREDICTION_WINDOW];
    uint16_t last;
    bool synthesized; /* The last take returned a repeated or neutral command. */
    unsigned hold, remaining;
    uint64_t repeats, missing;
} prediction_buffer_t;

/* Initialize a server-side input buffer per player. Hold is in fixed steps. */
prediction_status_t prediction_buffer_init(prediction_buffer_t *buffer, uint16_t last_tick,
                                           unsigned hold);

/* Cache one of the next PREDICTION_WINDOW inputs. First arrival wins. */
prediction_status_t prediction_buffer_put(prediction_buffer_t *buffer,
                                          prediction_command_t command);

/* Consume the next tick after a game-chosen startup delay. A missing input uses
 * the previous command for at most hold ticks, then zeroes. Acknowledge out->tick,
 * including synthesized ticks. Late inputs for them are stale. After a successful
 * take, apply one-shot fields only when !buffer->synthesized. Repeated commands
 * preserve every payload byte. Clear relative deltas, including yaw or pitch
 * when used as deltas, before applying a repeated command. */
prediction_status_t prediction_buffer_take(prediction_buffer_t *buffer, prediction_command_t *out);

/* Borrow capacity writable bytes for one call. Do not overlap client or size. */
typedef struct {
    uint8_t *bytes;
    size_t capacity;
} prediction_output_t;

/* Encode up to limit pending inputs, newest first. No padding or position data.
 * The little-endian header holds newest tick (u16), count (u8) and user width (u8).
 * Each record holds signed 16-bit axes, yaw and pitch, u32 buttons, then that
 * many user bytes. Omitted trailing bytes are zero. The caller frames the packet.
 * Require an initialized client, nonnull output.bytes and size, and a nonzero limit.
 * No pending input returns OK with size zero. INVALID or FULL preserves both outputs. */
prediction_status_t prediction_pack(const prediction_t *client, prediction_output_t output,
                                    size_t *size, unsigned limit);

/* Validate the complete datagram before queuing anything. The newest tick must
 * be in the next window. Old and duplicate records are ignored. STALE means no
 * new tick was queued. Validate game-defined fields before applying an input. */
prediction_status_t prediction_buffer_receive(prediction_buffer_t *buffer,
                                              const uint8_t *src, size_t size);

typedef struct {
    double corrections_per_s, mean_error;
    uint64_t corrections, repeats;
    double total_error;
    bool has_client, has_server;
} prediction_stats_t;

/* Zero the sample at session start or after resync. The rate and mean describe
 * corrections since the previous client sample. Pass the elapsed seconds since
 * that sample when resuming. Repeats are the server's running total.
 * Pass NULL for an absent side. Availability distinguishes missing data from zero.
 * No clock is read. An invalid interval leaves the previous sample intact. */
prediction_status_t prediction_sample(prediction_stats_t *stats, const prediction_t *client,
                                      const prediction_buffer_t *server, double elapsed_s);

#endif
