/* Fixed-step tests with a real seeded link and no wall clock or sockets. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/net.h"
#include "nn3d/prediction.h"

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            fprintf(stderr, "prediction:%d: %s\n", __LINE__, #expr);                 \
            exit(EXIT_FAILURE);                                                                    \
        }                                                                                          \
    } while (0)

enum { TICKS = 600, RATE_HZ = 60, SECOND_MS = 1000, REDUNDANCY = 4, LOSS_RATE = 500 };
enum { IMPULSE_AT = 200, IMPULSE_SIZE = 40 };
typedef struct {
    int32_t x, latch;
} state_t;
typedef struct {
    uint16_t tick, ack;
    state_t state;
} reply_t;

static prediction_t client;
static prediction_buffer_t server;
static state_t live;
static const int32_t stride = 3;

/* Simulate a small stateful controller using the supplied integer scale. */
static void step(void *state, const prediction_command_t *command, const void *context);
/* Reject any latch divergence, otherwise measure position error. */
static double error(const uint8_t *saved, const void *authority, const void *context);
/* Set up a fresh client and server at the same tick. */
static void reset(uint16_t tick, double threshold);
/* Produce a deterministic command with axes, buttons and custom data. */
static prediction_command_t command(uint16_t tick);
/* Check replayed states, threshold, rejection and ring capacity. */
static void test_replay(void);
/* Check duplicates, reordering, range limits and bounded repetition. */
static void test_queue(void);
/* Hold movement through loss while applying a one-shot action only once. */
static void test_press(void);
/* Reject invalid output views without changing the destination or reported length. */
static void test_output(void);
/* Check byte order, wrap, bounded decoding and packet length rejection. */
static void test_packet(void);
/* Preserve first arrivals interleaved with missing ticks at every user width. */
static void test_holes(void);
/* Validate the fixed-step path under seeded datagram loss and delay. */
static void test_loop(uint32_t delay, uint32_t loss, bool impulse);

static void step(void *state, const prediction_command_t *cmd, const void *context)
{
    state_t *s = state;
    s->x += *(const int32_t *)context * (cmd->forward / PREDICTION_AXIS_MAX) + s->latch;
    s->latch = cmd->buttons ? (int32_t)cmd->user[0] : 0;
}

static double error(const uint8_t *saved, const void *authority, const void *context)
{
    (void)context;
    state_t old;
    memcpy(&old, saved, sizeof(old));
    const state_t *now = authority;
    return old.latch != now->latch ? 1000.0 : fabs((double)old.x - now->x);
}

static void reset(uint16_t tick, double threshold)
{
    prediction_config_t cfg = {
        .state = &live, .bytes = sizeof(live), .context = &stride,
        .step = step, .error = error, .threshold = threshold
    };
    live = (state_t){0};
    CHECK(prediction_init(&client, &cfg, tick) == PREDICTION_OK);
    CHECK(prediction_buffer_init(&server, tick, 2) == PREDICTION_OK);
}

static prediction_command_t command(uint16_t tick)
{
    return (prediction_command_t){
        .tick = tick, .forward = tick % 3 ? PREDICTION_AXIS_MAX : -PREDICTION_AXIS_MAX,
        .buttons = tick % 2, .user = {2}
    };
}

static void test_replay(void)
{
    reset(0, 1);
    state_t expected[7] = {0};
    for (uint16_t i = 1; i <= 6; ++i) {
        CHECK(prediction_push(&client, command(i)) == PREDICTION_OK);
        expected[i] = live;
    }
    CHECK(prediction_push(&client, command(6)) == PREDICTION_STALE);
    CHECK(prediction_push(&client, command(8)) == PREDICTION_FUTURE);
    state_t small = expected[1];
    small.x++;
    CHECK(prediction_reconcile(&client, 1, 1, &small) == PREDICTION_OK);
    CHECK(!client.corrections && !client.replayed && live.x == expected[6].x);

    /* The server applies an unpredicted impulse and sets the latch at tick two. */
    expected[2].x += 40;
    expected[2].latch = 1;
    CHECK(prediction_reconcile(&client, 2, 2, expected + 2) == PREDICTION_OK);
    CHECK(client.corrections == 1 && client.replayed == 4);
    CHECK(memcmp(client.entries[2].state, expected + 2, sizeof(live)) == 0);
    for (uint16_t i = 3; i <= 6; ++i) {
        expected[i] = expected[i - 1];
        prediction_command_t cmd = command(i);
        step(&expected[i], &cmd, &stride);
        CHECK(memcmp(client.entries[i].state, expected + i, sizeof(live)) == 0);
    }
    CHECK(memcmp(&live, expected + 6, sizeof(live)) == 0);
    CHECK(prediction_reconcile(&client, 2, 3, &small) == PREDICTION_STALE);
    CHECK(prediction_reconcile(&client, 1, 4, &small) == PREDICTION_STALE);
    CHECK(prediction_reconcile(&client, 3, 1, &small) == PREDICTION_STALE);
    CHECK(prediction_reconcile(&client, 3, 7, &small) == PREDICTION_FUTURE);
    CHECK(prediction_reconcile(&client, 3, 5, expected + 5) == PREDICTION_OK);
    CHECK(client.corrections == 1 && client.replayed == 4);
    CHECK(prediction_reconcile(&client, 4, 6, expected + 6) == PREDICTION_OK);
    expected[6].x += 5;
    CHECK(prediction_reconcile(&client, 5, 6, expected + 6) == PREDICTION_OK);
    CHECK(client.corrections == 2 && client.total_error == 1005 && live.x == expected[6].x);

    reset(UINT16_MAX - 1, 0);
    CHECK(prediction_push(&client, command(UINT16_MAX)) == PREDICTION_OK);
    CHECK(prediction_push(&client, command(0)) == PREDICTION_OK);
    prediction_command_t recent[2];
    CHECK(prediction_recent(&client, recent, 2) == 2);
    CHECK(recent[0].tick == 0 && recent[1].tick == UINT16_MAX);
    state_t authority = {.x = 80};
    CHECK(prediction_reconcile(&client, UINT16_MAX, UINT16_MAX, &authority) == PREDICTION_OK);
    CHECK(live.x == 77 && client.replayed == 1);
    authority = live;
    CHECK(prediction_reconcile(&client, 0, 0, &authority) == PREDICTION_OK);
    CHECK(prediction_recent(&client, recent, 2) == 0);
    for (uint16_t i = 1; i < PREDICTION_WINDOW; ++i)
        CHECK(prediction_push(&client, command(i)) == PREDICTION_OK);
    state_t prior = live;
    CHECK(prediction_push(&client, command(PREDICTION_WINDOW)) == PREDICTION_FULL);
    CHECK(memcmp(&live, &prior, sizeof(prior)) == 0);
    CHECK(prediction_reconcile(&client, 1, client.latest, &prior) == PREDICTION_OK);
    CHECK(prediction_push(&client, command(PREDICTION_WINDOW)) == PREDICTION_OK);
    prediction_config_t bad = client.config;
    bad.bytes = PREDICTION_STATE_BYTES + 1;
    CHECK(prediction_init(&client, &bad, 0) == PREDICTION_INVALID);
    bad = client.config;
    bad.threshold = NAN;
    CHECK(prediction_init(&client, &bad, 0) == PREDICTION_INVALID);
}

static void test_queue(void)
{
    reset(UINT16_MAX - 1, 0);
    prediction_command_t cmd = command(UINT16_MAX);
    cmd.forward = INT32_MAX;
    cmd.strafe = INT32_MIN;
    CHECK(prediction_push(&client, cmd) == PREDICTION_OK && live.x == stride);
    CHECK(prediction_buffer_put(&server, command(0)) == PREDICTION_OK);
    CHECK(prediction_buffer_put(&server, cmd) == PREDICTION_OK);
    CHECK(prediction_buffer_put(&server, command(UINT16_MAX)) == PREDICTION_STALE);
    CHECK(prediction_buffer_take(&server, &cmd) == PREDICTION_OK);
    CHECK(cmd.tick == UINT16_MAX && cmd.forward == PREDICTION_AXIS_MAX);
    CHECK(cmd.strafe == -PREDICTION_AXIS_MAX);
    CHECK(prediction_buffer_take(&server, &cmd) == PREDICTION_OK && cmd.tick == 0);
    CHECK(prediction_buffer_put(&server, command(UINT16_MAX)) == PREDICTION_STALE);
    CHECK(prediction_buffer_put(&server, command(PREDICTION_WINDOW + 1)) == PREDICTION_FUTURE);
    CHECK(prediction_buffer_put(&server, command(PREDICTION_WINDOW)) == PREDICTION_OK);
    for (unsigned i = 1; i <= PREDICTION_WINDOW; ++i) {
        CHECK(prediction_buffer_take(&server, &cmd) == PREDICTION_OK && cmd.tick == i);
        if (i <= 2)
            CHECK(cmd.forward == -PREDICTION_AXIS_MAX);
        else if (i < PREDICTION_WINDOW)
            CHECK(cmd.forward == 0 && cmd.buttons == 0);
        else
            CHECK(cmd.forward == PREDICTION_AXIS_MAX);
    }
    CHECK(server.missing == PREDICTION_WINDOW - 1 && server.repeats == 2);
    CHECK(prediction_buffer_put(&server, command(1)) == PREDICTION_STALE);
}

static void test_press(void)
{
    prediction_command_t first = {.tick = 1, .forward = 1, .buttons = 1, .user = {1}};
    prediction_command_t next = {.tick = 5, .forward = -1};
    CHECK(prediction_buffer_init(&server, 0, 2) == PREDICTION_OK);
    CHECK(prediction_buffer_put(&server, next) == PREDICTION_OK);
    CHECK(prediction_buffer_put(&server, first) == PREDICTION_OK);
    unsigned presses = 0;
    for (unsigned tick = 1; tick <= 5; tick++) {
        prediction_command_t cmd;
        CHECK(prediction_buffer_take(&server, &cmd) == PREDICTION_OK);
        CHECK(cmd.tick == tick && server.synthesized == (tick > 1 && tick < 5));
        if (!server.synthesized && cmd.user[0])
            presses++;
        CHECK(presses == 1);
        if (tick <= 3) {
            CHECK(cmd.forward == 1 && cmd.buttons == 1 && cmd.user[0] == 1);
        } else {
            CHECK(cmd.forward == (tick == 4 ? 0 : -1) && !cmd.buttons && !cmd.user[0]);
        }
        if (tick == 2) {
            first.tick = 2;
            CHECK(prediction_buffer_put(&server, first) == PREDICTION_STALE);
        }
    }
    CHECK(server.missing == 3 && server.repeats == 2);
}

static void test_output(void)
{
    reset(0, 0);
    CHECK(prediction_push(&client, command(1)) == PREDICTION_OK);
    uint8_t packet[PREDICTION_HEADER_BYTES + PREDICTION_COMMAND_BYTES] = {0};
    const uint8_t untouched[sizeof(packet)] = {0};
    prediction_output_t output = {.bytes = packet, .capacity = sizeof(packet)};
    size_t size = sizeof(packet);
    CHECK(prediction_pack(&client, output, &size, 0) == PREDICTION_INVALID);
    CHECK(prediction_pack(&client, output, NULL, 1) == PREDICTION_INVALID);
    CHECK(prediction_pack(NULL, output, &size, 1) == PREDICTION_INVALID);
    output.bytes = NULL;
    CHECK(prediction_pack(&client, output, &size, 1) == PREDICTION_INVALID);
    output.bytes = packet;
    output.capacity = 0;
    CHECK(prediction_pack(&client, output, &size, 1) == PREDICTION_FULL);
    CHECK(size == sizeof(packet) && !memcmp(packet, untouched, sizeof(packet)));
}

static void test_packet(void)
{
    uint8_t packet[PREDICTION_HEADER_BYTES + PREDICTION_WINDOW * PREDICTION_COMMAND_BYTES];
    prediction_output_t view = {.bytes = packet, .capacity = sizeof(packet)};
    size_t size = 9;
    reset(UINT16_MAX - 1, 0);
    CHECK(prediction_pack(&client, view, &size, REDUNDANCY) == PREDICTION_OK);
    CHECK(size == 0);
    prediction_command_t input = {.tick = UINT16_MAX, .forward = INT32_MIN, .strafe = INT32_MAX,
        .yaw = INT16_MIN, .pitch = INT16_MAX, .buttons = 0x87654321, .user = {17}};
    CHECK(prediction_push(&client, input) == PREDICTION_OK);
    const uint8_t first[] = {255, 255, 1, 1, 1, 128, 255, 127, 0, 128, 255, 127,
                             33, 67, 101, 135, 17};
    memset(packet, 0xa5, sizeof(packet));
    prediction_output_t prefix = {.bytes = packet, .capacity = sizeof(first) - 1};
    CHECK(prediction_pack(&client, prefix, &size, 1) == PREDICTION_FULL);
    CHECK(packet[0] == 0xa5 && size == 0);
    prefix.capacity = sizeof(first);
    CHECK(prediction_pack(&client, prefix, &size, 1) == PREDICTION_OK);
    CHECK(size == sizeof(first) && !memcmp(first, packet, size));
    CHECK(prediction_buffer_receive(&server, packet, size) == PREDICTION_OK);
    input.tick = 0;
    input.user[PREDICTION_USER_BYTES - 1] = 9;
    CHECK(prediction_push(&client, input) == PREDICTION_OK);
    CHECK(prediction_pack(&client, view, &size, REDUNDANCY) == PREDICTION_OK);
    CHECK(size == PREDICTION_HEADER_BYTES + 2 * PREDICTION_COMMAND_BYTES);
    for (size_t i = 0; i < size; ++i)
        CHECK(prediction_buffer_receive(&server, packet, i) == PREDICTION_INVALID);
    CHECK(prediction_buffer_receive(&server, packet, size + 1) == PREDICTION_INVALID);
    packet[3]++;
    CHECK(prediction_buffer_receive(&server, packet, size) == PREDICTION_INVALID);
    packet[3]--;
    packet[0] = PREDICTION_WINDOW;
    CHECK(prediction_buffer_receive(&server, packet, size) == PREDICTION_FUTURE);
    packet[0] = 0;
    CHECK(!server.present[0]);
    CHECK(prediction_buffer_receive(&server, packet, size) == PREDICTION_OK);
    CHECK(prediction_buffer_receive(&server, packet, size) == PREDICTION_STALE);
    prediction_command_t output;
    CHECK(prediction_buffer_take(&server, &output) == PREDICTION_OK);
    CHECK(output.tick == UINT16_MAX && output.user[PREDICTION_USER_BYTES - 1] == 0);
    CHECK(prediction_buffer_take(&server, &output) == PREDICTION_OK);
    CHECK(output.tick == 0 && !memcmp(output.user, input.user, sizeof(input.user)));
    CHECK(output.forward == -PREDICTION_AXIS_MAX && output.strafe == PREDICTION_AXIS_MAX);
    CHECK(output.yaw == input.yaw && output.pitch == input.pitch);
    CHECK(output.buttons == input.buttons);
    CHECK(prediction_buffer_receive(&server, packet, size) == PREDICTION_STALE);
    reset(0, 0);
    for (uint16_t i = 1; i < PREDICTION_WINDOW; ++i)
        CHECK(prediction_push(&client, (prediction_command_t){.tick = i}) == PREDICTION_OK);
    CHECK(prediction_pack(&client, view, &size, PREDICTION_WINDOW) ==
          PREDICTION_OK);
    CHECK(packet[3] == 0 && size == 4 + 63 * 12);
    CHECK(prediction_buffer_receive(&server, packet, size) == PREDICTION_OK);
    for (uint16_t i = 1; i < PREDICTION_WINDOW; ++i) {
        CHECK(prediction_buffer_take(&server, &output) == PREDICTION_OK);
        CHECK(output.tick == i && !server.missing);
    }
}

static void test_holes(void)
{
    for (unsigned width = 0; width <= PREDICTION_USER_BYTES; ++width) {
        reset(UINT16_MAX - 1, 0);
        /* Reuse real queue slots. Unused user bytes must not leak from the prior lap. */
        uint16_t prior = UINT16_MAX - 1 - PREDICTION_WINDOW;
        CHECK(prediction_buffer_init(&server, prior, 0) == PREDICTION_OK);
        for (unsigned i = 1; i <= PREDICTION_WINDOW; ++i) {
            prediction_command_t old = {.tick = (uint16_t)(prior + i)};
            memset(old.user, 1, sizeof(old.user));
            CHECK(prediction_buffer_put(&server, old) == PREDICTION_OK);
            CHECK(prediction_buffer_take(&server, &old) == PREDICTION_OK);
        }
        prediction_command_t expected[REDUNDANCY];
        for (unsigned i = 0; i < REDUNDANCY; ++i) {
            uint16_t tick = (uint16_t)(UINT16_MAX + i);
            prediction_command_t cmd = {.tick = tick, .buttons = 1};
            if (i == 0) {
                cmd.forward = -PREDICTION_AXIS_MAX;
                if (width)
                    cmd.user[width - 1] = 1;
            }
            CHECK(prediction_push(&client, cmd) == PREDICTION_OK);
            if (i % 2) {
                cmd.buttons = 0;
                cmd.user[0] = 2;
                CHECK(prediction_buffer_put(&server, cmd) == PREDICTION_OK);
            }
            expected[i] = cmd;
        }
        uint8_t packet[PREDICTION_HEADER_BYTES + REDUNDANCY * PREDICTION_COMMAND_BYTES];
        prediction_output_t view = {.bytes = packet, .capacity = sizeof(packet)};
        size_t size;
        CHECK(prediction_pack(&client, view, &size, REDUNDANCY) ==
              PREDICTION_OK);
        CHECK(packet[3] == width);
        /* Force -32768 on the oldest record, bypassing the sender's axis clamp. */
        size_t record = (size - PREDICTION_HEADER_BYTES) / REDUNDANCY;
        packet[size - record] = 0;
        CHECK(prediction_buffer_receive(&server, packet, size) == PREDICTION_OK);
        CHECK(prediction_buffer_receive(&server, packet, size) == PREDICTION_STALE);
        for (unsigned i = 0; i < REDUNDANCY; ++i) {
            prediction_command_t got;
            CHECK(prediction_buffer_take(&server, &got) == PREDICTION_OK);
            CHECK(got.tick == expected[i].tick && got.buttons == expected[i].buttons);
            CHECK(got.forward == expected[i].forward);
            CHECK(!memcmp(got.user, expected[i].user, sizeof(got.user)));
        }
        CHECK(!server.missing);
    }
}

static void test_loop(uint32_t delay, uint32_t loss, bool impulse)
{
    reset(0, 0);
    net_t *link[2] = {0};
    net_loop_config_t cfg = {.seed = 321, .delay_ms = delay, .loss = loss};
    CHECK(net_loop_create(link, &cfg) == NET_OK);
    net_event_t a, b, event;
    CHECK(net_poll(link[0], &a) == NET_OK && a.kind == NET_CONNECTED);
    CHECK(net_poll(link[1], &b) == NET_OK && b.kind == NET_CONNECTED);
    unsigned latency = delay * RATE_HZ / SECOND_MS;
    unsigned start = latency + (loss ? REDUNDANCY - 1 : 0);
    unsigned tail = loss ? REDUNDANCY - 1 : 0;
    unsigned correction_at = IMPULSE_AT + start + latency;
    state_t expected[TICKS + 1] = {0}, actual = {0};
    unsigned sent = 0, received = 0;
    for (unsigned t = 1; t <= TICKS + start + tail + latency; ++t) {
        if (t <= TICKS) {
            CHECK(prediction_push(&client, command((uint16_t)t)) == PREDICTION_OK);
            expected[t] = live;
        }
        if (t <= TICKS + tail) {
            uint8_t packet[PREDICTION_HEADER_BYTES + REDUNDANCY * PREDICTION_COMMAND_BYTES];
            prediction_output_t view = {.bytes = packet, .capacity = sizeof(packet)};
            size_t bytes;
            CHECK(prediction_pack(&client, view, &bytes, REDUNDANCY) ==
                  PREDICTION_OK);
            if (t == REDUNDANCY && latency)
                CHECK(bytes == 56);
            CHECK(net_send(link[0], a.peer, packet, bytes) == NET_OK);
            sent++;
        }
        net_status_t status;
        while ((status = net_poll(link[1], &event)) == NET_OK) {
            CHECK(event.kind == NET_DATAGRAM);
            received++;
            prediction_status_t result = prediction_buffer_receive(&server, event.bytes,
                                                                    event.size);
            CHECK(result == PREDICTION_OK || result == PREDICTION_STALE);
        }
        CHECK(status == NET_EMPTY);
        if (t > start && t <= TICKS + start) {
            prediction_command_t cmd;
            CHECK(prediction_buffer_take(&server, &cmd) == PREDICTION_OK);
            CHECK(cmd.tick == t - start);
            step(&actual, &cmd, &stride);
            if (impulse && cmd.tick == IMPULSE_AT)
                actual.x += IMPULSE_SIZE;
            state_t reference = expected[cmd.tick];
            if (impulse && cmd.tick >= IMPULSE_AT && cmd.tick <= correction_at)
                reference.x += IMPULSE_SIZE;
            CHECK(memcmp(&actual, &reference, sizeof(actual)) == 0);
        }
        if (t > start && t <= TICKS + start + tail) {
            /* The synthetic snapshot is local to this loopback fixture. */
            reply_t reply = {(uint16_t)t, server.last, actual};
            CHECK(net_send(link[1], b.peer, (const uint8_t *)&reply, sizeof(reply)) == NET_OK);
        }
        while ((status = net_poll(link[0], &event)) == NET_OK) {
            reply_t reply;
            CHECK(event.kind == NET_DATAGRAM && event.size == sizeof(reply));
            memcpy(&reply, event.bytes, sizeof(reply));
            CHECK(prediction_reconcile(&client, reply.tick, reply.ack, &reply.state) ==
                  PREDICTION_OK);
        }
        CHECK(status == NET_EMPTY);
        if (impulse) {
            CHECK(client.corrections == (uint64_t)(t >= correction_at));
            if (t == correction_at) {
                CHECK(client.acknowledged == IMPULSE_AT);
                CHECK(client.replayed == correction_at - IMPULSE_AT);
                CHECK(client.total_error == (double)IMPULSE_SIZE);
                CHECK(live.x == expected[t].x + IMPULSE_SIZE && live.latch == expected[t].latch);
            }
        }
        unsigned ms = t * SECOND_MS / RATE_HZ - (t - 1) * SECOND_MS / RATE_HZ;
        CHECK(net_loop_advance(link[0], ms) == NET_OK);
    }
    CHECK(client.acknowledged == TICKS && client.corrections == (uint64_t)impulse);
    CHECK(server.missing == 0);
    CHECK(loss ? received < sent : sent == received);
    CHECK(memcmp(&live, &actual, sizeof(live)) == 0);
    prediction_stats_t stats = {0};
    CHECK(prediction_sample(&stats, &client, &server, 0) == PREDICTION_INVALID);
    CHECK(prediction_sample(&stats, &client, &server, TICKS / RATE_HZ) == PREDICTION_OK);
    CHECK(stats.mean_error == (impulse ? IMPULSE_SIZE : 0));
    CHECK(stats.corrections_per_s == (impulse ? 0.1 : 0.0) && stats.repeats == 0);
    CHECK(prediction_sample(&stats, &client, &server, 1) == PREDICTION_OK);
    CHECK(stats.mean_error == 0 && stats.corrections_per_s == 0);
    printf("%u ms one-way, %u of %u input packets lost, %d ticks, %u corrections\n",
           delay, sent - received, sent, TICKS, (unsigned)client.corrections);
    net_destroy(link[0]);
    net_destroy(link[1]);
}

int main(void)
{
    test_replay();
    test_queue();
    test_press();
    test_output();
    test_packet();
    test_holes();
    test_loop(0, 0, false);
    test_loop(200, LOSS_RATE, false);
    test_loop(200, 0, true);
    return EXIT_SUCCESS;
}
