#ifndef NN_MESH_H
#define NN_MESH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    MESH_OK = 0,
    MESH_ERR_ARG = -1,
    MESH_ERR_FILE = -2,
    MESH_ERR_ALLOC = -3,
    MESH_ERR_LIMIT = -4,
    MESH_ERR_PARSE = -5,
    MESH_ERR_GL = -6
} mesh_status_t;

/* Non-owning GPU handle. The loader that created it calls mesh_destroy once. */
typedef struct {
    uint32_t vao;
    uint32_t vbo;
    uint32_t ebo;
    int32_t index_count;
} mesh_t;

typedef struct {
    float px;
    float py;
    float pz;
    float nx;
    float ny;
    float nz;
    float u;
    float v;
} mesh_vertex_t;

/* CPU mesh. vertices and indices are owned. */
typedef struct {
    mesh_vertex_t *vertices;
    uint32_t *indices;
    size_t vertex_count;
    size_t index_count;
} mesh_cpu_t;

/* Clears a GPU handle. Does not touch the device. */
mesh_t mesh_empty(void);

/* True when the handle names a vertex array. */
bool mesh_is_live(mesh_t mesh);

/* Parses a triangle/quad OBJ file into owned CPU arrays.
 * Fails with MESH_ERR_ARG on a NULL argument, MESH_ERR_FILE when the file
 * cannot be opened, MESH_ERR_ALLOC on allocation failure, MESH_ERR_LIMIT
 * when a cap is exceeded, MESH_ERR_PARSE on a bad face. */
mesh_status_t mesh_cpu_parse_obj(mesh_cpu_t *out_cpu, const char *path);

/* Releases CPU arrays. Safe on a zeroed mesh. */
void mesh_cpu_destroy(mesh_cpu_t *cpu);

/* Uploads vertices to a new GPU mesh. The CPU copy stays with the caller.
 * Fails with MESH_ERR_ARG on a NULL or empty mesh. Fails with MESH_ERR_GL
 * when the device refuses the buffers. */
mesh_status_t mesh_upload(mesh_t *out_mesh, const mesh_cpu_t *cpu);

/* Draws an uploaded triangle mesh. */
void mesh_draw(mesh_t mesh);

/* Deletes GPU buffers. Safe on an empty handle. */
void mesh_destroy(mesh_t *mesh);

#endif /* NN_MESH_H */
