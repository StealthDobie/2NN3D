/* grass.c: six triangles and a small tapered alpha mask. No external assets. */

#include <assert.h>
#include <string.h>

#include "gl.h"
#include "nn3d/grass.h"
#include "nn3d/mesh_gpu.h"

enum { GRASS_SIDE = 8, GRASS_RGBA = 4, GRASS_ALPHA = 3 };

/* Creates a clamped texture with mipmaps. The first row meets ground level. */
static bool grass_texture(texture_t *out);

render_status_t grass_init(grass_t *grass)
{
    if (grass == NULL)
        return RENDER_ERR_ARG;
    *grass = (grass_t){0};
    mesh_vertex_t vertices[] = {
        {-0.5f,0,0, 0,0,1, 0,0}, {0.5f,0,0, 0,0,1, 1,0},
        {0.5f,1,0, 0,0,1, 1,1}, {-0.5f,1,0, 0,0,1, 0,1},
        {-0.25f,0,-0.433f, -0.866f,0,0.5f, 0,0}, {0.25f,0,0.433f, -0.866f,0,0.5f, 1,0},
        {0.25f,1,0.433f, -0.866f,0,0.5f, 1,1}, {-0.25f,1,-0.433f, -0.866f,0,0.5f, 0,1},
        {-0.25f,0,0.433f, 0.866f,0,0.5f, 0,0}, {0.25f,0,-0.433f, 0.866f,0,0.5f, 1,0},
        {0.25f,1,-0.433f, 0.866f,0,0.5f, 1,1}, {-0.25f,1,0.433f, 0.866f,0,0.5f, 0,1}
    };
    uint32_t indices[] = {0,1,2, 0,2,3, 4,5,6, 4,6,7, 8,9,10, 8,10,11};
    mesh_cpu_t cpu = {
        vertices, indices, sizeof(vertices) / sizeof(vertices[0]),
        sizeof(indices) / sizeof(indices[0])
    };
    if (mesh_upload(&grass->mesh, &cpu) != MESH_OK || !grass_texture(&grass->texture)) {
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
    uint8_t rgba[GRASS_SIDE][GRASS_SIDE][GRASS_RGBA];
    memset(rgba, UINT8_MAX, sizeof(rgba));
    for (size_t y = 0; y < GRASS_SIDE; y++) {
        for (size_t x = 0; x < GRASS_SIDE; x++)
            rgba[y][x][GRASS_ALPHA] = mask[y][x];
    }
    GLuint name = 0;
    glGenTextures(1, &name);
    if (name == 0)
        return false;
    glBindTexture(GL_TEXTURE_2D, name);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, GRASS_SIDE, GRASS_SIDE, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, rgba);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    *out = (texture_t){name, GRASS_SIDE, GRASS_SIDE};
    return true;
}
