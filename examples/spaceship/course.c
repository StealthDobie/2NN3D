#include "course.h"

#include <assert.h>
#include <math.h>

#include "nn3d/mesh_gpu.h"

const vec3_t SPACESHIP_GATES[SPACESHIP_GATE_COUNT] = {
    {0, 60, -62}, {25, 64, -163}, {-12, 75, -274},
    {-47, 60, -388}, {-8, 47, -510}, {36, 66, -648}
};

/* A compact arrowhead hull with two-sided winglets, authored for this fixture. */
static const char COURSE_HULL[] =
    "v 0 0 -3.6\nv -2.5 0 1.3\nv 2.5 0 1.3\nv 0 0.65 0.6\n"
    "v 0 -0.4 0.6\nv -3.4 -0.1 0.7\nv 3.4 -0.1 0.7\n"
    "f 1 2 4\nf 1 4 3\nf 2 3 4\nf 1 5 2\nf 1 3 5\nf 2 5 3\n"
    "f 1 6 2\nf 2 6 1\nf 1 3 7\nf 7 3 1\n";

static const char COURSE_RAIL[] =
    "v -1 -1 -1\nv 1 -1 -1\nv 1 1 -1\nv -1 1 -1\n"
    "v -1 -1 1\nv 1 -1 1\nv 1 1 1\nv -1 1 1\n"
    "f 4 3 2 1\nf 5 6 7 8\nf 1 5 8 4\nf 2 3 7 6\nf 1 2 6 5\nf 4 8 7 3\n";

/* Upload a small in-memory OBJ and release the temporary parser allocation. */
static bool course_upload(mesh_t *mesh, const char *obj, size_t bytes);

/* Place an illuminated octagon around one checkpoint. */
static bool course_add_gate(scene_t *scene, const spaceship_course_t *course, vec3_t center);

/* Create one visible root node with the supplied local transform and material. */
static bool course_add_mesh(scene_t *scene, size_t *node, mesh_t mesh, texture_t texture,
                            vec3_t position, vec3_t scale, scene_material_t material);

bool spaceship_course_init(spaceship_course_t *course, scene_t *scene)
{
    static const vec3_t unit_scale = {1, 1, 1};
    static const uint8_t rgba[TEXTURE_CHANNELS] = {UINT8_MAX, UINT8_MAX, UINT8_MAX, UINT8_MAX};
    assert(course && scene);
    texture_rgba8_t white = {.pixels = rgba, .bytes = sizeof(rgba), .width_px = 1, .height_px = 1};
    if (texture_upload_rgba(&course->white, white, TEXTURE_SRGB) != TEXTURE_OK)
        return false;
    if (!course_upload(&course->hull, COURSE_HULL, sizeof(COURSE_HULL) - 1) ||
        !course_upload(&course->rail, COURSE_RAIL, sizeof(COURSE_RAIL) - 1))
        return false;
    scene_material_t hull = scene_material_default();
    hull.tint = vec_make(0.02f, 0.42f, 0.72f);
    hull.emissive = vec_make(0.01f, 0.12f, 0.26f);
    hull.emissive_strength = 1;
    if (!course_add_mesh(scene, &course->ship, course->hull, course->white,
                         vec_make(0, 0, 0), unit_scale, hull))
        return false;
    for (size_t gate = 0; gate < SPACESHIP_GATE_COUNT; ++gate) {
        if (!course_add_gate(scene, course, SPACESHIP_GATES[gate]))
            return false;
    }
    return true;
}

void spaceship_course_deinit(spaceship_course_t *course)
{
    assert(course);
    mesh_deinit(&course->rail);
    mesh_deinit(&course->hull);
    texture_deinit(&course->white);
}

static bool course_upload(mesh_t *mesh, const char *obj, size_t bytes)
{
    assert(mesh && obj && bytes);
    mesh_cpu_t cpu = {0};
    if (mesh_cpu_parse_obj_buffer(&cpu, (const uint8_t *)obj, bytes) != MESH_OK)
        return false;
    mesh_status_t status = mesh_upload(mesh, &cpu);
    mesh_cpu_deinit(&cpu);
    return status == MESH_OK;
}

static bool course_add_gate(scene_t *scene, const spaceship_course_t *course, vec3_t center)
{
    enum { COURSE_GATE_SIDES = 8 };
    static const float rail_width_m = 0.24f;
    static const float side_rad = 0.78539816f;
    static const float tangent_rad = 1.57079633f;
    assert(scene && course);
    scene_material_t material = scene_material_default();
    material.tint = vec_make(0.80f, 0.35f, 0.06f);
    material.emissive = vec_make(0.50f, 0.17f, 0.03f);
    material.emissive_strength = 1;
    float apothem_m = SPACESHIP_GATE_RADIUS_M * cosf(side_rad / 2);
    float half_side_m = SPACESHIP_GATE_RADIUS_M * sinf(side_rad / 2);
    vec3_t scale = vec_make(half_side_m, rail_width_m, rail_width_m);
    for (size_t side = 0; side < COURSE_GATE_SIDES; ++side) {
        size_t node = NN_NONE;
        float angle = (float)side * side_rad;
        vec3_t offset = vec_make(apothem_m * cosf(angle), apothem_m * sinf(angle), 0);
        vec3_t position = vec_add(center, offset);
        if (!course_add_mesh(scene, &node, course->rail, course->white, position, scale,
                             material) ||
            scene_set_euler(scene, node, vec_make(0, 0, angle + tangent_rad)) != SCENE_OK)
            return false;
    }
    return true;
}

static bool course_add_mesh(scene_t *scene, size_t *node, mesh_t mesh, texture_t texture,
                            vec3_t position, vec3_t scale, scene_material_t material)
{
    assert(scene && node);
    return scene_add(scene, node, NN_NONE) == SCENE_OK &&
           scene_set_drawable(scene, *node, mesh, texture) == SCENE_OK &&
           scene_set_position(scene, *node, position) == SCENE_OK &&
           scene_set_scale(scene, *node, scale) == SCENE_OK &&
           scene_set_material(scene, *node, material) == SCENE_OK;
}
