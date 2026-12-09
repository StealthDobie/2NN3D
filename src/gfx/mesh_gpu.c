/* mesh_gpu.c: owns the vertex array and buffers of an uploaded mesh. */

#include <assert.h>
#include <math.h>
#include <stddef.h>

#include "gl.h"
#include "nn3d/mesh_gpu.h"

enum {
    MESH_ATTRIB_POSITION = 0,
    MESH_ATTRIB_NORMAL = 1,
    MESH_ATTRIB_UV = 2,
    MESH_POSITION_FLOATS = 3,
    MESH_UV_FLOATS = 2
};

/* Computes a conservative local bounding radius from the borrowed vertex array. */
static float mesh_radius(const mesh_cpu_t *cpu);

/* Builds the GPU buffers. Deletes them on failure. */
static mesh_status_t mesh_upload_gl(mesh_t *out_mesh, const mesh_cpu_t *cpu);

/* Binds the three vertex attributes. The array buffer is already bound. */
static void mesh_bind_attribs(void);

/* Deletes any non-zero buffer names. */
static void mesh_delete_names(uint32_t vao, uint32_t vbo, uint32_t ebo);

mesh_status_t mesh_upload(mesh_t *out_mesh, const mesh_cpu_t *cpu)
{
    if (out_mesh == NULL || cpu == NULL)
        return MESH_ERR_ARG;
    if (cpu->vertices == NULL || cpu->indices == NULL)
        return MESH_ERR_ARG;
    if (cpu->vertex_count == 0 || cpu->index_count == 0)
        return MESH_ERR_ARG;
    if (cpu->index_count > (size_t)INT32_MAX)
        return MESH_ERR_LIMIT;
    *out_mesh = mesh_empty();
    return mesh_upload_gl(out_mesh, cpu);
}

void mesh_draw(mesh_t mesh)
{
    assert(mesh.vao != 0);
    assert(mesh.index_count > 0);
    glBindVertexArray((GLuint)mesh.vao);
    glDrawElements(GL_TRIANGLES, (GLsizei)mesh.index_count, GL_UNSIGNED_INT, 0);
}

void mesh_deinit(mesh_t *mesh)
{
    if (mesh == NULL)
        return;
    mesh_delete_names(mesh->vao, mesh->vbo, mesh->ebo);
    *mesh = mesh_empty();
}

static mesh_status_t mesh_upload_gl(mesh_t *out_mesh, const mesh_cpu_t *cpu)
{
    GLuint vao = 0;
    GLuint vbo = 0;
    GLuint ebo = 0;

    glGenVertexArrays(1, &vao);
    if (vao == 0)
        return MESH_ERR_GL;
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glGenBuffers(1, &ebo);
    if (vbo == 0 || ebo == 0) {
        mesh_delete_names((uint32_t)vao, (uint32_t)vbo, (uint32_t)ebo);
        return MESH_ERR_GL;
    }
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(cpu->vertex_count * sizeof(mesh_vertex_t)),
                 cpu->vertices, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(cpu->index_count * sizeof(uint32_t)),
                 cpu->indices, GL_STATIC_DRAW);
    mesh_bind_attribs();
    glBindVertexArray(0);
    out_mesh->radius_m = mesh_radius(cpu);
    out_mesh->vao = (uint32_t)vao;
    out_mesh->vbo = (uint32_t)vbo;
    out_mesh->ebo = (uint32_t)ebo;
    out_mesh->index_count = (int32_t)cpu->index_count;
    assert(out_mesh->index_count > 0);
    return MESH_OK;
}

static void mesh_bind_attribs(void)
{
    GLsizei stride = (GLsizei)sizeof(mesh_vertex_t);

    glEnableVertexAttribArray(MESH_ATTRIB_POSITION);
    glVertexAttribPointer(MESH_ATTRIB_POSITION, MESH_POSITION_FLOATS, GL_FLOAT, GL_FALSE, stride,
                          (void *)offsetof(mesh_vertex_t, px));
    glEnableVertexAttribArray(MESH_ATTRIB_NORMAL);
    glVertexAttribPointer(MESH_ATTRIB_NORMAL, MESH_POSITION_FLOATS, GL_FLOAT, GL_FALSE, stride,
                          (void *)offsetof(mesh_vertex_t, nx));
    glEnableVertexAttribArray(MESH_ATTRIB_UV);
    glVertexAttribPointer(MESH_ATTRIB_UV, MESH_UV_FLOATS, GL_FLOAT, GL_FALSE, stride,
                          (void *)offsetof(mesh_vertex_t, u));
}

static void mesh_delete_names(uint32_t vao, uint32_t vbo, uint32_t ebo)
{
    GLuint name = 0;

    if (ebo != 0) {
        name = (GLuint)ebo;
        glDeleteBuffers(1, &name);
    }
    if (vbo != 0) {
        name = (GLuint)vbo;
        glDeleteBuffers(1, &name);
    }
    if (vao != 0) {
        name = (GLuint)vao;
        glDeleteVertexArrays(1, &name);
    }
}

static float mesh_radius(const mesh_cpu_t *cpu)
{
    assert(cpu != NULL && cpu->vertices != NULL);
    float squared = 0.0f;
    for (size_t idx = 0; idx < cpu->vertex_count; idx++) {
        const mesh_vertex_t *v = &cpu->vertices[idx];
        squared = fmaxf(squared, v->px * v->px + v->py * v->py + v->pz * v->pz);
    }
    return sqrtf(squared);
}
