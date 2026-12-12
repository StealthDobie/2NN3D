/* Supply flat normals or tangent frames missing from a triangle primitive. */

#include <assert.h>
#include <math.h>
#include <stdlib.h>

#include "gltf_import.h"

enum { GLTF_LAST_CORNER = GLTF_TRIANGLE - 1 };
static const float GLTF_UV_MIN = 1e-12f;

typedef struct {
    vec3_t normal;
    vec3_t tangent;
    vec3_t bitangent;
} gltf_basis_t;

/* Distributes one face's vectors to its three corners. */
static gltf_status_t gltf_accumulate_face(gltf_mesh_t *mesh, vec3_t *bitangents,
                                          const uint32_t *indices, bool normals);

/* Returns the triangle basis in the original glTF coordinate system. */
static gltf_basis_t gltf_compute_basis(mesh_vertex_t a, mesh_vertex_t b, mesh_vertex_t c);

/* Accumulates one face's contribution at a shared texture vertex. */
static void gltf_accumulate(gltf_tangent_t *tangent, vec3_t *bitangent, gltf_basis_t basis);

/* Writes an orthonormal tangent frame with the recovered handedness. */
static gltf_status_t gltf_orient(gltf_mesh_t *mesh, const vec3_t *bitangents);

/* Picks a stable perpendicular for vertices with no usable texture gradient. */
static vec3_t gltf_make_perpendicular(vec3_t normal);

gltf_status_t gltf_complete_frame(gltf_mesh_t *mesh, bool normals, bool tangents)
{
    assert(mesh && mesh->cpu.index_count % GLTF_TRIANGLE == 0);
    if (!normals && !tangents)
        return GLTF_OK;
    vec3_t *bitangents = NULL;
    if (tangents) {
        bitangents = calloc(mesh->cpu.vertex_count, sizeof(*bitangents));
        if (!bitangents)
            return GLTF_ERR_ALLOC;
    }
    gltf_status_t status = GLTF_OK;
    for (size_t i = 0; i < mesh->cpu.index_count; i += GLTF_TRIANGLE) {
        status = gltf_accumulate_face(mesh, bitangents, &mesh->cpu.indices[i], normals);
        if (status != GLTF_OK)
            break;
    }
    if (status == GLTF_OK && tangents)
        status = gltf_orient(mesh, bitangents);
    free(bitangents);
    return status;
}

static gltf_status_t gltf_accumulate_face(gltf_mesh_t *mesh, vec3_t *bitangents,
                                          const uint32_t *indices, bool normals)
{
    assert(mesh && indices);
    mesh_vertex_t *vertices = mesh->cpu.vertices;
    mesh_vertex_t last = vertices[indices[GLTF_LAST_CORNER]];
    gltf_basis_t basis = gltf_compute_basis(vertices[indices[0]], vertices[indices[1]], last);
    if (normals && !(vec_length(basis.normal) > 0))
        return GLTF_ERR_FORMAT;
    for (size_t i = 0; i < GLTF_TRIANGLE; i++) {
        size_t index = indices[i];
        if (normals) {
            vertices[index].nx = basis.normal.x;
            vertices[index].ny = basis.normal.y;
            vertices[index].nz = basis.normal.z;
        }
        if (bitangents)
            gltf_accumulate(&mesh->tangents[index], &bitangents[index], basis);
    }
    return GLTF_OK;
}

static gltf_basis_t gltf_compute_basis(mesh_vertex_t a, mesh_vertex_t b, mesh_vertex_t c)
{
    vec3_t ab = vec_make(b.px - a.px, b.py - a.py, b.pz - a.pz);
    vec3_t ac = vec_make(c.px - a.px, c.py - a.py, c.pz - a.pz);
    gltf_basis_t basis = { .normal = vec_normalize(vec_cross(ab, ac)) };
    float du = b.u - a.u;
    float dv = b.v - a.v;
    float su = c.u - a.u;
    float sv = c.v - a.v;
    float det = du * sv - dv * su;
    if (fabsf(det) <= GLTF_UV_MIN)
        return basis;
    basis.tangent = vec_scale(vec_sub(vec_scale(ab, sv), vec_scale(ac, dv)), 1 / det);
    basis.bitangent = vec_scale(vec_sub(vec_scale(ac, du), vec_scale(ab, su)), 1 / det);
    return basis;
}

static void gltf_accumulate(gltf_tangent_t *tangent, vec3_t *bitangent, gltf_basis_t basis)
{
    assert(tangent && bitangent);
    tangent->direction = vec_add(tangent->direction, basis.tangent);
    *bitangent = vec_add(*bitangent, basis.bitangent);
}

static gltf_status_t gltf_orient(gltf_mesh_t *mesh, const vec3_t *bitangents)
{
    assert(mesh && bitangents);
    for (size_t i = 0; i < mesh->cpu.vertex_count; i++) {
        mesh_vertex_t v = mesh->cpu.vertices[i];
        vec3_t n = vec_normalize(vec_make(v.nx, v.ny, v.nz));
        vec3_t t = mesh->tangents[i].direction;
        t = vec_normalize(vec_sub(t, vec_scale(n, vec_dot(n, t))));
        if (vec_length(t) == 0)
            t = gltf_make_perpendicular(n);
        float orientation = vec_dot(vec_cross(n, t), bitangents[i]);
        if (!isfinite(orientation) || !(vec_length(n) > 0))
            return GLTF_ERR_FORMAT;
        float sign = orientation < 0 ? -1.0f : 1.0f;
        mesh->tangents[i] = (gltf_tangent_t){ .direction = t, .sign = sign };
    }
    return GLTF_OK;
}

static vec3_t gltf_make_perpendicular(vec3_t normal)
{
    vec3_t axis = fabsf(normal.x) < fabsf(normal.y) ? vec_make(1, 0, 0) : vec_up();
    return vec_normalize(vec_cross(axis, normal));
}
