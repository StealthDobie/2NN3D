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

static const dogeos_fixture_config_t TEST_CONFIG = {
    .code = TEST_CODE, .address = TEST_ADDRESS, .chain = 1, .player = TEST_PLAYER
};

typedef struct {
    dogeos_fixture_action_t action;
    dogeos_kind_t expected;
    const char *text;
} dogeos_step_t;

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

/* Read a non-fixture snapshot without removing any queued events. */
static void dogeos_state(const dogeos_t *session, uint64_t request, dogeos_kind_t kind,
                          const char *text);

/* Compare the snapshot with pending and drained updates, including after teardown. */
static void dogeos_snapshots(void);

/* Check the scripted host through retries, denial, cancellation and expiry. */
static void dogeos_script(void);

/* Verify one transition, returning the ID to match against later results. */
static uint64_t dogeos_transition(dogeos_fixture_t *fixture, dogeos_step_t step, uint64_t last);

/* Invalid configuration or an unavailable action must not disturb a live attempt. */
static void dogeos_fixture_edges(void);

int main(void)
{
    dogeos_arguments();
    dogeos_progress();
    dogeos_lifetime();
    dogeos_closures();
    dogeos_payloads();
    dogeos_snapshots();
    dogeos_script();
    dogeos_fixture_edges();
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
    CHECK(event.request == request && !event.fixture);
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
    dogeos_event_t malformed = {.request = first, .kind = DOGEOS_SIGNED_IN};
    CHECK(dogeos_report(&second, &malformed) == DOGEOS_STALE);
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
         .text = "0y1234567890ABCDEF1234567890abcdef12345678"},
        {.kind = DOGEOS_CONNECTED, .chain = 1,
         .text = "0x1234567890ABCDEF1234567890abcdef1234567g"},
        {.kind = DOGEOS_SIGNED_IN, .text = TEST_PLAYER, .fixture = true},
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
    CHECK(dogeos_current(NULL, &event) == DOGEOS_ERR_ARG);
    CHECK(dogeos_current(&session, NULL) == DOGEOS_ERR_ARG);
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

static void dogeos_state(const dogeos_t *session, uint64_t request, dogeos_kind_t kind,
                          const char *text)
{
    dogeos_event_t state = {0};
    CHECK(dogeos_current(session, &state) == DOGEOS_OK);
    CHECK(state.kind == kind && !state.fixture);
    CHECK(state.request == request && strcmp(state.text, text) == 0);
    CHECK(state.chain == (kind == DOGEOS_CONNECTED ? 1u : 0u));
}

static void dogeos_snapshots(void)
{
    dogeos_t session = {0};
    uint64_t request = 0;
    CHECK(dogeos_init(&session) == DOGEOS_OK);
    dogeos_state(&session, 0, DOGEOS_IDLE, "");
    CHECK(dogeos_begin(&session, &request) == DOGEOS_OK);
    dogeos_state(&session, request, DOGEOS_PENDING, "");
    dogeos_event_t code = {.request = request, .kind = DOGEOS_PAIRING, .text = "ABCDEFGHIJKLMNOP"};
    CHECK(dogeos_report(&session, &code) == DOGEOS_OK);
    dogeos_state(&session, request, DOGEOS_PAIRING, code.text);
    dogeos_event_t wallet = {
        .request = request, .kind = DOGEOS_CONNECTED, .chain = 1, .text = TEST_ADDRESS
    };
    CHECK(dogeos_report(&session, &wallet) == DOGEOS_OK);
    dogeos_state(&session, request, DOGEOS_CONNECTED, TEST_ADDRESS);
    dogeos_expect(&session, request, DOGEOS_PAIRING, code.text);
    dogeos_state(&session, request, DOGEOS_CONNECTED, TEST_ADDRESS);
    dogeos_event_t login = {.request = request, .kind = DOGEOS_SIGNED_IN, .text = TEST_PLAYER};
    CHECK(dogeos_report(&session, &login) == DOGEOS_OK);
    dogeos_state(&session, request, DOGEOS_SIGNED_IN, TEST_PLAYER);
    dogeos_event_t rejected = {.request = request, .kind = DOGEOS_REJECTED};
    CHECK(dogeos_report(&session, &rejected) == DOGEOS_ERR_STATE);
    dogeos_event_t failed = {.request = request, .kind = DOGEOS_FAILED};
    CHECK(dogeos_report(&session, &failed) == DOGEOS_ERR_STATE);
    CHECK(dogeos_logout(&session, request) == DOGEOS_OK);
    dogeos_state(&session, 0, DOGEOS_IDLE, "");
    dogeos_expect(&session, request, DOGEOS_SIGNED_OUT, "");
    dogeos_deinit(&session);
    dogeos_state(&session, 0, DOGEOS_INACTIVE, "");
    CHECK(dogeos_begin(&session, &request) == DOGEOS_ERR_STATE);
    CHECK(dogeos_poll(&session, &code) == DOGEOS_ERR_STATE);
}

static void dogeos_script(void)
{
    static const dogeos_step_t steps[] = {
        {DOGEOS_FIXTURE_ADVANCE, DOGEOS_PAIRING, TEST_CODE},
        {DOGEOS_FIXTURE_ADVANCE, DOGEOS_CONNECTED, TEST_ADDRESS},
        {DOGEOS_FIXTURE_ADVANCE, DOGEOS_SIGNED_IN, TEST_PLAYER},
        {DOGEOS_FIXTURE_ADVANCE, DOGEOS_SIGNED_OUT, ""},
        {DOGEOS_FIXTURE_ADVANCE, DOGEOS_PAIRING, TEST_CODE},
        {DOGEOS_FIXTURE_CANCEL, DOGEOS_CANCELLED, ""},
        {DOGEOS_FIXTURE_ADVANCE, DOGEOS_PAIRING, TEST_CODE},
        {DOGEOS_FIXTURE_ADVANCE, DOGEOS_CONNECTED, TEST_ADDRESS},
        {DOGEOS_FIXTURE_CANCEL, DOGEOS_CANCELLED, ""},
        {DOGEOS_FIXTURE_ADVANCE, DOGEOS_PAIRING, TEST_CODE},
        {DOGEOS_FIXTURE_ADVANCE, DOGEOS_CONNECTED, TEST_ADDRESS},
        {DOGEOS_FIXTURE_DECLINE, DOGEOS_REJECTED, ""},
        {DOGEOS_FIXTURE_ADVANCE, DOGEOS_PAIRING, TEST_CODE},
        {DOGEOS_FIXTURE_EXPIRE, DOGEOS_EXPIRED, ""},
        {DOGEOS_FIXTURE_ADVANCE, DOGEOS_PAIRING, TEST_CODE},
        {DOGEOS_FIXTURE_ADVANCE, DOGEOS_CONNECTED, TEST_ADDRESS},
        {DOGEOS_FIXTURE_ADVANCE, DOGEOS_SIGNED_IN, TEST_PLAYER},
        {DOGEOS_FIXTURE_EXPIRE, DOGEOS_EXPIRED, ""},
        {DOGEOS_FIXTURE_ADVANCE, DOGEOS_PAIRING, TEST_CODE}
    };
    dogeos_fixture_t fixture = {0};
    CHECK(dogeos_fixture_init(&fixture, &TEST_CONFIG) == DOGEOS_OK);
    uint64_t last = 0;
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); ++i)
        last = dogeos_transition(&fixture, steps[i], last);
    dogeos_fixture_deinit(&fixture);
    dogeos_state(&fixture.session, 0, DOGEOS_INACTIVE, "");
}

static uint64_t dogeos_transition(dogeos_fixture_t *fixture, dogeos_step_t step, uint64_t last)
{
    CHECK(dogeos_fixture_step(fixture, step.action) == DOGEOS_OK);
    dogeos_t *session = &fixture->session;
    dogeos_event_t event = {0};
    CHECK(dogeos_poll(session, &event) == DOGEOS_OK);
    CHECK(event.fixture && event.kind == step.expected && event.request != 0);
    CHECK(step.expected == DOGEOS_PAIRING ? event.request != last : event.request == last);
    CHECK(event.chain == (step.expected == DOGEOS_CONNECTED ? TEST_CONFIG.chain : 0u));
    CHECK(strcmp(event.text, step.text) == 0);
    dogeos_event_t current = {0};
    CHECK(dogeos_poll(session, &current) == DOGEOS_EMPTY);
    CHECK(dogeos_current(session, &current) == DOGEOS_OK);
    CHECK(current.fixture && current.chain == event.chain);
    CHECK(strcmp(current.text, step.text) == 0);
    if (step.expected > DOGEOS_SIGNED_IN) {
        CHECK(current.kind == DOGEOS_IDLE && current.request == 0);
    } else {
        CHECK(current.kind == step.expected && current.request == event.request);
    }
    return event.request;
}

static void dogeos_fixture_edges(void)
{
    dogeos_fixture_t fixture = {0};
    CHECK(dogeos_fixture_step(&fixture, DOGEOS_FIXTURE_ADVANCE) == DOGEOS_ERR_STATE);
    CHECK(dogeos_fixture_init(NULL, &TEST_CONFIG) == DOGEOS_ERR_ARG);
    CHECK(dogeos_fixture_init(&fixture, NULL) == DOGEOS_ERR_ARG);
    dogeos_fixture_config_t config = TEST_CONFIG;
    config.chain = 0;
    CHECK(dogeos_fixture_init(&fixture, &config) == DOGEOS_ERR_ARG);
    config.chain = 1;
    char code[] = TEST_CODE;
    config.code = code;
    CHECK(dogeos_fixture_init(&fixture, &config) == DOGEOS_OK);
    code[0] = 'Z';
    CHECK(dogeos_fixture_step(&fixture, DOGEOS_FIXTURE_CANCEL) == DOGEOS_UNAVAILABLE);
    CHECK(dogeos_fixture_step(&fixture, DOGEOS_FIXTURE_EXPIRE) == DOGEOS_UNAVAILABLE);
    CHECK(dogeos_fixture_step(&fixture, DOGEOS_FIXTURE_ADVANCE) == DOGEOS_OK);
    CHECK(dogeos_fixture_step(&fixture, DOGEOS_FIXTURE_DECLINE) == DOGEOS_UNAVAILABLE);
    dogeos_event_t event = {0};
    CHECK(dogeos_poll(&fixture.session, &event) == DOGEOS_OK);
    CHECK(event.fixture && strcmp(event.text, TEST_CODE) == 0);
    CHECK(dogeos_fixture_step(&fixture, DOGEOS_FIXTURE_CANCEL) == DOGEOS_OK);
    CHECK(dogeos_fixture_step(&fixture, DOGEOS_FIXTURE_ADVANCE) == DOGEOS_UNAVAILABLE);
    CHECK(dogeos_poll(&fixture.session, &event) == DOGEOS_OK && event.kind == DOGEOS_CANCELLED);
    dogeos_fixture_deinit(&fixture);
}
