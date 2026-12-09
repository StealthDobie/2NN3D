/* terrain.c: owns the heightfield and the grid mesh built from it. */

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "stb_image.h"
#include "terrain.h"

static const float TERRAIN_SPAN_M = 64.0f;
static const float TERRAIN_NORMAL_EPS = 0.001f;
static const float TERRAIN_BYTE_MAX = 255.0f;

enum {
    TERRAIN_INDEX_CORNERS = 6,
    TERRAIN_FLOATS_RGBA = 4
};

/* Propagates any non-OK status. Permitted only in functions that acquire nothing. */
#define TERRAIN_TRY(expr)                         \
    do {                                          \
        terrain_status_t terrain_try_s_ = (expr); \
        if (terrain_try_s_ != TERRAIN_OK)         \
            return terrain_try_s_;                \
    } while (0)

/* Half-extent of the heightfield, in meters. */
static float terrain_half_m(void);

/* World size of one cell, in meters. */
static float terrain_cell_m(void);

/* True when the sample lies inside the heightfield span. */
static bool terrain_inside(float x_m, float z_m);

/* Grid coordinate for a world axis. 0 is the -half edge. */
static float terrain_grid_coord(float meters);

/* Clamped height sample. */
static float terrain_sample(const terrain_t *terrain, size_t ix, size_t iz);

/* Bilinear height. The point is inside the span. */
static float terrain_bilinear(const terrain_t *terrain, float x_m, float z_m);

/* Decodes one channel of a height image. The caller frees *out_pixels. */
static terrain_status_t terrain_decode(const char *path, unsigned char **out_pixels,
                                      int32_t *out_width, int32_t *out_height);

/* Writes one grid vertex. */
static void terrain_write_vertex(const terrain_t *terrain, mesh_vertex_t *vertex,
                                 size_t ix, size_t iz);

/* Writes two triangles for one cell. Winding is CCW from above. */
static void terrain_write_cell(uint32_t *indices, size_t *cursor, size_t ix, size_t iz);

/* Fills a CPU mesh. The caller destroys it. */
static terrain_status_t terrain_build_cpu(const terrain_t *terrain, mesh_cpu_t *out_cpu);

/* Y of the first triangle normal. Used to pin winding. */
static float terrain_first_normal_y(const mesh_cpu_t *cpu);

static float terrain_half_m(void)
{
    return TERRAIN_SPAN_M * 0.5f;
}

static float terrain_cell_m(void)
{
    return TERRAIN_SPAN_M / (float)TERRAIN_CELLS;
}

static bool terrain_inside(float x_m, float z_m)
{
    float half = terrain_half_m();

    if (x_m < -half || x_m > half)
        return false;
    if (z_m < -half || z_m > half)
        return false;
    return true;
}

static float terrain_grid_coord(float meters)
{
    return (meters + terrain_half_m()) / terrain_cell_m();
}

static float terrain_sample(const terrain_t *terrain, size_t ix, size_t iz)
{
    assert(terrain != NULL);
    assert(ix < (size_t)TERRAIN_GRID);
    assert(iz < (size_t)TERRAIN_GRID);
    return terrain->height_m[iz * (size_t)TERRAIN_GRID + ix];
}

static float terrain_bilinear(const terrain_t *terrain, float x_m, float z_m)
{
    float gx = vec_clampf(terrain_grid_coord(x_m), 0.0f, (float)TERRAIN_CELLS);
    float gz = vec_clampf(terrain_grid_coord(z_m), 0.0f, (float)TERRAIN_CELLS);
    size_t x0 = (size_t)gx;
    size_t z0 = (size_t)gz;
    size_t x1 = x0 + 1;
    size_t z1 = z0 + 1;
    float tx = gx - (float)x0;
    float tz = gz - (float)z0;
    float h00 = 0.0f;
    float h10 = 0.0f;
    float h01 = 0.0f;
    float h11 = 0.0f;

    if (x1 >= (size_t)TERRAIN_GRID)
        x1 = x0;
    if (z1 >= (size_t)TERRAIN_GRID)
        z1 = z0;
    h00 = terrain_sample(terrain, x0, z0);
    h10 = terrain_sample(terrain, x1, z0);
    h01 = terrain_sample(terrain, x0, z1);
    h11 = terrain_sample(terrain, x1, z1);
    return h00 * (1.0f - tx) * (1.0f - tz) + h10 * tx * (1.0f - tz)
         + h01 * (1.0f - tx) * tz + h11 * tx * tz;
}

static terrain_status_t terrain_decode(const char *path, unsigned char **out_pixels,
                                      int32_t *out_width, int32_t *out_height)
{
    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char *pixels = NULL;

    stbi_set_flip_vertically_on_load(1);
    pixels = stbi_load(path, &width, &height, &channels, 1);
    if (pixels == NULL)
        return TERRAIN_ERR_FILE;
    if (width != TERRAIN_GRID || height != TERRAIN_GRID) {
        stbi_image_free(pixels);
        return TERRAIN_ERR_LIMIT;
    }
    *out_pixels = pixels;
    *out_width = (int32_t)width;
    *out_height = (int32_t)height;
    return TERRAIN_OK;
}

static void terrain_write_vertex(const terrain_t *terrain, mesh_vertex_t *vertex,
                                 size_t ix, size_t iz)
{
    vec3_t normal = vec_up();
    float x = -terrain_half_m() + (float)ix * terrain_cell_m();
    float z = -terrain_half_m() + (float)iz * terrain_cell_m();

    assert(vertex != NULL);
    if (terrain_normal(terrain, &normal, x, z) != TERRAIN_OK)
        normal = vec_up();
    vertex->px = x;
    vertex->py = terrain_sample(terrain, ix, iz);
    vertex->pz = z;
    vertex->nx = normal.x;
    vertex->ny = normal.y;
    vertex->nz = normal.z;
    vertex->u = (float)ix / (float)TERRAIN_CELLS;
    vertex->v = (float)iz / (float)TERRAIN_CELLS;
}

static void terrain_write_cell(uint32_t *indices, size_t *cursor, size_t ix, size_t iz)
{
    uint32_t i00 = (uint32_t)(iz * (size_t)TERRAIN_GRID + ix);
    uint32_t row = (uint32_t)TERRAIN_GRID;

    assert(indices != NULL);
    assert(cursor != NULL);
    indices[*cursor] = i00;
    indices[*cursor + 1] = i00 + row;
    indices[*cursor + 2] = i00 + row + 1;
    indices[*cursor + 3] = i00;
    indices[*cursor + 4] = i00 + row + 1;
    indices[*cursor + 5] = i00 + 1;
    *cursor += (size_t)TERRAIN_INDEX_CORNERS;
}

static float terrain_first_normal_y(const mesh_cpu_t *cpu)
{
    mesh_vertex_t a = cpu->vertices[cpu->indices[0]];
    mesh_vertex_t b = cpu->vertices[cpu->indices[1]];
    mesh_vertex_t c = cpu->vertices[cpu->indices[2]];
    vec3_t ab = vec_make(b.px - a.px, b.py - a.py, b.pz - a.pz);
    vec3_t ac = vec_make(c.px - a.px, c.py - a.py, c.pz - a.pz);

    return vec_cross(ab, ac).y;
}

static terrain_status_t terrain_build_cpu(const terrain_t *terrain, mesh_cpu_t *out_cpu)
{
    size_t vertex_count = (size_t)TERRAIN_GRID * (size_t)TERRAIN_GRID;
    size_t index_count = (size_t)TERRAIN_CELLS * (size_t)TERRAIN_CELLS * (size_t)TERRAIN_INDEX_CORNERS;
    size_t cursor = 0;
    size_t iz = 0;

    out_cpu->vertices = calloc(vertex_count, sizeof(mesh_vertex_t));
    out_cpu->indices = calloc(index_count, sizeof(uint32_t));
    if (out_cpu->vertices == NULL || out_cpu->indices == NULL) {
        mesh_cpu_destroy(out_cpu);
        return TERRAIN_ERR_ALLOC;
    }
    out_cpu->vertex_count = vertex_count;
    out_cpu->index_count = index_count;
    for (iz = 0; iz < (size_t)TERRAIN_GRID; iz++) {
        size_t ix = 0;

        for (ix = 0; ix < (size_t)TERRAIN_GRID; ix++)
            terrain_write_vertex(terrain, &out_cpu->vertices[iz * (size_t)TERRAIN_GRID + ix], ix, iz);
    }
    for (iz = 0; iz < (size_t)TERRAIN_CELLS; iz++) {
        size_t ix = 0;

        for (ix = 0; ix < (size_t)TERRAIN_CELLS; ix++)
            terrain_write_cell(out_cpu->indices, &cursor, ix, iz);
    }
    assert(cursor == index_count);
    assert(terrain_first_normal_y(out_cpu) > TERRAIN_NORMAL_EPS);
    return TERRAIN_OK;
}

terrain_status_t terrain_init_flat(terrain_t *terrain, float height_m)
{
    size_t idx = 0;
    size_t count = (size_t)TERRAIN_GRID * (size_t)TERRAIN_GRID;

    if (terrain == NULL)
        return TERRAIN_ERR_ARG;
    for (idx = 0; idx < count; idx++)
        terrain->height_m[idx] = height_m;
    terrain->outside_m = height_m;
    terrain->ready = true;
    return TERRAIN_OK;
}

terrain_status_t terrain_load_height(terrain_t *terrain, const char *path, float height_scale_m)
{
    unsigned char *pixels = NULL;
    int32_t width = 0;
    int32_t height = 0;
    size_t idx = 0;
    size_t count = (size_t)TERRAIN_GRID * (size_t)TERRAIN_GRID;

    if (terrain == NULL || path == NULL)
        return TERRAIN_ERR_ARG;
    if (height_scale_m <= 0.0f)
        return TERRAIN_ERR_ARG;
    TERRAIN_TRY(terrain_decode(path, &pixels, &width, &height));
    for (idx = 0; idx < count; idx++)
        terrain->height_m[idx] = ((float)pixels[idx] / TERRAIN_BYTE_MAX) * height_scale_m;
    stbi_image_free(pixels);
    terrain->outside_m = 0.0f;
    terrain->ready = true;
    return TERRAIN_OK;
}

terrain_status_t terrain_height(const terrain_t *terrain, float *out_height_m, float x_m, float z_m)
{
    if (terrain == NULL || out_height_m == NULL)
        return TERRAIN_ERR_ARG;
    if (!terrain->ready)
        return TERRAIN_ERR_ARG;
    if (!terrain_inside(x_m, z_m)) {
        *out_height_m = terrain->outside_m;
        return TERRAIN_OK;
    }
    *out_height_m = terrain_bilinear(terrain, x_m, z_m);
    return TERRAIN_OK;
}

terrain_status_t terrain_normal(const terrain_t *terrain, vec3_t *out_normal, float x_m, float z_m)
{
    float step = terrain_cell_m();
    float left = 0.0f;
    float right = 0.0f;
    float down = 0.0f;
    float up = 0.0f;

    if (out_normal == NULL)
        return TERRAIN_ERR_ARG;
    TERRAIN_TRY(terrain_height(terrain, &left, x_m - step, z_m));
    TERRAIN_TRY(terrain_height(terrain, &right, x_m + step, z_m));
    TERRAIN_TRY(terrain_height(terrain, &down, x_m, z_m - step));
    TERRAIN_TRY(terrain_height(terrain, &up, x_m, z_m + step));
    *out_normal = vec_normalize(vec_make(left - right, 2.0f * step, down - up));
    assert(out_normal->y > 0.0f);
    return TERRAIN_OK;
}

terrain_status_t terrain_upload(const terrain_t *terrain, mesh_t *out_mesh)
{
    mesh_cpu_t cpu;
    mesh_status_t status = MESH_OK;

    memset(&cpu, 0, sizeof(cpu));
    if (terrain == NULL || out_mesh == NULL)
        return TERRAIN_ERR_ARG;
    if (!terrain->ready)
        return TERRAIN_ERR_ARG;
    TERRAIN_TRY(terrain_build_cpu(terrain, &cpu));
    status = mesh_upload(out_mesh, &cpu);
    mesh_cpu_destroy(&cpu);
    if (status != MESH_OK)
        return TERRAIN_ERR_MESH;
    return TERRAIN_OK;
}
