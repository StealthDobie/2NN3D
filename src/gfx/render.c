/* render.c: draws the sky, the scene meshes, and collider lines. */

#include <assert.h>
#include <math.h>
#include <string.h>

#include "gl.h"
#include "glsl.h"
#include "nn3d/mesh_gpu.h"
#include "nn3d/render.h"

enum {
    RENDER_TEXTURE_UNIT = 0,
    RENDER_ATTRIB_POSITION = 0,
    RENDER_POSITION_FLOATS = 3,
    RENDER_NORMAL_STRIDE = 3,
    RENDER_RGBA_BYTES = 4,
    RENDER_READ_MAX_PX = 8192,
    RENDER_ROW_X = 0,
    RENDER_ROW_Y = 1,
    RENDER_ROW_Z = 2,
    RENDER_TRANSLATION_COL = 3,
    RENDER_BOX_EDGES = 12,
    RENDER_BOX_PAIR = 2,
    RENDER_C000 = 0,
    RENDER_C100 = 1,
    RENDER_C010 = 2,
    RENDER_C110 = 3,
    RENDER_C001 = 4,
    RENDER_C101 = 5,
    RENDER_C011 = 6,
    RENDER_C111 = 7,
    RENDER_BOX_CORNERS = 8
};

typedef enum {
    RENDER_AXIS_X = 0,
    RENDER_AXIS_Y = 1,
    RENDER_AXIS_Z = 2
} render_axis_t;

static const float RENDER_TAU = 6.28318530718f;

/* Sign of each box corner along X, Y, Z, indexed by the RENDER_Cxyz names. */
static const vec3_t RENDER_CORNER_SIGNS[RENDER_BOX_CORNERS] = {
    [RENDER_C000] = { -1.0f, -1.0f, -1.0f },
    [RENDER_C100] = { 1.0f, -1.0f, -1.0f },
    [RENDER_C010] = { -1.0f, 1.0f, -1.0f },
    [RENDER_C110] = { 1.0f, 1.0f, -1.0f },
    [RENDER_C001] = { -1.0f, -1.0f, 1.0f },
    [RENDER_C101] = { 1.0f, -1.0f, 1.0f },
    [RENDER_C011] = { -1.0f, 1.0f, 1.0f },
    [RENDER_C111] = { 1.0f, 1.0f, 1.0f }
};

static const uint8_t RENDER_EDGES[RENDER_BOX_EDGES][RENDER_BOX_PAIR] = {
    { RENDER_C000, RENDER_C100 },
    { RENDER_C010, RENDER_C110 },
    { RENDER_C001, RENDER_C101 },
    { RENDER_C011, RENDER_C111 },
    { RENDER_C000, RENDER_C010 },
    { RENDER_C100, RENDER_C110 },
    { RENDER_C001, RENDER_C011 },
    { RENDER_C101, RENDER_C111 },
    { RENDER_C000, RENDER_C001 },
    { RENDER_C100, RENDER_C101 },
    { RENDER_C010, RENDER_C011 },
    { RENDER_C110, RENDER_C111 }
};

/* Propagates any non-OK status. Permitted only in functions that acquire nothing. */
#define RENDER_TRY(expr)                        \
    do {                                        \
        render_status_t render_try_s_ = (expr); \
        if (render_try_s_ != RENDER_OK)         \
            return render_try_s_;               \
    } while (0)

/* Rejects a missing renderer or an empty viewport. */
static render_status_t render_validate(const renderer_t *renderer, const render_pass_t *pass);

/* Maps a camera failure onto RENDER_ERR_CAMERA. */
static render_status_t render_from_camera(camera_status_t status);

/* Builds the three built-in programs. Releases a partial set on failure.
 * Fails with RENDER_ERR_SHADER. */
static render_status_t render_load(renderer_t *renderer);

/* Caches uniform locations. */
static void render_cache(renderer_t *renderer);

/* Creates the dynamic line buffer. */
static render_status_t render_make_lines(renderer_t *renderer);

/* Deletes a buffer name when it is non-zero. */
static void render_delete_buffer(uint32_t *name);

/* Deletes a vertex-array name when it is non-zero. */
static void render_delete_array(uint32_t *name);

/* Sets the viewport. */
static void render_viewport(int32_t width_px, int32_t height_px);

/* Clears colour and depth. */
static void render_clear(vec3_t color);

/* Enables back-face culling and LEQUAL depth. */
static void render_mesh_state(void);

/* View matrix with the translation column cleared. */
static mat4_t render_view_rotation(mat4_t view);

/* Writes a uniform matrix. A negative location is skipped. */
static void render_mat4(int32_t location, mat4_t matrix);

/* Writes a 3x3 uniform. A negative location is skipped. */
static void render_mat3(int32_t location, const float *matrix);

/* Writes a vec3 uniform. A negative location is skipped. */
static void render_vec3(int32_t location, vec3_t value);

/* Writes a sampler unit. A negative location is skipped. */
static void render_sampler(int32_t location, int32_t unit);

/* Fills a normal matrix. Uses identity when the model is singular. */
static void render_fill_normal(float *out_normal, mat4_t model);

/* Writes the 3x3 identity into out_normal. */
static void render_identity_normal(float *out_normal);

/* Draws one visible textured node. */
static void render_node(renderer_t *renderer, mat4_t view_proj, const scene_node_t *node);

/* Draws every visible node under the pass's light. */
static void render_scene(renderer_t *renderer, const render_pass_t *pass, mat4_t view_proj);

/* Draws the sky cube at the far plane. */
static void render_sky(renderer_t *renderer, const skybox_t *sky, mat4_t view, mat4_t projection);

/* Appends one line vertex. */
static void render_push(renderer_t *renderer, vec3_t point);

/* Offset on a circle in one axis plane. */
static vec3_t render_ring_offset(float radius, float angle, render_axis_t axis);

/* Appends one circle. */
static void render_ring(renderer_t *renderer, vec3_t center, float radius, render_axis_t axis);

/* Appends three circles for a sphere. */
static void render_sphere(renderer_t *renderer, vec3_t center, float radius);

/* Corner of an AABB around center. */
static vec3_t render_box_corner(vec3_t center, vec3_t half, size_t corner);

/* Appends the twelve edges of an AABB. */
static void render_box(renderer_t *renderer, vec3_t center, vec3_t half);

/* Appends one physics body. */
static void render_body(renderer_t *renderer, const scene_t *scene, const physics_body_t *body);

/* Replaces the queued lines with every physics body's wireframe. Queues
 * nothing when the pass has no physics world. */
static void render_colliders(renderer_t *renderer, const render_pass_t *pass);

/* Uploads queued lines and draws them in one colour. */
static void render_flush_lines(renderer_t *renderer, mat4_t view_proj, vec3_t color);

/* Submits a batch using the flat program, restoring the previous depth-test state. */
static void render_submit_hud(renderer_t *renderer, hud_batch_t batch, mat4_t clip, vec3_t color);

static render_status_t render_validate(const renderer_t *renderer, const render_pass_t *pass)
{
    if (renderer == NULL || pass == NULL)
        return RENDER_ERR_ARG;
    if (pass->scene == NULL || pass->camera == NULL)
        return RENDER_ERR_ARG;
    if (pass->width_px <= 0 || pass->height_px <= 0)
        return RENDER_ERR_ARG;
    if (pass->width_px > RENDER_READ_MAX_PX || pass->height_px > RENDER_READ_MAX_PX)
        return RENDER_ERR_ARG;
    return RENDER_OK;
}

static render_status_t render_from_camera(camera_status_t status)
{
    if (status != CAMERA_OK)
        return RENDER_ERR_CAMERA;
    return RENDER_OK;
}

static render_status_t render_load(renderer_t *renderer)
{
    bool built = shader_build(&renderer->mesh, GLSL_MESH_VERT, GLSL_MESH_FRAG) == SHADER_OK
              && shader_build(&renderer->sky, GLSL_SKY_VERT, GLSL_SKY_FRAG) == SHADER_OK
              && shader_build(&renderer->line, GLSL_LINE_VERT, GLSL_LINE_FRAG) == SHADER_OK;

    if (built)
        return RENDER_OK;
    shader_deinit(&renderer->mesh);
    shader_deinit(&renderer->sky);
    shader_deinit(&renderer->line);
    return RENDER_ERR_SHADER;
}

static void render_cache(renderer_t *renderer)
{
    renderer->mesh_mvp = shader_uniform(renderer->mesh, "u_mvp");
    renderer->mesh_normal = shader_uniform(renderer->mesh, "u_normal");
    renderer->mesh_light = shader_uniform(renderer->mesh, "u_light_dir");
    renderer->mesh_tint = shader_uniform(renderer->mesh, "u_tint");
    renderer->mesh_albedo = shader_uniform(renderer->mesh, "u_albedo");
    renderer->mesh_ambient = shader_uniform(renderer->mesh, "u_ambient");
    renderer->sky_view_proj = shader_uniform(renderer->sky, "u_view_proj");
    renderer->sky_sampler = shader_uniform(renderer->sky, "u_sky");
    renderer->line_mvp = shader_uniform(renderer->line, "u_mvp");
    renderer->line_color = shader_uniform(renderer->line, "u_color");
}

static void render_delete_buffer(uint32_t *name)
{
    GLuint gl_name = 0;

    if (name == NULL || *name == 0)
        return;
    gl_name = (GLuint)*name;
    glDeleteBuffers(1, &gl_name);
    *name = 0;
}

static void render_delete_array(uint32_t *name)
{
    GLuint gl_name = 0;

    if (name == NULL || *name == 0)
        return;
    gl_name = (GLuint)*name;
    glDeleteVertexArrays(1, &gl_name);
    *name = 0;
}

static render_status_t render_make_lines(renderer_t *renderer)
{
    GLuint vao = 0;
    GLuint vbo = 0;

    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    if (vao == 0 || vbo == 0) {
        if (vbo != 0)
            glDeleteBuffers(1, &vbo);
        if (vao != 0)
            glDeleteVertexArrays(1, &vao);
        return RENDER_ERR_GL;
    }
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glEnableVertexAttribArray(RENDER_ATTRIB_POSITION);
    glVertexAttribPointer(RENDER_ATTRIB_POSITION, RENDER_POSITION_FLOATS, GL_FLOAT, GL_FALSE,
                          (GLsizei)sizeof(render_vert_t), 0);
    glBindVertexArray(0);
    renderer->line_vao = (uint32_t)vao;
    renderer->line_vbo = (uint32_t)vbo;
    assert(renderer->line_vao != 0);
    return RENDER_OK;
}

static void render_viewport(int32_t width_px, int32_t height_px)
{
    glViewport(0, 0, (GLsizei)width_px, (GLsizei)height_px);
}

static void render_clear(vec3_t color)
{
    glClearColor(color.x, color.y, color.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

static void render_mesh_state(void)
{
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
}

static mat4_t render_view_rotation(mat4_t view)
{
    mat4_t spin = view;
    size_t column = (size_t)RENDER_TRANSLATION_COL * (size_t)MAT_ORDER;

    spin.m[column + (size_t)RENDER_ROW_X] = 0.0f;
    spin.m[column + (size_t)RENDER_ROW_Y] = 0.0f;
    spin.m[column + (size_t)RENDER_ROW_Z] = 0.0f;
    return spin;
}

static void render_mat4(int32_t location, mat4_t matrix)
{
    if (location < 0)
        return;
    glUniformMatrix4fv((GLint)location, 1, GL_FALSE, matrix.m);
}

static void render_mat3(int32_t location, const float *matrix)
{
    if (location < 0)
        return;
    glUniformMatrix3fv((GLint)location, 1, GL_FALSE, matrix);
}

static void render_vec3(int32_t location, vec3_t value)
{
    if (location < 0)
        return;
    glUniform3f((GLint)location, value.x, value.y, value.z);
}

static void render_sampler(int32_t location, int32_t unit)
{
    if (location < 0)
        return;
    glUniform1i((GLint)location, (GLint)unit);
}

static void render_identity_normal(float *out_normal)
{
    size_t idx = 0;

    for (idx = 0; idx < (size_t)MAT_NORMAL_FLOATS; idx++)
        out_normal[idx] = 0.0f;
    out_normal[(size_t)RENDER_AXIS_X * (size_t)RENDER_NORMAL_STRIDE + (size_t)RENDER_AXIS_X] = 1.0f;
    out_normal[(size_t)RENDER_AXIS_Y * (size_t)RENDER_NORMAL_STRIDE + (size_t)RENDER_AXIS_Y] = 1.0f;
    out_normal[(size_t)RENDER_AXIS_Z * (size_t)RENDER_NORMAL_STRIDE + (size_t)RENDER_AXIS_Z] = 1.0f;
}

static void render_fill_normal(float *out_normal, mat4_t model)
{
    if (mat_normal(out_normal, (size_t)MAT_NORMAL_FLOATS, model) != MAT_OK)
        render_identity_normal(out_normal);
}

static void render_node(renderer_t *renderer, mat4_t view_proj, const scene_node_t *node)
{
    mat4_t mvp = mat_identity();
    float normal[MAT_NORMAL_FLOATS];

    if (!node->visible || !mesh_is_live(node->mesh) || !texture_is_live(node->texture))
        return;
    mvp = mat_mul(view_proj, node->world);
    render_fill_normal(normal, node->world);
    render_mat4(renderer->mesh_mvp, mvp);
    render_mat3(renderer->mesh_normal, normal);
    texture_bind(node->texture, (uint32_t)RENDER_TEXTURE_UNIT);
    mesh_draw(node->mesh);
}

static void render_scene(renderer_t *renderer, const render_pass_t *pass, mat4_t view_proj)
{
    const scene_t *scene = pass->scene;

    assert(scene->count <= (size_t)SCENE_MAX_NODES);
    shader_use(renderer->mesh);
    render_vec3(renderer->mesh_light, pass->env.light_dir);
    render_vec3(renderer->mesh_tint, vec_make(1.0f, 1.0f, 1.0f));
    render_sampler(renderer->mesh_albedo, RENDER_TEXTURE_UNIT);
    if (renderer->mesh_ambient >= 0)
        glUniform1f((GLint)renderer->mesh_ambient, pass->env.ambient);
    for (size_t idx = 0; idx < scene->count; idx++)
        render_node(renderer, view_proj, &scene->nodes[idx]);
}

static void render_sky(renderer_t *renderer, const skybox_t *sky, mat4_t view, mat4_t projection)
{
    mat4_t view_proj = mat_mul(projection, render_view_rotation(view));

    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    shader_use(renderer->sky);
    render_mat4(renderer->sky_view_proj, view_proj);
    render_sampler(renderer->sky_sampler, RENDER_TEXTURE_UNIT);
    skybox_draw(sky);
    glDepthMask(GL_TRUE);
    glEnable(GL_CULL_FACE);
}

static void render_push(renderer_t *renderer, vec3_t point)
{
    render_vert_t *vert = NULL;

    assert(renderer->line_count < (size_t)RENDER_MAX_LINE_VERTS);
    vert = &renderer->line_verts[renderer->line_count];
    vert->x = point.x;
    vert->y = point.y;
    vert->z = point.z;
    renderer->line_count += 1;
}

static vec3_t render_ring_offset(float radius, float angle, render_axis_t axis)
{
    float along = cosf(angle) * radius;
    float across = sinf(angle) * radius;

    if (axis == RENDER_AXIS_X)
        return vec_make(0.0f, along, across);
    if (axis == RENDER_AXIS_Y)
        return vec_make(along, 0.0f, across);
    return vec_make(along, across, 0.0f);
}

static void render_ring(renderer_t *renderer, vec3_t center, float radius, render_axis_t axis)
{
    size_t seg = 0;

    for (seg = 0; seg < (size_t)RENDER_CIRCLE_SEGMENTS; seg++) {
        float a0 = RENDER_TAU * (float)seg / (float)RENDER_CIRCLE_SEGMENTS;
        float a1 = RENDER_TAU * (float)(seg + 1) / (float)RENDER_CIRCLE_SEGMENTS;

        render_push(renderer, vec_add(center, render_ring_offset(radius, a0, axis)));
        render_push(renderer, vec_add(center, render_ring_offset(radius, a1, axis)));
    }
}

static void render_sphere(renderer_t *renderer, vec3_t center, float radius)
{
    assert(radius > 0.0f);
    render_ring(renderer, center, radius, RENDER_AXIS_X);
    render_ring(renderer, center, radius, RENDER_AXIS_Y);
    render_ring(renderer, center, radius, RENDER_AXIS_Z);
}

static vec3_t render_box_corner(vec3_t center, vec3_t half, size_t corner)
{
    vec3_t sign = RENDER_CORNER_SIGNS[corner];

    assert(corner < (size_t)RENDER_BOX_CORNERS);
    return vec_add(center, vec_make(sign.x * half.x, sign.y * half.y, sign.z * half.z));
}

static void render_box(renderer_t *renderer, vec3_t center, vec3_t half)
{
    size_t edge = 0;

    for (edge = 0; edge < (size_t)RENDER_BOX_EDGES; edge++) {
        size_t a = (size_t)RENDER_EDGES[edge][0];
        size_t b = (size_t)RENDER_EDGES[edge][1];

        render_push(renderer, render_box_corner(center, half, a));
        render_push(renderer, render_box_corner(center, half, b));
    }
}

static void render_body(renderer_t *renderer, const scene_t *scene, const physics_body_t *body)
{
    vec3_t center = vec_zero();

    if (scene_world_position(scene, &center, body->node) != SCENE_OK)
        return;
    if (body->shape == PHYSICS_SHAPE_SPHERE)
        render_sphere(renderer, center, body->radius_m);
    else
        render_box(renderer, center, body->half_m);
}

static void render_colliders(renderer_t *renderer, const render_pass_t *pass)
{
    const physics_world_t *physics = pass->physics;

    renderer->line_count = 0;
    if (physics == NULL)
        return;
    assert(physics->count <= (size_t)PHYSICS_MAX_BODIES);
    for (size_t idx = 0; idx < physics->count; idx++)
        render_body(renderer, pass->scene, &physics->bodies[idx]);
}

static void render_flush_lines(renderer_t *renderer, mat4_t view_proj, vec3_t color)
{
    if (renderer->line_count == 0)
        return;
    glDisable(GL_DEPTH_TEST);
    shader_use(renderer->line);
    render_mat4(renderer->line_mvp, view_proj);
    render_vec3(renderer->line_color, color);
    glBindVertexArray((GLuint)renderer->line_vao);
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)renderer->line_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(renderer->line_count * sizeof(render_vert_t)),
                 renderer->line_verts, GL_DYNAMIC_DRAW);
    glDrawArrays(GL_LINES, 0, (GLsizei)renderer->line_count);
    glEnable(GL_DEPTH_TEST);
}

render_status_t render_init(renderer_t *renderer)
{
    render_status_t status = RENDER_OK;

    if (renderer == NULL)
        return RENDER_ERR_ARG;
    memset(renderer, 0, sizeof(*renderer));
    status = render_load(renderer);
    if (status != RENDER_OK)
        return status;
    render_cache(renderer);
    status = render_make_lines(renderer);
    if (status != RENDER_OK) {
        render_deinit(renderer);
        return status;
    }
    return RENDER_OK;
}

render_status_t render_draw(renderer_t *renderer, const render_pass_t *pass)
{
    mat4_t view = mat_identity();
    mat4_t projection = mat_identity();
    float aspect = 0.0f;

    RENDER_TRY(render_validate(renderer, pass));
    aspect = (float)pass->width_px / (float)pass->height_px;
    RENDER_TRY(render_from_camera(camera_view(pass->camera, pass->scene, &view)));
    RENDER_TRY(render_from_camera(camera_projection(pass->camera, &projection, aspect)));
    render_viewport(pass->width_px, pass->height_px);
    render_mesh_state();
    render_clear(pass->env.clear_color);
    if (pass->sky != NULL)
        render_sky(renderer, pass->sky, view, projection);
    render_scene(renderer, pass, mat_mul(projection, view));
    if (pass->draw_colliders) {
        render_colliders(renderer, pass);
        render_flush_lines(renderer, mat_mul(projection, view), pass->env.line_color);
    }
    return RENDER_OK;
}

render_status_t render_read_rgba(uint8_t *out_pixels, int32_t width_px, int32_t height_px)
{
    if (out_pixels == NULL)
        return RENDER_ERR_ARG;
    if (width_px <= 0 || height_px <= 0)
        return RENDER_ERR_ARG;
    if (width_px > RENDER_READ_MAX_PX || height_px > RENDER_READ_MAX_PX)
        return RENDER_ERR_ARG;
    glReadPixels(0, 0, (GLsizei)width_px, (GLsizei)height_px, GL_RGBA, GL_UNSIGNED_BYTE,
                 out_pixels);
    return RENDER_OK;
}

void render_deinit(renderer_t *renderer)
{
    if (renderer == NULL)
        return;
    shader_deinit(&renderer->mesh);
    shader_deinit(&renderer->sky);
    shader_deinit(&renderer->line);
    render_delete_buffer(&renderer->line_vbo);
    render_delete_array(&renderer->line_vao);
    renderer->line_count = 0;
}

render_status_t render_draw_hud_rect(renderer_t *renderer, hud_view_t view, hud_rect_t rect,
                                     vec3_t color)
{
    if (renderer == NULL)
        return RENDER_ERR_ARG;
    mat4_t clip = {0};
    hud_status_t status = hud_make_projection(&clip, view);
    if (status != HUD_OK)
        return RENDER_ERR_ARG;
    hud_batch_t batch = { .vertices = renderer->line_verts, .capacity = RENDER_MAX_LINE_VERTS };
    status = hud_append_rect(&batch, rect);
    if (status != HUD_OK)
        return RENDER_ERR_ARG;
    render_submit_hud(renderer, batch, clip, color);
    return RENDER_OK;
}

render_status_t render_draw_hud_text(renderer_t *renderer, hud_view_t view, const char *text,
                                     hud_text_style_t style)
{
    enum { RENDER_BATCH_CHARS = RENDER_MAX_LINE_VERTS / HUD_GLYPH_VERTICES };
    _Static_assert(RENDER_BATCH_CHARS >= 1, "line storage must fit at least one full glyph");
    if (renderer == NULL || text == NULL)
        return RENDER_ERR_ARG;
    mat4_t clip = {0};
    hud_status_t status = hud_make_projection(&clip, view);
    if (status != HUD_OK || !isfinite(style.pixel_size) || style.pixel_size <= 0)
        return RENDER_ERR_ARG;
    size_t length = 0;
    while (length <= HUD_MAX_CHARS && text[length] != '\0')
        length++;
    if (length > HUD_MAX_CHARS)
        return RENDER_ERR_ARG;
    for (size_t offset = 0; offset < length; offset += RENDER_BATCH_CHARS) {
        size_t left = length - offset;
        size_t count = left < RENDER_BATCH_CHARS ? left : RENDER_BATCH_CHARS;
        hud_batch_t batch = { .vertices = renderer->line_verts, .capacity = RENDER_MAX_LINE_VERTS };
        status = hud_append_text(&batch, text + offset, count, style);
        if (status != HUD_OK)
            return RENDER_ERR_ARG;
        render_submit_hud(renderer, batch, clip, style.color);
        style.x += (float)count * (float)HUD_ADVANCE * style.pixel_size;
    }
    return RENDER_OK;
}

static void render_submit_hud(renderer_t *renderer, hud_batch_t batch, mat4_t clip, vec3_t color)
{
    assert(renderer != NULL && batch.vertices != NULL && batch.count <= batch.capacity);
    if (batch.count == 0)
        return;
    GLboolean depth = glIsEnabled(GL_DEPTH_TEST);
    glDisable(GL_DEPTH_TEST);
    shader_use(renderer->line);
    render_mat4(renderer->line_mvp, clip);
    render_vec3(renderer->line_color, color);
    glBindVertexArray(renderer->line_vao);
    glBindBuffer(GL_ARRAY_BUFFER, renderer->line_vbo);
    GLsizeiptr bytes = (GLsizeiptr)(batch.count * sizeof(*batch.vertices));
    glBufferData(GL_ARRAY_BUFFER, bytes, batch.vertices, GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)batch.count);
    if (depth == GL_TRUE)
        glEnable(GL_DEPTH_TEST);
}
