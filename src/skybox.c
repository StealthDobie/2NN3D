/* skybox.c: owns the unit-cube mesh and the cubemap texture. */

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h>

#include "skybox.h"
#include "vec.h"

enum {
    SKY_X0_Y0_Z0 = 0,
    SKY_X1_Y0_Z0 = 1,
    SKY_X1_Y1_Z0 = 2,
    SKY_X0_Y1_Z0 = 3,
    SKY_X0_Y0_Z1 = 4,
    SKY_X1_Y0_Z1 = 5,
    SKY_X1_Y1_Z1 = 6,
    SKY_X0_Y1_Z1 = 7,
    SKY_CORNERS = 8,
    SKY_INDEX_COUNT = 36
};

static const float SKY_EXTENT = 1.0f;

static const uint32_t SKY_INDICES[SKY_INDEX_COUNT] = {
    SKY_X0_Y0_Z1, SKY_X1_Y0_Z1, SKY_X1_Y1_Z1,
    SKY_X0_Y0_Z1, SKY_X1_Y1_Z1, SKY_X0_Y1_Z1,
    SKY_X1_Y0_Z0, SKY_X0_Y0_Z0, SKY_X0_Y1_Z0,
    SKY_X1_Y0_Z0, SKY_X0_Y1_Z0, SKY_X1_Y1_Z0,
    SKY_X0_Y0_Z0, SKY_X0_Y0_Z1, SKY_X0_Y1_Z1,
    SKY_X0_Y0_Z0, SKY_X0_Y1_Z1, SKY_X0_Y1_Z0,
    SKY_X1_Y0_Z1, SKY_X1_Y0_Z0, SKY_X1_Y1_Z0,
    SKY_X1_Y0_Z1, SKY_X1_Y1_Z0, SKY_X1_Y1_Z1,
    SKY_X0_Y1_Z1, SKY_X1_Y1_Z1, SKY_X1_Y1_Z0,
    SKY_X0_Y1_Z1, SKY_X1_Y1_Z0, SKY_X0_Y1_Z0,
    SKY_X0_Y0_Z0, SKY_X1_Y0_Z0, SKY_X1_Y0_Z1,
    SKY_X0_Y0_Z0, SKY_X1_Y0_Z1, SKY_X0_Y0_Z1
};

/* Position of one cube corner. */
static vec3_t sky_corner(size_t corner);

/* Fills an owned CPU cube. The caller destroys it. */
static mesh_status_t sky_build_cpu(mesh_cpu_t *out_cpu);

/* Maps a mesh failure onto a skybox status. */
static skybox_status_t sky_from_mesh(mesh_status_t status);

/* Maps a texture failure onto a skybox status. */
static skybox_status_t sky_from_texture(texture_status_t status);

static vec3_t sky_corner(size_t corner)
{
    switch (corner) {
    case SKY_X0_Y0_Z0:
        return vec_make(-SKY_EXTENT, -SKY_EXTENT, -SKY_EXTENT);
    case SKY_X1_Y0_Z0:
        return vec_make(SKY_EXTENT, -SKY_EXTENT, -SKY_EXTENT);
    case SKY_X1_Y1_Z0:
        return vec_make(SKY_EXTENT, SKY_EXTENT, -SKY_EXTENT);
    case SKY_X0_Y1_Z0:
        return vec_make(-SKY_EXTENT, SKY_EXTENT, -SKY_EXTENT);
    case SKY_X0_Y0_Z1:
        return vec_make(-SKY_EXTENT, -SKY_EXTENT, SKY_EXTENT);
    case SKY_X1_Y0_Z1:
        return vec_make(SKY_EXTENT, -SKY_EXTENT, SKY_EXTENT);
    case SKY_X1_Y1_Z1:
        return vec_make(SKY_EXTENT, SKY_EXTENT, SKY_EXTENT);
    case SKY_X0_Y1_Z1:
        return vec_make(-SKY_EXTENT, SKY_EXTENT, SKY_EXTENT);
    default:
        assert(corner < (size_t)SKY_CORNERS);
        return vec_zero();
    }
}

static mesh_status_t sky_build_cpu(mesh_cpu_t *out_cpu)
{
    size_t idx = 0;

    out_cpu->vertices = calloc((size_t)SKY_CORNERS, sizeof(mesh_vertex_t));
    out_cpu->indices = calloc((size_t)SKY_INDEX_COUNT, sizeof(uint32_t));
    if (out_cpu->vertices == NULL || out_cpu->indices == NULL)
        return MESH_ERR_ALLOC;
    out_cpu->vertex_count = (size_t)SKY_CORNERS;
    out_cpu->index_count = (size_t)SKY_INDEX_COUNT;
    for (idx = 0; idx < (size_t)SKY_CORNERS; idx++) {
        vec3_t corner = sky_corner(idx);

        out_cpu->vertices[idx].px = corner.x;
        out_cpu->vertices[idx].py = corner.y;
        out_cpu->vertices[idx].pz = corner.z;
    }
    memcpy(out_cpu->indices, SKY_INDICES, sizeof(SKY_INDICES));
    return MESH_OK;
}

static skybox_status_t sky_from_mesh(mesh_status_t status)
{
    if (status == MESH_ERR_ALLOC)
        return SKYBOX_ERR_ALLOC;
    if (status != MESH_OK)
        return SKYBOX_ERR_MESH;
    return SKYBOX_OK;
}

static skybox_status_t sky_from_texture(texture_status_t status)
{
    if (status != TEXTURE_OK)
        return SKYBOX_ERR_TEXTURE;
    return SKYBOX_OK;
}

skybox_t skybox_empty(void)
{
    skybox_t sky;

    sky.mesh = mesh_empty();
    sky.texture = texture_empty();
    return sky;
}

skybox_status_t skybox_load(skybox_t *out, const char *const *paths)
{
    mesh_cpu_t cpu;
    mesh_status_t mesh_status = MESH_OK;
    texture_status_t texture_status = TEXTURE_OK;

    memset(&cpu, 0, sizeof(cpu));
    if (out == NULL || paths == NULL)
        return SKYBOX_ERR_ARG;
    *out = skybox_empty();
    mesh_status = sky_build_cpu(&cpu);
    if (mesh_status != MESH_OK) {
        mesh_cpu_destroy(&cpu);
        return sky_from_mesh(mesh_status);
    }
    mesh_status = mesh_upload(&out->mesh, &cpu);
    mesh_cpu_destroy(&cpu);
    if (mesh_status != MESH_OK)
        return sky_from_mesh(mesh_status);
    texture_status = texture_load_cube(&out->texture, paths);
    if (texture_status != TEXTURE_OK) {
        skybox_destroy(out);
        return sky_from_texture(texture_status);
    }
    assert(mesh_is_live(out->mesh));
    assert(texture_is_live(out->texture));
    return SKYBOX_OK;
}

void skybox_draw(const skybox_t *sky)
{
    assert(sky != NULL);
    assert(mesh_is_live(sky->mesh));
    assert(texture_is_live(sky->texture));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, (GLuint)sky->texture.id);
    mesh_draw(sky->mesh);
}

void skybox_destroy(skybox_t *sky)
{
    if (sky == NULL)
        return;
    mesh_destroy(&sky->mesh);
    texture_destroy(&sky->texture);
}
