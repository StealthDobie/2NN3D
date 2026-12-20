/* Exercise the public game and host APIs without a wallet, clock or network. */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/dogeos.h"

#define CHECK(expr) dogeos_check((expr), #expr, __LINE__)
#define TEST_CODE "CK83-FPLX"
#define TEST_PLAYER "player_7"
#define TEST_ADDRESS "0x1234567890ABCDEF1234567890abcdef12345678"

/* Stop at the first failing assertion, including in Release builds. */
static void dogeos_check(bool passed, const char *expression, size_t line);

/* Read exactly one expected public event for the borrowed live session. */
static void dogeos_expect(dogeos_t *session, uint64_t request, dogeos_kind_t kind,
                          const char *text);

/* Exercise all three progress events before polling. */
static void dogeos_progress(void);

/* Late callbacks cannot sign in after cancellation, storage reuse or another game's login. */
static void dogeos_lifetime(void);

/* Ensure every way to exit clears obsolete progress, including unread success. */
static void dogeos_closures(void);

/* Reject malformed fields without consuming the request. */
static void dogeos_payloads(void);

/* Check required pointers and inactive sessions. */
static void dogeos_arguments(void);

int main(void)
{
    dogeos_arguments();
    dogeos_progress();
    dogeos_lifetime();
    dogeos_closures();
    dogeos_payloads();
    return EXIT_SUCCESS;
}

static void dogeos_check(bool passed, const char *expression, size_t line)
{
    if (passed)
        return;
    fprintf(stderr, "DogeOS check failed on line %zu: %s\n", line, expression);
    exit(EXIT_FAILURE);
}

static void dogeos_expect(dogeos_t *session, uint64_t request, dogeos_kind_t kind, const char *text)
{
    dogeos_event_t event = {0};
    CHECK(dogeos_poll(session, &event) == DOGEOS_OK);
    CHECK(event.request == request);
    CHECK(event.kind == kind);
    CHECK(event.chain == (kind == DOGEOS_CONNECTED ? 1u : 0u));
    CHECK(strcmp(event.text, text) == 0);
}

static void dogeos_progress(void)
{
    dogeos_t session = {0};
    uint64_t request = 0;
    CHECK(dogeos_init(&session) == DOGEOS_OK);
    CHECK(dogeos_begin(&session, &request) == DOGEOS_OK);
    CHECK(request != 0);
    uint64_t other = 0;
    CHECK(dogeos_begin(&session, &other) == DOGEOS_BUSY && other == 0);
    dogeos_event_t code = {.request = request, .kind = DOGEOS_PAIRING, .text = TEST_CODE};
    CHECK(dogeos_report(&session, &code) == DOGEOS_OK);
    CHECK(dogeos_report(&session, &code) == DOGEOS_ERR_STATE);
    dogeos_event_t wallet = {
        .request = request, .kind = DOGEOS_CONNECTED, .chain = 1, .text = TEST_ADDRESS
    };
    CHECK(dogeos_report(&session, &wallet) == DOGEOS_OK);
    CHECK(dogeos_report(&session, &code) == DOGEOS_ERR_STATE);
    CHECK(dogeos_logout(&session, request) == DOGEOS_ERR_STATE);
    dogeos_event_t login = {.request = request, .kind = DOGEOS_SIGNED_IN, .text = TEST_PLAYER};
    CHECK(dogeos_report(&session, &login) == DOGEOS_OK);
    CHECK(dogeos_report(&session, &login) == DOGEOS_ERR_STATE);
    CHECK(dogeos_cancel(&session, request) == DOGEOS_ERR_STATE);
    wallet.text[0] = 'X';
    dogeos_expect(&session, request, DOGEOS_PAIRING, TEST_CODE);
    dogeos_expect(&session, request, DOGEOS_CONNECTED, TEST_ADDRESS);
    dogeos_expect(&session, request, DOGEOS_SIGNED_IN, TEST_PLAYER);
    CHECK(dogeos_poll(&session, &wallet) == DOGEOS_EMPTY && wallet.text[0] == 'X');
    CHECK(dogeos_begin(&session, &other) == DOGEOS_BUSY);
    CHECK(dogeos_logout(&session, request) == DOGEOS_OK);
    dogeos_expect(&session, request, DOGEOS_SIGNED_OUT, "");
    dogeos_deinit(&session);
}

static void dogeos_lifetime(void)
{
    dogeos_t session = {0};
    dogeos_t second = {0};
    uint64_t first = 0;
    uint64_t next = 0;
    CHECK(dogeos_init(&session) == DOGEOS_OK);
    CHECK(dogeos_init(&second) == DOGEOS_OK);
    CHECK(dogeos_begin(&session, &first) == DOGEOS_OK);
    CHECK(dogeos_begin(&second, &next) == DOGEOS_OK);
    dogeos_event_t late = {.request = first, .kind = DOGEOS_SIGNED_IN, .text = TEST_PLAYER};
    CHECK(dogeos_report(&second, &late) == DOGEOS_STALE);
    CHECK(dogeos_cancel(&session, next) == DOGEOS_STALE);
    CHECK(dogeos_cancel(&session, first) == DOGEOS_OK);
    CHECK(dogeos_report(&session, &late) == DOGEOS_STALE);
    CHECK(dogeos_begin(&session, &next) == DOGEOS_BUSY);
    dogeos_expect(&session, first, DOGEOS_CANCELLED, "");
    CHECK(dogeos_begin(&session, &next) == DOGEOS_OK);
    CHECK(next != first);
    CHECK(dogeos_report(&session, &late) == DOGEOS_STALE);
    late.request = next;
    dogeos_deinit(&session);
    CHECK(dogeos_report(&session, &late) == DOGEOS_STALE);
    CHECK(dogeos_init(&session) == DOGEOS_OK);
    CHECK(dogeos_begin(&session, &first) == DOGEOS_OK);
    CHECK(dogeos_report(&session, &late) == DOGEOS_STALE);
    CHECK(dogeos_poll(&session, &late) == DOGEOS_EMPTY);
    dogeos_deinit(&session);
    dogeos_deinit(&second);
}

static void dogeos_closures(void)
{
    static const dogeos_kind_t endings[] = {DOGEOS_REJECTED, DOGEOS_EXPIRED, DOGEOS_FAILED};
    dogeos_t session = {0};
    uint64_t request = 0;
    CHECK(dogeos_init(&session) == DOGEOS_OK);
    for (size_t i = 0; i < sizeof(endings) / sizeof(endings[0]); ++i) {
        CHECK(dogeos_begin(&session, &request) == DOGEOS_OK);
        dogeos_event_t code = {.request = request, .kind = DOGEOS_PAIRING, .text = TEST_CODE};
        CHECK(dogeos_report(&session, &code) == DOGEOS_OK);
        dogeos_event_t stop = {.request = request, .kind = endings[i]};
        CHECK(dogeos_report(&session, &stop) == DOGEOS_OK);
        CHECK(dogeos_report(&session, &stop) == DOGEOS_STALE);
        dogeos_expect(&session, request, endings[i], "");
        CHECK(dogeos_poll(&session, &stop) == DOGEOS_EMPTY);
    }
    CHECK(dogeos_begin(&session, &request) == DOGEOS_OK);
    dogeos_event_t login = {.request = request, .kind = DOGEOS_SIGNED_IN, .text = TEST_PLAYER};
    CHECK(dogeos_report(&session, &login) == DOGEOS_OK);
    CHECK(dogeos_logout(&session, request) == DOGEOS_OK);
    dogeos_expect(&session, request, DOGEOS_SIGNED_OUT, "");
    CHECK(dogeos_poll(&session, &login) == DOGEOS_EMPTY);
    CHECK(dogeos_begin(&session, &login.request) == DOGEOS_OK);
    CHECK(dogeos_report(&session, &login) == DOGEOS_OK);
    dogeos_event_t expiry = {.request = login.request, .kind = DOGEOS_EXPIRED};
    CHECK(dogeos_report(&session, &expiry) == DOGEOS_OK);
    dogeos_expect(&session, login.request, DOGEOS_EXPIRED, "");
    dogeos_deinit(&session);
}

static void dogeos_payloads(void)
{
    dogeos_t session = {0};
    uint64_t request = 0;
    CHECK(dogeos_init(&session) == DOGEOS_OK);
    CHECK(dogeos_begin(&session, &request) == DOGEOS_OK);
    dogeos_event_t invalid[] = {
        {.kind = DOGEOS_PENDING}, {.kind = (dogeos_kind_t)255},
        {.kind = DOGEOS_PAIRING}, {.kind = DOGEOS_PAIRING, .text = "bad\ncode"},
        {.kind = DOGEOS_PAIRING, .text = "12345678901234567"},
        {.kind = DOGEOS_CONNECTED, .text = TEST_ADDRESS},
        {.kind = DOGEOS_CONNECTED, .chain = 1, .text = "0x123"},
        {.kind = DOGEOS_CONNECTED, .chain = 1,
         .text = "0xZ234567890abcdef1234567890abcdef12345678"},
        {.kind = DOGEOS_SIGNED_IN}, {.kind = DOGEOS_SIGNED_IN, .text = "x\0y"},
        {.kind = DOGEOS_SIGNED_IN, .chain = 1, .text = TEST_PLAYER},
        {.kind = DOGEOS_REJECTED, .text = TEST_CODE}
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        invalid[i].request = request;
        CHECK(dogeos_report(&session, &invalid[i]) == DOGEOS_ERR_ARG);
    }
    dogeos_event_t login = {.request = request, .kind = DOGEOS_SIGNED_IN};
    memset(login.text, 'A', sizeof(login.text));
    CHECK(dogeos_report(&session, &login) == DOGEOS_ERR_ARG);
    CHECK(dogeos_poll(&session, &login) == DOGEOS_EMPTY);
    login.text[DOGEOS_PLAYER_MAX] = '\0';
    CHECK(dogeos_report(&session, &login) == DOGEOS_OK);
    dogeos_expect(&session, request, DOGEOS_SIGNED_IN, login.text);
    dogeos_deinit(&session);
}

static void dogeos_arguments(void)
{
    dogeos_t session = {0};
    dogeos_event_t event = {0};
    uint64_t request = 0;
    CHECK(dogeos_init(NULL) == DOGEOS_ERR_ARG);
    CHECK(dogeos_begin(NULL, &request) == DOGEOS_ERR_ARG);
    CHECK(dogeos_begin(&session, NULL) == DOGEOS_ERR_ARG);
    CHECK(dogeos_begin(&session, &request) == DOGEOS_ERR_STATE);
    CHECK(dogeos_poll(&session, &event) == DOGEOS_ERR_STATE);
    CHECK(dogeos_poll(&session, NULL) == DOGEOS_ERR_ARG);
    CHECK(dogeos_report(NULL, &event) == DOGEOS_ERR_ARG);
    CHECK(dogeos_report(&session, NULL) == DOGEOS_ERR_ARG);
    CHECK(dogeos_cancel(&session, 0) == DOGEOS_ERR_ARG);
    dogeos_deinit(NULL);
}
