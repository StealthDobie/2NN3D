/* Exercise raw wire data and targeted changes to a valid full frame or delta. */
#include <stdlib.h>
#include <string.h>

#include "nn3d/replica.h"

enum {
    RECORDS = 2,
    MAX_STATE = RECORDS * UINT8_MAX,
    MAX_FRAME = SNAPSHOT_HEADER_BYTES + MAX_STATE,
    MUTATION_BYTES = 2
};

/* Start at a known empty tick and require every rejection to preserve the entire history. */
static void check_frame(const uint8_t *bytes, size_t size, snapshot_layout_t layout);

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    snapshot_layout_t layout = replica_layout(&REPLICA_POSE, MAX_FRAME, RECORDS);
    check_frame(bytes, size, layout);

    /* The first input byte selects the form. Each following pair is an index and XOR mask.
     * This also exercises field validation behind the framing and layout checks. */
    uint8_t ring[MAX_STATE * SNAPSHOT_HISTORY];
    uint8_t scratch[MAX_STATE], frame[MAX_FRAME];
    snapshot_t history;
    if (snapshot_init(&history, layout, ring, sizeof(ring)) != SNAPSHOT_OK)
        abort();
    replica_pose_t pose = {.rotation = {.w = 1}};
    replica_item_t item = {.id = 1, .op = REPLICA_SKIP, .object = &pose};
    replica_queue_t queue = {
        .schema = &REPLICA_POSE, .items = &item, .count = 1,
        .scratch = scratch, .capacity = sizeof(scratch)
    };
    size_t length;
    uint32_t tick = 0;
    if (replica_send(&history, tick, NULL, &queue, frame, sizeof(frame), &length) != SNAPSHOT_OK)
        abort();
    item.op = REPLICA_SPAWN;
    const uint32_t *ack = size && bytes[0] == 'F' ? NULL : &tick;
    if (replica_send(&history, 1, ack, &queue, frame, sizeof(frame), &length) != SNAPSHOT_OK)
        abort();
    for (size_t i = 1; i + 1 < size && i < MAX_FRAME * MUTATION_BYTES; i += MUTATION_BYTES)
        frame[bytes[i] % length] ^= bytes[i + 1];
    check_frame(frame, length, layout);
    return 0;
}

static void check_frame(const uint8_t *bytes, size_t size, snapshot_layout_t layout)
{
    uint8_t ring[MAX_STATE * SNAPSHOT_HISTORY] = {0};
    uint8_t scratch[MAX_STATE] = {0}, initial[MAX_FRAME];
    snapshot_t history;
    size_t written;
    if (snapshot_init(&history, layout, ring, sizeof(ring)) != SNAPSHOT_OK ||
        snapshot_encode(&history, 0, NULL, scratch, history.state_bytes,
                        initial, sizeof(initial), &written) != SNAPSHOT_OK)
        abort();
    uint8_t metadata[sizeof(history)];
    memcpy(metadata, &history, sizeof(history));
    if (replica_receive(&history, &REPLICA_POSE, bytes, size, scratch, sizeof(scratch))
        != SNAPSHOT_OK) {
        if (memcmp(metadata, &history, sizeof(history)) != 0)
            abort();
        for (size_t i = 0; i < history.state_bytes * SNAPSHOT_HISTORY; i++) {
            if (ring[i] != 0)
                abort();
        }
        return;
    }
    const uint8_t *latest = snapshot_latest(&history, NULL);
    for (size_t i = 0; i < layout.count; i++) {
        replica_pose_t copy;
        replica_op_t op;
        uint32_t id;
        if (replica_read(&REPLICA_POSE, latest + i * layout.stride, layout.stride,
                         &id, &op, &copy) != REPLICA_OK)
            abort();
    }
}
