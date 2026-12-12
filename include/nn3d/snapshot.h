#ifndef NN_SNAPSHOT_H
#define NN_SNAPSHOT_H

#include <stddef.h>
#include <stdint.h>

enum { SNAPSHOT_HISTORY = 32, SNAPSHOT_HEADER_BYTES = 14 };

typedef enum {
    SNAPSHOT_OK = 0,
    SNAPSHOT_ERR_ARG,
    SNAPSHOT_ERR_SPACE,
    SNAPSHOT_ERR_FORMAT,
    SNAPSHOT_ERR_ORDER,
    SNAPSHOT_ERR_BASE
} snapshot_status_t;

/* Each slot has one fixed wire representation. Both endpoints agree on the type, entity
 * order and byte width. Supply canonical bytes, including any application quantization. */
typedef struct {
    uint16_t type;
    uint16_t count;
    uint8_t stride;
} snapshot_layout_t;

/* One history per peer and direction. Bit zero represents latest, bit n represents latest-n.
 * Contents are private to the codec. A fresh connection or layout needs a fresh history. */
typedef struct {
    snapshot_layout_t layout;
    uint8_t *storage;
    size_t state_bytes;
    uint32_t latest;
    uint32_t present;
} snapshot_t;

/* Returns the caller storage requirement in bytes, or zero for an invalid layout. */
size_t snapshot_storage_bytes(snapshot_layout_t layout);

/* Borrows storage for the lifetime of the history. No heap allocation or teardown. */
snapshot_status_t snapshot_init(snapshot_t *history, snapshot_layout_t layout,
                                uint8_t *storage, size_t capacity);

/* Encode and retain a complete state for tick. Pass the last tick acknowledged by this
 * receiver, or NULL to force a full frame. A missing, expired or future ack, or a delta
 * no smaller than the full frame, selects the full form. Maximum size is the header plus
 * state_bytes. On failure history, output and out_size are unchanged. All buffers are
 * disjoint. Advance ticks strictly forward by less than half the uint32_t range per send. */
snapshot_status_t snapshot_encode(snapshot_t *history, uint32_t tick, const uint32_t *ack,
                                  const uint8_t *state, size_t state_bytes,
                                  uint8_t *out, size_t capacity, size_t *out_size);

/* Apply one complete frame from a disjoint buffer. Reject malformed or non-forward frames
 * without changing any state. On SNAPSHOT_ERR_BASE request a full frame by withholding the
 * acknowledgement. Acknowledge only a successful decode. */
snapshot_status_t snapshot_decode(snapshot_t *history, const uint8_t *data, size_t size);

/* Returns NULL before the first successful frame. Otherwise the complete state is borrowed
 * until the next successful update. Writes its tick if out_tick is non-NULL. */
const uint8_t *snapshot_latest(const snapshot_t *history, uint32_t *out_tick);

#endif
