/* render_mirror.c: owns one projected horizontal reflection per live mirror. */

#include <assert.h>
#include <float.h>
#include <math.h>
#include <stdlib.h>

#include "gl.h"
#include "mirror_history.h"
#include "render_metrics.h"
#include "render_mirror.h"
#include "render_units.h"

enum {
    MIRROR_DIVISOR = 3,
    MIRROR_ROUNDING = 2,
    MIRROR_MAX_PX = 640,
    MIRROR_VERTICES = 4,
    MIRROR_TRIANGLES = 2,
    MIRROR_ROW_DEPTH = 2,
    MIRROR_ROW_WEIGHT = 3,
    MIRROR_FOCAL_Y = 5,
    MIRROR_COLUMN_WEIGHT = 12
};

/* The water receives linear light in the scene target. Tone mapping, bloom,
 * anti-aliasing and any game stages run exactly once, on the main view. */
static const char MIRROR_VERTEX[] =
    "uniform mat4 u_view;\n"
    "uniform mat4 u_capture;\n"
    "uniform vec4 u_plane;\n"
    "out vec4 v_projected;\n"
    "out vec2 v_surface;\n"
    "void main() {\n"
    "    vec2 corner = 2.0 * vec2(gl_VertexID & 1, gl_VertexID >> 1) - 1.0;\n"
    "    vec4 point = vec4(u_plane.xyz, 1.0);\n"
    "    point.xz += corner * u_plane.w;\n"
    "    v_surface = point.xz;\n"
    "    v_projected = u_capture * point;\n"
    "    gl_Position = u_view * point;\n"
    "}\n";

static const char MIRROR_FRAGMENT[] =
    "uniform sampler2D u_mirror;\n"
    "uniform vec2 u_wave;\n"
    "in vec4 v_projected;\n"
    "in vec2 v_surface;\n"
    "out vec4 color;\n"
    "void main() {\n"
    "    vec2 uv = 0.5 + 0.5 * v_projected.xy / max(v_projected.w, 0.00001);\n"
    "    float t = u_wave.y;\n"
    "    vec2 wave = vec2(sin(dot(v_surface, vec2(3.0, 12.0)) + 1.6*t),\n"
    "                     cos(dot(v_surface, vec2(-5.0, 19.0)) - 2.0*t));\n"
    "    vec3 light = texture(u_mirror, uv + 0.003 * u_wave.x * wave).rgb;\n"
    "    vec3 water = mix(light, vec3(0.008, 0.043, 0.066), 0.28 * u_wave.x);\n"
    "    color = vec4(water, 1.0);\n"
    "}\n";

/* Capture matrices advance only after a successful draw. Reusing the primary
 * renderer here would resize its targets twice per frame and lose LOD history. */
struct mirror {
    renderer_t renderer;
    scene_t reflected;
    mirror_history_t history;
    reflection_view_t captured;
    mirror_stats_t stats;
    mat4_t projected;
    bool ready;
    bool above;
    shader_t shader;
    GLint view;
    GLint source;
    GLint plane;
    GLint wave;
    GLint sampler;
};

/* Initialize the borrowed mirror's surface shader, returning MIRROR_ERR_SHADER on failure. */
static mirror_status_t mirror_load_shader(mirror_t *mirror);

/* Check the required horizontal surface parameters before touching GPU state. */
static bool mirror_is_valid(const mirror_surface_t *surface);

/* Build a camera key in capture pixels. A bad binding or lens returns RENDER_ERR_CAMERA. */
static render_status_t mirror_make_view(reflection_view_t *out, const render_pass_t *pass);

/* Choose a single scale independent of the refresh policy. */
static int32_t mirror_dimension(int32_t pixels, int32_t longest);

/* Project the mirrored eye with the up axis flipped back to preserve winding. */
static mat4_t mirror_camera(const reflection_view_t *view);

/* Borrow the main assets for a scene-only pass, suppressing recursion and presentation. */
static render_pass_t mirror_make_pass(mirror_t *mirror, const render_pass_t *main,
                                       const reflection_view_t *current);

/* Draw a stale capture. Failure leaves the previous projection unusable. */
static render_status_t mirror_refresh(mirror_t *mirror, const render_pass_t *main,
                                      const reflection_view_t *current);

/* Include the second view's actual submissions in the parent draw. */
static void mirror_count_pass(renderer_t *renderer, const perf_render_t *stats);

mirror_status_t mirror_create(mirror_t **out)
{
    if (!out)
        return MIRROR_ERR_ARG;
    *out = NULL;
    mirror_t *mirror = calloc(1, sizeof(*mirror));
    if (!mirror)
        return MIRROR_ERR_ALLOC;
    render_status_t renderer = render_init(&mirror->renderer);
    if (renderer != RENDER_OK) {
        free(mirror);
        return MIRROR_ERR_RENDERER;
    }
    mirror_status_t status = mirror_load_shader(mirror);
    if (status != MIRROR_OK) {
        mirror_destroy(mirror);
        return status;
    }
    *out = mirror;
    return MIRROR_OK;
}

mirror_stats_t mirror_stats(const mirror_t *mirror)
{
    return mirror ? mirror->stats : (mirror_stats_t){0};
}

void mirror_destroy(mirror_t *mirror)
{
    if (!mirror)
        return;
    shader_deinit(&mirror->shader);
    render_deinit(&mirror->renderer);
    free(mirror);
}

render_status_t mirror_prepare(renderer_t *renderer, const render_pass_t *pass)
{
    assert(renderer && pass && pass->mirror);
    const mirror_surface_t *surface = pass->mirror;
    if (!mirror_is_valid(surface))
        return RENDER_ERR_ARG;
    reflection_view_t current = {0};
    render_status_t status = mirror_make_view(&current, pass);
    if (status != RENDER_OK)
        return status;

    mirror_t *mirror = surface->resource;
    mirror->above = mat_translation(current.camera_world).y > current.height_m;
    if (!mirror->above)
        return RENDER_OK;
    if (mirror->ready && reflection_can_reuse(&mirror->captured, &current) &&
        mirror_history_matches(&mirror->history, pass)) {
        mirror->stats.reuses++;
        return RENDER_OK;
    }
    status = mirror_refresh(mirror, pass, &current);
    if (status == RENDER_OK)
        mirror_count_pass(renderer, &mirror->renderer.stats);
    return status;
}

void mirror_submit(renderer_t *renderer, const mirror_surface_t *surface, mat4_t view_projection)
{
    assert(renderer && surface && surface->resource);
    const mirror_t *mirror = surface->resource;
    if (!mirror->above)
        return;
    assert(mirror->ready && mirror->renderer.scene_target.color);
    render_bind_program(renderer, mirror->shader);
    glUniformMatrix4fv(mirror->view, 1, GL_FALSE, view_projection.m);
    glUniformMatrix4fv(mirror->source, 1, GL_FALSE, mirror->projected.m);
    vec3_t center = surface->center;
    glUniform4f(mirror->plane, center.x, center.y, center.z, surface->half_extent_m);
    glUniform2f(mirror->wave, surface->ripple_strength, surface->time_s);
    glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_ALBEDO);
    render_bind_texture(renderer, GL_TEXTURE_2D, mirror->renderer.scene_target.color);
    glUniform1i(mirror->sampler, RENDER_UNIT_ALBEDO);
    glBindVertexArray(renderer->line_vao);
    glDisable(GL_CULL_FACE);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, MIRROR_VERTICES);
    glEnable(GL_CULL_FACE);
    render_bind_texture(renderer, GL_TEXTURE_2D, 0);
    renderer->stats.draw_calls++;
    renderer->stats.triangles += MIRROR_TRIANGLES;
}

mat4_t mirror_clip(mat4_t view_projection, mat4_t projection, float height_m)
{
    /* Replace the near clip equation z + w with scale * (world.y - height).
     * From the submerged eye, height above the plane is bounded by ray length.
     * Scaling by the longest frustum ray keeps all visible points inside z <= w.
     * Sky, culling and shadow projections retain the unmodified lens. */
    float x = 1 / projection.m[0];
    float y = 1 / projection.m[MIRROR_FOCAL_Y];
    float scale = 1 / sqrtf(1 + x * x + y * y);
    for (size_t i = 0; i < MAT_FLOATS; i += MAT_ORDER) {
        view_projection.m[i + MIRROR_ROW_DEPTH] = -view_projection.m[i + MIRROR_ROW_WEIGHT];
    }
    view_projection.m[MAT_ORDER + MIRROR_ROW_DEPTH] += scale;
    view_projection.m[MIRROR_COLUMN_WEIGHT + MIRROR_ROW_DEPTH] -= height_m * scale;
    return view_projection;
}

static mirror_status_t mirror_load_shader(mirror_t *mirror)
{
    assert(mirror && !mirror->shader.program);
    shader_status_t status = shader_build(&mirror->shader, MIRROR_VERTEX, MIRROR_FRAGMENT);
    if (status != SHADER_OK)
        return MIRROR_ERR_SHADER;
    mirror->view = shader_uniform(mirror->shader, "u_view");
    mirror->source = shader_uniform(mirror->shader, "u_capture");
    mirror->plane = shader_uniform(mirror->shader, "u_plane");
    mirror->wave = shader_uniform(mirror->shader, "u_wave");
    mirror->sampler = shader_uniform(mirror->shader, "u_mirror");
    return MIRROR_OK;
}

static bool mirror_is_valid(const mirror_surface_t *surface)
{
    assert(surface);
    vec3_t center = surface->center;
    float extent = surface->half_extent_m;
    return surface->resource && reflection_is_valid_preset(surface->preset) &&
           isfinite(extent) && extent > 0 && isfinite(center.y + center.y) &&
           fabsf(center.x) <= FLT_MAX - extent && fabsf(center.z) <= FLT_MAX - extent &&
           surface->ripple_strength >= 0 && surface->ripple_strength <= 1 &&
           isfinite(surface->time_s);
}

static render_status_t mirror_make_view(reflection_view_t *out, const render_pass_t *pass)
{
    assert(pass && out && pass->mirror);
    const mirror_surface_t *surface = pass->mirror;
    const camera_t *camera = pass->camera;
    const scene_t *scene = pass->scene;
    if (scene->count > SCENE_MAX_NODES)
        return RENDER_ERR_ARG;
    mat4_t view = {0};
    if (camera_view(camera, scene, &view) != CAMERA_OK)
        return RENDER_ERR_CAMERA;
    int32_t longest = pass->width_px > pass->height_px ? pass->width_px : pass->height_px;
    out->width_px = mirror_dimension(pass->width_px, longest);
    out->height_px = mirror_dimension(pass->height_px, longest);
    float aspect = (float)out->width_px / (float)out->height_px;
    if (camera_projection(camera, &out->projection, aspect) != CAMERA_OK)
        return RENDER_ERR_CAMERA;
    out->camera_world = scene->nodes[camera->node.slot].world;
    out->revision = surface->revision;
    out->preset = surface->preset;
    out->height_m = surface->center.y;
    return RENDER_OK;
}

static int32_t mirror_dimension(int32_t pixels, int32_t longest)
{
    assert(pixels > 0 && pixels <= longest);
    int32_t edge = longest / MIRROR_DIVISOR;
    if (edge > MIRROR_MAX_PX)
        edge = MIRROR_MAX_PX;
    int64_t rounded = (int64_t)pixels * edge + longest / MIRROR_ROUNDING;
    int32_t size = (int32_t)(rounded / longest);
    return size > 0 ? size : 1;
}

static mat4_t mirror_camera(const reflection_view_t *view)
{
    assert(view);
    mat4_t flip = mat_scale(vec_make(1, -1, 1));
    mat4_t plane = mat_replace_translation(flip, vec_make(0, view->height_m + view->height_m, 0));
    return mat_mul(plane, mat_mul(view->camera_world, flip));
}

static render_pass_t mirror_make_pass(mirror_t *mirror, const render_pass_t *main,
                                       const reflection_view_t *current)
{
    assert(mirror && main && current);
    const camera_t *camera = main->camera;
    mirror->reflected = *main->scene;
    mirror->reflected.nodes[camera->node.slot].world = mirror_camera(current);
    render_pass_t pass = *main;
    pass.scene = &mirror->reflected;
    pass.mirror = NULL;
    pass.width_px = current->width_px;
    pass.height_px = current->height_px;
    pass.env.bloom_strength = 0;
    pass.samples = 0;
    pass.fxaa = false;
    pass.draw_colliders = false;
    pass.stage_count = 0;
    pass.post = NULL;
    pass.measure_stages = false;
    pass.measure_gpu = false;
    return pass;
}

static render_status_t mirror_refresh(mirror_t *mirror, const render_pass_t *main,
                                      const reflection_view_t *current)
{
    assert(mirror && main && current);
    mirror->ready = false;
    render_pass_t pass = mirror_make_pass(mirror, main, current);
    mat4_t view = {0};
    if (camera_view(pass.camera, pass.scene, &view) != CAMERA_OK)
        return RENDER_ERR_CAMERA;
    render_status_t status = render_capture(&mirror->renderer, &pass, current->height_m);
    if (status != RENDER_OK)
        return status;
    mirror->projected = mat_mul(current->projection, view);
    mirror->captured = *current;
    mirror_history_store(&mirror->history, main);
    mirror->stats.width_px = pass.width_px;
    mirror->stats.height_px = pass.height_px;
    mirror->stats.draws++;
    mirror->ready = true;
    return RENDER_OK;
}

static void mirror_count_pass(renderer_t *renderer, const perf_render_t *stats)
{
    assert(renderer && stats);
    renderer->stats.draw_calls += stats->draw_calls;
    renderer->stats.triangles += stats->triangles;
    renderer->stats.program_binds += stats->program_binds;
    renderer->stats.texture_binds += stats->texture_binds;
    renderer->stats.instances_drawn += stats->instances_drawn;
    renderer->stats.cells_visible += stats->cells_visible;
}
