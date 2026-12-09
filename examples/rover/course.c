/* course.c: reads the bounded text format used by the rover course. */

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "demo.h"
#include "nn3d/path.h"

enum { COURSE_LINE_BYTES = 192, COURSE_PROP_FIELDS = 4, COURSE_EDGE_FIELDS = 2,
       COURSE_AXIS_FIELDS = 4, COURSE_START_FIELDS = 2, COURSE_ROTATION_FIELDS = 4,
       COURSE_RECORD_LIMIT = DEMO_PROP_COUNT + DEMO_BIND_LIMIT * 2 };

/* Reads the quaternion suffix of a spawn record. Zero rotations are invalid. */
static demo_status_t course_rotation(quat_t *out, const char *fields);

/* Reads records from a borrowed stream into empty course storage. */
static demo_status_t course_read(demo_course_t *course, FILE *file);

/* Dispatches one complete line, rejecting unknown record types. */
static demo_status_t course_record(demo_course_t *course, const char *line);

/* Appends a scaled prop to the course, rejecting invalid dimensions. */
static demo_status_t course_prop(demo_course_t *course, const char *fields, demo_skin_t skin);

/* Appends one axis binding. Inputs use the action and USB HID codes in input.h. */
static demo_status_t course_axis(demo_course_t *course, const char *fields);

/* Appends one key press binding. */
static demo_status_t course_edge(demo_course_t *course, const char *fields);

demo_status_t demo_load_course(demo_course_t *course, const char *root)
{
    if (course == NULL || root == NULL)
        return DEMO_ERR_ARG;
    char path[PATH_BYTES] = {0};
    if (path_join(path, sizeof(path), root, "course.txt") != PATH_OK)
        return DEMO_ERR_LIMIT;
    FILE *file = fopen(path, "r");
    if (file == NULL)
        return DEMO_ERR_IO;
    *course = (demo_course_t){0};
    demo_status_t status = course_read(course, file);
    if (fclose(file) != 0)
        return DEMO_ERR_IO;
    return status;
}

static demo_status_t course_read(demo_course_t *course, FILE *file)
{
    assert(course != NULL && file != NULL);
    char line[COURSE_LINE_BYTES] = {0};
    if (fgets(line, sizeof(line), file) == NULL || strchr(line, '\n') == NULL)
        return DEMO_ERR_IO;
    int offset = 0; /* sscanf %n requires int storage. */
    if (sscanf(line, "%f %f%n", &course->player_x, &course->player_z, &offset)
        != COURSE_START_FIELDS || !isfinite(course->player_x) || !isfinite(course->player_z))
        return DEMO_ERR_IO;
    if (course_rotation(&course->player_rotation, line + offset) != DEMO_OK)
        return DEMO_ERR_IO;
    for (size_t idx = 0; idx <= COURSE_RECORD_LIMIT; idx++) {
        if (fgets(line, sizeof(line), file) == NULL)
            return feof(file) && course->prop_count > 0 ? DEMO_OK : DEMO_ERR_IO;
        if (strchr(line, '\n') == NULL && !feof(file))
            return DEMO_ERR_LIMIT;
        demo_status_t status = course_record(course, line);
        if (status != DEMO_OK)
            return status;
    }
    return DEMO_ERR_LIMIT;
}

static demo_status_t course_record(demo_course_t *course, const char *line)
{
    const char *fields = strchr(line, ' ');
    if (fields == NULL)
        return DEMO_ERR_IO;
    if (strncmp(line, "rock ", sizeof("rock ") - 1) == 0)
        return course_prop(course, fields, DEMO_SKIN_ROCK);
    if (strncmp(line, "crate ", sizeof("crate ") - 1) == 0)
        return course_prop(course, fields, DEMO_SKIN_CRATE);
    if (strncmp(line, "axis ", sizeof("axis ") - 1) == 0)
        return course_axis(course, fields);
    if (strncmp(line, "edge ", sizeof("edge ") - 1) == 0)
        return course_edge(course, fields);
    return DEMO_ERR_IO;
}

static demo_status_t course_prop(demo_course_t *course, const char *fields, demo_skin_t skin)
{
    assert(fields != NULL);
    if (course->prop_count == DEMO_PROP_COUNT)
        return DEMO_ERR_LIMIT;
    demo_prop_t prop = { .skin = skin };
    unsigned dynamic = 0;
    int offset = 0; /* sscanf %n requires int storage. */
    if (sscanf(fields, "%f %f %f %1u%n", &prop.x_m, &prop.z_m, &prop.scale,
               &dynamic, &offset) != COURSE_PROP_FIELDS)
        return DEMO_ERR_IO;
    if (!isfinite(prop.x_m) || !isfinite(prop.z_m) || !isfinite(prop.scale) ||
        prop.scale <= 0 || dynamic > 1)
        return DEMO_ERR_IO;
    if (course_rotation(&prop.rotation, fields + offset) != DEMO_OK)
        return DEMO_ERR_IO;
    prop.dynamic = dynamic == 1;
    course->props[course->prop_count++] = prop;
    return DEMO_OK;
}

static demo_status_t course_axis(demo_course_t *course, const char *fields)
{
    assert(fields != NULL);
    if (course->axis_count == DEMO_BIND_LIMIT)
        return DEMO_ERR_LIMIT;
    unsigned action = 0;
    unsigned source = 0;
    unsigned positive = 0;
    unsigned negative = 0;
    char extra = 0;
    if (sscanf(fields, "%3u %3u %3u %3u %c", &action, &source, &positive, &negative,
               &extra) != COURSE_AXIS_FIELDS || action >= DEMO_ACTION_COUNT ||
        source > INPUT_SOURCE_MOUSE_Y || positive >= INPUT_KEY_COUNT || negative >= INPUT_KEY_COUNT)
        return DEMO_ERR_IO;
    course->axes[course->axis_count++] = (input_axis_bind_t){
        .action = action, .source = (input_source_t)source, .positive = (input_key_t)positive,
        .negative = (input_key_t)negative };
    return DEMO_OK;
}

static demo_status_t course_edge(demo_course_t *course, const char *fields)
{
    assert(fields != NULL);
    if (course->edge_count == DEMO_BIND_LIMIT)
        return DEMO_ERR_LIMIT;
    unsigned action = 0;
    unsigned key = 0;
    char extra = 0;
    if (sscanf(fields, "%3u %3u %c", &action, &key, &extra) != COURSE_EDGE_FIELDS ||
        action >= DEMO_ACTION_COUNT || key == INPUT_KEY_NONE || key >= INPUT_KEY_COUNT)
        return DEMO_ERR_IO;
    course->edges[course->edge_count++] = (input_edge_bind_t){
        .action = action, .key = (input_key_t)key };
    return DEMO_OK;
}

static demo_status_t course_rotation(quat_t *out, const char *fields)
{
    assert(out != NULL && fields != NULL);
    quat_t rotation = {0};
    char extra = 0;
    if (sscanf(fields, "%f %f %f %f %c", &rotation.axis.x, &rotation.axis.y,
               &rotation.axis.z, &rotation.w, &extra) != COURSE_ROTATION_FIELDS)
        return DEMO_ERR_IO;
    float length = hypotf(hypotf(rotation.axis.x, rotation.axis.y),
                          hypotf(rotation.axis.z, rotation.w));
    if (!(length > 0) || !isfinite(length))
        return DEMO_ERR_IO;
    *out = rotation;
    return DEMO_OK;
}
