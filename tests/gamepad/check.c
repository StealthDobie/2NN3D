/* Gamepad client check, without SDL, a window or a device. */

#include <math.h>
#include <stdio.h>

#include "pad.h"

/* Checks a held movement, a pending edge at removal and a fresh input after reconnect. */
static bool check_motion(pad_t *pad);

int main(void)
{
    static pad_t pad;
    if (!pad_init(&pad) || !check_motion(&pad)) {
        fprintf(stderr, "FAIL gamepad drive, look or reconnect\n");
        return 1;
    }
    puts("PASS gamepad drive, look, clearing and fresh press");
    return 0;
}

static bool check_motion(pad_t *pad)
{
    const float dt = 0.125f;
    input_t *in = &pad->input;
    input_feed_pad_axis(in, INPUT_SOURCE_PAD_LEFT_Y, -1);
    input_feed_pad_axis(in, INPUT_SOURCE_PAD_RIGHT_X, 1);
    input_feed_pad_button(in, INPUT_PAD_SOUTH, true);
    if (!pad_frame(pad, dt) || pad->presses != 1 || fabsf(pad->angles.y + 0.25f) > 1e-5f ||
        fabsf(vec_length(pad->position) - 0.5f) > 1e-5f || pad->position.x <= 0 ||
        pad->position.z >= 0)
        return false;
    input_end_frame(in);
    if (!pad_frame(pad, dt) || pad->presses != 1 || fabsf(pad->angles.y + 0.5f) > 1e-5f)
        return false;
    input_end_frame(in);
    input_feed_pad_button(in, INPUT_PAD_SOUTH, false);
    input_feed_pad_button(in, INPUT_PAD_SOUTH, true);
    input_clear_pad(in);
    vec3_t position = pad->position;
    float yaw = pad->angles.y;
    if (!pad_frame(pad, dt) || pad->presses != 1 || in->held[INPUT_PAD_SOUTH] ||
        vec_length(vec_sub(pad->position, position)) != 0 || pad->angles.y != yaw)
        return false;
    input_end_frame(in);
    input_feed_pad_axis(in, INPUT_SOURCE_PAD_LEFT_X, 1);
    input_feed_pad_axis(in, INPUT_SOURCE_PAD_RIGHT_Y, -1);
    input_feed_pad_button(in, INPUT_PAD_SOUTH, true);
    return pad_frame(pad, dt) && pad->presses == 2 && pad->angles.y == yaw &&
           fabsf(pad->angles.x - dt) < 1e-5f && pad->position.x > position.x;
}
