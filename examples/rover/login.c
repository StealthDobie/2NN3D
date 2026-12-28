/* login.c: binds sign-in to Rover controls and HUD labels. */

#include <assert.h>
#include <stdio.h>

#ifdef NN3D_ROVER_DOGEOS_WEB
#include "nn3d/dogeos_web.h"
#endif
#include "rover.h"

static const dogeos_fixture_config_t LOGIN_CONFIG = {
    .code = "P7K2-M8Q6",
    .address = "0x0000000000000000000000000000000000000001",
    .chain = 6281971,
    .player = "PILOT7"
};

static const struct {
    demo_action_t binding;
    dogeos_fixture_action_t action;
} LOGIN_ACTIONS[] = {
    {DEMO_ACTION_LOGIN_CANCEL, DOGEOS_FIXTURE_CANCEL},
    {DEMO_ACTION_LOGIN_EXPIRE, DOGEOS_FIXTURE_EXPIRE},
    {DEMO_ACTION_LOGIN_DECLINE, DOGEOS_FIXTURE_DECLINE},
    {DEMO_ACTION_LOGIN_ADVANCE, DOGEOS_FIXTURE_ADVANCE}
};

static const char *const LOGIN_NOTICES[] = {
    [DOGEOS_REJECTED] = "DENIED",
    [DOGEOS_CANCELLED] = "CANCELLED",
    [DOGEOS_EXPIRED] = "EXPIRED",
    [DOGEOS_FAILED] = "FAILED",
    [DOGEOS_SIGNED_OUT] = "SIGNED OUT"
};

_Static_assert((int)DEMO_ACTION_COUNT <= (int)INPUT_MAX_ACTIONS, "Input action capacity");

/* Format the public phase of a live wallet for the required HUD buffer. */
static rover_status_t login_web_prompt(char *out, size_t capacity, const dogeos_event_t *state,
                                       const char *notice);

/* Apply at most one mapped action to the required fixture, with cancel taking precedence. */
static dogeos_status_t login_action(dogeos_fixture_t *fixture, const input_t *input);

/* Drain all events on the game thread. Retain only the text for a closed attempt. */
static rover_status_t login_drain(rover_login_t *login);

/* Return a static label for the first mapped control, or a dash if unbound. */
static const char *login_label(const input_map_t *map, demo_action_t action);

rover_status_t rover_login_init(rover_login_t *login)
{
    if (login == NULL)
        return ROVER_ERR_ARG;
    dogeos_status_t status = dogeos_fixture_init(&login->fixture, &LOGIN_CONFIG);
    if (status != DOGEOS_OK)
        return ROVER_ERR_BOOT;
    login->web = false;
    login->notice = NULL;
    return ROVER_OK;
}

#ifdef NN3D_ROVER_DOGEOS_WEB
rover_status_t rover_login_bind(rover_login_t *login)
{
    if (!login)
        return ROVER_ERR_ARG;
    dogeos_status_t status = dogeos_web_init(&login->online);
    if (status == DOGEOS_UNAVAILABLE)
        return ROVER_OK;
    if (status != DOGEOS_OK)
        return ROVER_ERR_BOOT;
    login->web = true;
    login->notice = NULL;
    return ROVER_OK;
}
#endif

void rover_login_deinit(rover_login_t *login)
{
    if (login == NULL)
        return;
    login->notice = NULL;
#ifdef NN3D_ROVER_DOGEOS_WEB
    if (login->web) {
        dogeos_web_deinit(&login->online);
        login->web = false;
        return;
    }
#endif
    dogeos_fixture_deinit(&login->fixture);
}

rover_status_t rover_login_step(rover_login_t *login, const input_t *input)
{
    if (login == NULL || input == NULL)
        return ROVER_ERR_ARG;
    if (login->web)
        return login_drain(login);
    dogeos_event_t state = {0};
    if (dogeos_current(&login->fixture.session, &state) != DOGEOS_OK)
        return ROVER_ERR_STEP;
    if (state.kind == DOGEOS_INACTIVE)
        return ROVER_OK;
    dogeos_status_t status = login_action(&login->fixture, input);
    if (status != DOGEOS_OK && status != DOGEOS_UNAVAILABLE)
        return ROVER_ERR_STEP;
    return login_drain(login);
}

rover_status_t rover_login_prompt(char *out, size_t capacity, const rover_login_t *login,
                                  const input_map_t *map)
{
    if (!out || !login || !map)
        return ROVER_ERR_ARG;
    if (capacity == 0)
        return ROVER_ERR_DRAW;
    const dogeos_t *session = login->web ? &login->online : &login->fixture.session;
    dogeos_event_t state = {0};
    if (dogeos_current(session, &state) != DOGEOS_OK)
        return ROVER_ERR_DRAW;
    if (login->web)
        return login_web_prompt(out, capacity, &state, login->notice);
    out[0] = '\0';
    if (state.kind == DOGEOS_INACTIVE)
        return ROVER_OK;
    const char *advance = login_label(map, DEMO_ACTION_LOGIN_ADVANCE);
    const char *cancel = login_label(map, DEMO_ACTION_LOGIN_CANCEL);
    const char *expire = login_label(map, DEMO_ACTION_LOGIN_EXPIRE);
    int bytes = 0;
    if (state.kind == DOGEOS_IDLE) {
        const char *notice = login->notice ? login->notice : "DOGEOS";
        bytes = snprintf(out, capacity, "OFFLINE %s   %s CONNECT", notice, advance);
    } else if (state.kind == DOGEOS_PENDING) {
        bytes = snprintf(out, capacity, "OFFLINE WAITING   %s CANCEL", cancel);
    } else if (state.kind == DOGEOS_PAIRING) {
        bytes = snprintf(out, capacity, "OFFLINE %s   %s PAIR   %s CANCEL   %s EXPIRE",
                         state.text, advance, cancel, expire);
    } else if (state.kind == DOGEOS_CONNECTED) {
        const char *decline = login_label(map, DEMO_ACTION_LOGIN_DECLINE);
        bytes = snprintf(out, capacity,
                         "OFFLINE LINKED   %s SIGN   %s DENY   %s CANCEL   %s EXPIRE",
                         advance, decline, cancel, expire);
    } else {
        bytes = snprintf(out, capacity, "OFFLINE %s   %s LOG OUT   %s EXPIRE",
                         state.text, advance, expire);
    }
    return bytes >= 0 && (size_t)bytes < capacity ? ROVER_OK : ROVER_ERR_DRAW;
}

static rover_status_t login_web_prompt(char *out, size_t capacity, const dogeos_event_t *state,
                                       const char *notice)
{
    static const char *const labels[] = {
        [DOGEOS_PENDING] = "CONNECTING",
        [DOGEOS_CONNECTED] = "WALLET LINKED",
        [DOGEOS_SIGNED_IN] = "SIGNED IN"
    };
    assert(out && capacity);
    assert(state && state->kind <= DOGEOS_SIGNED_IN);
    const char *label = state->kind == DOGEOS_IDLE ? notice : labels[state->kind];
    out[0] = '\0';
    if (!label)
        return ROVER_OK;
    int bytes = snprintf(out, capacity, "DOGEOS   %s", label);
    return bytes >= 0 && (size_t)bytes < capacity ? ROVER_OK : ROVER_ERR_DRAW;
}

static dogeos_status_t login_action(dogeos_fixture_t *fixture, const input_t *input)
{
    assert(fixture != NULL);
    assert(input != NULL);
    for (size_t i = 0; i < sizeof(LOGIN_ACTIONS) / sizeof(LOGIN_ACTIONS[0]); ++i) {
        if (input_is_pressed(input, LOGIN_ACTIONS[i].binding))
            return dogeos_fixture_step(fixture, LOGIN_ACTIONS[i].action);
    }
    return DOGEOS_OK;
}

static rover_status_t login_drain(rover_login_t *login)
{
    assert(login != NULL);
    dogeos_t *session = login->web ? &login->online : &login->fixture.session;
    dogeos_event_t event = {0};
    for (size_t i = 0; i <= DOGEOS_QUEUE_CAPACITY; ++i) {
        dogeos_status_t status = dogeos_poll(session, &event);
        if (status == DOGEOS_EMPTY)
            return ROVER_OK;
        if (status != DOGEOS_OK)
            return ROVER_ERR_STEP;
        assert(event.fixture != login->web && event.kind <= DOGEOS_SIGNED_OUT);
        login->notice = LOGIN_NOTICES[event.kind];
    }
    return ROVER_ERR_STEP;
}

static const char *login_label(const input_map_t *map, demo_action_t action)
{
    assert(map != NULL);
    assert(action < DEMO_ACTION_COUNT);
    const char *label = hud_binding_label(map, action);
    return label ? label : "-";
}
