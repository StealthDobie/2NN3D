/* Exercises both sides of the HTTP upgrade using the native carrier's pure parser. */

#include <stdlib.h>

#include "ws.h"

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    static const char *const origins[] = {"http://localhost"};
    net_config_t config = {.origins = origins, .origin_count = 1};
    char accept[WS_ACCEPT_CHARS + 1] = {0};
    size_t consumed = 0;
    if (ws_request(bytes, size, &config, accept, &consumed) == WS_READY &&
        (consumed > size || consumed > WS_HEADER_BYTES))
        abort();
    if (ws_response(bytes, size, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=", &consumed) == WS_READY &&
        (consumed > size || consumed > WS_HEADER_BYTES))
        abort();
    return 0;
}
