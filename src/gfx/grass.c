/* grass.c: six triangles and a small tapered alpha mask. No external assets. */

#include <assert.h>
#include <string.h>

#include "gl.h"
#include "nn3d/grass.h"
#include "nn3d/mesh_gpu.h"

enum {
    GRASS_SIDE = 8,
    GRASS_RGBA = 4,
    GRASS_ALPHA = GRASS_RGBA - 1
};

const float GRASS_CUTOFF = 0.45f;

/* Creates a clamped texture with mipmaps. The first row meets ground level. */
static bool grass_texture(texture_t *out);

render_status_t grass_init(grass_t *grass)
{
    if (grass == NULL)
        return RENDER_ERR_ARG;
    *grass = (grass_t){0};
    mesh_vertex_t vertices[] = {
        {.px = -0.5f, .nz = 1},
        {.px = 0.5f, .nz = 1, .u = 1},
        {.px = 0.5f, .py = 1, .nz = 1, .u = 1, .v = 1},
        {.px = -0.5f, .py = 1, .nz = 1, .v = 1},
        {.px = -0.25f, .pz = -0.433f, .nx = -0.866f, .nz = 0.5f},
        {.px = 0.25f, .pz = 0.433f, .nx = -0.866f, .nz = 0.5f, .u = 1},
        {.px = 0.25f, .py = 1, .pz = 0.433f, .nx = -0.866f, .nz = 0.5f, .u = 1, .v = 1},
        {.px = -0.25f, .py = 1, .pz = -0.433f, .nx = -0.866f, .nz = 0.5f, .v = 1},
        {.px = -0.25f, .pz = 0.433f, .nx = 0.866f, .nz = 0.5f},
        {.px = 0.25f, .pz = -0.433f, .nx = 0.866f, .nz = 0.5f, .u = 1},
        {.px = 0.25f, .py = 1, .pz = -0.433f, .nx = 0.866f, .nz = 0.5f, .u = 1, .v = 1},
        {.px = -0.25f, .py = 1, .pz = 0.433f, .nx = 0.866f, .nz = 0.5f, .v = 1}
    };
    uint32_t indices[] = {0,1,2, 0,2,3, 4,5,6, 4,6,7, 8,9,10, 8,10,11};
    mesh_cpu_t cpu = {
        .vertices = vertices, .indices = indices,
        .vertex_count = sizeof(vertices) / sizeof(vertices[0]),
        .index_count = sizeof(indices) / sizeof(indices[0])
    };
    mesh_status_t uploaded = mesh_upload(&grass->mesh, &cpu);
    if (uploaded != MESH_OK)
        return RENDER_ERR_GL;
    bool textured = grass_texture(&grass->texture);
    if (!textured) {
        grass_deinit(grass);
        return RENDER_ERR_GL;
    }
    return RENDER_OK;
}

void grass_deinit(grass_t *grass)
{
    if (grass == NULL)
        return;
    mesh_deinit(&grass->mesh);
    texture_deinit(&grass->texture);
}

static bool grass_texture(texture_t *out)
{
    assert(out != NULL);
    static const uint8_t mask[GRASS_SIDE][GRASS_SIDE] = {
        { 0,180,255,255,255,255,180, 0},
        { 0,230,255,255,255,255,220, 0},
        { 0,255,220,255,255,175,255, 0},
        {25,255,120,255,255, 55,255,45},
        {70,230,  0,255,250,  0,225,80},
        { 0,120,  0,225,185,  0,100, 0},
        { 0,  0,  0,205, 70,  0,  0, 0},
        { 0,  0,  0, 85,  0,  0,  0, 0}
    };
    /* Bake the darker roots into the same sample used for alpha testing. */
    static const uint8_t shade[GRASS_SIDE] = {102, 128, 154, 188, 210, 229, 245, 255};
    uint8_t rgba[GRASS_SIDE][GRASS_SIDE][GRASS_RGBA] = {0};
    for (size_t y = 0; y < GRASS_SIDE; y++) {
        memset(rgba[y], shade[y], sizeof(rgba[y]));
        for (size_t x = 0; x < GRASS_SIDE; x++)
            rgba[y][x][GRASS_ALPHA] = mask[y][x];
    }
    texture_rgba8_t image = {
        .pixels = &rgba[0][0][0], .bytes = sizeof(rgba),
        .width_px = GRASS_SIDE, .height_px = GRASS_SIDE
    };
    texture_status_t status = texture_upload_rgba(out, image, TEXTURE_SRGB);
    if (status != TEXTURE_OK)
        return false;
    glBindTexture(GL_TEXTURE_2D, (GLuint)out->id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return true;
}
