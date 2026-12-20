/* dogeos.c: owns a game thread's sign-in attempt and its public notifications. */

#include <assert.h>
#include <stdbool.h>
#include <string.h>

#include "generation.h"
#include "nn3d/dogeos.h"

enum { DOGEOS_ADDRESS_PREFIX = 2 };

_Static_assert(DOGEOS_SIGNED_IN - DOGEOS_PENDING == DOGEOS_QUEUE_CAPACITY,
               "Queue must hold every progress update");

/* Validate a required host event, including unused bytes after its terminator. */
static bool dogeos_is_valid(const dogeos_event_t *event);

/* Accept a public identifier within the borrowed, terminated text field. */
static bool dogeos_is_identifier(const char *text, size_t len);

/* Check the syntax of a borrowed EVM address. Ownership is verified by the service. */
static bool dogeos_is_address(const char *text, size_t len);

/* Accept forward progress or a terminal event appropriate to the active phase. */
static bool dogeos_is_allowed(dogeos_kind_t phase, dogeos_kind_t kind);

/* Queue the validated update. Ending a request revokes even unread sign-in events. */
static void dogeos_record(dogeos_t *session, dogeos_event_t event);

dogeos_status_t dogeos_init(dogeos_t *session)
{
    if (session == NULL)
        return DOGEOS_ERR_ARG;
    *session = (dogeos_t){.phase = DOGEOS_IDLE};
    assert(session->request == 0);
    return DOGEOS_OK;
}

void dogeos_deinit(dogeos_t *session)
{
    if (session == NULL)
        return;
    *session = (dogeos_t){.phase = DOGEOS_INACTIVE};
    assert(session->count == 0);
}

dogeos_status_t dogeos_begin(dogeos_t *session, uint64_t *out_request)
{
    if (session == NULL || out_request == NULL)
        return DOGEOS_ERR_ARG;
    if (session->phase == DOGEOS_INACTIVE)
        return DOGEOS_ERR_STATE;
    if (session->phase != DOGEOS_IDLE || session->count != 0)
        return DOGEOS_BUSY;
    assert(session->request == 0);
    uint64_t request = nn_issue_generation();
    if (request == 0)
        return DOGEOS_ERR_EXHAUSTED;
    session->request = request;
    session->phase = DOGEOS_PENDING;
    *out_request = request;
    return DOGEOS_OK;
}

dogeos_status_t dogeos_report(dogeos_t *session, const dogeos_event_t *event)
{
    if (session == NULL || event == NULL || event->request == 0)
        return DOGEOS_ERR_ARG;
    if (session->request != event->request)
        return DOGEOS_STALE;
    if (!dogeos_is_valid(event))
        return DOGEOS_ERR_ARG;
    if (!dogeos_is_allowed(session->phase, event->kind))
        return DOGEOS_ERR_STATE;
    dogeos_record(session, *event);
    return DOGEOS_OK;
}

dogeos_status_t dogeos_cancel(dogeos_t *session, uint64_t request)
{
    dogeos_event_t event = {.request = request, .kind = DOGEOS_CANCELLED};
    return dogeos_report(session, &event);
}

dogeos_status_t dogeos_logout(dogeos_t *session, uint64_t request)
{
    dogeos_event_t event = {.request = request, .kind = DOGEOS_SIGNED_OUT};
    return dogeos_report(session, &event);
}

dogeos_status_t dogeos_poll(dogeos_t *session, dogeos_event_t *out)
{
    if (session == NULL || out == NULL)
        return DOGEOS_ERR_ARG;
    if (session->phase == DOGEOS_INACTIVE)
        return DOGEOS_ERR_STATE;
    if (session->count == 0)
        return DOGEOS_EMPTY;
    assert(session->count <= DOGEOS_QUEUE_CAPACITY);
    *out = session->events[0];
    session->count--;
    memmove(session->events, session->events + 1, session->count * sizeof(*out));
    session->events[session->count] = (dogeos_event_t){0};
    return DOGEOS_OK;
}

static bool dogeos_is_valid(const dogeos_event_t *event)
{
    assert(event != NULL);
    const char *text = event->text;
    const char *end = memchr(text, '\0', DOGEOS_TEXT_BYTES);
    if (end == NULL)
        return false;
    size_t len = (size_t)(end - text);
    for (size_t i = len + 1; i < DOGEOS_TEXT_BYTES; ++i) {
        if (text[i] != '\0')
            return false;
    }
    if (event->kind == DOGEOS_CONNECTED)
        return event->chain != 0 && dogeos_is_address(text, len);
    if (event->chain != 0)
        return false;
    if (event->kind == DOGEOS_PAIRING)
        return len <= DOGEOS_CODE_MAX && dogeos_is_identifier(text, len);
    if (event->kind == DOGEOS_SIGNED_IN)
        return dogeos_is_identifier(text, len);
    return event->kind >= DOGEOS_REJECTED && event->kind <= DOGEOS_SIGNED_OUT && len == 0;
}

static bool dogeos_is_identifier(const char *text, size_t len)
{
    assert(text != NULL);
    assert(len <= DOGEOS_PLAYER_MAX);
    for (size_t i = 0; i < len; ++i) {
        char c = text[i];
        bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        bool digit = c >= '0' && c <= '9';
        if (!letter && !digit && c != '-' && c != '_')
            return false;
    }
    return len > 0;
}

static bool dogeos_is_address(const char *text, size_t len)
{
    assert(text != NULL);
    assert(len < DOGEOS_TEXT_BYTES);
    if (len != DOGEOS_ADDRESS_CHARS || text[0] != '0' || text[1] != 'x')
        return false;
    for (size_t i = DOGEOS_ADDRESS_PREFIX; i < DOGEOS_ADDRESS_CHARS; ++i) {
        char c = text[i];
        bool letter = (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!letter && (c < '0' || c > '9'))
            return false;
    }
    return true;
}

static bool dogeos_is_allowed(dogeos_kind_t phase, dogeos_kind_t kind)
{
    assert(phase >= DOGEOS_PENDING && phase <= DOGEOS_SIGNED_IN);
    assert(kind >= DOGEOS_PAIRING && kind <= DOGEOS_SIGNED_OUT);
    if (phase == DOGEOS_SIGNED_IN)
        return kind == DOGEOS_SIGNED_OUT || kind == DOGEOS_EXPIRED;
    if (kind == DOGEOS_SIGNED_OUT)
        return false;
    return kind > phase;
}

static void dogeos_record(dogeos_t *session, dogeos_event_t event)
{
    assert(session != NULL);
    assert(session->request == event.request);
    if (event.kind > DOGEOS_SIGNED_IN)
        *session = (dogeos_t){.phase = DOGEOS_IDLE};
    else
        session->phase = event.kind;
    assert(session->count < DOGEOS_QUEUE_CAPACITY);
    session->events[session->count] = event;
    session->count++;
}
