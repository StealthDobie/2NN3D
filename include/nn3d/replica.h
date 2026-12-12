#ifndef NN_REPLICA_H
#define NN_REPLICA_H

#include "nn3d/id.h"
#include "nn3d/quat.h"
#include "nn3d/snapshot.h"

/* A stream carries one agreed type. Its slots are interchangeable because each record carries
 * a network id. The five prefix bytes contain the operation and little-endian id. */
enum { REPLICA_PREFIX = 5, REPLICA_FIELDS = 16, REPLICA_BATCH = 256 };
/* One bit per successful send, independent of the simulation tick interval. */
enum { REPLICA_SEND_HISTORY = 64 };

typedef enum {
    REPLICA_OK = 0,
    REPLICA_ERR_ARG,
    REPLICA_ERR_SPACE,
    REPLICA_ERR_ID,
    REPLICA_ERR_VALUE
} replica_status_t;

typedef enum { REPLICA_FLOAT, REPLICA_VEC3, REPLICA_QUAT, REPLICA_FLAG } replica_kind_t;
typedef enum { REPLICA_SKIP, REPLICA_SPAWN, REPLICA_UPDATE, REPLICA_DESPAWN } replica_op_t;

/* Offset names a float, vec3_t, quat_t or uint8_t in an application-owned object. Extent
 * specifies the symmetric range of each float/vector component. Rotations use unit range.
 * Flags must be 0 or 1. Local padding and undeclared fields never cross the wire. */
typedef struct {
    size_t offset;
    replica_kind_t kind;
    float extent;
} replica_field_t;

typedef struct {
    uint16_t type;
    size_t object_bytes;
    const replica_field_t *fields;
    size_t count;
} replica_schema_t;

typedef struct {
    vec3_t position;
    vec3_t velocity;
    quat_t rotation;
    uint8_t teleport;
} replica_pose_t;

/* Position and velocity range +/-327.67 in metres and metres per second. */
extern const replica_schema_t REPLICA_POSE;

/* Return zero for invalid, overlapping or oversized descriptions. */
size_t replica_stride(const replica_schema_t *schema);

/* Per-endpoint bindings. Zero-initialize the array. ID zero is reserved. Retiring an ID
 * quarantines it for SNAPSHOT_HISTORY ticks. Tick advances must stay below half a wrap. */
typedef struct {
    nn_ref_t local;
    uint32_t id;
    uint32_t retired;
    uint16_t type;
    bool live;
} replica_binding_t;

replica_status_t replica_bind(replica_binding_t *table, size_t count, uint32_t tick,
                              uint32_t id, uint16_t type, nn_ref_t local);
replica_status_t replica_retire(replica_binding_t *table, size_t count, uint32_t tick, uint32_t id);
const replica_binding_t *replica_lookup(const replica_binding_t *table, size_t count, uint32_t id);

/* One visibility flag per entity per peer. A callback can supply its own policy, including
 * hysteresis using the previous visibility. A leave hides this peer's instance only. */
typedef bool (*replica_interest_t)(void *context, uint32_t id, bool visible);
typedef struct {
    vec3_t origin;
    float enter_m, leave_m;
    replica_interest_t callback;
    void *context;
} replica_view_t;
replica_op_t replica_interest(const replica_view_t *view, uint32_t id, vec3_t position,
                              bool *visible);

/* One zero-initialized item per network id per peer. Skipped eligible items gain priority
 * after each successful encode. Only frames actually containing an event mark it sent. */
typedef struct {
    uint32_t id;
    replica_op_t op;
    const void *object;
    uint32_t skipped;
    bool visible, has_run;
    uint32_t first_event, last_event, event_period;
    uint64_t events;
} replica_item_t;

/* Resolve feedback once per peer before updating interest. A zero receipt means no
 * feedback. Use it only on this queue and before the next successful send. The valid
 * flag checks tick age only. A zero bit can mean an unsent tick or an older reply.
 * Let replica_watch check delivery against the pending event. */
typedef struct {
    uint64_t bit;
    uint32_t tick;
    bool valid;
} replica_receipt_t;

/* Refresh interest before each send. Pending events persist until a frame containing
 * this exact transition is acknowledged, or an opposite transition supersedes it. */
void replica_watch(replica_item_t *item, const replica_view_t *view, vec3_t position,
                   replica_receipt_t receipt);

/* Client-side transition for a decoded nonempty record. Repeated spawns update an existing
 * instance and repeated despawns do nothing. Keep one flag per network id. */
replica_op_t replica_deliver(replica_op_t op, bool *visible);

/* Zero-initialize and retain one queue per sending peer and stream for the session.
 * Keep pending items in that queue even on sends where they do not fit. Reset an
 * item when reusing it for a new identity. Reset the queue, its items and the snapshot
 * history together at the start of a new session. */
typedef struct {
    const replica_schema_t *schema;
    replica_item_t *items;
    size_t count;
    uint8_t *scratch;
    size_t capacity;
    uint32_t ticks[REPLICA_SEND_HISTORY];
    unsigned next, retained;
} replica_queue_t;

/* Match a decoded 32-bit tick against the last REPLICA_SEND_HISTORY successful sends.
 * For an older reply, the watch can still recognize an exact periodic run. Feedback
 * outside both histories can leave an event pending. Stay within half a tick wrap.
 * Pass the original tick to replica_send separately for delta selection. */
replica_receipt_t replica_receipt(const replica_queue_t *queue, const uint32_t *ack);

/* Use this layout for both ends and retain the same packet budget. The caller chooses which
 * simulation ticks to send. Schedule enough room for at least one record and the header. */
snapshot_layout_t replica_layout(const replica_schema_t *schema, size_t budget, size_t entities);
snapshot_status_t replica_send(snapshot_t *history, uint32_t tick, const uint32_t *ack,
                               replica_queue_t *queue, uint8_t *out, size_t budget, size_t *size);

/* Check all ids, operations and fields before publishing. Supply disjoint scratch space for
 * one reconstructed snapshot. After success read the records from snapshot_latest(). */
snapshot_status_t replica_receive(snapshot_t *history, const replica_schema_t *schema,
                                  const uint8_t *wire, size_t size, uint8_t *scratch,
                                  size_t capacity);

/* Read exactly one stride. Outputs are unchanged on failure. For REPLICA_SKIP or
 * REPLICA_DESPAWN the object is not touched. Supply at least schema->object_bytes. */
replica_status_t replica_read(const replica_schema_t *schema, const uint8_t *record,
                              size_t size, uint32_t *id, replica_op_t *op, void *object);

/* Time is measured in fractional simulation ticks. Zero-initialize once per connection.
 * Observe each accepted snapshot once, before pushing any poses. observed is the unwrapped
 * tick of the received frame. estimate advances every local step and never retreats. */
typedef struct {
    double observed, estimate, correction;
    uint32_t latest;
    bool valid;
} replica_clock_t;

bool replica_observe(replica_clock_t *clock, uint32_t tick, double round_trip_ticks);
bool replica_advance_clock(replica_clock_t *clock, double elapsed_ticks);

typedef struct {
    replica_pose_t pose;
    double tick;
} replica_sample_t;

/* Keep a separate zeroed buffer per visible entity. Reset it on spawn. */
typedef struct {
    replica_sample_t samples[SNAPSHOT_HISTORY];
    size_t next, count;
} replica_track_t;

typedef struct {
    double ticks_per_second;
    double delay_ticks;
    double extrapolation_ticks;
} replica_playback_t;

/* Reject stale, repeated or invalid samples. The rotation is normalized on insertion. */
bool replica_push(replica_track_t *track, double observed, const replica_pose_t *pose);

/* Interpolate at estimate - delay_ticks. Before the oldest pose hold that pose. After the
 * newest, advance position by velocity up to the extrapolation limit and then hold. */
bool replica_sample(const replica_track_t *track, replica_playback_t playback,
                    double estimate, replica_pose_t *out);

#endif
