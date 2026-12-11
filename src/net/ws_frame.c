/* ws_frame.c: binary frames, interleaved controls and bounded fragment reassembly. */

#include <assert.h>
#include <string.h>

#include "ws.h"

enum {
    WS_FIN = 128,
    WS_RSV = 112,
    WS_OPCODE = 15,
    WS_EXT16 = 126,
    WS_EXT64 = 127,
    WS_BITS = 8,
    WS_SHORT = 2,
    WS_LONG = 8,
    WS_BASE = 2
};

/* Reads the canonical RFC length before any payload access. */
static ws_status_t ws_length(uint64_t *out, size_t *header, const uint8_t *bytes, size_t size);
/* Validates a close code and the UTF-8 reason if present. */
static bool ws_close_valid(const uint8_t *bytes, size_t size);
/* Returns true for complete, shortest-form Unicode scalar sequences. */
static bool ws_utf8(const uint8_t *bytes, size_t size);

ws_status_t ws_frame(ws_message_t *message, ws_result_t *out, const uint8_t *bytes, size_t size,
                     bool masked)
{
    if (size < WS_BASE)
        return WS_MORE;
    bool fin = (bytes[0] & WS_FIN) != 0;
    uint8_t op = bytes[0] & WS_OPCODE;
    bool control = op >= WS_CLOSE;
    if ((bytes[0] & WS_RSV) || ((bytes[1] & WS_FIN) != 0) != masked ||
        (control && (!fin || op > WS_PONG)) ||
        (!control && op != (message->fragmented ? WS_CONTINUE : WS_BINARY)))
        return WS_INVALID;
    uint64_t length = 0;
    size_t header = 0;
    ws_status_t status = ws_length(&length, &header, bytes, size);
    if (status != WS_READY)
        return status;
    size_t used = !control && message->fragmented ? message->size : 0;
    if (length > (control ? WS_CONTROL_BYTES : NET_DATAGRAM_BYTES - used))
        return WS_INVALID;
    const uint8_t *key = bytes + header;
    header += masked ? WS_MASK_BYTES : 0;
    if (size < header + length)
        return WS_MORE;
    *out = (ws_result_t){.opcode = op, .consumed = header + (size_t)length};
    uint8_t *dest = control ? out->bytes : message->bytes + used;
    for (size_t i = 0; i < length; i++)
        dest[i] = bytes[header + i] ^ (masked ? key[i % WS_MASK_BYTES] : 0);
    if (control) {
        out->size = (size_t)length;
        return op == WS_CLOSE && !ws_close_valid(dest, out->size) ? WS_INVALID : WS_READY;
    }
    message->size = used + (size_t)length;
    message->fragmented = !fin;
    out->message = fin;
    return WS_READY;
}

size_t ws_write(uint8_t *out, uint8_t opcode, const uint8_t *bytes, size_t size,
                const uint8_t *mask)
{
    assert(size <= NET_DATAGRAM_BYTES && out != NULL);
    out[0] = WS_FIN | opcode;
    size_t header = WS_BASE;
    if (size <= WS_CONTROL_BYTES) {
        out[1] = (uint8_t)size;
    } else {
        out[1] = WS_EXT16;
        out[header++] = (uint8_t)(size >> WS_BITS);
        out[header++] = (uint8_t)size;
    }
    if (mask != NULL) {
        out[1] |= WS_FIN;
        memcpy(out + header, mask, WS_MASK_BYTES);
        header += WS_MASK_BYTES;
    }
    for (size_t i = 0; i < size; i++)
        out[header + i] = bytes[i] ^ (mask == NULL ? 0 : mask[i % WS_MASK_BYTES]);
    return header + size;
}

static ws_status_t ws_length(uint64_t *out, size_t *header, const uint8_t *bytes, size_t size)
{
    uint8_t tag = bytes[1] & WS_EXT64;
    *header = WS_BASE;
    if (tag < WS_EXT16) {
        *out = tag;
        return WS_READY;
    }
    size_t width = tag == WS_EXT16 ? WS_SHORT : WS_LONG;
    if (size < WS_BASE + width)
        return WS_MORE;
    uint64_t value = 0;
    for (size_t i = 0; i < width; i++)
        value = (value << WS_BITS) | bytes[WS_BASE + i];
    if (value < WS_EXT16 || (width == WS_LONG && (value <= UINT16_MAX || value > INT64_MAX)))
        return WS_INVALID;
    *header += width;
    *out = value;
    return WS_READY;
}

static bool ws_close_valid(const uint8_t *bytes, size_t size)
{
    if (size < WS_SHORT)
        return size == 0;
    unsigned code = ((unsigned)bytes[0] << WS_BITS) | bytes[1];
    if (code < 1000 || code == 1004 || code == 1005 || code == 1006 ||
        (code > 1014 && code < 3000) || code > 4999)
        return false;
    return ws_utf8(bytes + WS_SHORT, size - WS_SHORT);
}

static bool ws_utf8(const uint8_t *bytes, size_t size)
{
    for (size_t i = 0; i < size;) {
        unsigned a = bytes[i++];
        if (a < 0x80)
            continue;
        if (a < 0xc2 || a > 0xf4)
            return false;
        size_t tail = a < 0xe0 ? 1u : (a < 0xf0 ? 2u : 3u);
        if (size - i < tail)
            return false;
        unsigned b = bytes[i];
        if ((a == 0xe0 && b < 0xa0) || (a == 0xed && b > 0x9f) || (a == 0xf0 && b < 0x90) ||
            (a == 0xf4 && b > 0x8f))
            return false;
        for (size_t j = 0; j < tail; j++) {
            if ((bytes[i++] & 0xc0) != 0x80)
                return false;
        }
    }
    return true;
}
