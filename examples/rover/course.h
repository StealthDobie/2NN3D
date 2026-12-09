#ifndef ROVER_COURSE_H
#define ROVER_COURSE_H

#include "nn3d/input.h"
#include "nn3d/quat.h"

enum {
    COURSE_MAX_PROPS = 24,
    COURSE_MAX_BINDINGS = 32
};

typedef enum {
    COURSE_OK = 0,
    COURSE_ERR_ARG,
    COURSE_ERR_IO,
    COURSE_ERR_RECORD,
    COURSE_ERR_FIELDS,
    COURSE_ERR_LIMIT,
    COURSE_ERR_INCOMPLETE
} course_status_t;

/* The demo's input actions. The engine only sees them as numbers. */
typedef enum {
    DEMO_ACTION_FORWARD = 0,
    DEMO_ACTION_STRAFE = 1,
    DEMO_ACTION_RISE = 2,
    DEMO_ACTION_LOOK_X = 3,
    DEMO_ACTION_LOOK_Y = 4,
    DEMO_ACTION_JUMP = 5,
    DEMO_ACTION_TOGGLE = 6,
    DEMO_ACTION_RESET = 7,
    DEMO_ACTION_DEBUG = 8,
    DEMO_ACTION_QUIT = 9,
    DEMO_ACTION_COUNT = 10
} demo_action_t;

typedef enum {
    DEMO_SKIN_ROCK = 0,
    DEMO_SKIN_CRATE = 1
} demo_skin_t;

/* One crate-mesh prop: where it rests, how large, and whether it moves. */
typedef struct {
    demo_skin_t skin;
    float x_m;
    float z_m;
    float scale;
    quat_t rotation;
    bool dynamic;
} demo_prop_t;

/* Course storage outlives the input map that borrows its bindings. */
typedef struct {
    demo_prop_t props[COURSE_MAX_PROPS];
    input_axis_bind_t axes[COURSE_MAX_BINDINGS];
    input_edge_bind_t edges[COURSE_MAX_BINDINGS];
    size_t push_prop; /* COURSE_MAX_PROPS when no push-crate was designated. */
    size_t prop_count;
    size_t axis_count;
    size_t edge_count;
    quat_t player_rotation;
    float player_x;
    float player_z;
} demo_course_t;

/* Reads path into out. On failure out is unusable. line receives the one-based
 * offending line, the next line for missing records at EOF, or zero for open failure. */
course_status_t course_load(demo_course_t *out, size_t *line, const char *path);

/* Human-readable diagnostic for a course status. */
const char *course_message(course_status_t status);

#endif /* ROVER_COURSE_H */
