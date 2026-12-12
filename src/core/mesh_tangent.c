/* mesh_tangent.c: tangent frames for indexed CPU meshes. */

#include <assert.h>
#include <float.h>
#include <math.h>
#include <stdlib.h>

#include "nn3d/mesh.h"
#include "nn3d/vec.h"

enum { MESH_LAST_CORNER = MESH_TRIANGLE_CORNERS - 1 };
static const double MESH_UV_TOLERANCE = 4 * FLT_EPSILON;
static const float MESH_TANGENT_AXIS_LIMIT = 0.9f;

/* Three borrowed corners in the index buffer's winding order. */
typedef struct {
    const mesh_vertex_t *a;
    const mesh_vertex_t *b;
    const mesh_vertex_t *c;
} mesh_tangent_face_t;

typedef struct {
    vec3_t tangent;
    vec3_t bitangent;
} mesh_tangent_sum_t;

/* Checks every attribute and index before allocating scratch or touching output. */
static mesh_status_t mesh_validate_tangents(const mesh_cpu_t *cpu);

/* Returns a unit direction, or zero for a zero derivative. */
static vec3_t mesh_unit_vector(double x, double y, double z);

/* Forms the direction of u * (b - a) + v * (c - a) without float overflow. */
static vec3_t mesh_build_direction(mesh_tangent_face_t face, double u, double v);

/* Adds one pair of UV derivative directions to each corner of a triangle. */
static void mesh_accumulate_face(mesh_tangent_sum_t *sums, const mesh_vertex_t *vertices,
                                 const uint32_t *indices);

/* Projects the summed tangent into the vertex plane and recovers the UV orientation. */
static mesh_tangent_t mesh_build_frame(const mesh_vertex_t *vertex, mesh_tangent_sum_t sum);

mesh_status_t mesh_cpu_tangents(mesh_cpu_t *cpu)
{
    mesh_status_t status = mesh_validate_tangents(cpu);
    if (status != MESH_OK)
        return status;
    mesh_tangent_sum_t *sums = calloc(cpu->vertex_count, sizeof(*sums));
    if (sums == NULL)
        return MESH_ERR_ALLOC;
    for (size_t i = 0; i < cpu->index_count; i += MESH_TRIANGLE_CORNERS)
        mesh_accumulate_face(sums, cpu->vertices, cpu->indices + i);
    for (size_t i = 0; i < cpu->vertex_count; i++)
        cpu->vertices[i].tangent = mesh_build_frame(cpu->vertices + i, sums[i]);
    free(sums);
    return MESH_OK;
}

static mesh_status_t mesh_validate_tangents(const mesh_cpu_t *cpu)
{
    if (cpu == NULL || cpu->vertices == NULL || cpu->indices == NULL ||
        cpu->vertex_count == 0 || cpu->index_count == 0)
        return MESH_ERR_ARG;
    if (cpu->vertex_count > SIZE_MAX / sizeof(mesh_tangent_sum_t) ||
        cpu->vertex_count > SIZE_MAX / sizeof(*cpu->vertices) ||
        cpu->index_count > SIZE_MAX / sizeof(*cpu->indices))
        return MESH_ERR_LIMIT;
    if (cpu->index_count % MESH_TRIANGLE_CORNERS != 0)
        return MESH_ERR_ARG;
    for (size_t i = 0; i < cpu->vertex_count; i++) {
        const mesh_vertex_t *v = cpu->vertices + i;
        if (!isfinite(v->px) || !isfinite(v->py) || !isfinite(v->pz) ||
            !isfinite(v->nx) || !isfinite(v->ny) || !isfinite(v->nz) ||
            !isfinite(v->u) || !isfinite(v->v) ||
            (v->nx == 0 && v->ny == 0 && v->nz == 0))
            return MESH_ERR_ARG;
    }
    for (size_t i = 0; i < cpu->index_count; i++) {
        if (cpu->indices[i] >= cpu->vertex_count)
            return MESH_ERR_ARG;
    }
    return MESH_OK;
}

static vec3_t mesh_unit_vector(double x, double y, double z)
{
    double length = sqrt(x * x + y * y + z * z);
    if (length == 0)
        return vec_zero();
    return vec_make((float)(x / length), (float)(y / length), (float)(z / length));
}

static vec3_t mesh_build_direction(mesh_tangent_face_t face, double u, double v)
{
    assert(face.a != NULL && face.b != NULL && face.c != NULL);
    const mesh_vertex_t *a = face.a;
    const mesh_vertex_t *b = face.b;
    const mesh_vertex_t *c = face.c;
    return mesh_unit_vector(u * ((double)b->px - a->px) + v * ((double)c->px - a->px),
                            u * ((double)b->py - a->py) + v * ((double)c->py - a->py),
                            u * ((double)b->pz - a->pz) + v * ((double)c->pz - a->pz));
}

static void mesh_accumulate_face(mesh_tangent_sum_t *sums, const mesh_vertex_t *vertices,
                                 const uint32_t *indices)
{
    assert(sums != NULL && vertices != NULL && indices != NULL);
    const mesh_vertex_t *a = vertices + indices[0];
    const mesh_vertex_t *b = vertices + indices[1];
    const mesh_vertex_t *c = vertices + indices[MESH_LAST_CORNER];
    double du1 = (double)b->u - a->u;
    double dv1 = (double)b->v - a->v;
    double du2 = (double)c->u - a->u;
    double dv2 = (double)c->v - a->v;
    double determinant = du1 * dv2 - du2 * dv1;
    /* Scale the error bound by both products so even tiny, well-conditioned
     * UV islands survive, but cancellation at float precision contributes nothing. */
    double scale = fabs(du1 * dv2) + fabs(du2 * dv1);
    if (fabs(determinant) <= MESH_UV_TOLERANCE * scale)
        return;

    /* Each face contributes unit directions. The magnitude of the reciprocal
     * determinant cancels on normalization, even for very small UV islands. */
    double sign = determinant < 0 ? -1.0 : 1.0;
    mesh_tangent_face_t face = {.a = a, .b = b, .c = c};
    vec3_t t = mesh_build_direction(face, sign * dv2, -sign * dv1);
    vec3_t bitangent = mesh_build_direction(face, -sign * du2, sign * du1);
    for (size_t i = 0; i < MESH_TRIANGLE_CORNERS; i++) {
        mesh_tangent_sum_t *sum = sums + indices[i];
        sum->tangent = vec_add(sum->tangent, t);
        sum->bitangent = vec_add(sum->bitangent, bitangent);
    }
}

static mesh_tangent_t mesh_build_frame(const mesh_vertex_t *vertex, mesh_tangent_sum_t sum)
{
    assert(vertex != NULL);
    vec3_t n = mesh_unit_vector(vertex->nx, vertex->ny, vertex->nz);
    vec3_t t = vec_normalize(vec_cross(vec_cross(n, sum.tangent), n));
    if (vec_dot(t, t) == 0) {
        vec3_t axis = fabsf(n.y) < MESH_TANGENT_AXIS_LIMIT ? vec_up() : vec_make(0, 0, 1);
        t = vec_normalize(vec_cross(axis, n));
    }
    float sign = vec_dot(vec_cross(n, t), sum.bitangent) < 0 ? -1.0f : 1.0f;
    return (mesh_tangent_t){ .x = t.x, .y = t.y, .z = t.z, .w = sign };
}
