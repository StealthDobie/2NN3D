/* render.c: draws the sky, the scene meshes, and collider lines. */

#include <assert.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "gl.h"
#include "glsl.h"
#include "nn3d/mesh_gpu.h"
#include "nn3d/render.h"
#include "render_metrics.h"
#include "render_post.h"
#include "render_shadow.h"
#include "render_skin.h"
#include "render_units.h"

enum {
    RENDER_ATTRIB_POSITION = 0,
    RENDER_VERTEX_SOURCE_BYTES = 4096,
    RENDER_MAX_SKIN_JOINTS = 128,
    RENDER_RESERVED_VECTORS = 16,
    RENDER_POSITION_FLOATS = 3,
    RENDER_SKY_VERTICES = 3,
    RENDER_CLIP_SPAN = 2,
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

typedef struct {
    float rays[MAT_NORMAL_FLOATS];
    vec3_t eye; /* Shared by material highlights and height fog. */
} render_day_view_t;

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

/* Validate the borrowed scene, viewport and linear-light environment. */
static render_status_t render_validate(const render_pass_t *pass);

/* Check the display chain before touching any GL state. */
static bool render_is_chain_valid(const render_pass_t *pass);

/* Reject palettes too large for the GPU. The queue validates the scene bindings. */
static render_status_t render_check_skin_limit(const renderer_t *renderer,
                                               const render_pass_t *pass);

/* Derives the safe matrix count from the current vertex uniform budget. */
static size_t render_query_joint_limit(void);

/* True for a finite nonnegative light component or gain. */
static bool render_is_light_value(float value);

/* True for a finite nonnegative light colour. */
static bool render_is_light_color(vec3_t color);

/* Require finite radiance after combining the sun colour and intensity. */
static bool render_is_sun_valid(const render_env_t *env);

/* Maps a camera failure onto RENDER_ERR_CAMERA. */
static render_status_t render_from_camera(camera_status_t status);

/* Builds the scene programs. Releases a partial set on capacity or shader failure. */
static render_status_t render_load(renderer_t *renderer);

/* Insert the device joint count in a vertex program. Return a capacity or shader error. */
static render_status_t render_build_skin(shader_t *out, const char *vertex, const char *fragment,
                                         size_t count);

/* Resolves the common analytic sky uniforms in either program. */
static render_day_uniforms_t render_day_cache(shader_t shader);

/* Set up the borrowed cubemap on a distinct unit. An absent probe disables sampling. */
static void render_bind_reflection(renderer_t *renderer, const render_pass_t *pass);

/* Caches uniform locations. */
static void render_cache(renderer_t *renderer);

/* Cache uniform locations for the borrowed renderer's mesh material program. */
static void render_cache_material(renderer_t *renderer);
/* Cache the palette and cutout locations for all three joint-aware programs. */
static void render_cache_skin(renderer_t *renderer);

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

/* Bind only present maps. All sampler units stay valid until the mesh pass ends. */
static uint64_t render_bind_map(texture_t map, int32_t unit, int32_t sampler, int32_t enabled);

/* Send one node's material factors and optional maps to the mesh program. */
static void render_apply_material(renderer_t *renderer, const scene_material_t *material);

/* Sets the current node's uniforms. Its selected mesh is submitted by render_scene. */
static void render_node(renderer_t *renderer, const render_pass_t *pass, mat4_t view_proj,
                        size_t slot);

/* Recover the camera origin from a validated rigid view matrix. */
static vec3_t render_eye(mat4_t view);

/* True if each nonnegative channel fits in a float after scaling. */
static bool render_is_scalable(vec3_t color, double intensity);

/* Derive light in a private pass. Reject unrepresentable radiance before any GL call. */
static render_status_t render_day_environment(render_pass_t *pass);

/* Map fragment centres to world rays. Report a missing eye pose as RENDER_ERR_CAMERA. */
static render_status_t render_day_view(render_day_view_t *out, const render_pass_t *pass,
                                       mat4_t projection);

/* Uploads matching sky colours and rays for either analytic program. */
static void render_day_bind(render_day_uniforms_t uniforms, const render_pass_t *pass,
                            const render_day_view_t *view);

/* Fills the far plane without a sky mesh or texture. */
static void render_day_sky(renderer_t *renderer, const render_pass_t *pass,
                           const render_day_view_t *view);

/* Bind the active mesh program's shared lighting for all visible material groups. */
static void render_bind_lighting(renderer_t *renderer, const render_pass_t *pass,
                                 const render_day_view_t *day);

/* Draws every visible node under the pass's light. */
static void render_scene(renderer_t *renderer, const render_pass_t *pass, mat4_t view_proj,
                         const render_day_view_t *day);

/* Keep depth tests, but leave opaque depths intact for every blended surface. */
static void render_begin_blend(void);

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
    RENDER_TRY(render_check_skin_limit(renderer, pass));
    render_pass_t sampled = {0};
    if (pass->daylight != NULL) {
        sampled = *pass;
        RENDER_TRY(render_day_environment(&sampled));
        pass = &sampled;
    }
    bool timing = pass->measure_gpu && !pass->measure_stages && render_timer_begin(renderer);
    render_status_t status = render_view(renderer, pass);
    if (timing)
        render_timer_end(&renderer->timer);
    return status;
}

const char *render_device_name(void)
{
    const GLubyte *name = glGetString(GL_RENDERER);
    return name != NULL ? (const char *)name : "";
}

bool render_device_is_ok(void)
{
    return glGetError() == GL_NO_ERROR;
}

size_t render_device_count_objects(uint32_t texture, uint32_t framebuffer, uint32_t renderbuffer)
{
    size_t live = texture && glIsTexture(texture);
    live += framebuffer && glIsFramebuffer(framebuffer);
    live += renderbuffer && glIsRenderbuffer(renderbuffer);
    return live;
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
    render_output_deinit(renderer);
    render_shadow_deinit(renderer);
    shader_deinit(&renderer->cutout_shadow);
    shader_deinit(&renderer->mesh);
    shader_deinit(&renderer->sky);
    shader_deinit(&renderer->day);
    shader_deinit(&renderer->line);
    render_delete_buffer(&renderer->line_vbo);
    render_delete_array(&renderer->line_vao);
    renderer->line_count = 0;
}

const render_skin_t *render_skin_at(const renderer_t *renderer, const render_pass_t *pass,
                                    size_t slot)
{
    assert(renderer && pass && slot < SCENE_MAX_NODES);
    if (!pass->skin_count)
        return NULL;
    size_t entry = renderer->queue.skin_by_slot[slot];
    assert(entry <= pass->skin_count);
    return entry ? &pass->skins[entry - 1] : NULL;
}

void render_bind_skin(int32_t enabled, int32_t matrices, const render_skin_t *skin)
{
    assert(!skin || (skin->matrices && skin->count));
    glUniform1i(enabled, skin != NULL);
    if (skin != NULL)
        glUniformMatrix4fv(matrices, (GLsizei)skin->count, GL_FALSE, skin->matrices[0].m);
}

static render_status_t render_view(renderer_t *renderer, const render_pass_t *pass)
{
    float aspect = (float)pass->width_px / (float)pass->height_px;
    mat4_t view = mat_identity();
    RENDER_TRY(render_from_camera(camera_view(pass->camera, pass->scene, &view)));
    mat4_t projection = mat_identity();
    RENDER_TRY(render_from_camera(camera_projection(pass->camera, &projection, aspect)));
    render_day_view_t day = {0};
    if (pass->daylight != NULL)
        RENDER_TRY(render_day_view(&day, pass, projection));
    else
        day.eye = render_eye(view);
    draw_view_t gather = {
        .view = view, .projection = projection, .height_px = pass->height_px,
        .program = renderer->mesh.program, .shadows = pass->env.shadow.strength > 0,
        .skins = pass->skins, .skin_count = pass->skin_count
    };
    draw_status_t status_queue = draw_collect(&renderer->queue, pass->scene, gather);
    if (status_queue != DRAW_OK)
        return RENDER_ERR_ARG;
    render_mesh_state();
    RENDER_TRY(render_shadow_map(renderer, pass));
    int32_t destination = 0;
    RENDER_TRY(render_target_begin(renderer, &destination, pass));
    render_viewport(pass->width_px, pass->height_px);
    render_clear(pass->env.clear_color);
    if (pass->daylight != NULL)
        render_day_sky(renderer, pass, &day);
    else if (pass->sky != NULL)
        render_sky(renderer, pass, view, projection);
    mat4_t view_proj = mat_mul(projection, view);
    render_scene(renderer, pass, view_proj, &day);
    if (pass->draw_colliders) {
        render_colliders(renderer, pass);
        render_flush_lines(renderer, view_proj, pass->env.line_color);
    }
    render_post_present(renderer, pass, destination);
    return RENDER_OK;
}

static render_status_t render_check_skin_limit(const renderer_t *renderer,
                                               const render_pass_t *pass)
{
    assert(renderer && pass && pass->scene);
    if (pass->skin_count > SCENE_MAX_NODES || pass->skin_count > pass->scene->count ||
        (pass->skin_count && !pass->skins))
        return RENDER_ERR_ARG;
    for (size_t i = 0; i < pass->skin_count; ++i) {
        if (pass->skins[i].count > renderer->max_skin_joints)
            return RENDER_ERR_LIMIT;
    }
    return RENDER_OK;
}

static size_t render_query_joint_limit(void)
{
    GLint vectors = 0;
#ifdef __EMSCRIPTEN__
    glGetIntegerv(GL_MAX_VERTEX_UNIFORM_VECTORS, &vectors);
#else
    glGetIntegerv(GL_MAX_VERTEX_UNIFORM_COMPONENTS, &vectors);
    vectors /= MAT_ORDER;
#endif
    /* Reserve the model, MVP, shadow clip, normal matrix and enable flag before allocating
     * one four-vector slot per joint. Bound the shader size on high-limit devices. */
    if (vectors <= RENDER_RESERVED_VECTORS)
        return 0;
    size_t count = (size_t)(vectors - RENDER_RESERVED_VECTORS) / MAT_ORDER;
    return count < RENDER_MAX_SKIN_JOINTS ? count : RENDER_MAX_SKIN_JOINTS;
}

static render_status_t render_load(renderer_t *renderer)
{
    assert(renderer);
    size_t count = render_query_joint_limit();
    if (!count)
        return RENDER_ERR_LIMIT;
    renderer->max_skin_joints = count;
    render_status_t status = render_build_skin(&renderer->mesh, GLSL_MESH_VERT,
                                                GLSL_MESH_FRAG, count);
    if (status == RENDER_OK)
        status = render_build_skin(&renderer->line, GLSL_LINE_VERT, GLSL_LINE_FRAG, count);
    if (status == RENDER_OK)
        status = render_build_skin(&renderer->cutout_shadow, GLSL_CUTOUT_VERT,
                                   GLSL_CUTOUT_FRAG, count);
    if (status == RENDER_OK &&
        shader_build(&renderer->sky, GLSL_SKY_VERT, GLSL_SKY_FRAG) != SHADER_OK)
        status = RENDER_ERR_SHADER;
    if (status == RENDER_OK &&
        shader_build(&renderer->day, GLSL_DAY_VERT, GLSL_DAY_FRAG) != SHADER_OK)
        status = RENDER_ERR_SHADER;
    if (status != RENDER_OK) {
        shader_deinit(&renderer->cutout_shadow);
        shader_deinit(&renderer->mesh);
        shader_deinit(&renderer->sky);
        shader_deinit(&renderer->day);
        shader_deinit(&renderer->line);
    }
    return status;
}

static render_status_t render_build_skin(shader_t *out, const char *vertex, const char *fragment,
                                         size_t count)
{
    assert(out && vertex && fragment && count);
    char source[RENDER_VERTEX_SOURCE_BYTES] = {0};
    /* Deviation: snprintf returns int, including negative values on error. */
    int length = snprintf(source, sizeof(source), vertex, count);
    if (length < 0 || (size_t)length >= sizeof(source))
        return RENDER_ERR_LIMIT;
    return shader_build(out, source, fragment) == SHADER_OK ? RENDER_OK : RENDER_ERR_SHADER;
}

static render_day_uniforms_t render_day_cache(shader_t shader)
{
    return (render_day_uniforms_t){
        .rays = shader_uniform(shader, "u_rays"),
        .zenith = shader_uniform(shader, "u_zenith"),
        .horizon = shader_uniform(shader, "u_horizon")
    };
}

static void render_cache(renderer_t *renderer)
{
    assert(renderer && renderer->mesh.program && renderer->sky.program);
    assert(renderer->line.program && renderer->cutout_shadow.program);
    render_cache_skin(renderer);
    render_cache_material(renderer);
    renderer->mesh_shadow_clip = shader_uniform(renderer->mesh, "u_shadow_clip");
    renderer->mesh_shadow_map = shader_uniform(renderer->mesh, "u_shadow_map");
    renderer->mesh_shadow_strength = shader_uniform(renderer->mesh, "u_shadow_strength");
    renderer->mesh_shadow_splits = shader_uniform(renderer->mesh, "u_shadow_splits");
    renderer->mesh_shadow_layers = shader_uniform(renderer->mesh, "u_shadow_layers");
    renderer->mesh_shadow_debug = shader_uniform(renderer->mesh, "u_shadow_debug");
    renderer->mesh_shadow_transform = shader_uniform(renderer->mesh, "u_shadow_transform[0]");
    renderer->mesh_shadow_bias = shader_uniform(renderer->mesh, "u_shadow_bias");
    renderer->mesh_shadow_filtered = shader_uniform(renderer->mesh, "u_shadow_filtered");
    renderer->day_sky = render_day_cache(renderer->day);
    renderer->day_mesh = render_day_cache(renderer->mesh);
    renderer->day_sun = shader_uniform(renderer->day, "u_sun");
    renderer->day_light = shader_uniform(renderer->day, "u_light_dir");
    renderer->mesh_day = shader_uniform(renderer->mesh, "u_day");
    renderer->mesh_eye = shader_uniform(renderer->mesh, "u_eye");
    renderer->mesh_falloff = shader_uniform(renderer->mesh, "u_falloff");
    renderer->mesh_ground = shader_uniform(renderer->mesh, "u_ground");
    renderer->mesh_mvp = shader_uniform(renderer->mesh, "u_mvp");
    renderer->mesh_normal = shader_uniform(renderer->mesh, "u_normal");
    renderer->mesh_light = shader_uniform(renderer->mesh, "u_light_dir");
    renderer->mesh_tint = shader_uniform(renderer->mesh, "u_tint");
    renderer->mesh_albedo = shader_uniform(renderer->mesh, "u_albedo");
    renderer->mesh_fog_color = shader_uniform(renderer->mesh, "u_fog_color");
    renderer->mesh_fog_density = shader_uniform(renderer->mesh, "u_fog_density");
    renderer->mesh_sun = shader_uniform(renderer->mesh, "u_sun");
    renderer->sky_intensity = shader_uniform(renderer->sky, "u_sky_intensity");
    renderer->mesh_ambient = shader_uniform(renderer->mesh, "u_ambient");
    renderer->sky_view_proj = shader_uniform(renderer->sky, "u_view_proj");
    renderer->sky_sampler = shader_uniform(renderer->sky, "u_sky");
    renderer->line_mvp = shader_uniform(renderer->line, "u_mvp");
    renderer->line_clamp_near = shader_uniform(renderer->line, "u_clamp_near");
    renderer->line_color = shader_uniform(renderer->line, "u_color");
}

static void render_cache_material(renderer_t *renderer)
{
    assert(renderer);
    renderer->mesh_cutoff = shader_uniform(renderer->mesh, "u_cutoff");
    renderer->mesh_opacity = shader_uniform(renderer->mesh, "u_opacity");
    renderer->mesh_model = shader_uniform(renderer->mesh, "u_model");
    renderer->mesh_sky_ambient = shader_uniform(renderer->mesh, "u_sky_ambient");
    renderer->mesh_reflection_probe = shader_uniform(renderer->mesh, "u_reflection_probe");
    renderer->mesh_reflection_strength = shader_uniform(renderer->mesh, "u_reflection_strength");
    renderer->mesh_occlusion_strength = shader_uniform(renderer->mesh, "u_occlusion_strength");
    renderer->mesh_ggx = shader_uniform(renderer->mesh, "u_ggx");
    renderer->mesh_metallic = shader_uniform(renderer->mesh, "u_metallic");
    renderer->mesh_roughness = shader_uniform(renderer->mesh, "u_roughness");
    renderer->mesh_emissive = shader_uniform(renderer->mesh, "u_emissive");
    renderer->mesh_emissive_map = shader_uniform(renderer->mesh, "u_emissive_map");
    renderer->mesh_has_emissive = shader_uniform(renderer->mesh, "u_has_emissive");
    renderer->mesh_normal_map = shader_uniform(renderer->mesh, "u_normal_map");
    renderer->mesh_has_normal = shader_uniform(renderer->mesh, "u_has_normal");
    renderer->mesh_normal_scale = shader_uniform(renderer->mesh, "u_normal_scale");
    renderer->mesh_packed_map = shader_uniform(renderer->mesh, "u_packed_map");
    renderer->mesh_has_packed = shader_uniform(renderer->mesh, "u_has_packed");
}

static void render_cache_skin(renderer_t *renderer)
{
    assert(renderer && renderer->mesh.program && renderer->line.program);
    assert(renderer->cutout_shadow.program);
    renderer->mesh_skinned = shader_uniform(renderer->mesh, "u_skinned");
    renderer->mesh_skin = shader_uniform(renderer->mesh, "u_skin[0]");
    renderer->line_skinned = shader_uniform(renderer->line, "u_skinned");
    renderer->line_skin = shader_uniform(renderer->line, "u_skin[0]");
    renderer->cutout_skinned = shader_uniform(renderer->cutout_shadow, "u_skinned");
    renderer->cutout_skin = shader_uniform(renderer->cutout_shadow, "u_skin[0]");
    renderer->cutout_mvp = shader_uniform(renderer->cutout_shadow, "u_mvp");
    renderer->cutout_clamp_near = shader_uniform(renderer->cutout_shadow, "u_clamp_near");
    renderer->cutout_albedo = shader_uniform(renderer->cutout_shadow, "u_albedo");
    renderer->cutout_threshold = shader_uniform(renderer->cutout_shadow, "u_cutoff");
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
    if (pass->daylight != NULL && !daylight_is_valid(pass->daylight))
        return RENDER_ERR_ARG;
    const render_env_t *env = &pass->env;
    if (env->tone < RENDER_TONE_ACES || env->tone > RENDER_TONE_NONE ||
        !render_is_light_value(env->exposure) || !render_is_sun_valid(env) ||
        !render_is_light_value(env->sky_intensity) || !render_is_light_value(env->ambient) ||
        !render_is_light_color(env->sky_ambient) ||
        !(env->reflection_strength >= 0 && env->reflection_strength <= 1) ||
        !render_is_chain_valid(pass))
        return RENDER_ERR_ARG;
    if (pass->samples != 0 && pass->samples != RENDER_MSAA_2X &&
        pass->samples != RENDER_MSAA_4X)
        return RENDER_ERR_ARG;
    if (pass->scene == NULL || pass->camera == NULL)
        return RENDER_ERR_ARG;
    if (pass->width_px <= 0 || pass->height_px <= 0)
        return RENDER_ERR_ARG;
    if (pass->width_px > RENDER_READ_MAX_PX || pass->height_px > RENDER_READ_MAX_PX)
        return RENDER_ERR_ARG;
    return RENDER_OK;
}

static bool render_is_chain_valid(const render_pass_t *pass)
{
    assert(pass != NULL);
    const render_env_t *env = &pass->env;
    if (!isfinite(env->bloom_strength) || env->bloom_strength < 0 || env->bloom_strength > 1 ||
        !isfinite(pass->time_s) || pass->stage_count > RENDER_GAME_STAGES ||
        (pass->stage_count != 0 && pass->stages == NULL) ||
        (pass->post != NULL && !render_post_is_live(pass->post)))
        return false;
    const render_stage_t *stages = pass->stages;
    for (size_t i = 0; i < pass->stage_count; i++) {
        const render_stage_t *stage = &stages[i];
        if (!render_post_is_live(stage->program) || stage->divisor == 0 ||
            (stage->input != RENDER_DISPLAY && stage->input != RENDER_PREVIOUS) ||
            (i + 1 == pass->stage_count && pass->post == NULL && stage->divisor != 1))
            return false;
    }
    return true;
}

static bool render_is_light_value(float value)
{
    return isfinite(value) && value >= 0;
}

static bool render_is_light_color(vec3_t color)
{
    return render_is_light_value(color.x) && render_is_light_value(color.y) &&
           render_is_light_value(color.z);
}

static bool render_is_sun_valid(const render_env_t *env)
{
    assert(env != NULL);
    vec3_t color = env->sun_color;
    if (!render_is_light_value(env->sun_intensity) || !render_is_light_color(color))
        return false;
    return render_is_scalable(color, env->sun_intensity);
}

static bool render_is_scalable(vec3_t color, double intensity)
{
    assert(isfinite(intensity) && intensity >= 0);
    /* Promote before the multiply so the validation itself cannot overflow. */
    return color.x * intensity <= FLT_MAX && color.y * intensity <= FLT_MAX &&
           color.z * intensity <= FLT_MAX;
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
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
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
    assert(renderer != NULL && pass != NULL && pass->sky != NULL);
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

static vec3_t render_eye(mat4_t view)
{
    /* The view translation is -R * eye. Forward is the negative Z column. */
    vec3_t offset = mat_translation(view);
    return vec_make(-vec_dot(mat_right(view), offset), -vec_dot(mat_up_axis(view), offset),
                    vec_dot(mat_forward(view), offset));
}

static render_status_t render_day_environment(render_pass_t *pass)
{
    assert(pass != NULL && pass->daylight != NULL);
    const daylight_t *day = pass->daylight;
    double sky = pass->env.sky_intensity;
    if (!render_is_scalable(day->colors.zenith, sky) ||
        !render_is_scalable(day->colors.ground, sky) ||
        !render_is_scalable(day->colors.horizon, sky))
        return RENDER_ERR_ARG;
    float visible = daylight_visibility(day);
    pass->env.light_dir = vec_scale(day->direction, -1);
    pass->env.sun_color = day->colors.sun;
    pass->env.sun_intensity = day->colors.intensity * visible;
    pass->env.shadow.strength *= visible;
    return render_is_sun_valid(&pass->env) ? RENDER_OK : RENDER_ERR_ARG;
}

static render_status_t render_day_view(render_day_view_t *out, const render_pass_t *pass,
                                       mat4_t projection)
{
    assert(out && pass && pass->width_px > 0 && pass->height_px > 0);
    assert(pass->camera && pass->scene);
    /* camera_view already checked the binding. Re-inverting the view would lose
     * precision in eye height far from the origin. */
    const camera_t *binding = pass->camera;
    mat4_t camera = mat_identity();
    scene_status_t status = scene_world(pass->scene, &camera, binding->node.slot);
    if (status != SCENE_OK)
        return RENDER_ERR_CAMERA;
    vec3_t x = vec_scale(mat_right(camera), 1 / projection.m[0]);
    vec3_t y = vec_scale(mat_up_axis(camera), 1 / projection.m[MAT_ORDER + 1]);
    vec3_t origin = vec_sub(mat_forward(camera), vec_add(x, y));
    vec3_t dx = vec_scale(x, (float)RENDER_CLIP_SPAN / (float)pass->width_px);
    vec3_t dy = vec_scale(y, (float)RENDER_CLIP_SPAN / (float)pass->height_px);
    *out = (render_day_view_t){
        .rays = {dx.x, dx.y, dx.z, dy.x, dy.y, dy.z, origin.x, origin.y, origin.z},
        .eye = mat_translation(camera)
    };
    return RENDER_OK;
}

static void render_day_bind(render_day_uniforms_t uniforms, const render_pass_t *pass,
                            const render_day_view_t *view)
{
    assert(pass && pass->daylight && view);
    const daylight_t *day = pass->daylight;
    const daylight_colors_t *colors = &day->colors;
    render_mat3(uniforms.rays, view->rays);
    render_vec3(uniforms.zenith, vec_scale(colors->zenith, pass->env.sky_intensity));
    render_vec3(uniforms.horizon, vec_scale(colors->horizon, pass->env.sky_intensity));
}

static void render_day_sky(renderer_t *renderer, const render_pass_t *pass,
                           const render_day_view_t *view)
{
    assert(renderer && pass && pass->daylight && view);
    glDepthMask(GL_FALSE);
    render_bind_program(renderer, renderer->day);
    render_day_bind(renderer->day_sky, pass, view);
    render_vec3(renderer->day_light, pass->env.light_dir);
    render_vec3(renderer->day_sun, vec_scale(pass->env.sun_color, pass->env.sun_intensity));
    glBindVertexArray(renderer->line_vao);
    glDrawArrays(GL_TRIANGLES, 0, RENDER_SKY_VERTICES);
    renderer->stats.draw_calls++;
    renderer->stats.triangles++;
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
}

static void render_bind_reflection(renderer_t *renderer, const render_pass_t *pass)
{
    assert(renderer && pass);
    const skybox_t *probe = pass->reflection_probe;
    float strength = probe && texture_is_live(probe->texture) ? pass->env.reflection_strength : 0;
    render_sampler(renderer->mesh_reflection_probe, RENDER_UNIT_REFLECTION);
    render_scalar(renderer->mesh_reflection_strength, strength);
    if (strength == 0)
        return;
    glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_REFLECTION);
    glBindTexture(GL_TEXTURE_CUBE_MAP, (GLuint)probe->texture.id);
    glActiveTexture(GL_TEXTURE0);
    renderer->stats.texture_binds++;
}

static void render_bind_lighting(renderer_t *renderer, const render_pass_t *pass,
                                 const render_day_view_t *day)
{
    assert(renderer && pass && day);
    render_shadow_bind(renderer, pass->env.shadow);
    render_vec3(renderer->mesh_eye, day->eye);
    render_vec3(renderer->mesh_sky_ambient, pass->env.sky_ambient);
    render_bind_reflection(renderer, pass);
    glUniform1i(renderer->mesh_day, pass->daylight != NULL);
    if (pass->daylight != NULL) {
        const daylight_t *sample = pass->daylight;
        const daylight_colors_t *colors = &sample->colors;
        render_day_bind(renderer->day_mesh, pass, day);
        render_scalar(renderer->mesh_falloff, colors->falloff_per_m);
        render_vec3(renderer->mesh_ground, vec_scale(colors->ground, pass->env.sky_intensity));
    }
    render_vec3(renderer->mesh_light, pass->env.light_dir);
    render_vec3(renderer->mesh_fog_color, pass->env.fog_color);
    render_scalar(renderer->mesh_ambient, pass->env.ambient);
    render_vec3(renderer->mesh_sun, vec_scale(pass->env.sun_color, pass->env.sun_intensity));
}

static void render_scene(renderer_t *renderer, const render_pass_t *pass, mat4_t view_proj,
                         const render_day_view_t *day)
{
    assert(renderer && pass && pass->scene && day);
    const scene_t *scene = pass->scene;
    assert(scene->count <= (size_t)SCENE_MAX_NODES);
    render_bind_program(renderer, renderer->mesh);
    render_bind_lighting(renderer, pass, day);
    render_sampler(renderer->mesh_albedo, RENDER_UNIT_ALBEDO);
    /* WebGL checks every sampler. Start on a live unit once per pass. Each map
     * bound below stays live across subsequent draws, even when unused. */
    render_sampler(renderer->mesh_normal_map, RENDER_UNIT_ALBEDO);
    render_sampler(renderer->mesh_packed_map, RENDER_UNIT_ALBEDO);
    render_sampler(renderer->mesh_emissive_map, RENDER_UNIT_ALBEDO);
    render_bindings_t bindings = {0};
    bool blending = false;
    for (size_t i = 0; i < renderer->queue.count; i++) {
        const draw_entry_t *entry = &renderer->queue.entries[i];
        if (!entry->visible)
            continue;
        const scene_node_t *node = &scene->nodes[entry->node];
        if (!blending && node->material.blend == SCENE_BLENDED) {
            blending = true;
            render_begin_blend();
        }
        render_node(renderer, pass, view_proj, entry->node);
        render_submit(renderer, &bindings, entry->mesh, node->texture);
    }
    if (blending) {
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }
}

static void render_begin_blend(void)
{
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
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

static uint64_t render_bind_map(texture_t map, int32_t unit, int32_t sampler, int32_t enabled)
{
    assert(unit > RENDER_UNIT_ALBEDO);
    bool present = texture_is_live(map);
    glUniform1i(enabled, present);
    if (!present)
        return 0;
    render_sampler(sampler, unit);
    texture_bind(map, (uint32_t)unit);
    return 1;
}

static void render_apply_material(renderer_t *renderer, const scene_material_t *material)
{
    assert(renderer != NULL && material != NULL);
    render_vec3(renderer->mesh_tint, material->tint);
    render_scalar(renderer->mesh_fog_density, material->fog_per_m);
    float cutoff = material->blend == SCENE_CUTOUT ? material->cutoff : 0;
    float opacity = material->blend == SCENE_BLENDED ? material->opacity : -1;
    render_scalar(renderer->mesh_cutoff, cutoff);
    render_scalar(renderer->mesh_opacity, opacity);
    glUniform1i(renderer->mesh_ggx, material->ggx);
    if (!material->ggx)
        return;
    render_scalar(renderer->mesh_metallic, material->metallic);
    render_scalar(renderer->mesh_roughness, material->roughness);
    render_scalar(renderer->mesh_occlusion_strength, material->occlusion_strength);
    render_scalar(renderer->mesh_normal_scale, material->normal_scale);
    vec3_t emission = vec_scale(material->emissive, material->emissive_strength);
    render_vec3(renderer->mesh_emissive, emission);
    renderer->stats.texture_binds += render_bind_map(
        material->emissive_map, RENDER_UNIT_EMISSIVE,
        renderer->mesh_emissive_map, renderer->mesh_has_emissive);
    renderer->stats.texture_binds += render_bind_map(
        material->normal_map, RENDER_UNIT_NORMAL,
        renderer->mesh_normal_map, renderer->mesh_has_normal);
    renderer->stats.texture_binds += render_bind_map(
        material->metallic_roughness, RENDER_UNIT_PACKED,
        renderer->mesh_packed_map, renderer->mesh_has_packed);
}

static void render_node(renderer_t *renderer, const render_pass_t *pass, mat4_t view_proj,
                        size_t slot)
{
    assert(renderer && pass && pass->scene);
    const scene_t *scene = pass->scene;
    assert(slot < scene->count);
    const scene_node_t *node = &scene->nodes[slot];
    const render_skin_t *skin = render_skin_at(renderer, pass, slot);
    mat4_t mvp = mat_mul(view_proj, node->world);
    float normal[MAT_NORMAL_FLOATS] = {0};
    render_fill_normal(normal, node->world);
    render_mat4(renderer->mesh_model, node->world);
    render_bind_skin(renderer->mesh_skinned, renderer->mesh_skin, skin);
    render_mat4(renderer->mesh_mvp, mvp);
    if (pass->env.shadow.strength > 0)
        render_mat4(renderer->mesh_shadow_clip, mat_mul(renderer->shadow_clip, node->world));
    render_mat3(renderer->mesh_normal, normal);
    render_apply_material(renderer, &node->material);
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
