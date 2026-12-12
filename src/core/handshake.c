/* Stateless admission followed by a fixed-size session at each end. */
#include "nn3d/handshake.h"

enum {
    BYTE_BITS = 8,
    SHORT_BITS = 16,
    WORD_BITS = 32,
    CONTROL_TAG = 0xC1
};

_Static_assert(HANDSHAKE_BYTES <= sizeof(((net_event_t *)0)->bytes), "One frame per datagram");

/* Serialize the low word first with the same checked operations as packet_frame. */
static bool handshake_wide(packet_stream_t *stream, uint64_t *value);
/* Fold the server cookie into the nonzero salt used by packet_identity_t. */
static uint32_t handshake_salt(uint64_t cookie);
/* Check the required and reserved fields for each wire kind. */
static bool handshake_canonical(const handshake_message_t *msg);
/* Compare build identifiers before considering a salt or a challenge. */
static bool handshake_game(packet_identity_t a, packet_identity_t b);
/* Construct one complete control datagram for a previously validated session. */
static bool handshake_emit(const handshake_t *s, handshake_kind_t kind, uint8_t *out);
/* Handle an unknown address without touching the slot until a valid challenge echo. */
static bool handshake_admit(handshake_t *s, const handshake_server_t *server, net_peer_t peer,
                            uint64_t now, const handshake_message_t *msg, uint8_t *out);
/* Expire attempts and live sessions, even if the application receives before polling. */
static bool handshake_live(handshake_t *s, uint64_t now);

static bool handshake_wide(packet_stream_t *stream, uint64_t *value)
{
    uint32_t low = (uint32_t)*value, high = (uint32_t)(*value >> WORD_BITS);
    if (!packet_bits(stream, &low, WORD_BITS) || !packet_bits(stream, &high, WORD_BITS))
        return false;
    *value = low | ((uint64_t)high << WORD_BITS);
    return true;
}

static uint32_t handshake_salt(uint64_t cookie)
{
    uint32_t salt = (uint32_t)(cookie ^ (cookie >> WORD_BITS));
    return salt ? salt : 1;
}

static bool handshake_canonical(const handshake_message_t *msg)
{
    if (!msg->nonce)
        return false;
    uint32_t salt = msg->identity.salt;
    switch (msg->kind) {
    case HANDSHAKE_REQUEST:
        return !salt && !msg->cookie && !msg->issued_ms;
    case HANDSHAKE_CHALLENGE:
    case HANDSHAKE_RESPONSE:
        return !salt && msg->cookie;
    case HANDSHAKE_CONNECTED:
        return msg->cookie && salt == handshake_salt(msg->cookie);
    case HANDSHAKE_KEEPALIVE:
    case HANDSHAKE_DISCONNECT:
        return salt && !msg->cookie && !msg->issued_ms;
    default:
        return false;
    }
}

bool handshake_message(packet_stream_t *stream, handshake_message_t *message)
{
    if (stream == NULL || message == NULL || stream->position)
        return false;
    bool reading = stream->mode == PACKET_READ;
    if (reading && stream->limit != HANDSHAKE_BYTES * BYTE_BITS)
        return false;
    handshake_message_t msg = reading ? (handshake_message_t){0} : *message;
    uint32_t tag = CONTROL_TAG, kind = (uint32_t)msg.kind, version = msg.identity.version;
    /* At byte 12 packet_frame requires a boolean ack flag. The formats are disjoint. */
    if (!packet_bits(stream, &msg.identity.protocol, WORD_BITS) ||
        !handshake_wide(stream, &msg.nonce) ||
        !packet_bits(stream, &tag, BYTE_BITS) || tag != CONTROL_TAG ||
        !packet_bits(stream, &kind, BYTE_BITS) ||
        !packet_bits(stream, &version, SHORT_BITS) ||
        !packet_bits(stream, &msg.identity.salt, WORD_BITS) ||
        !handshake_wide(stream, &msg.issued_ms) ||
        !handshake_wide(stream, &msg.cookie))
        return false;
    msg.kind = (handshake_kind_t)kind;
    msg.identity.version = (uint16_t)version;
    if (!handshake_canonical(&msg))
        return false;
    if (reading)
        *message = msg;
    return true;
}

static bool handshake_game(packet_identity_t a, packet_identity_t b)
{
    return a.protocol == b.protocol && a.version == b.version;
}

static bool handshake_emit(const handshake_t *s, handshake_kind_t kind, uint8_t *out)
{
    handshake_message_t msg = {.identity = s->identity, .kind = kind, .nonce = s->nonce};
    if (kind == HANDSHAKE_CHALLENGE || kind == HANDSHAKE_RESPONSE ||
        kind == HANDSHAKE_CONNECTED) {
        msg.issued_ms = s->issued_ms;
        msg.cookie = s->cookie;
    }
    packet_stream_t stream = packet_writer(out, HANDSHAKE_BYTES);
    return handshake_message(&stream, &msg);
}

handshake_status_t handshake_init(handshake_t *client, packet_identity_t game,
                                  net_peer_t peer, uint64_t nonce, uint64_t now_ms)
{
    if (!client || !peer.id || !nonce || game.salt)
        return HANDSHAKE_INVALID;
    *client = (handshake_t){.phase = HANDSHAKE_REQUESTING, .identity = game, .peer = peer,
                            .nonce = nonce, .heard_ms = now_ms};
    return HANDSHAKE_OK;
}

static bool handshake_admit(handshake_t *s, const handshake_server_t *server, net_peer_t peer,
                            uint64_t now, const handshake_message_t *msg, uint8_t *out)
{
    if (!server || !server->cookie || server->game.salt ||
        !handshake_game(server->game, msg->identity))
        return false;
    bool request = msg->kind == HANDSHAKE_REQUEST;
    if (!request && (msg->kind != HANDSHAKE_RESPONSE || now < msg->issued_ms ||
                     now - msg->issued_ms >= HANDSHAKE_TIMEOUT_MS))
        return false;
    uint64_t issued = request ? now : msg->issued_ms;
    uint64_t cookie = server->cookie(server->context, peer, msg->nonce, issued);
    if (!cookie)
        return false;
    handshake_t pending = {.identity = server->game, .nonce = msg->nonce,
                           .cookie = cookie, .issued_ms = issued};
    if (request)
        return handshake_emit(&pending, HANDSHAKE_CHALLENGE, out);
    if (cookie != msg->cookie)
        return false;

    pending.phase = HANDSHAKE_OPEN;
    pending.identity.salt = handshake_salt(cookie);
    pending.peer = peer;
    pending.server = true;
    pending.heard_ms = pending.sent_ms = now;
    pending.sent = true;
    *s = pending;
    return handshake_emit(s, HANDSHAKE_CONNECTED, out);
}

static bool handshake_live(handshake_t *s, uint64_t now)
{
    if (s->phase != HANDSHAKE_OPEN && s->phase != HANDSHAKE_REQUESTING &&
        s->phase != HANDSHAKE_RESPONDING)
        return false;
    if (now < s->heard_ms || (s->sent && now < s->sent_ms))
        return false;
    if (now - s->heard_ms >= HANDSHAKE_TIMEOUT_MS) {
        s->phase = HANDSHAKE_TIMED_OUT;
        return false;
    }
    return true;
}

bool handshake_activity(handshake_t *s, net_peer_t peer, packet_identity_t identity,
                        uint64_t now_ms)
{
    if (!s || s->phase != HANDSHAKE_OPEN || s->peer.id != peer.id ||
        !handshake_game(s->identity, identity) || s->identity.salt != identity.salt ||
        !handshake_live(s, now_ms))
        return false;
    s->heard_ms = now_ms;
    return true;
}

bool handshake_receive(handshake_t *s, const handshake_server_t *server, net_peer_t peer,
                       uint64_t now_ms, const uint8_t *data, size_t size,
                       uint8_t out[HANDSHAKE_BYTES])
{
    handshake_message_t msg;
    packet_stream_t stream = packet_reader(data, size);
    if (!s || !out || !peer.id || !handshake_message(&stream, &msg))
        return false;
    if (s->phase == HANDSHAKE_IDLE)
        return handshake_admit(s, server, peer, now_ms, &msg, out);
    if (peer.id != s->peer.id || s->nonce != msg.nonce ||
        !handshake_game(s->identity, msg.identity) || !handshake_live(s, now_ms))
        return false;
    if (s->phase == HANDSHAKE_REQUESTING && msg.kind == HANDSHAKE_CHALLENGE) {
        /* Stick to the first challenge. Reordered requests may have generated others. */
        s->phase = HANDSHAKE_RESPONDING;
        s->cookie = msg.cookie;
        s->issued_ms = msg.issued_ms;
        s->sent = true;
        s->sent_ms = now_ms;
        return handshake_emit(s, HANDSHAKE_RESPONSE, out);
    }
    bool same = msg.cookie == s->cookie && msg.issued_ms == s->issued_ms;
    if (s->phase == HANDSHAKE_RESPONDING && msg.kind == HANDSHAKE_CONNECTED && same) {
        s->identity = msg.identity;
        s->phase = HANDSHAKE_OPEN;
        s->heard_ms = now_ms;
        return false;
    }
    if (s->phase != HANDSHAKE_OPEN)
        return false;
    /* A lost CONNECTED triggers another response. Reissue the confirmation without
     * reopening the slot or extending the lifetime on an unsalted packet. */
    if (s->server && msg.kind == HANDSHAKE_RESPONSE && same &&
        now_ms - s->issued_ms < HANDSHAKE_TIMEOUT_MS)
        return handshake_emit(s, HANDSHAKE_CONNECTED, out);
    if (msg.kind != HANDSHAKE_KEEPALIVE && msg.kind != HANDSHAKE_DISCONNECT)
        return false;
    if (!handshake_activity(s, peer, msg.identity, now_ms))
        return false;
    if (msg.kind == HANDSHAKE_DISCONNECT)
        s->phase = HANDSHAKE_CLOSED;
    return false;
}

bool handshake_poll(handshake_t *s, uint64_t now_ms, uint8_t out[HANDSHAKE_BYTES])
{
    if (!s || !out || (s->sent && now_ms < s->sent_ms))
        return false;
    if (s->phase != HANDSHAKE_CLOSING && !handshake_live(s, now_ms))
        return false;
    uint64_t interval = s->phase == HANDSHAKE_OPEN ? HANDSHAKE_KEEPALIVE_MS
                                                   : HANDSHAKE_RETRY_MS;
    if (s->sent && now_ms - s->sent_ms < interval)
        return false;
    handshake_kind_t kind;
    switch (s->phase) {
    case HANDSHAKE_REQUESTING: kind = HANDSHAKE_REQUEST; break;
    case HANDSHAKE_RESPONDING: kind = HANDSHAKE_RESPONSE; break;
    case HANDSHAKE_OPEN: kind = HANDSHAKE_KEEPALIVE; break;
    case HANDSHAKE_CLOSING: kind = HANDSHAKE_DISCONNECT; break;
    default: return false;
    }
    if (!handshake_emit(s, kind, out))
        return false;
    s->sent_ms = now_ms;
    s->sent = true;
    if (kind == HANDSHAKE_DISCONNECT && ++s->notices == HANDSHAKE_NOTICES)
        s->phase = HANDSHAKE_CLOSED;
    return true;
}

void handshake_disconnect(handshake_t *s)
{
    if (!s)
        return;
    if (s->phase == HANDSHAKE_OPEN) {
        s->phase = HANDSHAKE_CLOSING;
        s->sent = false;
    } else if (s->phase == HANDSHAKE_REQUESTING || s->phase == HANDSHAKE_RESPONDING) {
        s->phase = HANDSHAKE_CLOSED;
    }
}
