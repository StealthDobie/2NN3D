/* render_mirror.c: owns one projected horizontal reflection per live mirror. */

#include <assert.h>
#include <float.h>
#include <math.h>
#include <stdlib.h>

#include "gl.h"
#include "mirror_history.h"
#include "nn3d/texture.h"
#include "render_metrics.h"
#include "render_mirror.h"
#include "render_units.h"

enum {
    MIRROR_DIVISOR = 3,
    MIRROR_ROUNDING = 2,
    MIRROR_MAX_PX = 640,
    MIRROR_STRIP_SIDES = 2,
    MIRROR_STRIP_LEAD = 2,
    MIRROR_DISPLACED_CELLS = 64,
    MIRROR_ROW_DEPTH = 2,
    MIRROR_ROW_WEIGHT = 3,
    MIRROR_FOCAL_Y = 5,
    MIRROR_COLUMN_WEIGHT = 12
};

static const float MIRROR_WIND_SCALE = 2;
static const float MIRROR_TAP_DURATION_S = 3;

/* Alternate strip direction at each shared edge to stitch the grid with degenerate
 * triangles. Zero displacement uses the original single quad. The capture plane
 * remains flat while the low-frequency swells move the visible shoreline. */
static const char MIRROR_VERTEX[] =
    "uniform mat4 u_view;\n"
    "uniform mat4 u_capture;\n"
    "uniform vec4 u_plane;\n"
    "uniform vec4 u_wave;\n"
    "uniform int u_cells;\n"
    "out vec4 v_projected;\n"
    "out vec3 v_point;\n"
    "out vec2 v_slope;\n"
    "void main() {\n"
    "    int stride = 2 * (u_cells + 1);\n"
    "    int row = gl_VertexID / stride;\n"
    "    int col = (gl_VertexID % stride) / 2;\n"
    "    if ((row & 1) != 0) col = u_cells - col;\n"
    "    vec2 grid = vec2(row + (gl_VertexID & 1), col);\n"
    "    vec2 corner = grid * (2.0 / float(u_cells)) - 1.0;\n"
    "    vec4 point = vec4(u_plane.xyz, 1.0);\n"
    "    point.xz += corner * u_plane.w;\n"
    "    v_slope = vec2(0.0);\n"
    "    if (u_wave.w > 0.0) {\n"
    "        float t = u_wave.y * u_wave.z;\n"
    "        vec2 a = vec2(0.63, 1.14), b = vec2(-1.61, 0.77);\n"
    "        vec2 phase = vec2(dot(point.xz, a), dot(point.xz, b)) + t * vec2(2.3, 2.65);\n"
    "        vec2 amplitude = vec2(0.048, 0.023) * u_wave.w;\n"
    "        point.y += dot(amplitude, sin(phase));\n"
    "        vec2 change = amplitude * cos(phase);\n"
    "        v_slope = a * change.x + b * change.y;\n"
    "    }\n"
    "    v_point = point.xyz;\n"
    "    v_projected = u_capture * point;\n"
    "    gl_Position = u_view * point;\n"
    "}\n";

/* Small ripples alter the reflected ray independently of the mesh resolution.
 * The receiver shades in linear light, before the main view's display effects. */
static const char MIRROR_FRAGMENT[] =
    "uniform sampler2D u_mirror;\n"
    "uniform highp sampler2D u_heights;\n"
    "uniform sampler2D u_substrate;\n"
    "uniform vec4 u_bed;\n"
    "uniform vec4 u_wave, u_optics, u_tap;\n"
    "uniform vec3 u_eye, u_to_sun, u_sun;\n"
    "in vec4 v_projected;\n"
    "in vec3 v_point;\n"
    "in vec2 v_slope;\n"
    "out vec4 color;\n"
    "const vec3 deep = vec3(0.008, 0.043, 0.066);\n"
    "vec2 disturbance() {\n"
    "    if (u_tap.w <= 0.0) return vec2(0.0);\n"
    "    vec2 offset = v_point.xz - u_tap.xy;\n"
    "    float radius = length(offset);\n"
    "    float front = radius - 1.8 * u_tap.z;\n"
    "    float ring = 0.21 * u_tap.w * exp(-9.0 * front * front) * sin(19.0 * front);\n"
    "    return ring * offset / max(0.025, radius);\n"
    "}\n"
    /* Same 00-11 diagonal and +XZ coordinates as terrain_surface_height.
     * Return the local slope and the water column above this triangle in metres. */
    "vec3 bathymetry() {\n"
    "    int cells = textureSize(u_heights, 0).x - 1;\n"
    "    vec2 grid = (v_point.xz * u_bed.x + 0.5) * float(cells);\n"
    "    if (any(lessThan(grid, vec2(0))) || any(greaterThan(grid, vec2(cells))))\n"
    "        return vec3(0, 0, -1);\n"
    "    ivec2 cell = min(ivec2(grid), ivec2(cells - 1));\n"
    "    vec2 xy = grid - vec2(cell);\n"
    "    float lo = texelFetch(u_heights, cell, 0).r;\n"
    "    float hi = texelFetch(u_heights, cell + ivec2(1), 0).r;\n"
    "    bool east = xy.x > xy.y;\n"
    "    ivec2 corner = east ? ivec2(1,0) : ivec2(0,1);\n"
    "    float mid = texelFetch(u_heights, cell + corner, 0).r;\n"
    "    vec2 slope = vec2(mid - lo, hi - mid);\n"
    "    if (!east) slope = slope.yx;\n"
    "    float level = lo + dot(slope, xy);\n"
    "    return vec3(slope * u_bed.y, max(v_point.y - level, 0.0));\n"
    "}\n"
    /* Intersect a refracted ray with the current bed triangle's tangent plane.
     * Bound grazing travel on steep banks. Split extinction across RGB channels. */
    "vec3 transmit(vec3 body, vec3 eye, vec3 n, vec3 bed) {\n"
    "    vec3 ray = refract(-eye, n, 1.0/1.333);\n"
    "    float travel = max(bed.z, 0.0) / max(0.35, dot(bed.xy, ray.xz) - ray.y);\n"
    "    vec2 uv = 0.5 + (v_point.xz + travel * ray.xz) * u_bed.x;\n"
    "    vec3 floorColor = texture(u_substrate, clamp(uv, 0.001, 0.999)).rgb;\n"
    /* Keep implicit texture derivatives defined across the heightfield boundary. */
    "    if (bed.z < 0.0) return body;\n"
    "    vec3 up = normalize(vec3(-bed.x, 1.0, -bed.y));\n"
    "    float cosine = clamp(dot(up, u_to_sun), 0.0, 1.0);\n"
    "    vec3 tint = floorColor * (vec3(0.19,0.24,0.27) + 0.54*u_sun*cosine);\n"
    "    vec3 source = mix(body, tint, u_bed.w);\n"
    "    float path = travel + bed.z / max(0.42, u_to_sun.y);\n"
    "    vec3 loss = 0.55*u_bed.w + vec3(3.2,1.06,0.54)*u_bed.z;\n"
    "    vec3 scatter = body * vec3(0.72,1.32,1.13);\n"
    "    return mix(scatter, source, exp(-path * loss));\n"
    "}\n"
    /* Short waves change direction and speed independently. Filter the steepest
     * band with the world footprint to avoid sparkle at the horizon. */
    "vec2 wind_slope(vec2 p, float t) {\n"
    "    vec2 footprint = fwidth(p);\n"
    "    vec2 q = p + 0.12*sin(p.yx*vec2(1.4,0.74) + vec2(0.6,-0.47)*t);\n"
    "    vec2 result = vec2(0.0);\n"
    "    vec2 axis = vec2(0.42,0.9075);\n"
    "    float rate = 5.3;\n"
    "    for (int i = 0; i < 10; ++i) {\n"
    "        vec2 dir = normalize(vec2(axis.x * 0.65, 1.0 + 0.48*axis.y));\n"
    "        float phase = dot(q,dir)*rate - sqrt(9.81*rate)*t + axis.y*7.0;\n"
    "        float fade = 1.0-smoothstep(0.7,3.14,dot(footprint,abs(dir))*rate);\n"
    "        result += dir*cos(phase)*fade;\n"
    "        rate *= 1.32;\n"
    "        axis = mat2(-0.7374,0.6755,-0.6755,-0.7374)*axis;\n"
    "    }\n"
    "    float gust = sin(p.x*0.71 + p.y*0.36 - 0.52*t);\n"
    "    return result*(0.49 + 0.17*gust);\n"
    "}\n"
    "float glint(vec3 normal, vec3 eye) {\n"
    "    vec3 halfway = u_to_sun + eye;\n"
    "    float facing = clamp(dot(normal, halfway) / max(length(halfway), 1e-5), 0.0, 1.0);\n"
    "    float width = 0.012 + 0.028 * u_wave.x;\n"
    "    if (u_bed.z + u_bed.w > 0.0) width *= 0.072;\n"
    "    float d = 1.0 + facing * facing * (width - 1.0);\n"
    "    return u_optics.z * max(dot(normal, u_to_sun), 0.0) * 0.08 * width / (d * d);\n"
    "}\n"
    "void main() {\n"
    "    vec2 uv = 0.5 + 0.5 * v_projected.xy / max(v_projected.w, 0.00001);\n"
    "    float t = u_wave.y * u_wave.z;\n"
    "    vec2 wave = vec2(sin(dot(v_point.xz, vec2(3.0, 12.0)) + 1.6*t),\n"
    "                     cos(dot(v_point.xz, vec2(-5.0, 19.0)) - 2.0*t));\n"
    "    if (u_optics.w == 0.0) {\n"
    "        vec3 light = texture(u_mirror, uv + 0.003 * u_wave.x * wave).rgb;\n"
    "        color = vec4(mix(light, deep, 0.28 * u_wave.x), 1.0);\n"
    "        return;\n"
    "    }\n"
    "    if (u_bed.z + u_bed.w > 0.0) wave = wind_slope(v_point.xz, t);\n"
    "    vec2 slope = v_slope + wave * u_wave.x * (0.035 + 0.028 * u_wave.z);\n"
    "    slope += disturbance();\n"
    "    vec3 bed = vec3(0, 0, -1);\n"
    "    if (u_bed.z + u_bed.w > 0.0) bed = bathymetry();\n"
    "    if (bed.z >= 0.0 && u_bed.w > 0.0) {\n"
    "        float contact = u_bed.w * (1.0 - smoothstep(0.015,0.24,bed.z));\n"
    "        vec2 shore = bed.xy / max(length(bed.xy), 0.1);\n"
    "        float surge = sin(44.0 * bed.z + t * 3.2 + wave.x);\n"
    "        slope *= 1.0 - 0.78 * contact;\n"
    "        slope += 0.065 * shore * contact * surge * u_wave.x;\n"
    "    }\n"
    "    vec3 normal = normalize(vec3(-slope.x, 1.0, -slope.y));\n"
    "    vec3 eye = normalize(u_eye - v_point);\n"
    "    float grazing = 1.0 - clamp(dot(eye, normal), 0.0, 1.0);\n"
    "    float fresnel = 0.0204 + 0.9796 * pow(grazing, 5.0);\n"
    "    float strength = u_optics.x * mix(1.0, fresnel, u_optics.y);\n"
    "    vec2 warp = 0.064 * slope;\n"
    "    if (u_bed.z + u_bed.w > 0.0) {\n"
    "        float extent = smoothstep(0.015, 0.8, abs(bed.z));\n"
    "        warp += vec2(0.12,0.32) * slope * extent;\n"
    "    }\n"
    "    vec3 light = texture(u_mirror, clamp(uv + warp, 0.001, 0.999)).rgb;\n"
    "    vec3 body = deep * (0.48 + 0.52 * max(dot(normal, u_to_sun), 0.0) * u_sun);\n"
    "    if (u_bed.z + u_bed.w > 0.0) body = transmit(body, eye, normal, bed);\n"
    "    vec3 water = mix(body, light, strength) + u_sun * glint(normal, eye);\n"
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
    vec3_t eye;
    bool ready;
    bool above;
    texture_t fallback;
    texture_t heights; /* Owned metre samples, read with texelFetch. */
    texture_t substrate; /* Borrowed terrain colour. */
    float inv_cell;
    float inv_span;
    shader_t shader;
    GLint view;
    GLint source;
    GLint plane;
    GLint wave;
    GLint optics;
    GLint tap;
    GLint cells;
    GLint observer;
    GLint to_sun;
    GLint sun;
    GLint sampler;
    GLint terrain;
    GLint albedo;
    GLint bed;
};

/* Initialize the borrowed mirror's surface shader, returning MIRROR_ERR_SHADER on failure. */
static mirror_status_t mirror_load_shader(mirror_t *mirror);

/* Check the required borrowed pass's active water inputs before touching GPU state. */
static bool mirror_is_valid(const render_pass_t *pass);

/* Build a camera key in capture pixels. A bad binding or lens returns RENDER_ERR_CAMERA. */
static render_status_t mirror_make_view(reflection_view_t *out, const render_pass_t *pass);

/* Choose a single scale independent of the refresh policy. */
static int32_t mirror_dimension(int32_t pixels, int32_t longest);

/* Ensure a complete sampler before the first capture. Allocation failure returns
 * RENDER_ERR_GL. The required mirror owns the fallback until destruction. */
static render_status_t mirror_prepare_fallback(mirror_t *mirror);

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

/* Bind the prepared surface in the required borrowed pass to the active shader. */
static void mirror_bind_surface(const mirror_t *mirror, const render_pass_t *pass,
                                mat4_t view_projection);

/* Set optical inputs from the required visual pass on the active mirror shader. */
static void mirror_bind_water(const mirror_t *mirror, const render_pass_t *pass);

/* Set the fading ring from the borrowed surface's latest impact, if active. */
static void mirror_bind_tap(const mirror_t *mirror, const mirror_surface_t *surface, float gain);

/* Bind optional height and colour maps on free texture units. Return true if bound. */
static bool mirror_bind_bed(renderer_t *renderer, const mirror_t *mirror,
                            const visual_settings_t *visual);

/* Draw the active shader's regular grid. Both renderer and mirror are required. */
static void mirror_draw_grid(renderer_t *renderer, const mirror_t *mirror, int32_t cells);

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

mirror_status_t mirror_set_bed(mirror_t *mirror, const terrain_t *terrain, texture_t albedo)
{
    if (!mirror)
        return MIRROR_ERR_ARG;
    if (!terrain) {
        texture_deinit(&mirror->heights);
        mirror->substrate = texture_empty();
        return MIRROR_OK;
    }
    if (!terrain->height_m || terrain->grid < TERRAIN_MIN_GRID ||
        terrain->grid > TERRAIN_MAX_GRID || !(terrain->cell_m > 0) ||
        !isfinite(terrain->cell_m) || !texture_is_live(albedo))
        return MIRROR_ERR_ARG;
    float inv_cell = 1 / terrain->cell_m;
    float inv_span = inv_cell / (float)(terrain->grid - 1);
    if (!isfinite(inv_cell) || inv_span <= 0)
        return MIRROR_ERR_ARG;
    for (size_t i = 0; i < terrain->grid * terrain->grid; ++i) {
        if (!isfinite(terrain->height_m[i]))
            return MIRROR_ERR_ARG;
    }

    /* R32F with nearest filtering is core WebGL 2. Interpolate the actual triangles
     * in the shader, avoiding the optional floating-point linear filter extension. */
    GLint binding = 0;
    GLint alignment = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &binding);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
    GLsizei size = (GLsizei)terrain->grid;
    GLuint name = 0;
    glGenTextures(1, &name);
    if (!name)
        return MIRROR_ERR_GL;
    glBindTexture(GL_TEXTURE_2D, name);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, size, size, 0, GL_RED, GL_FLOAT, terrain->height_m);
    glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
    glBindTexture(GL_TEXTURE_2D, (GLuint)binding);
    if (glGetError() != GL_NO_ERROR) {
        glDeleteTextures(1, &name);
        return MIRROR_ERR_GL;
    }
    texture_deinit(&mirror->heights);
    mirror->heights = (texture_t){.id = name, .width_px = size, .height_px = size};
    mirror->substrate = albedo;
    mirror->inv_cell = inv_cell;
    mirror->inv_span = inv_span;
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
    texture_deinit(&mirror->heights);
    texture_deinit(&mirror->fallback);
    shader_deinit(&mirror->shader);
    render_deinit(&mirror->renderer);
    free(mirror);
}

render_status_t mirror_prepare(renderer_t *renderer, const render_pass_t *pass)
{
    assert(renderer && pass && pass->mirror);
    const mirror_surface_t *surface = pass->mirror;
    if (!mirror_is_valid(pass))
        return RENDER_ERR_ARG;
    reflection_view_t current = {0};
    render_status_t status = mirror_make_view(&current, pass);
    if (status != RENDER_OK)
        return status;

    mirror_t *mirror = surface->resource;
    mirror->eye = mat_translation(current.camera_world);
    mirror->above = mirror->eye.y > current.height_m;
    if (!mirror->above)
        return RENDER_OK;
    const visual_settings_t *visual = pass->visual;
    if (visual && visual->reflection == 0)
        return mirror_prepare_fallback(mirror);
    if (mirror->ready && reflection_can_reuse(&mirror->captured, &current) &&
        mirror_history_matches(&mirror->history, pass)) {
        mirror->stats.reuses++;
        return RENDER_OK;
    }
    status = mirror_refresh(mirror, pass, &current);
    if (status == RENDER_OK) {
        mirror_count_pass(renderer, &mirror->renderer.stats);
    }
    return status;
}

void mirror_submit(renderer_t *renderer, const render_pass_t *pass, mat4_t view_projection)
{
    assert(renderer && pass && pass->mirror);
    const mirror_surface_t *surface = pass->mirror;
    assert(surface->resource);
    const mirror_t *mirror = surface->resource;
    if (!mirror->above)
        return;
    render_bind_program(renderer, mirror->shader);
    mirror_bind_surface(mirror, pass, view_projection);
    const visual_settings_t *visual = pass->visual;
    bool displaced = visual && visual->displacement > 0;
    bool bed = mirror_bind_bed(renderer, mirror, visual);
    mirror_draw_grid(renderer, mirror, displaced ? MIRROR_DISPLACED_CELLS : 1);
    if (bed) {
        glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_NORMAL);
        render_bind_texture(renderer, GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_PACKED);
        render_bind_texture(renderer, GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
    }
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
    mirror->optics = shader_uniform(mirror->shader, "u_optics");
    mirror->tap = shader_uniform(mirror->shader, "u_tap");
    mirror->cells = shader_uniform(mirror->shader, "u_cells");
    mirror->observer = shader_uniform(mirror->shader, "u_eye");
    mirror->to_sun = shader_uniform(mirror->shader, "u_to_sun");
    mirror->sun = shader_uniform(mirror->shader, "u_sun");
    mirror->sampler = shader_uniform(mirror->shader, "u_mirror");
    mirror->terrain = shader_uniform(mirror->shader, "u_heights");
    mirror->albedo = shader_uniform(mirror->shader, "u_substrate");
    mirror->bed = shader_uniform(mirror->shader, "u_bed");
    return MIRROR_OK;
}

static bool mirror_is_valid(const render_pass_t *pass)
{
    assert(pass && pass->mirror);
    const mirror_surface_t *surface = pass->mirror;
    vec3_t center = surface->center;
    float extent = surface->half_extent_m;
    if (!surface->resource || !reflection_is_valid_preset(surface->preset))
        return false;
    if (!isfinite(extent) || extent <= 0 || !isfinite(center.y + center.y) ||
        !isfinite(surface->time_s))
        return false;
    if (!(fabsf(center.x) <= FLT_MAX - extent && fabsf(center.z) <= FLT_MAX - extent))
        return false;
    if (!pass->visual)
        return surface->ripple_strength >= 0 && surface->ripple_strength <= 1;
    const mirror_tap_t *tap = &surface->tap;
    return !tap->active || (isfinite(tap->time_s) && isfinite(tap->position.x) &&
                            isfinite(tap->position.z));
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

static render_status_t mirror_prepare_fallback(mirror_t *mirror)
{
    assert(mirror && mirror->above);
    if (mirror->ready || texture_is_live(mirror->fallback))
        return RENDER_OK;
    const uint8_t black[TEXTURE_CHANNELS] = {0};
    texture_rgba8_t image = {
        .pixels = black, .bytes = sizeof(black), .width_px = 1, .height_px = 1
    };
    texture_status_t status = texture_upload_rgba(&mirror->fallback, image, TEXTURE_LINEAR);
    return status == TEXTURE_OK ? RENDER_OK : RENDER_ERR_GL;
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

static void mirror_bind_surface(const mirror_t *mirror, const render_pass_t *pass,
                                mat4_t view_projection)
{
    assert(mirror && pass && pass->mirror);
    const mirror_surface_t *surface = pass->mirror;
    assert(mirror == surface->resource);
    glUniformMatrix4fv(mirror->view, 1, GL_FALSE, view_projection.m);
    glUniformMatrix4fv(mirror->source, 1, GL_FALSE, mirror->projected.m);
    vec3_t center = surface->center;
    glUniform4f(mirror->plane, center.x, center.y, center.z, surface->half_extent_m);
    if (pass->visual) {
        mirror_bind_water(mirror, pass);
        return;
    }
    glUniform4f(mirror->wave, surface->ripple_strength, surface->time_s, 1, 0);
    glUniform4f(mirror->optics, 0, 0, 0, 0);
}

static void mirror_bind_water(const mirror_t *mirror, const render_pass_t *pass)
{
    assert(mirror && pass && pass->visual);
    const mirror_surface_t *surface = pass->mirror;
    assert(surface && surface->resource == mirror);
    const visual_settings_t *visual = pass->visual;
    float speed = visual->wind * MIRROR_WIND_SCALE;
    glUniform4f(mirror->wave, visual->waves, surface->time_s, speed, visual->displacement);
    glUniform4f(mirror->optics, visual->reflection, visual->fresnel, visual->glint, 1);
    glUniform3f(mirror->observer, mirror->eye.x, mirror->eye.y, mirror->eye.z);
    vec3_t incoming = vec_normalize(pass->env.light_dir);
    glUniform3f(mirror->to_sun, -incoming.x, -incoming.y, -incoming.z);
    vec3_t light = vec_scale(pass->env.sun_color, pass->env.sun_intensity);
    glUniform3f(mirror->sun, light.x, light.y, light.z);
    mirror_bind_tap(mirror, surface, visual->ripple);
}

static void mirror_bind_tap(const mirror_t *mirror, const mirror_surface_t *surface, float gain)
{
    assert(mirror && surface);
    assert(gain >= 0 && gain <= 1);
    const mirror_tap_t *tap = &surface->tap;
    double age = tap->active ? (double)surface->time_s - tap->time_s : -1;
    if (age < 0 || age >= MIRROR_TAP_DURATION_S) {
        glUniform4f(mirror->tap, 0, 0, 0, 0);
        return;
    }
    float fade = 1 - (float)age / MIRROR_TAP_DURATION_S;
    glUniform4f(mirror->tap, tap->position.x, tap->position.z, (float)age, gain * fade);
}

static bool mirror_bind_bed(renderer_t *renderer, const mirror_t *mirror,
                            const visual_settings_t *visual)
{
    assert(renderer && mirror);
    if (!visual || !texture_is_live(mirror->heights) ||
        (visual->absorption == 0 && visual->shallows == 0)) {
        /* WebGL needs complete samplers even when the shading branch is disabled. */
        glUniform1i(mirror->terrain, RENDER_UNIT_ALBEDO);
        glUniform1i(mirror->albedo, RENDER_UNIT_ALBEDO);
        glUniform4f(mirror->bed, 0, 0, 0, 0);
        return false;
    }
    glUniform4f(mirror->bed, mirror->inv_span, mirror->inv_cell, visual->absorption,
                visual->shallows);
    glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_NORMAL);
    render_bind_texture(renderer, GL_TEXTURE_2D, mirror->heights.id);
    glUniform1i(mirror->terrain, RENDER_UNIT_NORMAL);
    glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_PACKED);
    render_bind_texture(renderer, GL_TEXTURE_2D, mirror->substrate.id);
    glUniform1i(mirror->albedo, RENDER_UNIT_PACKED);
    return true;
}

static void mirror_draw_grid(renderer_t *renderer, const mirror_t *mirror, int32_t cells)
{
    assert(renderer && mirror);
    assert(cells > 0 && cells <= MIRROR_DISPLACED_CELLS);
    GLuint capture = mirror->ready ? mirror->renderer.scene_target.color : mirror->fallback.id;
    assert(capture != 0);
    glUniform1i(mirror->cells, cells);
    glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_ALBEDO);
    render_bind_texture(renderer, GL_TEXTURE_2D, capture);
    glUniform1i(mirror->sampler, RENDER_UNIT_ALBEDO);
    glBindVertexArray(renderer->line_vao);
    glDisable(GL_CULL_FACE);
    int32_t vertices = MIRROR_STRIP_SIDES * (cells + 1) * cells;
    glDrawArrays(GL_TRIANGLE_STRIP, 0, vertices);
    glEnable(GL_CULL_FACE);
    render_bind_texture(renderer, GL_TEXTURE_2D, 0);
    renderer->stats.draw_calls++;
    renderer->stats.triangles += (uint64_t)(vertices - MIRROR_STRIP_LEAD);
}
