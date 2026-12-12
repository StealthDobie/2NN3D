/* Supply flat normals or tangent frames missing from a triangle primitive. */

#include <assert.h>

#include "gltf_import.h"

enum { GLTF_LAST_CORNER = GLTF_TRIANGLE - 1 };

/* Write a flat normal on each expanded corner. Reject a degenerate triangle. */
static gltf_status_t gltf_set_normal(mesh_vertex_t *vertices, const uint32_t *indices);

/* Translate the shared mesh builder's result to a glTF import status. */
static gltf_status_t gltf_build_tangents(mesh_cpu_t *cpu);

gltf_status_t gltf_complete_frame(gltf_mesh_t *mesh, bool normals, bool tangents)
{
    assert(mesh && mesh->cpu.index_count % GLTF_TRIANGLE == 0);
    mesh_cpu_t *cpu = &mesh->cpu;
    if (normals) {
        for (size_t i = 0; i < cpu->index_count; i += GLTF_TRIANGLE)
            GLTF_TRY(gltf_set_normal(cpu->vertices, cpu->indices + i));
    }
    if (tangents)
        GLTF_TRY(gltf_build_tangents(cpu));
    /* Preserve the public CPU stream without a second tangent calculation. */
    if (!mesh->tangents)
        return GLTF_OK;
    for (size_t i = 0; i < cpu->vertex_count; i++) {
        mesh_tangent_t frame = cpu->vertices[i].tangent;
        mesh->tangents[i] = (gltf_tangent_t){
            .direction = vec_make(frame.x, frame.y, frame.z), .sign = frame.w
        };
    }
    return GLTF_OK;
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
    for (size_t i = 0; i < GLTF_TRIANGLE; i++) {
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
    return status == MESH_OK ? GLTF_OK : GLTF_ERR_FORMAT;
}
