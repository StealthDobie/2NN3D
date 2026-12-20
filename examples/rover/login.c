/* login.c: a keyboard-operated offline host for the game sign-in interface. */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "rover.h"

enum { LOGIN_TEST_CHAIN = 6281971 };

static const char *const LOGIN_PROMPTS[] = {
    [DOGEOS_IDLE] = "DOGEOS OFFLINE   1 CONNECT",
    [DOGEOS_PAIRING] = "OFFLINE   %s   1 PAIR   3 CANCEL",
    [DOGEOS_CONNECTED] = "OFFLINE LINKED   1 SIGN   2 DENY   3 CANCEL",
    [DOGEOS_SIGNED_IN] = "OFFLINE   %s   1 LOG OUT",
    [DOGEOS_REJECTED] = "OFFLINE DENIED   1 RETRY",
    [DOGEOS_CANCELLED] = "OFFLINE CANCELLED   1 RETRY",
    [DOGEOS_SIGNED_OUT] = "OFFLINE SIGNED OUT   1 CONNECT"
};

/* Apply at most one action to a required live fixture. Cancellation takes precedence. */
static dogeos_status_t login_action(rover_login_t *login, const input_t *input);

/* Reserve a request and supply a fixed public code without contacting a service. */
static dogeos_status_t login_pair(dogeos_t *session);

/* Announce the fixture wallet. This identifies the connection only. */
static dogeos_status_t login_connect(dogeos_t *session, uint64_t request);

rover_status_t rover_login_init(rover_login_t *login)
{
    if (login == NULL)
        return ROVER_ERR_ARG;
    if (dogeos_init(&login->session) != DOGEOS_OK)
        return ROVER_ERR_BOOT;
    login->shown = (dogeos_event_t){.kind = DOGEOS_IDLE};
    assert(login->shown.request == 0);
    return ROVER_OK;
}

void rover_login_deinit(rover_login_t *login)
{
    if (login == NULL)
        return;
    dogeos_deinit(&login->session);
    login->shown = (dogeos_event_t){0};
    assert(login->shown.kind == DOGEOS_INACTIVE);
}

rover_status_t rover_login_step(rover_login_t *login, const input_t *input)
{
    if (login == NULL || input == NULL)
        return ROVER_ERR_ARG;
    if (login->shown.kind == DOGEOS_INACTIVE)
        return ROVER_OK;
    dogeos_status_t status = login_action(login, input);
    if (status != DOGEOS_OK)
        return ROVER_ERR_STEP;
    status = dogeos_poll(&login->session, &login->shown);
    return status == DOGEOS_OK || status == DOGEOS_EMPTY ? ROVER_OK : ROVER_ERR_STEP;
}

rover_status_t rover_login_prompt(char *out, size_t capacity, const dogeos_event_t *event)
{
    if (out == NULL || event == NULL || event->kind < DOGEOS_IDLE ||
        event->kind > DOGEOS_SIGNED_OUT || LOGIN_PROMPTS[event->kind] == NULL)
        return ROVER_ERR_ARG;
    if (memchr(event->text, '\0', sizeof(event->text)) == NULL)
        return ROVER_ERR_ARG;
    int bytes = snprintf(out, capacity, LOGIN_PROMPTS[event->kind], event->text);
    return bytes >= 0 && (size_t)bytes < capacity ? ROVER_OK : ROVER_ERR_DRAW;
}

static dogeos_status_t login_action(rover_login_t *login, const input_t *input)
{
    assert(login && input);
    dogeos_t *session = &login->session;
    dogeos_kind_t kind = login->shown.kind;
    uint64_t request = login->shown.request;
    if ((kind == DOGEOS_PAIRING || kind == DOGEOS_CONNECTED) && input->pressed[INPUT_KEY_3])
        return dogeos_cancel(session, request);
    if (kind == DOGEOS_CONNECTED && input->pressed[INPUT_KEY_2]) {
        dogeos_event_t denial = {.request = request, .kind = DOGEOS_REJECTED};
        return dogeos_report(session, &denial);
    }
    if (!input->pressed[INPUT_KEY_1])
        return DOGEOS_OK;
    if (kind == DOGEOS_SIGNED_IN)
        return dogeos_logout(session, request);
    if (kind == DOGEOS_PAIRING)
        return login_connect(session, request);
    if (kind == DOGEOS_CONNECTED) {
        dogeos_event_t player = {
            .request = request, .kind = DOGEOS_SIGNED_IN, .text = "PILOT7"
        };
        return dogeos_report(session, &player);
    }
    return login_pair(session);
}

static dogeos_status_t login_pair(dogeos_t *session)
{
    assert(session != NULL);
    uint64_t request = 0;
    dogeos_status_t status = dogeos_begin(session, &request);
    if (status != DOGEOS_OK)
        return status;
    assert(request != 0);
    dogeos_event_t pairing = {.request = request, .kind = DOGEOS_PAIRING, .text = "P7K2-M8Q6"};
    return dogeos_report(session, &pairing);
}

static dogeos_status_t login_connect(dogeos_t *session, uint64_t request)
{
    assert(session != NULL);
    assert(request != 0);
    dogeos_event_t wallet = {
        .request = request, .kind = DOGEOS_CONNECTED,
        .chain = LOGIN_TEST_CHAIN, .text = "0x0000000000000000000000000000000000000001"
    };
    return dogeos_report(session, &wallet);
}
