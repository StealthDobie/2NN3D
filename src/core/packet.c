/* Allocation-free, independent channels. The caller supplies transport and monotonic time. */
#include "nn3d/packet.h"

#include <math.h>
#include <string.h>

enum {
    SEQUENCE_HALF = 32768,
    ACK_SPAN = PACKET_ACK_BITS + 1,
    BYTE_BITS = 8,
    SHORT_BITS = 16,
    WORD_BITS = 32,
    HIGH_HALF = SHORT_BITS / BYTE_BITS,
    HIGH_BYTE = WORD_BITS / BYTE_BITS - 1,
    VAR_BITS = 7,
    VAR_MORE = 128,
    VAR_LAST = 28,
    MAX_PRECISION = 24
};
static const double SAMPLE_WEIGHT = 0.125;
static const double ROUND_HALF = 0.5;
_Static_assert(PACKET_WINDOW <= PACKET_ACK_BITS, "Every pending message must fit the ack map");
_Static_assert((PACKET_WINDOW & (PACKET_WINDOW - 1)) == 0, "Ring must divide sequence space");

/* Converts capacity to bits without wrapping. */
static size_t packet_capacity(size_t bytes);
/* Checks a field against the session identity on read and emits it on write. */
static bool packet_constant(packet_stream_t *s, uint32_t expected, unsigned width);
/* Incorporates an acknowledgement without counting ambiguous retransmits as RTT samples. */
static void packet_sample(packet_tx_t *tx, const packet_slot_t *slot, uint64_t now_ms);

bool packet_newer(uint16_t a, uint16_t b)
{
    uint16_t delta = (uint16_t)(a - b);
    return delta != 0 && delta < SEQUENCE_HALF;
}

bool packet_acked(const packet_ack_t *ack, uint16_t sequence)
{
    if (ack == NULL || !ack->valid)
        return false;
    uint16_t age = (uint16_t)(ack->latest - sequence);
    return age == 0 || (age <= PACKET_ACK_BITS && (ack->bits & (UINT32_C(1) << (age - 1))));
}

bool packet_record(packet_ack_t *ack, uint16_t sequence)
{
    if (ack == NULL)
        return false;
    if (!ack->valid) {
        *ack = (packet_ack_t){.valid = true, .latest = sequence};
        return true;
    }
    if (packet_newer(sequence, ack->latest)) {
        uint16_t delta = (uint16_t)(sequence - ack->latest);
        ack->bits = delta < PACKET_ACK_BITS ? ack->bits << delta : 0;
        if (delta <= PACKET_ACK_BITS)
            ack->bits |= UINT32_C(1) << (delta - 1);
        ack->latest = sequence;
        return true;
    }
    uint16_t age = (uint16_t)(ack->latest - sequence);
    if (age == 0 || age > PACKET_ACK_BITS || packet_acked(ack, sequence))
        return false;
    ack->bits |= UINT32_C(1) << (age - 1);
    return true;
}

bool packet_loss_update(packet_loss_t *loss, const packet_ack_t *ack, uint16_t next)
{
    if (loss == NULL || ack == NULL || !ack->valid || loss->span > ACK_SPAN)
        return false;
    unsigned pending = (uint16_t)(next - loss->first);
    unsigned offset = (uint16_t)(ack->latest - loss->first);
    if (pending >= SEQUENCE_HALF || offset >= pending || pending < loss->span)
        return false;

    /* Bit zero represents the newest receipt. Merge late acks without rewinding. */
    uint64_t incoming = ((uint64_t)ack->bits << 1) | 1;
    unsigned extent = offset + 1;
    unsigned span = loss->span;
    if (extent > span) {
        unsigned advance = extent - span;
        if (extent > ACK_SPAN) {
            unsigned retired = extent - ACK_SPAN;
            unsigned retained = retired < span ? span - retired : 0;
            uint64_t arrived = loss->receipts >> retained;
            loss->evaluated += retired;
            loss->missed += retired;
            while (arrived != 0) {
                loss->missed--;
                arrived &= arrived - 1;
            }
            loss->first = (uint16_t)(loss->first + retired);
        }
        loss->receipts = advance < ACK_SPAN ? loss->receipts << advance : 0;
        loss->span = extent < ACK_SPAN ? (uint16_t)extent : ACK_SPAN;
    } else {
        incoming <<= span - extent;
    }
    uint64_t mask = (UINT64_C(1) << loss->span) - 1;
    loss->receipts = (loss->receipts | incoming) & mask;
    return true;
}

double packet_loss_fraction(const packet_loss_t *loss)
{
    if (loss == NULL || loss->evaluated == 0)
        return 0.0;
    return (double)loss->missed / (double)loss->evaluated;
}

static size_t packet_capacity(size_t bytes)
{
    return bytes <= SIZE_MAX / BYTE_BITS ? bytes * BYTE_BITS : 0;
}

packet_stream_t packet_measure(void)
{
    return (packet_stream_t){.mode = PACKET_MEASURE, .limit = SIZE_MAX};
}

packet_stream_t packet_writer(uint8_t *output, size_t limit)
{
    return (packet_stream_t){.mode = PACKET_WRITE, .output = output,
                             .limit = packet_capacity(limit)};
}

packet_stream_t packet_reader(const uint8_t *input, size_t limit)
{
    return (packet_stream_t){.mode = PACKET_READ, .input = input,
                             .limit = packet_capacity(limit)};
}

bool packet_bits(packet_stream_t *s, uint32_t *value, unsigned width)
{
    if (s == NULL || value == NULL || width > WORD_BITS || s->position > s->limit ||
        width > s->limit - s->position)
        return false;
    bool reading = s->mode == PACKET_READ;
    if ((reading && s->input == NULL) || (s->mode == PACKET_WRITE && s->output == NULL))
        return false;
    if (!reading && s->mode != PACKET_WRITE && s->mode != PACKET_MEASURE)
        return false;
    if (!reading && width < WORD_BITS && (*value >> width) != 0)
        return false;

    /* Headers and integer byte groups already start on byte boundaries. Use explicit
     * little-endian loads and stores, including when the buffer is unaligned. */
    if ((width == BYTE_BITS || width == SHORT_BITS || width == WORD_BITS) &&
        s->position % BYTE_BITS == 0) {
        size_t index = s->position / BYTE_BITS;
        if (reading) {
            const uint8_t *p = s->input + index;
            uint32_t field = p[0];
            if (width >= SHORT_BITS)
                field |= (uint32_t)p[1] << BYTE_BITS;
            if (width == WORD_BITS) {
                field |= (uint32_t)p[HIGH_HALF] << SHORT_BITS;
                field |= (uint32_t)p[HIGH_BYTE] << (SHORT_BITS + BYTE_BITS);
            }
            *value = field;
        } else if (s->mode == PACKET_WRITE) {
            uint8_t *p = s->output + index;
            p[0] = (uint8_t)*value;
            if (width >= SHORT_BITS)
                p[1] = (uint8_t)(*value >> BYTE_BITS);
            if (width == WORD_BITS) {
                p[HIGH_HALF] = (uint8_t)(*value >> SHORT_BITS);
                p[HIGH_BYTE] = (uint8_t)(*value >> (SHORT_BITS + BYTE_BITS));
            }
        }
        s->position += width;
        return true;
    }

    /* A field can cross byte boundaries. Assemble bytes explicitly on either host endian. */
    uint32_t result = 0;
    unsigned done = 0;
    while (s->mode != PACKET_MEASURE && done < width) {
        size_t cursor = s->position + done;
        size_t index = cursor / BYTE_BITS;
        unsigned offset = (unsigned)(cursor % BYTE_BITS);
        unsigned take = BYTE_BITS - offset;
        if (take > width - done)
            take = width - done;
        uint32_t mask = (UINT32_C(1) << take) - 1;
        if (reading) {
            uint32_t byte = s->input[index];
            result |= ((byte >> offset) & mask) << done;
        } else {
            uint32_t part = ((*value >> done) & mask) << offset;
            if (offset == 0)
                s->output[index] = (uint8_t)part;
            else
                s->output[index] |= (uint8_t)part;
        }
        done += take;
    }
    if (reading)
        *value = result;
    s->position += width;
    return true;
}

bool packet_range(packet_stream_t *s, uint32_t *value, uint32_t minimum, uint32_t maximum)
{
    if (s == NULL || value == NULL || minimum > maximum)
        return false;
    uint32_t span = maximum - minimum;
    unsigned width = 0;
    for (uint32_t bits = span; bits != 0; bits >>= 1)
        width++;
    uint32_t code = 0;
    if (s->mode != PACKET_READ) {
        if (*value < minimum || *value > maximum)
            return false;
        code = *value - minimum;
    }
    if (!packet_bits(s, &code, width) || code > span)
        return false;
    if (s->mode == PACKET_READ)
        *value = code + minimum;
    return true;
}

bool packet_varuint(packet_stream_t *s, uint32_t *value)
{
    if (s == NULL || value == NULL)
        return false;
    uint32_t result = 0;
    for (unsigned shift = 0; shift <= VAR_LAST; shift += VAR_BITS) {
        uint32_t byte = 0;
        if (s->mode != PACKET_READ) {
            uint32_t remaining = *value >> shift;
            byte = remaining & (VAR_MORE - 1);
            if (remaining >= VAR_MORE)
                byte |= VAR_MORE;
        }
        if (!packet_bits(s, &byte, BYTE_BITS) || byte > (UINT32_MAX >> shift))
            return false;
        result |= (byte & (VAR_MORE - 1)) << shift;
        if (byte < VAR_MORE) {
            if (shift != 0 && byte == 0)
                return false; /* Noncanonical leading zero group. */
            if (s->mode == PACKET_READ)
                *value = result;
            return true;
        }
    }
    return false;
}

bool packet_quantize(packet_stream_t *s, float *value, float low, float high, unsigned width)
{
    if (s == NULL || value == NULL || !isfinite(low) || !isfinite(high) || low >= high ||
        width == 0 || width > MAX_PRECISION)
        return false;
    uint32_t maximum = (UINT32_C(1) << width) - 1;
    double span = (double)high - low;
    uint32_t code = 0;
    if (s->mode != PACKET_READ) {
        if (!isfinite(*value) || *value < low || *value > high)
            return false;
        code = (uint32_t)((((double)*value - low) / span) * maximum + ROUND_HALF);
    }
    if (!packet_bits(s, &code, width))
        return false;
    if (s->mode == PACKET_READ)
        *value = code == maximum ? high : (float)(low + span * code / maximum);
    return true;
}

static bool packet_constant(packet_stream_t *s, uint32_t expected, unsigned width)
{
    uint32_t value = expected;
    return packet_bits(s, &value, width) && value == expected;
}

bool packet_frame(packet_stream_t *s, packet_identity_t id,
                  packet_message_t *message, packet_ack_t *ack)
{
    if (s == NULL || message == NULL || ack == NULL || s->position != 0)
        return false;
    bool reading = s->mode == PACKET_READ;
    uint32_t seq = reading ? 0 : message->sequence;
    uint32_t size = reading ? 0 : message->size;
    uint32_t valid = reading || !ack->valid ? 0u : 1u;
    uint32_t latest = valid ? ack->latest : 0;
    uint32_t bits = valid ? ack->bits : 0;
    if (!packet_constant(s, id.protocol, WORD_BITS) ||
        !packet_constant(s, id.version, SHORT_BITS) ||
        !packet_constant(s, id.salt, WORD_BITS) || !packet_bits(s, &seq, SHORT_BITS) ||
        !packet_bits(s, &valid, BYTE_BITS) || valid > 1 || !packet_bits(s, &latest, SHORT_BITS) ||
        !packet_bits(s, &bits, WORD_BITS) || (!valid && (latest || bits)) ||
        !packet_bits(s, &size, SHORT_BITS) || size > PACKET_PAYLOAD)
        return false;
    size_t payload = size * BYTE_BITS;
    if (payload > s->limit - s->position || (reading && payload != s->limit - s->position))
        return false;
    if (reading) {
        message->sequence = (uint16_t)seq;
        message->size = (uint16_t)size;
        *ack = (packet_ack_t){valid != 0, (uint16_t)latest, bits};
        memcpy(message->data, s->input + PACKET_HEADER_BYTES, size);
    } else if (s->mode == PACKET_WRITE) {
        memcpy(s->output + PACKET_HEADER_BYTES, message->data, size);
    }
    s->position += payload;
    return true;
}

packet_status_t packet_enqueue(packet_tx_t *tx, const uint8_t *data, size_t size)
{
    if (tx == NULL || data == NULL || size == 0 || size > PACKET_PAYLOAD)
        return PACKET_INVALID;
    if ((uint16_t)(tx->next - tx->first) >= PACKET_WINDOW)
        return PACKET_FULL;
    packet_slot_t *slot = &tx->slots[tx->next % PACKET_WINDOW];
    slot->pending = true;
    slot->sent = false;
    slot->retried = false;
    slot->message.sequence = tx->next++;
    slot->message.size = (uint16_t)size;
    memcpy(slot->message.data, data, size);
    return PACKET_OK;
}

bool packet_due(packet_tx_t *tx, uint64_t now_ms, uint32_t retry_ms, packet_message_t *out)
{
    if (tx == NULL || out == NULL || retry_ms == 0)
        return false;
    uint16_t count = (uint16_t)(tx->next - tx->first);
    uint16_t seq = (uint16_t)(tx->first + tx->cursor);
    for (uint16_t checked = 0; checked < count; checked++) {
        if (seq == tx->next)
            seq = tx->first;
        packet_slot_t *slot = &tx->slots[seq % PACKET_WINDOW];
        seq++;
        if (!slot->pending)
            continue;
        if (slot->sent && (now_ms < slot->sent_ms || now_ms - slot->sent_ms < retry_ms))
            continue;
        slot->retried = slot->sent;
        slot->sent = true;
        slot->sent_ms = now_ms;
        tx->cursor = seq == tx->next ? 0 : (uint16_t)(seq - tx->first);
        *out = slot->message;
        return true;
    }
    /* A fully drained batch starts the next pass at the oldest outstanding message. */
    tx->cursor = 0;
    return false;
}

static void packet_sample(packet_tx_t *tx, const packet_slot_t *slot, uint64_t now_ms)
{
    double retry = slot->retried ? 1 : 0;
    if (!tx->has_sample)
        tx->retry_fraction = retry;
    tx->retry_fraction += SAMPLE_WEIGHT * (retry - tx->retry_fraction);
    tx->has_sample = true;
    if (!slot->retried) {
        double sample = (double)(now_ms - slot->sent_ms);
        if (!tx->has_rtt)
            tx->rtt_ms = sample;
        tx->rtt_ms += SAMPLE_WEIGHT * (sample - tx->rtt_ms);
        tx->has_rtt = true;
    }
}

size_t packet_confirm(packet_tx_t *tx, const packet_ack_t *ack, uint64_t now_ms)
{
    if (tx == NULL || ack == NULL || !ack->valid ||
        (uint16_t)(ack->latest - tx->first) >= (uint16_t)(tx->next - tx->first) ||
        !tx->slots[ack->latest % PACKET_WINDOW].sent)
        return 0;
    size_t confirmed = 0;
    for (uint16_t seq = tx->first; seq != tx->next; seq++) {
        packet_slot_t *slot = &tx->slots[seq % PACKET_WINDOW];
        if (slot->pending && slot->sent && now_ms >= slot->sent_ms && packet_acked(ack, seq)) {
            slot->pending = false;
            packet_sample(tx, slot, now_ms);
            confirmed++;
        }
    }
    while (tx->first != tx->next && !tx->slots[tx->first % PACKET_WINDOW].pending) {
        tx->first++;
        if (tx->cursor != 0)
            tx->cursor--;
    }
    /* A later receipt with an earlier gap should put its retry first when due. */
    if (confirmed && (uint16_t)(ack->latest - tx->first) < (uint16_t)(tx->next - tx->first))
        tx->cursor = 0;
    return confirmed;
}

bool packet_accept(packet_rx_t *rx, const packet_message_t *message)
{
    if (rx == NULL || message == NULL || !message->size || message->size > PACKET_PAYLOAD ||
        (uint16_t)(message->sequence - rx->next) >= PACKET_WINDOW)
        return false;
    packet_message_t *slot = &rx->slots[message->sequence % PACKET_WINDOW];
    if (slot->size || !packet_record(&rx->ack, message->sequence))
        return false;
    *slot = *message;
    return true;
}

bool packet_pop(packet_rx_t *rx, packet_message_t *out)
{
    if (rx == NULL || out == NULL)
        return false;
    packet_message_t *slot = &rx->slots[rx->next % PACKET_WINDOW];
    if (!slot->size)
        return false;
    *out = *slot;
    slot->size = 0;
    rx->next++;
    return true;
}
