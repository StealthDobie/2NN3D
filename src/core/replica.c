/* Canonical records, per-peer priority scheduling and local identity bindings. */
#include <math.h>
#include <string.h>

#include "nn3d/replica.h"

enum {
    BYTE_BITS = 8,
    ID_BYTES = 4,
    VECTOR_COMPONENTS = 3,
    QUAT_COMPONENTS = 4,
    POSE_TYPE = 1
};
static const double SAMPLE_MAX = 32767.0;
static const float ROTATION_TOLERANCE = 0.001f;
static const replica_field_t POSE_FIELDS[] = {
    {offsetof(replica_pose_t, position), REPLICA_VEC3, 327.67f},
    {offsetof(replica_pose_t, velocity), REPLICA_VEC3, 327.67f},
    {offsetof(replica_pose_t, rotation), REPLICA_QUAT, 1},
    {offsetof(replica_pose_t, teleport), REPLICA_FLAG, 1}
};
const replica_schema_t REPLICA_POSE = {
    POSE_TYPE, sizeof(replica_pose_t), POSE_FIELDS, sizeof(POSE_FIELDS) / sizeof(POSE_FIELDS[0])
};

/* Local size for bounds and overlap checks, or zero for an unknown kind. */
static size_t replica_local_size(replica_kind_t kind);
/* Number of quantized components in a numeric field. */
static size_t replica_components(replica_kind_t kind);
/* Serialize one field from an unaligned object into the canonical representation. */
static bool replica_pack_field(uint8_t *out, const replica_field_t *field, const uint8_t *src);
/* Validate a canonical field. Optionally copy its value to an unaligned object. */
static bool replica_unpack_field(uint8_t *dst, const replica_field_t *field, const uint8_t *src);
/* Count the wire bytes for one field of a validated schema. */
static size_t replica_field_size(replica_kind_t kind);
/* Write one nonempty record into zero-filled scratch. */
static bool replica_pack(const replica_schema_t *schema, const replica_item_t *item, uint8_t *dst);
/* Decode the id at a record boundary. */
static uint32_t replica_id(const uint8_t *record);
/* Reject invalid operations, fields and noncanonical padding. */
static bool replica_valid(const replica_schema_t *schema, const uint8_t *record, size_t stride);
/* Validate every record in a staged frame, including uniqueness across slot boundaries. */
static bool replica_check(const uint8_t *state, snapshot_layout_t layout, void *context);
/* Prefer the longest wait, breaking ties by stable item index. */
static bool replica_before(const replica_queue_t *queue, size_t a, size_t b);
/* Select the next item strictly after the previous item in priority order. */
static size_t replica_choose(const replica_queue_t *queue, size_t previous);
/* Outside the exact frame window, only accept a verified periodic tick or an anchor. */
static bool replica_confirms(const replica_item_t *item, replica_receipt_t receipt);
/* Extend the regular run of transmitted ticks, retaining its first tick on a gap. */
static void replica_mark(replica_item_t *item, uint32_t tick);
/* Advance wait counters only for items that did not fit a successful send. */
static void replica_advance(replica_queue_t *queue, size_t last, uint32_t tick);

replica_status_t replica_bind(replica_binding_t *table, size_t count, uint32_t tick,
                              uint32_t id, uint16_t type, nn_ref_t local)
{
    if (table == NULL || id == 0 || nn_ref_is_none(local) || local.generation == 0)
        return REPLICA_ERR_ARG;
    replica_binding_t *free_slot = NULL;
    for (size_t i = 0; i < count; i++) {
        replica_binding_t *entry = &table[i];
        uint32_t age = tick - entry->retired;
        bool available = !entry->live && (entry->id == 0 ||
                         (age >= SNAPSHOT_HISTORY && age <= INT32_MAX));
        if (available) {
            if (free_slot == NULL || entry->id == id)
                free_slot = entry;
        } else if (entry->id == id || (entry->live && entry->local.slot == local.slot &&
                                      entry->local.generation == local.generation)) {
            return REPLICA_ERR_ID;
        }
    }
    if (free_slot == NULL)
        return REPLICA_ERR_SPACE;
    *free_slot = (replica_binding_t){.local = local, .id = id, .type = type, .live = true};
    return REPLICA_OK;
}

replica_status_t replica_retire(replica_binding_t *table, size_t count, uint32_t tick, uint32_t id)
{
    if (table == NULL || id == 0)
        return REPLICA_ERR_ARG;
    for (size_t i = 0; i < count; i++) {
        if (table[i].live && table[i].id == id) {
            table[i].live = false;
            table[i].retired = tick;
            table[i].local = NN_REF_NONE;
            return REPLICA_OK;
        }
    }
    return REPLICA_ERR_ID;
}

const replica_binding_t *replica_lookup(const replica_binding_t *table, size_t count, uint32_t id)
{
    if (table != NULL) {
        for (size_t i = 0; i < count; i++) {
            if (table[i].live && table[i].id == id)
                return &table[i];
        }
    }
    return NULL;
}

replica_op_t replica_interest(const replica_view_t *view, uint32_t id, vec3_t position,
                              bool *visible)
{
    if (view == NULL || visible == NULL || id == 0)
        return REPLICA_SKIP;
    bool next;
    if (view->callback != NULL) {
        next = view->callback(view->context, id, *visible);
    } else {
        if (!isfinite(view->enter_m) || !isfinite(view->leave_m) || view->enter_m < 0 ||
            view->leave_m < view->enter_m)
            return REPLICA_SKIP;
        double x = (double)position.x - view->origin.x;
        double y = (double)position.y - view->origin.y;
        double z = (double)position.z - view->origin.z;
        double distance = x * x + y * y + z * z;
        if (!isfinite(distance))
            return REPLICA_SKIP;
        double radius = *visible ? view->leave_m : view->enter_m;
        next = distance <= radius * radius;
    }
    return replica_deliver(next ? REPLICA_UPDATE : REPLICA_DESPAWN, visible);
}

replica_op_t replica_deliver(replica_op_t op, bool *visible)
{
    if (visible == NULL || op < REPLICA_SPAWN || op > REPLICA_DESPAWN)
        return REPLICA_SKIP;
    bool next = op != REPLICA_DESPAWN;
    if (*visible == next)
        return next ? REPLICA_UPDATE : REPLICA_SKIP;
    *visible = next;
    return next ? REPLICA_SPAWN : REPLICA_DESPAWN;
}

replica_receipt_t replica_receipt(const replica_queue_t *queue, const uint32_t *ack)
{
    replica_receipt_t receipt = {0};
    if (queue == NULL || ack == NULL)
        return receipt;
    if (queue->retained == 0)
        return receipt;
    unsigned latest = (queue->next + REPLICA_SEND_HISTORY - 1) % REPLICA_SEND_HISTORY;
    if (queue->ticks[latest] - *ack > INT32_MAX)
        return receipt;
    receipt.valid = true;
    receipt.tick = *ack;
    for (unsigned age = 0; age < queue->retained; age++) {
        unsigned slot = (queue->next + REPLICA_SEND_HISTORY - age - 1) % REPLICA_SEND_HISTORY;
        if (queue->ticks[slot] == *ack) {
            receipt.bit = UINT64_C(1) << age;
            break;
        }
    }
    return receipt;
}

void replica_watch(replica_item_t *item, const replica_view_t *view, vec3_t position,
                   replica_receipt_t receipt)
{
    if (item == NULL || view == NULL)
        return;
    replica_op_t next = replica_interest(view, item->id, position, &item->visible);
    if (next == REPLICA_SPAWN || next == REPLICA_DESPAWN) {
        item->has_run = false;
        item->events = 0;
    } else if (item->op == REPLICA_SPAWN || item->op == REPLICA_DESPAWN) {
        if (!replica_confirms(item, receipt)) {
            /* A late reply beyond the last irregular anchor starts a new run. */
            if (receipt.valid && item->has_run && !item->event_period &&
                receipt.tick - item->first_event <= INT32_MAX)
                item->first_event = item->last_event;
            return;
        }
        item->has_run = false;
    }
    item->op = next;
}

static size_t replica_local_size(replica_kind_t kind)
{
    switch (kind) {
    case REPLICA_FLOAT: return sizeof(float);
    case REPLICA_VEC3: return sizeof(vec3_t);
    case REPLICA_QUAT: return sizeof(quat_t);
    case REPLICA_FLAG: return sizeof(uint8_t);
    default: return 0;
    }
}

static size_t replica_components(replica_kind_t kind)
{
    if (kind == REPLICA_QUAT)
        return QUAT_COMPONENTS;
    return kind == REPLICA_VEC3 ? VECTOR_COMPONENTS : 1;
}

static size_t replica_field_size(replica_kind_t kind)
{
    return kind == REPLICA_FLAG ? 1 : replica_components(kind) * sizeof(uint16_t);
}

size_t replica_stride(const replica_schema_t *schema)
{
    if (schema == NULL || schema->fields == NULL || schema->count == 0 ||
        schema->count > REPLICA_FIELDS)
        return 0;
    size_t bytes = REPLICA_PREFIX;
    for (size_t i = 0; i < schema->count; i++) {
        const replica_field_t *f = &schema->fields[i];
        size_t width = replica_local_size(f->kind);
        if (width == 0 || width > schema->object_bytes || f->offset > schema->object_bytes - width)
            return 0;
        if ((f->kind == REPLICA_VEC3 || f->kind == REPLICA_FLOAT) &&
            (!(f->extent > 0) || !isfinite(f->extent)))
            return 0;
        for (size_t j = 0; j < i; j++) {
            const replica_field_t *other = &schema->fields[j];
            if (f->offset < other->offset + replica_local_size(other->kind) &&
                other->offset < f->offset + width)
                return 0;
        }
        bytes += replica_field_size(f->kind);
    }
    return bytes <= UINT8_MAX ? bytes : 0;
}

snapshot_layout_t replica_layout(const replica_schema_t *schema, size_t budget, size_t entities)
{
    size_t stride = replica_stride(schema);
    if (stride == 0 || budget < SNAPSHOT_HEADER_BYTES + stride || entities == 0)
        return (snapshot_layout_t){0};
    size_t count = (budget - SNAPSHOT_HEADER_BYTES) / stride;
    if (count > entities)
        count = entities;
    if (count > REPLICA_BATCH)
        count = REPLICA_BATCH;
    return (snapshot_layout_t){schema->type, (uint16_t)count, (uint8_t)stride};
}

static bool replica_pack_field(uint8_t *out, const replica_field_t *field, const uint8_t *src)
{
    src += field->offset;
    if (field->kind == REPLICA_FLAG) {
        *out = *src;
        return *src <= 1;
    }
    float components[QUAT_COMPONENTS] = {0};
    if (field->kind == REPLICA_FLOAT) {
        memcpy(components, src, sizeof(float));
    } else {
        vec3_t vector;
        if (field->kind == REPLICA_QUAT) {
            quat_t q;
            memcpy(&q, src, sizeof(q));
            if (quat_normalize(&q, q) != QUAT_OK)
                return false;
            components[VECTOR_COMPONENTS] = q.w;
            vector = q.imaginary;
        } else {
            memcpy(&vector, src, sizeof(vector));
        }
        components[0] = vector.x;
        components[1] = vector.y;
        components[VECTOR_COMPONENTS - 1] = vector.z;
    }
    double extent = field->kind == REPLICA_QUAT ? 1 : field->extent;
    for (size_t i = 0; i < replica_components(field->kind); i++) {
        double v = components[i];
        if (!isfinite(v) || fabs(v) > extent)
            return false;
        uint16_t code = (uint16_t)(round(v * SAMPLE_MAX / extent) + SAMPLE_MAX);
        out[0] = (uint8_t)code;
        out[1] = (uint8_t)(code >> BYTE_BITS);
        out += sizeof(code);
    }
    return true;
}

static bool replica_unpack_field(uint8_t *dst, const replica_field_t *field, const uint8_t *src)
{
    if (field->kind == REPLICA_FLAG) {
        if (*src > 1)
            return false;
        if (dst != NULL)
            dst[field->offset] = *src;
        return true;
    }
    double extent = field->kind == REPLICA_QUAT ? 1 : field->extent;
    float components[QUAT_COMPONENTS] = {0};
    for (size_t i = 0; i < replica_components(field->kind); i++) {
        int code = src[0] | (src[1] << BYTE_BITS);
        if (code == UINT16_MAX)
            return false;
        components[i] = (float)((code - SAMPLE_MAX) * extent / SAMPLE_MAX);
        src += sizeof(uint16_t);
    }
    vec3_t vector = vec_make(components[0], components[1], components[VECTOR_COMPONENTS - 1]);
    if (field->kind == REPLICA_QUAT) {
        quat_t q = {vector, components[VECTOR_COMPONENTS]};
        float length_sq = vec_dot(vector, vector) + q.w * q.w;
        if (fabsf(length_sq - 1) > ROTATION_TOLERANCE || quat_normalize(&q, q) != QUAT_OK)
            return false;
        if (dst != NULL)
            memcpy(dst + field->offset, &q, sizeof(q));
    } else if (dst != NULL) {
        if (field->kind == REPLICA_FLOAT)
            memcpy(dst + field->offset, components, sizeof(float));
        else
            memcpy(dst + field->offset, &vector, sizeof(vector));
    }
    return true;
}

static bool replica_pack(const replica_schema_t *schema, const replica_item_t *item, uint8_t *dst)
{
    if (item->id == 0 || item->op < REPLICA_SPAWN || item->op > REPLICA_DESPAWN)
        return false;
    dst[0] = (uint8_t)item->op;
    for (size_t i = 0; i < ID_BYTES; i++)
        dst[i + 1] = (uint8_t)(item->id >> (i * BYTE_BITS));
    if (item->op == REPLICA_DESPAWN)
        return true;
    if (item->object == NULL)
        return false;
    dst += REPLICA_PREFIX;
    for (size_t i = 0; i < schema->count; i++) {
        if (!replica_pack_field(dst, &schema->fields[i], item->object))
            return false;
        dst += replica_field_size(schema->fields[i].kind);
    }
    return true;
}

static uint32_t replica_id(const uint8_t *record)
{
    uint32_t id = 0;
    for (size_t i = 0; i < ID_BYTES; i++)
        id |= (uint32_t)record[i + 1] << (i * BYTE_BITS);
    return id;
}

static bool replica_valid(const replica_schema_t *schema, const uint8_t *record, size_t stride)
{
    if (record[0] > REPLICA_DESPAWN || (record[0] == REPLICA_SKIP) != (replica_id(record) == 0))
        return false;
    if (record[0] == REPLICA_SKIP || record[0] == REPLICA_DESPAWN) {
        for (size_t i = REPLICA_PREFIX; i < stride; i++) {
            if (record[i] != 0)
                return false;
        }
        return true;
    }
    const uint8_t *field = record + REPLICA_PREFIX;
    for (size_t i = 0; i < schema->count; i++) {
        if (!replica_unpack_field(NULL, &schema->fields[i], field))
            return false;
        field += replica_field_size(schema->fields[i].kind);
    }
    return true;
}

replica_status_t replica_read(const replica_schema_t *schema, const uint8_t *record,
                              size_t size, uint32_t *id, replica_op_t *op, void *object)
{
    if (record == NULL || size == 0 || size != replica_stride(schema) ||
        id == NULL || op == NULL || object == NULL)
        return REPLICA_ERR_ARG;
    if (!replica_valid(schema, record, size))
        return REPLICA_ERR_VALUE;
    *id = replica_id(record);
    *op = (replica_op_t)record[0];
    if (*op == REPLICA_UPDATE || *op == REPLICA_SPAWN) {
        const uint8_t *field = record + REPLICA_PREFIX;
        for (size_t i = 0; i < schema->count; i++) {
            (void)replica_unpack_field(object, &schema->fields[i], field);
            field += replica_field_size(schema->fields[i].kind);
        }
    }
    return REPLICA_OK;
}

static bool replica_check(const uint8_t *state, snapshot_layout_t layout, void *context)
{
    const replica_schema_t *schema = context;
    for (size_t i = 0; i < layout.count; i++) {
        const uint8_t *record = state + i * layout.stride;
        if (!replica_valid(schema, record, layout.stride))
            return false;
        uint32_t id = replica_id(record);
        if (id == 0)
            continue;
        for (size_t j = 0; j < i; j++) {
            if (replica_id(state + j * layout.stride) == id)
                return false;
        }
    }
    return true;
}

snapshot_status_t replica_receive(snapshot_t *history, const replica_schema_t *schema,
                                  const uint8_t *wire, size_t size, uint8_t *scratch,
                                  size_t capacity)
{
    if (history == NULL || schema == NULL || history->layout.type != schema->type ||
        history->layout.count > REPLICA_BATCH || history->layout.stride == 0 ||
        history->layout.stride != replica_stride(schema))
        return SNAPSHOT_ERR_ARG;
    replica_schema_t description = *schema;
    return snapshot_decode_checked(history, wire, size, scratch, capacity, replica_check,
                                   &description);
}

static bool replica_before(const replica_queue_t *queue, size_t a, size_t b)
{
    uint32_t x = queue->items[a].skipped;
    uint32_t y = queue->items[b].skipped;
    return x > y || (x == y && a < b);
}

static size_t replica_choose(const replica_queue_t *queue, size_t previous)
{
    const replica_item_t *items = queue->items;
    size_t end = queue->count, best = end;
    size_t start = previous == end ? 0 : previous + 1;
    uint32_t wait = previous == end ? UINT32_MAX : items[previous].skipped;
    uint32_t high = 0;

    /* The next equal wait in the suffix wins immediately. Remember the best
     * lower wait as we go, so distinct priorities never need a second scan. */
    for (size_t i = start; i < end; i++) {
        uint32_t age = items[i].skipped;
        if (items[i].op == REPLICA_SKIP || age > wait)
            continue;
        if (age == wait)
            return i;
        if (best == end || age > high) {
            high = age;
            best = i;
        }
    }
    if (start == 0 || wait == 0)
        return best;

    /* In reverse order, replace ties to keep the lowest index. */
    while (previous != 0) {
        size_t i = --previous;
        uint32_t age = items[i].skipped;
        if (items[i].op != REPLICA_SKIP && age < wait && age >= high) {
            high = age;
            best = i;
        }
    }
    return best;
}

static bool replica_confirms(const replica_item_t *item, replica_receipt_t receipt)
{
    if (!receipt.valid)
        return false;
    if (receipt.bit)
        return (item->events & receipt.bit) != 0;
    if (!item->has_run)
        return false;
    if (receipt.tick == item->first_event)
        return true;
    uint32_t age = item->last_event - receipt.tick;
    uint32_t span = item->last_event - item->first_event;
    return item->event_period && age <= span && age % item->event_period == 0;
}

static void replica_mark(replica_item_t *item, uint32_t tick)
{
    item->skipped = 0;
    if (item->op != REPLICA_SPAWN && item->op != REPLICA_DESPAWN)
        return;
    uint32_t interval = tick - item->last_event;
    if (!item->has_run || tick - item->first_event > INT32_MAX) {
        item->first_event = tick;
        item->event_period = 0;
    } else if (item->last_event == item->first_event) {
        item->event_period = interval;
    } else if (item->event_period != interval) {
        item->event_period = 0;
    }
    item->events = (item->events << 1) | 1;
    item->last_event = tick;
    item->has_run = true;
}

static void replica_advance(replica_queue_t *queue, size_t last, uint32_t tick)
{
    queue->ticks[queue->next] = tick;
    queue->next = (queue->next + 1) % REPLICA_SEND_HISTORY;
    if (queue->retained < REPLICA_SEND_HISTORY)
        queue->retained++;
    /* Each step advances by less than half a wrap. Evict old entries before their
     * 32-bit tick can alias a later transmission, even across large gaps. */
    while (queue->retained > 1) {
        unsigned tail = queue->next + REPLICA_SEND_HISTORY - queue->retained;
        if (tick - queue->ticks[tail % REPLICA_SEND_HISTORY] <= INT32_MAX)
            break;
        queue->retained--;
    }

    for (size_t i = 0; i < queue->count; i++) {
        if (i == last)
            continue;
        replica_item_t *item = &queue->items[i];
        if (item->op == REPLICA_SKIP || last == queue->count || replica_before(queue, i, last)) {
            replica_mark(item, tick);
        } else {
            if (item->has_run && tick - item->first_event > INT32_MAX)
                item->has_run = false;
            item->events <<= 1;
            if (item->skipped < UINT32_MAX)
                item->skipped++;
        }
    }
    if (last < queue->count)
        replica_mark(&queue->items[last], tick);
}

snapshot_status_t replica_send(snapshot_t *history, uint32_t tick, const uint32_t *ack,
                               replica_queue_t *queue, uint8_t *out, size_t budget, size_t *size)
{
    if (history == NULL || history->storage == NULL || queue == NULL || queue->schema == NULL ||
        queue->items == NULL || queue->scratch == NULL || out == NULL || size == NULL)
        return SNAPSHOT_ERR_ARG;
    snapshot_layout_t layout = history->layout;
    if (layout.type != queue->schema->type || layout.count > REPLICA_BATCH ||
        layout.stride != replica_stride(queue->schema))
        return SNAPSHOT_ERR_ARG;
    if (history->state_bytes > queue->capacity)
        return SNAPSHOT_ERR_SPACE;
    memset(queue->scratch, 0, history->state_bytes);
    size_t last = queue->count;
    for (size_t slot = 0; slot < layout.count; slot++) {
        last = replica_choose(queue, last);
        if (last == queue->count)
            break;
        uint8_t *record = queue->scratch + slot * layout.stride;
        if (!replica_pack(queue->schema, &queue->items[last], record))
            return SNAPSHOT_ERR_ARG;
        for (size_t i = 0; i < slot; i++) {
            if (replica_id(queue->scratch + i * layout.stride) == queue->items[last].id)
                return SNAPSHOT_ERR_ARG;
        }
    }
    snapshot_status_t status = snapshot_encode(history, tick, ack, queue->scratch,
                                               history->state_bytes, out, budget, size);
    if (status == SNAPSHOT_OK)
        replica_advance(queue, last, tick);
    return status;
}
