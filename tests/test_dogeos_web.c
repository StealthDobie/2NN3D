/* Exercise the page boundary with actual Wasm storage and a simulated host. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/dogeos_web.h"

#define CHECK(expr) do { if (!(expr)) { puts(#expr); return EXIT_FAILURE; } } while (0)

/* Install the page host for this module. */
extern void test_install(void);

/* Return nonzero if cancelling prevents retry until the next poll. */
extern int test_cancel(void);

/* Retry, reject stale and malformed data, then report two stack-backed strings. */
extern int test_sign_in(void);

/* Verify that old closures cannot begin or finish sessions after rebinding. */
extern int test_reuse(void);

int main(void)
{
    dogeos_t session;
    dogeos_t other;
    dogeos_event_t event;
    CHECK(dogeos_web_init(&session) == DOGEOS_UNAVAILABLE);
    test_install();
    CHECK(dogeos_web_init(&session) == DOGEOS_OK);
    CHECK(dogeos_web_init(&other) == DOGEOS_UNAVAILABLE);
    CHECK(test_cancel());
    CHECK(dogeos_poll(&session, &event) == DOGEOS_OK);
    CHECK(event.kind == DOGEOS_CANCELLED);
    uint64_t cancelled = event.request;
    CHECK(test_sign_in());
    CHECK(dogeos_poll(&session, &event) == DOGEOS_OK);
    CHECK(event.kind == DOGEOS_CONNECTED && event.chain == 1 && !event.fixture);
    CHECK(strcmp(event.text, "0xaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") == 0);
    uint64_t connected = event.request;
    CHECK(connected != cancelled);
    CHECK(dogeos_poll(&session, &event) == DOGEOS_OK);
    CHECK(event.kind == DOGEOS_SIGNED_IN && event.request == connected);
    CHECK(strcmp(event.text, "player_7") == 0);
    dogeos_web_deinit(&session);
    CHECK(dogeos_web_init(&session) == DOGEOS_OK);
    CHECK(test_reuse());
    dogeos_web_deinit(&session);
    return EXIT_SUCCESS;
}
