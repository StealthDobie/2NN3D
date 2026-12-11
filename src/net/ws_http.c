/* ws_http.c: bounded HTTP upgrade parsing for the native WebSocket carrier. */

#include <assert.h>
#include <string.h>

#include "ws.h"

typedef struct {
    char text[WS_HEADER_BYTES + 1];
    char *start, *host, *key, *origin, *version, *accept;
    bool connection, upgrade, extension;
} ws_headers_t;

/* Isolates the header from any following frames. */
static ws_status_t ws_headers(ws_headers_t *headers, const uint8_t *bytes, size_t size,
                              size_t *consumed);
/* Stores only handshake fields and rejects ambiguous singleton headers. */
static bool ws_field(ws_headers_t *headers, char *line);
/* Matches an HTTP name using ASCII case folding. */
static bool ws_equal(const char *text, size_t size, const char *name);
/* Recognizes a comma-separated upgrade token with optional whitespace. */
static bool ws_token(const char *list, const char *name);
/* Checks the canonical Base64 encoding of a 16-byte nonce. */
static bool ws_key_valid(const char *key);
/* Checks the HTTP/1.1 request line and origin allowlist. */
static bool ws_allowed(const ws_headers_t *headers, const net_config_t *config);

ws_status_t ws_request(const uint8_t *bytes, size_t size, const net_config_t *config,
                       char accept[WS_ACCEPT_CHARS + 1], size_t *consumed)
{
    ws_headers_t headers = {0};
    ws_status_t status = ws_headers(&headers, bytes, size, consumed);
    if (status != WS_READY)
        return status;
    if (!ws_allowed(&headers, config) || !ws_key_valid(headers.key) || headers.version == NULL ||
        strcmp(headers.version, "13") != 0)
        return WS_INVALID;
    ws_accept_key(accept, headers.key);
    return WS_READY;
}

ws_status_t ws_response(const uint8_t *bytes, size_t size, const char *accept, size_t *consumed)
{
    ws_headers_t headers = {0};
    ws_status_t status = ws_headers(&headers, bytes, size, consumed);
    if (status != WS_READY)
        return status;
    static const char prefix[] = "HTTP/1.1 101 ";
    return strncmp(headers.start, prefix, sizeof(prefix) - 1) == 0 && headers.connection &&
                   headers.upgrade && !headers.extension && headers.accept != NULL &&
                   strcmp(headers.accept, accept) == 0
               ? WS_READY
               : WS_INVALID;
}

static ws_status_t ws_headers(ws_headers_t *headers, const uint8_t *bytes, size_t size,
                              size_t *consumed)
{
    static const char end[] = "\r\n\r\n";
    size_t limit = size < WS_HEADER_BYTES ? size : WS_HEADER_BYTES;
    size_t n = 0;
    for (; n < limit; n++) {
        uint8_t c = bytes[n];
        if ((c < ' ' && c != '\t' && c != '\r' && c != '\n') || c >= 127)
            return WS_INVALID;
        if ((c == '\n' && (n == 0 || bytes[n - 1] != '\r')) ||
            (n > 0 && bytes[n - 1] == '\r' && c != '\n'))
            return WS_INVALID;
        if (n + 1 >= sizeof(end) - 1 &&
            memcmp(bytes + (n + 2 - sizeof(end)), end, sizeof(end) - 1) == 0)
            break;
    }
    if (n == limit)
        return limit == WS_HEADER_BYTES ? WS_INVALID : WS_MORE;
    *consumed = n + 1;
    memcpy(headers->text, bytes, *consumed);
    char *line = headers->text;
    headers->start = line;
    for (size_t i = 0; i <= WS_HEADERS + 1; i++) {
        char *next = strstr(line, "\r\n");
        assert(next != NULL);
        *next = '\0';
        if (*line == '\0')
            return i > 0 ? WS_READY : WS_INVALID;
        if (i > 0 && (i > WS_HEADERS || !ws_field(headers, line)))
            return WS_INVALID;
        line = next + 2;
    }
    return WS_INVALID;
}

static bool ws_equal(const char *text, size_t size, const char *name)
{
    if (strlen(name) != size)
        return false;
    for (size_t i = 0; i < size; i++) {
        char c = text[i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c + ('a' - 'A'));
        if (c != name[i])
            return false;
    }
    return true;
}

static bool ws_token(const char *list, const char *name)
{
    while (*list) {
        list += strspn(list, " \t,");
        size_t length = strcspn(list, ",");
        size_t trimmed = length;
        while (trimmed && (list[trimmed - 1] == ' ' || list[trimmed - 1] == '\t'))
            trimmed--;
        if (ws_equal(list, trimmed, name))
            return true;
        list += length;
    }
    return false;
}

static bool ws_field(ws_headers_t *h, char *line)
{
    char *colon = strchr(line, ':');
    if (colon == NULL || colon == line)
        return false;
    size_t n = (size_t)(colon - line);
    static const char names[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789!#$%&'*+-.^_`|~";
    if (strspn(line, names) != n)
        return false;
    char *value = colon + 1;
    value += strspn(value, " \t");
    size_t len = strlen(value);
    while (len && (value[len - 1] == '\t' || value[len - 1] == ' '))
        value[--len] = '\0';
    /* Each of these fields must appear once at most. Comma-list headers accumulate tokens. */
    struct {
        const char *name;
        char **slot;
    } singletons[] = {{"host", &h->host},
                      {"origin", &h->origin},
                      {"sec-websocket-key", &h->key},
                      {"sec-websocket-version", &h->version},
                      {"sec-websocket-accept", &h->accept}};
    for (size_t i = 0; i < sizeof(singletons) / sizeof(singletons[0]); i++) {
        if (!ws_equal(line, n, singletons[i].name))
            continue;
        char **slot = singletons[i].slot;
        if (*slot != NULL || *value == '\0')
            return false;
        *slot = value;
        return true;
    }
    if (ws_equal(line, n, "connection"))
        h->connection |= ws_token(value, "upgrade");
    else if (ws_equal(line, n, "upgrade"))
        h->upgrade |= ws_token(value, "websocket");
    else if (ws_equal(line, n, "sec-websocket-extensions") ||
             ws_equal(line, n, "sec-websocket-protocol"))
        h->extension = true;
    return true;
}

static bool ws_key_valid(const char *key)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (key == NULL || strlen(key) != WS_KEY_CHARS || strspn(key, alphabet) != WS_KEY_CHARS - 2)
        return false;
    return strcmp(key + WS_KEY_CHARS - 2, "==") == 0 &&
           strchr("AQgw", key[WS_KEY_CHARS - 3]) != NULL;
}

static bool ws_allowed(const ws_headers_t *h, const net_config_t *config)
{
    static const char prefix[] = "GET /";
    if (!h->connection || !h->upgrade || h->host == NULL || h->origin == NULL ||
        strncmp(h->start, prefix, sizeof(prefix) - 1) != 0)
        return false;
    const char *path = h->start + sizeof(prefix) - 1;
    size_t length = strcspn(path, " \t");
    if (strcmp(path + length, " HTTP/1.1") != 0)
        return false;
    for (size_t i = 0; i < config->origin_count; i++) {
        if (strcmp(config->origins[i], h->origin) == 0)
            return true;
    }
    return false;
}
