/* ws_digest.c: SHA-1 and Base64 for the RFC 6455 upgrade challenge. */

#include <assert.h>
#include <string.h>

#include "ws.h"

enum {
    SHA_BLOCK = 64,
    SHA_WORD = 4,
    SHA_BITS = 8,
    SHA_LENGTH_AT = 56,
    SHA_ROUNDS = 80,
    SHA_GROUP = 20,
    SHA_INITIAL_WORDS = 16,
    SHA_STATE = 5,
    BASE64_GROUP = 3,
    BASE64_MASK = 63,
    SHA_PADDING = 0x80,
    SHA_WORD_BITS = 32,
    SHA_FIRST_ROTATE = 5,
    SHA_SECOND_ROTATE = 30,
    BASE64_LOW = 6,
    BASE64_MIDDLE = 12,
    BASE64_HIGH = 18,
    BASE64_FIRST_BYTE = 16,
    BASE64_SECOND_BYTE = 8
};
static const char WS_ALPHABET[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static const char WS_GUID[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

/* Rotates one 32-bit SHA word. */
static uint32_t ws_rotate(uint32_t value, unsigned shift);
/* Compresses one padded 64-byte block into the running digest. */
static void ws_compress(uint32_t state[SHA_STATE], const uint8_t *block);

void ws_sha1(uint8_t out[WS_DIGEST_BYTES], const uint8_t *bytes, size_t size)
{
    uint32_t state[SHA_STATE] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
    uint64_t bits = (uint64_t)size * SHA_BITS;
    while (size >= SHA_BLOCK) {
        ws_compress(state, bytes);
        bytes += SHA_BLOCK;
        size -= SHA_BLOCK;
    }
    uint8_t tail[SHA_BLOCK] = {0};
    memcpy(tail, bytes, size);
    tail[size] = SHA_PADDING;
    if (size >= SHA_LENGTH_AT) {
        ws_compress(state, tail);
        memset(tail, 0, sizeof(tail));
    }
    for (size_t i = 0; i < sizeof(bits); i++)
        tail[SHA_BLOCK - 1 - i] = (uint8_t)(bits >> (SHA_BITS * i));
    ws_compress(state, tail);
    for (size_t i = 0; i < WS_DIGEST_BYTES; i++)
        out[i] = (uint8_t)(state[i / SHA_WORD] >> (SHA_BITS * (SHA_WORD - 1 - i % SHA_WORD)));
}

void ws_base64(char *out, const uint8_t *bytes, size_t size)
{
    for (size_t i = 0; i < size; i += BASE64_GROUP) {
        size_t left = size - i;
        uint32_t v = (uint32_t)bytes[i] << BASE64_FIRST_BYTE;
        if (left > 1)
            v |= (uint32_t)bytes[i + 1] << BASE64_SECOND_BYTE;
        if (left > 2)
            v |= bytes[i + 2];
        *out++ = WS_ALPHABET[(v >> BASE64_HIGH) & BASE64_MASK];
        *out++ = WS_ALPHABET[(v >> BASE64_MIDDLE) & BASE64_MASK];
        *out++ = left > 1 ? WS_ALPHABET[(v >> BASE64_LOW) & BASE64_MASK] : '=';
        *out++ = left > 2 ? WS_ALPHABET[v & BASE64_MASK] : '=';
    }
    *out = '\0';
}

void ws_accept_key(char out[WS_ACCEPT_CHARS + 1], const char *key)
{
    assert(strlen(key) == WS_KEY_CHARS);
    uint8_t input[WS_KEY_CHARS + sizeof(WS_GUID) - 1];
    memcpy(input, key, WS_KEY_CHARS);
    memcpy(input + WS_KEY_CHARS, WS_GUID, sizeof(WS_GUID) - 1);
    uint8_t digest[WS_DIGEST_BYTES];
    ws_sha1(digest, input, sizeof(input));
    ws_base64(out, digest, sizeof(digest));
}

static uint32_t ws_rotate(uint32_t value, unsigned shift)
{
    return (value << shift) | (value >> (SHA_WORD_BITS - shift));
}

static void ws_compress(uint32_t state[SHA_STATE], const uint8_t *block)
{
    static const uint32_t constants[] = {0x5a827999, 0x6ed9eba1, 0x8f1bbcdc, 0xca62c1d6};
    uint32_t w[SHA_ROUNDS] = {0};
    for (size_t i = 0; i < SHA_BLOCK; i++)
        w[i / SHA_WORD] = (w[i / SHA_WORD] << SHA_BITS) | block[i];
    for (size_t i = SHA_INITIAL_WORDS; i < SHA_ROUNDS; i++)
        w[i] = ws_rotate(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
    for (size_t i = 0; i < SHA_ROUNDS; i++) {
        uint32_t f = b ^ c ^ d;
        size_t group = i / SHA_GROUP;
        if (group == 0)
            f = (b & c) | (~b & d);
        if (group == 2)
            f = (b & c) | (b & d) | (c & d);
        uint32_t next = ws_rotate(a, SHA_FIRST_ROTATE) + f + e + w[i] + constants[group];
        e = d;
        d = c;
        c = ws_rotate(b, SHA_SECOND_ROTATE);
        b = a;
        a = next;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
}
