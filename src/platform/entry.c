/* entry.c: owns the process entry point and feeds platform events to the game.
 *
 * Deviation: the SDL_App* names, signatures, and void *appstate below are
 * SDL's main-callback contract, not this module's. This file adapts them
 * to the game_* functions and holds no other logic. */

#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "nn3d/game.h"

/* input_key_t reuses SDL's scancode numbering, so a scancode is passed
 * through unchanged. These pin the assumption at compile time. */
_Static_assert((int)INPUT_KEY_COUNT >= (int)SDL_SCANCODE_COUNT, "key table too small");
_Static_assert((int)INPUT_KEY_A == (int)SDL_SCANCODE_A, "key numbering");
_Static_assert((int)INPUT_KEY_Z == (int)SDL_SCANCODE_Z, "key numbering");
_Static_assert((int)INPUT_KEY_0 == (int)SDL_SCANCODE_0, "key numbering");
_Static_assert((int)INPUT_KEY_ESCAPE == (int)SDL_SCANCODE_ESCAPE, "key numbering");
_Static_assert((int)INPUT_KEY_SPACE == (int)SDL_SCANCODE_SPACE, "key numbering");
_Static_assert((int)INPUT_KEY_F1 == (int)SDL_SCANCODE_F1, "key numbering");
_Static_assert((int)INPUT_KEY_F12 == (int)SDL_SCANCODE_F12, "key numbering");
_Static_assert((int)INPUT_KEY_UP == (int)SDL_SCANCODE_UP, "key numbering");
_Static_assert((int)INPUT_KEY_LCTRL == (int)SDL_SCANCODE_LCTRL, "key numbering");
_Static_assert((int)INPUT_KEY_RALT == (int)SDL_SCANCODE_RALT, "key numbering");

/* Maps a game status onto SDL's continue, success, or failure. */
static SDL_AppResult entry_result(game_status_t status);

/* Records one platform event in the game's input. in may be NULL. */
static void entry_feed(input_t *in, const SDL_Event *event);

/* Records a key change. Auto-repeat is dropped so edges fire once. */
static void entry_feed_key(input_t *in, const SDL_KeyboardEvent *key);

SDL_AppResult SDL_AppInit(void **appstate, int argc, char *argv[])
{
    game_t *game = NULL;
    game_status_t status = game_create(&game, argc, argv);

    *appstate = game;
    return entry_result(status);
}

/* SDL pumps events on the main thread between iterations, so the game's
 * input is not touched concurrently with game_frame. */
SDL_AppResult SDL_AppEvent(void *appstate, SDL_Event *event)
{
    entry_feed(game_input(appstate), event);
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppIterate(void *appstate)
{
    game_t *game = appstate;
    game_status_t status = game_frame(game);

    input_end_frame(game_input(game));
    return entry_result(status);
}

void SDL_AppQuit(void *appstate, SDL_AppResult result)
{
    (void)result;
    game_destroy(appstate);
}

static SDL_AppResult entry_result(game_status_t status)
{
    switch (status) {
    case GAME_OK:
        return SDL_APP_CONTINUE;
    case GAME_DONE:
        return SDL_APP_SUCCESS;
    default:
        return SDL_APP_FAILURE;
    }
}

static void entry_feed(input_t *in, const SDL_Event *event)
{
    switch (event->type) {
    case SDL_EVENT_QUIT:
        input_feed_quit(in);
        break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        entry_feed_key(in, &event->key);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        input_feed_button(in, (size_t)event->button.button, event->button.down);
        break;
    case SDL_EVENT_MOUSE_MOTION:
        input_feed_motion(in, (input_motion_t){
            .x = event->motion.x, .y = event->motion.y,
            .delta_x = event->motion.xrel, .delta_y = event->motion.yrel
        });
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        input_feed_scroll(in, event->wheel.y);
        break;
    default:
        break;
    }
}

static void entry_feed_key(input_t *in, const SDL_KeyboardEvent *key)
{
    if (key->repeat)
        return;
    input_feed_key(in, (size_t)key->scancode, key->down);
}
