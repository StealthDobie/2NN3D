#ifndef NN_GAME_H
#define NN_GAME_H

#include <stdint.h>

#include "nn3d/input.h"

/* game.h: the four functions a game defines so the engine can run it.
 *
 * The engine library nn3d_main owns the process entry point and calls
 * these. A game never writes a main loop: on the web the browser owns the
 * loop, so the engine asks for one frame at a time on every platform.
 * The engine declares the functions here; the game links their bodies. */

typedef enum {
    GAME_OK = 0,
    GAME_DONE = 1,
    GAME_ERR = -1
} game_status_t;

/* The game's own state. The game defines struct game. */
typedef struct game game_t;

/* Builds the game from the command line. Returns GAME_OK to start frames,
 * GAME_DONE to exit successfully without any, GAME_ERR to exit with a
 * failure status after reporting why on stderr. *out_game is the new game
 * or NULL; the engine passes it to game_destroy in every case. */
game_status_t game_create(game_t **out_game, int argc, char **argv);

/* The input the engine feeds platform events into, or NULL for none.
 * The engine clears its one-frame edges after each game_frame. One controller is
 * active. When it leaves, an already connected replacement can take over. Its axes
 * are sampled immediately and buttons held before the handoff require a fresh press. */
input_t *game_input(game_t *game);

/* Requests rumble on the active controller from the frame callback. Strengths and
 * comfort scale are clamped to [0,1]. Zero scale or duration requests a stop.
 * Returns true for a submitted request. A browser can still deny it asynchronously.
 * Web rumble requires exactly one visible pad and may need a button press first. */
bool gamepad_rumble(float low, float high, uint32_t duration_ms, float scale);

/* Runs one presented frame: read input, step, draw, swap.
 * Returns GAME_OK to continue, GAME_DONE to quit, GAME_ERR to quit with a
 * failure status after reporting why on stderr. */
game_status_t game_frame(game_t *game);

/* Releases everything game_create acquired. game may be NULL. */
void game_destroy(game_t *game);

#endif /* NN_GAME_H */
