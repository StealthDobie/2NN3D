/* mesh.c: owns OBJ loading and the triangle mesh GPU buffers. */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h>

#include "mesh.h"
#include "vec.h"

enum {
    MESH_MAX_POSITIONS = 8192,
    MESH_MAX_UVS = 8192,
    MESH_MAX_NORMALS = 8192,
    MESH_MAX_VERTICES = 8192,
    MESH_MAX_INDICES = 32768,
    MESH_MAX_LINES = 20000,
    MESH_LINE_BYTES = 256,
    MESH_TOKEN_BYTES = 64,
    MESH_CORNERS = 4,
    MESH_ATTRIB_POSITION = 0,
    MESH_ATTRIB_NORMAL = 1,
    MESH_ATTRIB_UV = 2,
    MESH_POSITION_FLOATS = 3,
    MESH_UV_FLOATS = 2
};

typedef struct {
    int32_t position;
    int32_t uv;
    int32_t normal;
} mesh_key_t;

typedef struct {
    vec3_t *positions;
    vec3_t *normals;
    float *uvs;
    mesh_key_t *keys;
    mesh_vertex_t *vertices;
    uint32_t *indices;
    size_t position_count;
    size_t normal_count;
    size_t uv_count;
    size_t vertex_count;
    size_t index_count;
} mesh_parse_t;

/* Propagates any non-OK status. Permitted only in functions that acquire nothing. */
#define MESH_TRY(expr)                      \
    do {                                    \
        mesh_status_t mesh_try_s_ = (expr); \
        if (mesh_try_s_ != MESH_OK)         \
            return mesh_try_s_;             \
    } while (0)

/* Allocates the bounded parse tables. */
static mesh_status_t mesh_parse_init(mesh_parse_t *parse);

/* Releases parse tables. Safe on a zeroed parse. */
static void mesh_parse_destroy(mesh_parse_t *parse);

/* Reads an OBJ file into parse tables. */
static mesh_status_t mesh_parse_file(mesh_parse_t *parse, const char *path);

/* Parses one line. */
static mesh_status_t mesh_parse_line(mesh_parse_t *parse, const char *line);

/* Copies the used vertices into an owned CPU mesh. */
static mesh_status_t mesh_parse_publish(const mesh_parse_t *parse, mesh_cpu_t *out_cpu);

/* Opens a text file. Fails with MESH_ERR_FILE. */
static mesh_status_t mesh_open(const char *path, FILE **out_file);

/* True when line begins with prefix. */
static bool mesh_starts(const char *line, const char *prefix);

/* Next whitespace-delimited token. False at end of line. */
static bool mesh_next_token(const char **cursor, char *token, size_t token_len);

/* Parses a v/vt/vn corner token. Indices stay 1-based. */
static mesh_status_t mesh_parse_corner(const char *token, mesh_key_t *out_key);

/* Appends one triangle, deduplicating corners. */
static mesh_status_t mesh_emit_triangle(mesh_parse_t *parse, const mesh_key_t *keys);

/* Finds or appends one corner. Writes the vertex index. */
static mesh_status_t mesh_emit_corner(mesh_parse_t *parse, mesh_key_t key, uint32_t *out_index);

/* Builds the GPU buffers. Deletes them on failure. */
static mesh_status_t mesh_upload_gl(mesh_t *out_mesh, const mesh_cpu_t *cpu);

/* Deletes any non-zero buffer names. */
static void mesh_delete_names(uint32_t vao, uint32_t vbo, uint32_t ebo);

/* Binds the three vertex attributes. The array buffer is already bound. */
static void mesh_bind_attribs(void);

static mesh_status_t mesh_parse_init(mesh_parse_t *parse)
{
    memset(parse, 0, sizeof(*parse));
    parse->positions = calloc((size_t)MESH_MAX_POSITIONS, sizeof(vec3_t));
    parse->normals = calloc((size_t)MESH_MAX_NORMALS, sizeof(vec3_t));
    parse->uvs = calloc((size_t)MESH_MAX_UVS * (size_t)MESH_UV_FLOATS, sizeof(float));
    parse->keys = calloc((size_t)MESH_MAX_VERTICES, sizeof(mesh_key_t));
    parse->vertices = calloc((size_t)MESH_MAX_VERTICES, sizeof(mesh_vertex_t));
    parse->indices = calloc((size_t)MESH_MAX_INDICES, sizeof(uint32_t));
    if (parse->positions == NULL || parse->normals == NULL || parse->uvs == NULL
        || parse->keys == NULL || parse->vertices == NULL || parse->indices == NULL) {
        mesh_parse_destroy(parse);
        return MESH_ERR_ALLOC;
    }
    return MESH_OK;
}

static void mesh_parse_destroy(mesh_parse_t *parse)
{
    if (parse == NULL)
        return;
    free(parse->positions);
    free(parse->normals);
    free(parse->uvs);
    free(parse->keys);
    free(parse->vertices);
    free(parse->indices);
    memset(parse, 0, sizeof(*parse));
}

static mesh_status_t mesh_open(const char *path, FILE **out_file)
{
    FILE *file = fopen(path, "r");

    if (file == NULL)
        return MESH_ERR_FILE;
    *out_file = file;
    return MESH_OK;
}

static bool mesh_starts(const char *line, const char *prefix)
{
    size_t len = strlen(prefix);

    return strncmp(line, prefix, len) == 0;
}

static bool mesh_next_token(const char **cursor, char *token, size_t token_len)
{
    const char *src = *cursor;
    size_t count = 0;

    assert(cursor != NULL);
    assert(token != NULL);
    assert(token_len > 1);
    while (*src == ' ' || *src == '\t')
        src++;
    if (*src == '\0' || *src == '\n' || *src == '\r' || *src == '#') {
        *cursor = src;
        return false;
    }
    while (*src != '\0' && *src != ' ' && *src != '\t' && *src != '\n' && *src != '\r') {
        if (count + 1 >= token_len)
            return false;
        token[count] = *src;
        count += 1;
        src += 1;
    }
    token[count] = '\0';
    *cursor = src;
    return true;
}

static mesh_status_t mesh_parse_corner(const char *token, mesh_key_t *out_key)
{
    int position = 0;
    int uv = 0;
    int normal = 0;

    if (sscanf(token, "%d/%d/%d", &position, &uv, &normal) != 3)
        return MESH_ERR_PARSE;
    if (position <= 0 || uv <= 0 || normal <= 0)
        return MESH_ERR_PARSE;
    out_key->position = (int32_t)position;
    out_key->uv = (int32_t)uv;
    out_key->normal = (int32_t)normal;
    return MESH_OK;
}

static mesh_status_t mesh_emit_corner(mesh_parse_t *parse, mesh_key_t key, uint32_t *out_index)
{
    size_t idx = 0;
    size_t position = (size_t)key.position - 1;
    size_t uv = (size_t)key.uv - 1;
    size_t normal = (size_t)key.normal - 1;
    mesh_vertex_t *vertex = NULL;

    if (position >= parse->position_count || uv >= parse->uv_count || normal >= parse->normal_count)
        return MESH_ERR_PARSE;
    for (idx = 0; idx < parse->vertex_count; idx++) {
        if (parse->keys[idx].position == key.position
            && parse->keys[idx].uv == key.uv
            && parse->keys[idx].normal == key.normal) {
            *out_index = (uint32_t)idx;
            return MESH_OK;
        }
    }
    if (parse->vertex_count >= (size_t)MESH_MAX_VERTICES)
        return MESH_ERR_LIMIT;
    vertex = &parse->vertices[parse->vertex_count];
    vertex->px = parse->positions[position].x;
    vertex->py = parse->positions[position].y;
    vertex->pz = parse->positions[position].z;
    vertex->nx = parse->normals[normal].x;
    vertex->ny = parse->normals[normal].y;
    vertex->nz = parse->normals[normal].z;
    vertex->u = parse->uvs[uv * (size_t)MESH_UV_FLOATS];
    vertex->v = parse->uvs[uv * (size_t)MESH_UV_FLOATS + 1];
    parse->keys[parse->vertex_count] = key;
    *out_index = (uint32_t)parse->vertex_count;
    parse->vertex_count += 1;
    return MESH_OK;
}

static mesh_status_t mesh_emit_triangle(mesh_parse_t *parse, const mesh_key_t *keys)
{
    uint32_t index = 0;
    size_t corner = 0;

    if (parse->index_count + (size_t)MESH_POSITION_FLOATS > (size_t)MESH_MAX_INDICES)
        return MESH_ERR_LIMIT;
    for (corner = 0; corner < (size_t)MESH_POSITION_FLOATS; corner++) {
        MESH_TRY(mesh_emit_corner(parse, keys[corner], &index));
        parse->indices[parse->index_count] = index;
        parse->index_count += 1;
    }
    return MESH_OK;
}

static mesh_status_t mesh_parse_face(mesh_parse_t *parse, const char *line)
{
    const char *cursor = line;
    mesh_key_t keys[MESH_CORNERS];
    size_t count = 0;
    char token[MESH_TOKEN_BYTES];

    while (count < (size_t)MESH_CORNERS) {
        if (!mesh_next_token(&cursor, token, sizeof(token)))
            break;
        MESH_TRY(mesh_parse_corner(token, &keys[count]));
        count += 1;
    }
    if (count < (size_t)MESH_POSITION_FLOATS)
        return MESH_ERR_PARSE;
    MESH_TRY(mesh_emit_triangle(parse, keys));
    if (count == (size_t)MESH_CORNERS) {
        mesh_key_t quad[MESH_POSITION_FLOATS];

        quad[0] = keys[0];
        quad[1] = keys[2];
        quad[2] = keys[3];
        return mesh_emit_triangle(parse, quad);
    }
    return MESH_OK;
}

static mesh_status_t mesh_parse_position(mesh_parse_t *parse, const char *line)
{
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    if (parse->position_count >= (size_t)MESH_MAX_POSITIONS)
        return MESH_ERR_LIMIT;
    if (sscanf(line, "v %f %f %f", &x, &y, &z) != 3)
        return MESH_ERR_PARSE;
    parse->positions[parse->position_count] = vec_make(x, y, z);
    parse->position_count += 1;
    return MESH_OK;
}

static mesh_status_t mesh_parse_uv(mesh_parse_t *parse, const char *line)
{
    float u = 0.0f;
    float v = 0.0f;

    if (parse->uv_count >= (size_t)MESH_MAX_UVS)
        return MESH_ERR_LIMIT;
    if (sscanf(line, "vt %f %f", &u, &v) != 2)
        return MESH_ERR_PARSE;
    parse->uvs[parse->uv_count * (size_t)MESH_UV_FLOATS] = u;
    parse->uvs[parse->uv_count * (size_t)MESH_UV_FLOATS + 1] = v;
    parse->uv_count += 1;
    return MESH_OK;
}

static mesh_status_t mesh_parse_normal(mesh_parse_t *parse, const char *line)
{
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    if (parse->normal_count >= (size_t)MESH_MAX_NORMALS)
        return MESH_ERR_LIMIT;
    if (sscanf(line, "vn %f %f %f", &x, &y, &z) != 3)
        return MESH_ERR_PARSE;
    parse->normals[parse->normal_count] = vec_make(x, y, z);
    parse->normal_count += 1;
    return MESH_OK;
}

static mesh_status_t mesh_parse_line(mesh_parse_t *parse, const char *line)
{
    if (line[0] == '\0' || line[0] == '#' || line[0] == '\n')
        return MESH_OK;
    if (mesh_starts(line, "vt "))
        return mesh_parse_uv(parse, line);
    if (mesh_starts(line, "vn "))
        return mesh_parse_normal(parse, line);
    if (mesh_starts(line, "v "))
        return mesh_parse_position(parse, line);
    if (mesh_starts(line, "f "))
        return mesh_parse_face(parse, line + 2);
    return MESH_OK;
}

static mesh_status_t mesh_parse_file(mesh_parse_t *parse, const char *path)
{
    FILE *file = NULL;
    char line[MESH_LINE_BYTES];
    size_t lines = 0;

    MESH_TRY(mesh_open(path, &file));
    while (lines < (size_t)MESH_MAX_LINES) {
        mesh_status_t status = MESH_OK;

        if (fgets(line, (int)sizeof(line), file) == NULL)
            break;
        status = mesh_parse_line(parse, line);
        lines += 1;
        if (status != MESH_OK) {
            fclose(file);
            return status;
        }
    }
    fclose(file);
    if (parse->index_count == 0)
        return MESH_ERR_PARSE;
    return MESH_OK;
}

static mesh_status_t mesh_parse_publish(const mesh_parse_t *parse, mesh_cpu_t *out_cpu)
{
    size_t vertex_bytes = parse->vertex_count * sizeof(mesh_vertex_t);
    size_t index_bytes = parse->index_count * sizeof(uint32_t);

    out_cpu->vertices = malloc(vertex_bytes);
    out_cpu->indices = malloc(index_bytes);
    if (out_cpu->vertices == NULL || out_cpu->indices == NULL) {
        mesh_cpu_destroy(out_cpu);
        return MESH_ERR_ALLOC;
    }
    memcpy(out_cpu->vertices, parse->vertices, vertex_bytes);
    memcpy(out_cpu->indices, parse->indices, index_bytes);
    out_cpu->vertex_count = parse->vertex_count;
    out_cpu->index_count = parse->index_count;
    return MESH_OK;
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
    out_mesh->vao = (uint32_t)vao;
    out_mesh->vbo = (uint32_t)vbo;
    out_mesh->ebo = (uint32_t)ebo;
    out_mesh->index_count = (int32_t)cpu->index_count;
    assert(out_mesh->index_count > 0);
    return MESH_OK;
}

mesh_t mesh_empty(void)
{
    mesh_t mesh;

    mesh.vao = 0;
    mesh.vbo = 0;
    mesh.ebo = 0;
    mesh.index_count = 0;
    return mesh;
}

bool mesh_is_live(mesh_t mesh)
{
    return mesh.vao != 0;
}

mesh_status_t mesh_cpu_parse_obj(mesh_cpu_t *out_cpu, const char *path)
{
    mesh_parse_t parse;
    mesh_status_t status = MESH_OK;

    if (out_cpu == NULL || path == NULL)
        return MESH_ERR_ARG;
    memset(out_cpu, 0, sizeof(*out_cpu));
    status = mesh_parse_init(&parse);
    if (status != MESH_OK)
        return status;
    status = mesh_parse_file(&parse, path);
    if (status == MESH_OK)
        status = mesh_parse_publish(&parse, out_cpu);
    mesh_parse_destroy(&parse);
    return status;
}

void mesh_cpu_destroy(mesh_cpu_t *cpu)
{
    if (cpu == NULL)
        return;
    free(cpu->vertices);
    free(cpu->indices);
    cpu->vertices = NULL;
    cpu->indices = NULL;
    cpu->vertex_count = 0;
    cpu->index_count = 0;
}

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

void mesh_destroy(mesh_t *mesh)
{
    if (mesh == NULL)
        return;
    mesh_delete_names(mesh->vao, mesh->vbo, mesh->ebo);
    *mesh = mesh_empty();
}
