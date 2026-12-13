/* Supply flat normals or tangent frames missing from a triangle primitive. */

#include <assert.h>

#include "gltf_import.h"

enum { GLTF_LAST_CORNER = MESH_TRIANGLE_CORNERS - 1 };

/* Write a flat normal on each expanded corner. Reject a degenerate triangle. */
static gltf_status_t gltf_set_normal(mesh_vertex_t *vertices, const uint32_t *indices);

/* Translate the shared mesh builder's result to a glTF import status. */
static gltf_status_t gltf_build_tangents(mesh_cpu_t *cpu);

gltf_status_t gltf_complete_frame(gltf_mesh_t *mesh, bool normals, bool tangents)
{
    assert(mesh && mesh->cpu.index_count % MESH_TRIANGLE_CORNERS == 0);
    mesh_cpu_t *cpu = &mesh->cpu;
    if (normals) {
        for (size_t i = 0; i < cpu->index_count; i += MESH_TRIANGLE_CORNERS)
            GLTF_TRY(gltf_set_normal(cpu->vertices, cpu->indices + i));
    }
    return tangents ? gltf_build_tangents(cpu) : GLTF_OK;
}

static gltf_status_t gltf_set_normal(mesh_vertex_t *vertices, const uint32_t *indices)
{
    assert(vertices && indices);
    const mesh_vertex_t *a = &vertices[indices[0]];
    const mesh_vertex_t *b = &vertices[indices[1]];
    const mesh_vertex_t *c = &vertices[indices[GLTF_LAST_CORNER]];
    vec3_t ab = vec_make(b->px - a->px, b->py - a->py, b->pz - a->pz);
    vec3_t ac = vec_make(c->px - a->px, c->py - a->py, c->pz - a->pz);
    vec3_t normal = vec_normalize(vec_cross(ab, ac));
    if (!(vec_length(normal) > 0))
        return GLTF_ERR_FORMAT;
    for (size_t i = 0; i < MESH_TRIANGLE_CORNERS; i++) {
        mesh_vertex_t *vertex = &vertices[indices[i]];
        vertex->nx = normal.x;
        vertex->ny = normal.y;
        vertex->nz = normal.z;
    }
    return GLTF_OK;
}

static gltf_status_t gltf_build_tangents(mesh_cpu_t *cpu)
{
    assert(cpu);
    mesh_status_t status = mesh_cpu_tangents(cpu);
    if (status == MESH_ERR_ALLOC)
        return GLTF_ERR_ALLOC;
    if (status == MESH_ERR_LIMIT)
        return GLTF_ERR_LIMIT;
    if (status != MESH_OK)
        return GLTF_ERR_FORMAT;
    /* glTF keeps top-first images. Increasing V points down, while the green
     * channel points up. Authored tangents already encode this convention. */
    for (size_t i = 0; i < cpu->vertex_count; i++)
        cpu->vertices[i].tangent.w *= -1;
    return GLTF_OK;
}
