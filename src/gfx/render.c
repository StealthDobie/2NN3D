/* render.c: draws the sky, the scene meshes, and collider lines. */

#include <assert.h>
#include <math.h>
#include <string.h>

#include "gl.h"
#include "glsl.h"
#include "nn3d/mesh_gpu.h"
#include "nn3d/render.h"
#include "render_metrics.h"
#include "render_post.h"
#include "render_shadow.h"
#include "render_units.h"

enum {
    RENDER_ATTRIB_POSITION = 0,
    RENDER_VECTOR_FLOATS = 4,
    RENDER_LOCAL_VECTORS = LIGHTS_PER_DRAW * GLSL_VECTORS_PER_LIGHT,
    /* Allow one vector per existing fragment uniform, the count and spare slots. */
    RENDER_RESERVED_VECTORS = 16,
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

/* Issues one validated scene pass. The caller owns the optional elapsed-time scope. */
static render_status_t render_view(renderer_t *renderer, const render_pass_t *pass);

/* Rejects a missing pass, scene or camera, or an invalid viewport. */
static render_status_t render_validate(const render_pass_t *pass);

/* Maps a camera failure onto RENDER_ERR_CAMERA. */
static render_status_t render_from_camera(camera_status_t status);

/* Builds the scene programs. Releases a partial set on failure.
 * Fails with RENDER_ERR_SHADER. */
static render_status_t render_load(renderer_t *renderer);

/* Queries the fragment uniform budget once at startup. */
static bool render_local_supported(void);

/* Caches the locations in one variant of the mesh shader. */
static void render_cache_mesh(render_mesh_program_t *mesh);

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

/* Sets an active scalar uniform. */
static void render_scalar(int32_t location, float value);

/* Writes a sampler unit. A negative location is skipped. */
static void render_sampler(int32_t location, int32_t unit);

/* Fills a normal matrix. Uses identity when the model is singular. */
static void render_fill_normal(float *out_normal, mat4_t model);

/* Writes the 3x3 identity into out_normal. */
static void render_identity_normal(float *out_normal);

/* Uploads the nearest touching lights and the mesh's world matrix. */
static void render_lights(const render_mesh_program_t *mesh, const render_pass_t *pass,
                          const scene_node_t *node);

/* Draws one visible textured node. */
static void render_node(renderer_t *renderer, const render_mesh_program_t *mesh,
                        const render_pass_t *pass, mat4_t view_proj, const scene_node_t *node);

/* Draws every visible node under the pass's light. */
static void render_scene(renderer_t *renderer, const render_pass_t *pass, mat4_t view_proj);

/* Draws the sky cube at the far plane. */
static void render_sky(renderer_t *renderer, const render_pass_t *pass, mat4_t view,
                       mat4_t projection);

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

render_status_t render_init(renderer_t *renderer)
{
    if (renderer == NULL)
        return RENDER_ERR_ARG;
    memset(renderer, 0, sizeof(*renderer));
    if (!render_local_supported())
        return RENDER_ERR_LIMIT;
    render_status_t status = render_load(renderer);
    if (status != RENDER_OK)
        return status;
    status = render_output_init(renderer);
    if (status != RENDER_OK) {
        render_deinit(renderer);
        return status;
    }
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
    if (renderer == NULL)
        return RENDER_ERR_ARG;
    renderer->stats = (perf_render_t){0};
    RENDER_TRY(render_validate(pass));
    bool timing = pass->measure_gpu && render_timer_begin(renderer);
    render_status_t status = render_view(renderer, pass);
    if (timing)
        render_timer_end(&renderer->timer);
    return status;
}

bool render_device_ok(void)
{
    return glGetError() == GL_NO_ERROR;
}

const char *render_device_name(void)
{
    const GLubyte *name = glGetString(GL_RENDERER);
    return name != NULL ? (const char *)name : "";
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
    render_timer_deinit(&renderer->timer);
    render_target_deinit(&renderer->post_target);
    render_target_deinit(&renderer->scene_target);
    render_post_deinit(&renderer->output);
    render_shadow_deinit(renderer);
    shader_deinit(&renderer->mesh.shader);
    shader_deinit(&renderer->lit_mesh.shader);
    shader_deinit(&renderer->sky);
    shader_deinit(&renderer->line);
    render_delete_buffer(&renderer->line_vbo);
    render_delete_array(&renderer->line_vao);
    renderer->line_count = 0;
}

static render_status_t render_view(renderer_t *renderer, const render_pass_t *pass)
{
    float aspect = (float)pass->width_px / (float)pass->height_px;
    mat4_t view = mat_identity();
    RENDER_TRY(render_from_camera(camera_view(pass->camera, pass->scene, &view)));
    mat4_t projection = mat_identity();
    RENDER_TRY(render_from_camera(camera_projection(pass->camera, &projection, aspect)));
    render_mesh_state();
    RENDER_TRY(render_shadow_map(renderer, pass));
    int32_t destination = 0;
    RENDER_TRY(render_target_begin(renderer, &destination, pass));
    render_viewport(pass->width_px, pass->height_px);
    render_clear(pass->env.clear_color);
    if (pass->sky != NULL)
        render_sky(renderer, pass, view, projection);
    render_scene(renderer, pass, mat_mul(projection, view));
    if (pass->draw_colliders) {
        render_colliders(renderer, pass);
        render_flush_lines(renderer, mat_mul(projection, view), pass->env.line_color);
    }
    render_post_present(renderer, pass, destination);
    return RENDER_OK;
}

static bool render_local_supported(void)
{
    GLint budget = 0;
#if defined(__EMSCRIPTEN__)
    glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_VECTORS, &budget);
#else
    glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_COMPONENTS, &budget);
    budget /= RENDER_VECTOR_FLOATS;
#endif
    return budget >= RENDER_RESERVED_VECTORS + RENDER_LOCAL_VECTORS;
}

static render_status_t render_load(renderer_t *renderer)
{
    shader_t *basic = &renderer->mesh.shader;
    shader_t *local = &renderer->lit_mesh.shader;
    bool built = shader_build(basic, GLSL_MESH_VERT, GLSL_MESH_FRAG) == SHADER_OK
              && shader_build(local, GLSL_LOCAL_VERT, GLSL_LOCAL_FRAG) == SHADER_OK
              && shader_build(&renderer->sky, GLSL_SKY_VERT, GLSL_SKY_FRAG) == SHADER_OK
              && shader_build(&renderer->line, GLSL_LINE_VERT, GLSL_LINE_FRAG) == SHADER_OK;

    if (built)
        return RENDER_OK;
    shader_deinit(basic);
    shader_deinit(local);
    shader_deinit(&renderer->sky);
    shader_deinit(&renderer->line);
    return RENDER_ERR_SHADER;
}

static void render_cache_mesh(render_mesh_program_t *mesh)
{
    mesh->shadow_clip = shader_uniform(mesh->shader, "u_shadow_clip");
    mesh->shadow_map = shader_uniform(mesh->shader, "u_shadow_map");
    mesh->shadow_strength = shader_uniform(mesh->shader, "u_shadow_strength");
    mesh->shadow_bias = shader_uniform(mesh->shader, "u_shadow_bias");
    mesh->mvp = shader_uniform(mesh->shader, "u_mvp");
    mesh->normal = shader_uniform(mesh->shader, "u_normal");
    mesh->light = shader_uniform(mesh->shader, "u_light_dir");
    mesh->tint = shader_uniform(mesh->shader, "u_tint");
    mesh->albedo = shader_uniform(mesh->shader, "u_albedo");
    mesh->fog_color = shader_uniform(mesh->shader, "u_fog_color");
    mesh->fog_density = shader_uniform(mesh->shader, "u_fog_density");
    mesh->sun = shader_uniform(mesh->shader, "u_sun");
    mesh->ambient = shader_uniform(mesh->shader, "u_ambient");
}

static void render_cache(renderer_t *renderer)
{
    render_cache_mesh(&renderer->mesh);
    render_mesh_program_t *local = &renderer->lit_mesh;
    render_cache_mesh(local);
    local->model = shader_uniform(local->shader, "u_model");
    local->local = shader_uniform(local->shader, "u_local[0]");
    local->local_count = shader_uniform(local->shader, "u_local_count");
    renderer->sky_intensity = shader_uniform(renderer->sky, "u_sky_intensity");
    renderer->sky_view_proj = shader_uniform(renderer->sky, "u_view_proj");
    renderer->sky_sampler = shader_uniform(renderer->sky, "u_sky");
    renderer->line_mvp = shader_uniform(renderer->line, "u_mvp");
    renderer->line_color = shader_uniform(renderer->line, "u_color");
}

static render_status_t render_make_lines(renderer_t *renderer)
{
    GLuint vao = 0;

    glGenVertexArrays(1, &vao);
    GLuint vbo = 0;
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

static render_status_t render_validate(const render_pass_t *pass)
{
    if (pass == NULL)
        return RENDER_ERR_ARG;
    const render_env_t *env = &pass->env;
    if (env->tone < RENDER_TONE_ACES || env->tone > RENDER_TONE_NONE ||
        !isfinite(env->exposure) || env->exposure < 0 ||
        !isfinite(env->sun_intensity) || env->sun_intensity < 0 ||
        !isfinite(env->sky_intensity) || env->sky_intensity < 0 ||
        !isfinite(env->ambient) || env->ambient < 0 ||
        (pass->post != NULL && !render_post_is_live(pass->post)))
        return RENDER_ERR_ARG;
    if (pass->light_count > SIZE_MAX / sizeof(light_t) ||
        (pass->light_count != 0 && pass->lights == NULL))
        return RENDER_ERR_ARG;
    for (size_t i = 0; i < pass->light_count; i++) {
        if (!light_valid(&pass->lights[i]))
            return RENDER_ERR_ARG;
    }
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

static void render_viewport(int32_t width_px, int32_t height_px)
{
    glViewport(0, 0, (GLsizei)width_px, (GLsizei)height_px);
}

static void render_mesh_state(void)
{
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
}

static void render_clear(vec3_t color)
{
    glClearColor(color.x, color.y, color.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

static void render_sky(renderer_t *renderer, const render_pass_t *pass, mat4_t view,
                       mat4_t projection)
{
    mat4_t view_proj = mat_mul(projection, render_view_rotation(view));

    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    render_bind_program(renderer, renderer->sky);
    render_mat4(renderer->sky_view_proj, view_proj);
    render_sampler(renderer->sky_sampler, RENDER_UNIT_ALBEDO);
    const skybox_t *sky = pass->sky;
    render_scalar(renderer->sky_intensity, pass->env.sky_intensity);
    skybox_draw(sky);
    renderer->stats.texture_binds++; /* skybox_draw binds its cubemap once. */
    render_count_mesh(renderer, sky->mesh);
    glDepthMask(GL_TRUE);
    glEnable(GL_CULL_FACE);
}

static void render_scene(renderer_t *renderer, const render_pass_t *pass, mat4_t view_proj)
{
    const scene_t *scene = pass->scene;

    assert(scene->count <= (size_t)SCENE_MAX_NODES);
    const render_mesh_program_t *mesh = pass->light_count ? &renderer->lit_mesh : &renderer->mesh;
    render_bind_program(renderer, mesh->shader);
    render_shadow_bind(renderer, mesh, pass->env.shadow);
    render_vec3(mesh->light, pass->env.light_dir);
    render_vec3(mesh->fog_color, pass->env.fog_color);
    render_sampler(mesh->albedo, RENDER_UNIT_ALBEDO);
    render_scalar(mesh->ambient, pass->env.ambient);
    render_vec3(mesh->sun, vec_scale(pass->env.sun_color, pass->env.sun_intensity));
    for (size_t idx = 0; idx < scene->count; idx++) {
        if (scene->nodes[idx].occupied)
            render_node(renderer, mesh, pass, view_proj, &scene->nodes[idx]);
    }
}

static void render_colliders(renderer_t *renderer, const render_pass_t *pass)
{
    const physics_world_t *physics = pass->physics;

    renderer->line_count = 0;
    if (physics == NULL)
        return;
    assert(physics->count <= (size_t)PHYSICS_MAX_BODIES);
    for (size_t idx = 0; idx < physics->count; idx++) {
        if (physics->bodies[idx].occupied)
            render_body(renderer, pass->scene, &physics->bodies[idx]);
    }
}

static void render_flush_lines(renderer_t *renderer, mat4_t view_proj, vec3_t color)
{
    if (renderer->line_count == 0)
        return;
    glDisable(GL_DEPTH_TEST);
    render_bind_program(renderer, renderer->line);
    render_mat4(renderer->line_mvp, view_proj);
    render_vec3(renderer->line_color, color);
    glBindVertexArray((GLuint)renderer->line_vao);
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)renderer->line_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(renderer->line_count * sizeof(render_vert_t)),
                 renderer->line_verts, GL_DYNAMIC_DRAW);
    glDrawArrays(GL_LINES, 0, (GLsizei)renderer->line_count);
    renderer->stats.draw_calls++;
    glEnable(GL_DEPTH_TEST);
}

static void render_delete_buffer(uint32_t *name)
{
    if (name == NULL || *name == 0)
        return;
    GLuint gl_name = (GLuint)*name;
    glDeleteBuffers(1, &gl_name);
    *name = 0;
}

static void render_delete_array(uint32_t *name)
{
    if (name == NULL || *name == 0)
        return;
    GLuint gl_name = (GLuint)*name;
    glDeleteVertexArrays(1, &gl_name);
    *name = 0;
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

static void render_sampler(int32_t location, int32_t unit)
{
    if (location < 0)
        return;
    glUniform1i((GLint)location, (GLint)unit);
}

static void render_vec3(int32_t location, vec3_t value)
{
    if (location < 0)
        return;
    glUniform3f((GLint)location, value.x, value.y, value.z);
}

static void render_scalar(int32_t location, float value)
{
    if (location >= 0)
        glUniform1f((GLint)location, value);
}

static void render_lights(const render_mesh_program_t *mesh, const render_pass_t *pass,
                          const scene_node_t *node)
{
    size_t indices[LIGHTS_PER_DRAW];
    size_t count = light_select(indices, pass->lights, pass->light_count, node->world,
                                node->mesh.radius_m);
    glUniform1i(mesh->local_count, (GLint)count);
    if (count == 0)
        return;
    render_mat4(mesh->model, node->world);
    float data[RENDER_LOCAL_VECTORS * RENDER_VECTOR_FLOATS];
    for (size_t i = 0; i < count; i++) {
        const light_t *light = &pass->lights[indices[i]];
        vec3_t energy = vec_scale(light->color, light->intensity);
        bool spot = light->type == LIGHT_SPOT;
        vec3_t axis = spot ? vec_normalize(light->direction) : vec_zero();
        /* A negative inner cosine marks a point. The outer cosine is unused then. */
        float rows[GLSL_VECTORS_PER_LIGHT * RENDER_VECTOR_FLOATS] = {
            light->position.x, light->position.y, light->position.z, light->range_m,
            energy.x, energy.y, energy.z, spot ? cosf(light->inner_rad) : -1.0f,
            axis.x, axis.y, axis.z, spot ? cosf(light->outer_rad) : 0.0f
        };
        memcpy(data + i * GLSL_VECTORS_PER_LIGHT * RENDER_VECTOR_FLOATS, rows, sizeof(rows));
    }
    glUniform4fv(mesh->local, (GLsizei)(count * GLSL_VECTORS_PER_LIGHT), data);
}

static void render_node(renderer_t *renderer, const render_mesh_program_t *mesh,
                        const render_pass_t *pass, mat4_t view_proj, const scene_node_t *node)
{
    if (!node->visible || !mesh_is_live(node->mesh) || !texture_is_live(node->texture))
        return;
    mat4_t mvp = mat_mul(view_proj, node->world);
    if (!mat_is_sphere_visible(mvp, node->mesh.radius_m))
        return;
    float normal[MAT_NORMAL_FLOATS];
    render_fill_normal(normal, node->world);
    render_mat4(mesh->mvp, mvp);
    if (pass->light_count != 0)
        render_lights(mesh, pass, node);
    if (pass->env.shadow.strength > 0)
        render_mat4(mesh->shadow_clip, mat_mul(renderer->shadow_clip, node->world));
    render_mat3(mesh->normal, normal);
    render_vec3(mesh->tint, node->material.tint);
    render_scalar(mesh->fog_density, node->material.fog_per_m);
    texture_bind(node->texture, (uint32_t)RENDER_UNIT_ALBEDO);
    renderer->stats.texture_binds++;
    mesh_draw(node->mesh);
    render_count_mesh(renderer, node->mesh);
}

static void render_body(renderer_t *renderer, const scene_t *scene, const physics_body_t *body)
{
    vec3_t center = vec_zero();

    size_t node = NN_NONE;
    if (scene_resolve_ref(scene, &node, body->node) != SCENE_OK)
        return;
    if (scene_world_position(scene, &center, node) != SCENE_OK)
        return;
    if (body->shape == PHYSICS_SHAPE_SPHERE)
        render_sphere(renderer, center, body->radius_m);
    else
        render_box(renderer, center, body->half_m);
}

static void render_fill_normal(float *out_normal, mat4_t model)
{
    if (mat_normal(out_normal, (size_t)MAT_NORMAL_FLOATS, model) != MAT_OK)
        render_identity_normal(out_normal);
}

static void render_mat3(int32_t location, const float *matrix)
{
    if (location < 0)
        return;
    glUniformMatrix3fv((GLint)location, 1, GL_FALSE, matrix);
}

static void render_sphere(renderer_t *renderer, vec3_t center, float radius)
{
    assert(radius > 0.0f);
    render_ring(renderer, center, radius, RENDER_AXIS_X);
    render_ring(renderer, center, radius, RENDER_AXIS_Y);
    render_ring(renderer, center, radius, RENDER_AXIS_Z);
}

static void render_box(renderer_t *renderer, vec3_t center, vec3_t half)
{
    for (size_t edge = 0; edge < (size_t)RENDER_BOX_EDGES; edge++) {
        size_t a = (size_t)RENDER_EDGES[edge][0];
        size_t b = (size_t)RENDER_EDGES[edge][1];

        render_push(renderer, render_box_corner(center, half, a));
        render_push(renderer, render_box_corner(center, half, b));
    }
}

static void render_identity_normal(float *out_normal)
{
    for (size_t idx = 0; idx < (size_t)MAT_NORMAL_FLOATS; idx++)
        out_normal[idx] = 0.0f;
    out_normal[(size_t)RENDER_AXIS_X * (size_t)RENDER_NORMAL_STRIDE + (size_t)RENDER_AXIS_X] = 1.0f;
    out_normal[(size_t)RENDER_AXIS_Y * (size_t)RENDER_NORMAL_STRIDE + (size_t)RENDER_AXIS_Y] = 1.0f;
    out_normal[(size_t)RENDER_AXIS_Z * (size_t)RENDER_NORMAL_STRIDE + (size_t)RENDER_AXIS_Z] = 1.0f;
}

static void render_ring(renderer_t *renderer, vec3_t center, float radius, render_axis_t axis)
{
    for (size_t seg = 0; seg < (size_t)RENDER_CIRCLE_SEGMENTS; seg++) {
        float a0 = RENDER_TAU * (float)seg / (float)RENDER_CIRCLE_SEGMENTS;
        float a1 = RENDER_TAU * (float)(seg + 1) / (float)RENDER_CIRCLE_SEGMENTS;

        render_push(renderer, vec_add(center, render_ring_offset(radius, a0, axis)));
        render_push(renderer, vec_add(center, render_ring_offset(radius, a1, axis)));
    }
}

static void render_push(renderer_t *renderer, vec3_t point)
{
    assert(renderer->line_count < (size_t)RENDER_MAX_LINE_VERTS);
    render_vert_t *vert = &renderer->line_verts[renderer->line_count];
    vert->x = point.x;
    vert->y = point.y;
    vert->z = point.z;
    renderer->line_count += 1;
}

static vec3_t render_box_corner(vec3_t center, vec3_t half, size_t corner)
{
    assert(corner < (size_t)RENDER_BOX_CORNERS);
    vec3_t sign = RENDER_CORNER_SIGNS[corner];
    return vec_add(center, vec_make(sign.x * half.x, sign.y * half.y, sign.z * half.z));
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
