/* render_post.c: owns the scaled target pool, HDR bloom and display-stage chain. */

#include <assert.h>
#include <math.h>
#include <stdio.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/html5_webgl.h>
#endif

#include "gl.h"
#include "glsl.h"
#include "render_aa.h"
#include "render_metrics.h"
#include "render_post.h"
#include "render_units.h"

enum {
    RENDER_POST_TRIANGLE_VERTICES = 3,
    RENDER_VISUAL_ROWS = 6,
    RENDER_VISUAL_COMPONENTS = 4,
    RENDER_VISUAL_FLOATS = RENDER_VISUAL_ROWS * RENDER_VISUAL_COMPONENTS,
    RENDER_WEIGHT_X = MAT_ORDER - 1,
    RENDER_WEIGHT_Y = RENDER_WEIGHT_X + MAT_ORDER,
    RENDER_WEIGHT_Z = RENDER_WEIGHT_Y + MAT_ORDER
};

/* Longer clock gaps represent discontinuities, such as resuming from suspension. */
static const float RENDER_METER_MAX_GAP_S = 1;
static const float RENDER_METER_CUT = -1;

/* The oversized triangle covers the viewport without an internal diagonal. */
static const char RENDER_POST_VERTEX[] =
    "out vec2 v_uv;\n"
    "void main() {\n"
    "    const vec2 uv[3] = vec2[3](vec2(0,0), vec2(2,0), vec2(0,2));\n"
    "    v_uv = uv[gl_VertexID];\n"
    "    gl_Position = vec4(v_uv * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

/* Store a correction of -2 to +2 stops in two base-255 digits. One byte alone
 * would round away small changes near convergence, especially at high frame rates. */
#define RENDER_METER_DECODE                                                        \
    "float meter_ev(vec2 digits) {\n"                                              \
    "    return 4.0 * (digits.x + digits.y / 255.0) - 2.0;\n"                      \
    "}\n"

/* One fragment measures linear lighting before bloom and lens effects. Centre weighting,
 * log luminance and a limited sample range keep tiny hot sources from dominating. */
static const char RENDER_METER_FRAGMENT[] =
    "uniform highp sampler2D u_scene;\n"
    "uniform highp sampler2D u_previous;\n"
    "uniform float u_elapsed;\n"
    "out vec4 f_color;\n"
    RENDER_METER_DECODE
    "void main() {\n"
    "    const vec3 luma = vec3(0.2126, 0.7152, 0.0722);\n"
    "    const ivec2 grid = ivec2(16, 9);\n"
    "    float sum = 0.0, weights = 0.0;\n"
    "    for (int y = 0; y < grid.y; ++y) {\n"
    "        for (int x = 0; x < grid.x; ++x) {\n"
    "            vec2 uv = (vec2(x,y) + 0.5) / vec2(grid);\n"
    "            vec2 d = 2.0 * uv - 1.0;\n"
    "            float w = 1.0 / (1.0 + 3.0 * dot(d,d));\n"
    "            vec3 rgb = textureLod(u_scene, uv, 0.0).rgb;\n"
    "            sum += w * log2(clamp(dot(rgb,luma), 0.002, 16.0));\n"
    "            weights += w;\n"
    "        }\n"
    "    }\n"
    "    float ev = clamp(log2(0.18) - sum / weights, -2.0, 2.0);\n"
    "    if (u_elapsed >= 0.0) {\n"
    "        float last = meter_ev(texelFetch(u_previous, ivec2(0), 0).rg);\n"
    "        float rate = ev < last ? 3.2 : 1.4;\n"
    "        ev = mix(last, ev, 1.0 - exp(-rate * u_elapsed));\n"
    "    }\n"
    "    float code = floor((0.5 + 0.25 * ev) * 65025.0 + 0.5);\n"
    "    f_color = vec4(floor(code / 255.0) / 255.0, mod(code,255.0) / 255.0, 0.0, 1.0);\n"
    "}\n";

/* Narkowicz ACES fit and the minimal AgX approximation by Benjamin Wrensch.
 * AgX returns linear values so both operators share the same sRGB transfer.
 * Interleaved gradient noise is deterministic, with amplitude below half a code. */
static const char RENDER_OUTPUT_FRAGMENT[] =
    "in vec2 v_uv;\n"
    "uniform highp sampler2D u_scene;\n"
    "uniform highp sampler2D u_meter;\n"
    "uniform float u_exposure;\n"
    "uniform int u_tone;\n"
    "out vec4 f_color;\n"
    /* Four grade rows precede the projected sun and meter. Explicit sampling keeps
     * derivatives out of the radial gather's per-pixel screen bounds check. */
    "uniform vec4 u_visual[6];\n"
    RENDER_METER_DECODE
    "const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);\n"
    "vec3 sample_offset(vec2 offset)\n"
    "{\n"
    "    return textureLod(u_scene, v_uv + offset, 0.0).rgb;\n"
    "}\n"
    "vec3 streak(vec2 step_uv)\n"
    "{\n"
    "    vec3 pair = sample_offset(step_uv) + sample_offset(-step_uv);\n"
    "    return pair * smoothstep(0.4, 2.0, dot(pair, LUMA));\n"
    "}\n"
    "vec3 sun_scatter()\n"
    "{\n"
    "    vec4 sun = u_visual[4];\n"
    "    if (sun.z <= 0.001 || sun.w <= 0.0) return vec3(0.0);\n"
    "    vec2 delta = sun.xy * (0.5 / sun.z) + 0.5 - v_uv;\n"
    /* Jitter the ray origin within each interval to avoid repeated bright rings. */
    "    const int steps = 12;\n"
    "    float hash = dot(gl_FragCoord.xy,vec2(0.06711056,0.00583715));\n"
    "    float jitter = fract(52.982*fract(hash));\n"
    "    vec2 stride = delta / (float(steps) * max(1.0, length(delta)));\n"
    "    float energy = 0.0;\n"
    "    for (int i = 1; i <= steps; ++i) {\n"
    "        vec2 offset = stride * (float(i) - jitter);\n"
    "        vec2 extent = abs(v_uv + offset - 0.5);\n"
    "        if (max(extent.x, extent.y) > 0.5) break;\n"
    "        float level = dot(sample_offset(offset), LUMA);\n"
    "        energy += smoothstep(0.12, 1.0, level);\n"
    "    }\n"
    "    float gain = min(1.0, sun.w) * smoothstep(0.0, 0.2, sun.z);\n"
    "    return vec3(0.20, 0.17, 0.12) * gain * energy / float(steps);\n"
    "}\n"
    "float exposure_stops() { return (u_visual[0].y - 0.5) * 4.0; }\n"
    /* Display-space colours. Mid-grey gets a one-stop band centred at zero. */
    "vec3 meter(vec3 light)\n"
    "{\n"
    "    float luminance = dot(max(light, vec3(0.0)), LUMA) * u_exposure;\n"
    "    float stops = log2(max(1e-8, luminance) / 0.18) + exposure_stops();\n"
    "    if (stops < -4.0) return vec3(0.45, 0.08, 0.70);\n"
    "    if (stops < -2.0) return vec3(0.08, 0.30, 0.96);\n"
    "    if (stops < -0.5) return vec3(0.05, 0.82, 0.95);\n"
    "    if (stops <  0.5) return vec3(0.16, 0.78, 0.35);\n"
    "    if (stops <  2.0) return vec3(0.98, 0.89, 0.21);\n"
    "    if (stops <  4.0) return vec3(1.00, 0.52, 0.04);\n"
    "    return vec3(0.95, 0.06, 0.04);\n"
    "}\n"
    /* Unit slope at the knee. One peak-based scale preserves linear RGB ratios. */
    "vec3 roll_highlights(vec3 color, float amount)\n"
    "{\n"
    "    const float knee = 0.5;\n"
    "    float peak = max(color.r, max(color.g, color.b));\n"
    "    if (peak <= knee) return color;\n"
    "    float tail = peak - knee;\n"
    "    float mapped = knee + tail / (1.0 + amount * tail / (1.0 - knee));\n"
    "    return color * (mapped / peak);\n"
    "}\n"
    "vec3 lens(vec3 light)\n"
    "{\n"
    "    vec2 pixel = 1.0 / vec2(textureSize(u_scene, 0));\n"
    "    vec4 optics = u_visual[2];\n"
    "    if (optics.w > 0.0) {\n"
    "        vec2 radial = v_uv * 2.0 - 1.0;\n"
    "        vec2 offset = 2.0 * pixel * radial * dot(radial, radial) * optics.w;\n"
    "        light.r = sample_offset(offset).r;\n"
    "        light.b = sample_offset(-offset).b;\n"
    "    }\n"
    "    float diffusion = u_visual[5].w;\n"
    "    if (optics.y + optics.z + diffusion > 0.0) {\n"
    "        vec3 blur = (sample_offset(pixel) + sample_offset(-pixel)\n"
    "                   + sample_offset(vec2(pixel.x, -pixel.y))\n"
    "                   + sample_offset(vec2(-pixel.x, pixel.y))) * 0.25;\n"
    "        float glow = max(0.0, dot(blur - light, LUMA));\n"
    "        glow *= smoothstep(0.12, 0.82, dot(blur, LUMA));\n"
    "        light += optics.y * 0.45 * (light - blur);\n"
    "        light += optics.z * vec3(0.8, 0.18, 0.04) * glow;\n"
    /* Scatter a fraction of the light over a wider footprint in linear colour.
     * The two rings have unit combined weight, preserving uniform radiance. */
    "        if (diffusion > 0.0) {\n"
    "            vec2 dx = vec2(3.5 * pixel.x, 0.0);\n"
    "            vec2 dy = vec2(0.0, 3.5 * pixel.y);\n"
    "            vec3 wide = 0.25 * (sample_offset(dx) + sample_offset(-dx)\n"
    "                              + sample_offset(dy) + sample_offset(-dy));\n"
    "            light = mix(light, mix(blur, wide, 0.32), 0.36 * diffusion);\n"
    "        }\n"
    "    }\n"
    "    if (u_visual[3].z > 0.0) {\n"
    "        vec2 axis = vec2(pixel.x, 0.0);\n"
    "        vec3 rays = streak(axis * 3.0) + 0.6 * streak(axis * 9.0);\n"
    "        light += u_visual[3].z * rays * 0.09;\n"
    "    }\n"
    "    if (u_visual[3].w > 0.0) light += u_visual[3].w * sun_scatter();\n"
    "    float temperature = u_visual[0].z - 0.5;\n"
    "    float tint = u_visual[0].w - 0.5;\n"
    "    vec3 balance = vec3(temperature + 0.35*tint, -0.75*tint, 0.35*tint - temperature);\n"
    "    float ev = exposure_stops();\n"
    "    if (u_visual[5].z > 0.0)\n"
    "        ev += u_visual[5].z * meter_ev(texelFetch(u_meter, ivec2(0), 0).rg);\n"
    "    return light * exp2(balance + ev);\n"
    "}\n"
    "vec3 grade(vec3 color, float noise)\n"
    "{\n"
    "    vec4 curve = u_visual[1];\n"
    "    float y = dot(color, LUMA);\n"
    "    float stops = (curve.x - 0.5) * smoothstep(0.5, 1.0, y)\n"
    "                + (curve.y - 0.5) * (1.0 - smoothstep(0.0, 0.5, y));\n"
    "    color *= exp2(stops);\n"
    "    color = 0.45 * pow(color / 0.45, vec3(exp2(curve.z - 0.5)));\n"
    "    color = mix(vec3(dot(color, LUMA)), color, 2.0 * curve.w);\n"
    "    vec2 radial = v_uv * 2.0 - 1.0;\n"
    "    color *= 1.0 - 0.85 * u_visual[3].y * smoothstep(0.15, 2.0, dot(radial, radial));\n"
    "    return color + noise * u_visual[3].x * 0.24 * clamp(y * (1.0-y), 0.0, 1.0);\n"
    "}\n"
    "vec3 agx(vec3 x)\n"
    "{\n"
    "    const mat3 inset = mat3(0.84248, 0.04233, 0.04238,\n"
    "                            0.07843, 0.87847, 0.07843,\n"
    "                            0.07909, 0.07916, 0.87914);\n"
    "    x = clamp((log2(max(inset * x, vec3(1e-8))) + 12.47393) / 16.5, 0.0, 1.0);\n"
    "    vec3 x2 = x * x;\n"
    "    vec3 x4 = x2 * x2;\n"
    "    vec3 y = 15.5*x4*x2 - 40.14*x4*x + 31.96*x4 - 6.868*x2*x\n"
    "           + 0.4298*x2 + 0.1191*x - 0.00232;\n"
    "    return pow(max(inverse(inset) * y, vec3(0.0)), vec3(2.2));\n"
    "}\n"
    "void main()\n"
    "{\n"
    "    bool active_grade = u_visual[0].x > 0.0;\n"
    "    vec3 light = texture(u_scene, v_uv).rgb;\n"
    "    if (active_grade && u_visual[5].y > 0.0) {\n"
    "        f_color = vec4(meter(light), 1.0);\n"
    "        return;\n"
    "    }\n"
    "    if (active_grade) light = lens(light);\n"
    "    vec3 x = clamp(light * u_exposure, 0.0, 65504.0);\n"
    "    if (active_grade && u_visual[5].x > 0.0) x = roll_highlights(x, u_visual[5].x);\n"
    "    vec3 linear = min(x, vec3(1.0));\n"
    "    if (u_tone == 0 || (active_grade && u_tone != 1))\n"
    "        x = x * (2.51*x + 0.03) / (x * (2.43*x + 0.59) + 0.14);\n"
    "    else if (u_tone == 1)\n"
    "        x = agx(x);\n"
    "    if (active_grade) x = mix(linear, x, u_visual[2].x);\n"
    "    x = mix(1.055 * pow(x, vec3(1.0/2.4)) - 0.055, 12.92*x,\n"
    "            lessThanEqual(x, vec3(0.0031308)));\n"
    "    float phase = dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715));\n"
    "    float noise = fract(52.9829189 * fract(phase)) - 0.5;\n"
    "    if (active_grade) x = grade(x, noise);\n"
    "    f_color = vec4(x + noise * (0.98 / 255.0), 1.0);\n"
    "}\n";

_Static_assert(RENDER_TONE_ACES == 0 && RENDER_TONE_AGX == 1, "GLSL tone selectors");

/* A plan names the required outputs without allocating or discarding any attachments. */
typedef struct {
    int32_t width_px;
    int32_t height_px;
    bool floating;
} render_request_t;

/* The source is always the preceding result unless the caller selected the original
 * display image. The destination is NULL only for the final full-size draw. */
typedef struct {
    const render_post_t *program;
    uint32_t source;
    const render_target_t *target;
} render_link_t;

/* Final linear texture, caller framebuffer and view used to project the light. */
typedef struct {
    GLuint source;
    GLuint destination;
    size_t stage_count;
    mat4_t view_projection;
} render_display_t;

/* Keep the previous float scene available if both replacement formats fail. */
static render_status_t render_post_prepare_scene(renderer_t *renderer, const render_pass_t *pass);

/* Collect scaled requests in downsample then reconstruction order. */
static void render_collect_bloom(render_request_t *requests, size_t count,
                                  const render_pass_t *pass);

/* Combine a single level with the next higher resolution. */
static GLuint render_upscale_level(renderer_t *renderer, GLuint source, size_t index,
                                    float strength);

/* Select the explicit game stage or the implicit full-resolution post stage. */
static render_stage_t render_choose_stage(const render_pass_t *pass, size_t index);

/* Count the optional legacy final effect with the ordered display stages. */
static size_t render_count_stages(const render_pass_t *pass);

/* Build bloom programs lazily on the first requested float-capable draw. */
static render_status_t render_prepare_bloom(renderer_t *renderer);

/* True only for an opt-in presentation with the diagnostic override off. */
static bool render_meter_enabled(const render_pass_t *pass);

/* Provide the metering program and its two small colour targets on first use. */
static render_status_t render_prepare_meter(renderer_t *renderer, const render_pass_t *pass);

/* Return seconds since this view was metered, or RENDER_METER_CUT for a new history. */
static float render_meter_interval(const render_meter_t *meter, const render_pass_t *pass);

/* Update the correction texture. Leave unit DETAIL bound to the result for display. */
static void render_draw_meter(renderer_t *renderer, const render_pass_t *pass);

/* Prepare all intermediate targets before drawing into the scene. */
static render_status_t render_prepare_targets(renderer_t *renderer, const render_pass_t *pass);

/* Describe a scaled output, rounding each dimension up to at least one pixel. */
static render_request_t render_plan_target(const render_pass_t *pass, uint32_t divisor,
                                           bool floating);

/* Reserve every reusable output before fitting replacements for the remaining requests. */
static render_status_t render_fit_pool(renderer_t *renderer, const render_pass_t *pass,
                                       const render_request_t *requests, size_t count);

/* Exchange two target records without reallocating their attachments. */
static void render_swap_targets(renderer_t *renderer, size_t left, size_t right);

/* True when the existing target can serve this output without allocation. */
static bool render_is_target_match(const render_target_t *target, render_request_t request);

/* Reserve an exact size/format match before any new allocations. */
static bool render_reserve_target(renderer_t *renderer, const bool *reserved, size_t slot,
                                  render_request_t request);

/* Fit a single missing scaled output. Report attachment failures as RENDER_ERR_GL. */
static render_status_t render_fit_output(renderer_t *renderer, const render_pass_t *pass,
                                          size_t slot, render_request_t request);

/* On a format change, keep the old attachment if the unused tail has room. */
static void render_preserve_target(renderer_t *renderer, size_t slot, size_t count, bool floating);

/* Count only allocated GL names, including partial allocations on a failed resize. */
static size_t render_count_objects(const render_target_t *target);

/* Retire every attachment of an allocated or partial framebuffer. */
static void render_target_deinit(renderer_t *renderer, render_target_t *target);

/* Reuse a complete target or replace it only after its new attachments validate. */
static render_status_t render_post_fit(renderer_t *renderer, render_target_t *target,
                                         const render_pass_t *pass, bool floating);

/* Create a linear or display attachment. Only the scene needs a depth buffer. */
static render_status_t render_post_allocate(renderer_t *renderer, render_target_t *target,
                                            const render_pass_t *pass, bool scene);

/* One non-overlapping asynchronous query per group, only in stage timing mode. */
static bool render_begin_group(renderer_t *renderer, perf_post_group_t group);

/* Reconstruct the linear scene from the five levels into the last bloom target. */
static GLuint render_draw_bloom(renderer_t *renderer, float strength);

/* Submit the timed output group with a borrowed valid renderer/pass. Cannot fail. */
static void render_draw_output(renderer_t *renderer, const render_pass_t *pass,
                               render_display_t display, size_t next);

/* Map linear colour for a borrowed renderer with a valid pass. Cannot fail. */
static void render_draw_display(renderer_t *renderer, const render_pass_t *pass,
                                render_display_t display);

/* Set the optional final grade for a borrowed valid pass. Cannot fail. */
static void render_bind_visual(int32_t location, const render_pass_t *pass, mat4_t clip);

/* Return homogeneous screen coordinates (x, y, w) toward the sun. Pure. */
static vec3_t render_project_sun(mat4_t clip, vec3_t incoming);

/* Submit game effects in order, starting after the active bloom targets. */
static void render_draw_stages(renderer_t *renderer, const render_pass_t *pass,
                               GLuint destination, size_t next);

/* Submit one data-defined display-space draw, setting the optional game uniforms. */
static void render_draw_link(renderer_t *renderer, const render_pass_t *pass,
                             render_link_t link, GLuint destination);

/* Bind a target and its viewport for a fullscreen draw. */
static void render_bind_destination(const render_target_t *target);

/* Draw the currently bound fullscreen program, sampling one colour texture. */
static void render_post_draw_triangle(renderer_t *renderer, const render_post_t *post,
                                      GLuint texture);

render_status_t render_output_init(renderer_t *renderer)
{
    if (renderer == NULL)
        return RENDER_ERR_ARG;
    render_post_t *output = &renderer->output;
    render_status_t status = render_post_init(output, RENDER_OUTPUT_FRAGMENT);
    if (status != RENDER_OK)
        return status;
    glGetIntegerv(GL_MAX_SAMPLES, &renderer->max_samples);
    renderer->output_exposure = shader_uniform(output->shader, "u_exposure");
    renderer->output_tone = shader_uniform(output->shader, "u_tone");
    renderer->output_visual = shader_uniform(output->shader, "u_visual[0]");
    renderer->meter.output_sampler = shader_uniform(output->shader, "u_meter");
#ifdef __EMSCRIPTEN__
    renderer->float_supported = emscripten_webgl_enable_extension(
        emscripten_webgl_get_current_context(), "EXT_color_buffer_float");
#else
    renderer->float_supported = true;
#endif
    return RENDER_OK;
}

render_status_t render_post_init(render_post_t *post, const char *fragment)
{
    if (post == NULL || fragment == NULL)
        return RENDER_ERR_ARG;
    *post = (render_post_t){0};
    shader_status_t status = shader_build(&post->shader, RENDER_POST_VERTEX, fragment);
    if (status != SHADER_OK)
        return RENDER_ERR_SHADER;
    post->scene_sampler = shader_uniform(post->shader, "u_scene");
    post->resolution = shader_uniform(post->shader, "u_resolution");
    post->time = shader_uniform(post->shader, "u_time");
    return RENDER_OK;
}

bool render_post_is_live(const render_post_t *post)
{
    return post != NULL && post->shader.program != 0;
}

void render_post_deinit(render_post_t *post)
{
    if (post != NULL)
        shader_deinit(&post->shader);
}

render_status_t render_target_begin(renderer_t *renderer, int32_t *out_destination,
                                    const render_pass_t *pass, bool present)
{
    assert(renderer != NULL && out_destination != NULL && pass != NULL);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, out_destination);
    render_status_t status = render_post_prepare_scene(renderer, pass);
    if (status == RENDER_OK && present)
        status = render_prepare_meter(renderer, pass);
    if (status == RENDER_OK && pass->fxaa)
        status = render_fxaa_prepare(renderer);
    if (status == RENDER_OK)
        status = render_prepare_targets(renderer, pass);
    if (status == RENDER_OK)
        status = render_aa_begin(renderer, pass);
    if (status != RENDER_OK) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)*out_destination);
        return status;
    }
    return RENDER_OK;
}

void render_post_present(renderer_t *renderer, const render_pass_t *pass,
                         int32_t destination, mat4_t view_projection)
{
    assert(renderer != NULL && pass != NULL && renderer->scene_target.color != 0);
    render_aa_resolve(renderer);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    /* Every fullscreen draw uses gl_VertexID. A core context still needs one live VAO. */
    glBindVertexArray(renderer->line_vao);
    renderer->stats.stages_requested = pass->measure_stages;
    render_display_t display = {
        .source = renderer->scene_target.color,
        .destination = (GLuint)destination,
        .stage_count = render_count_stages(pass),
        .view_projection = view_projection
    };
    size_t next = 0;
    /* Only a complete bloom pyramid puts float targets first in the active chain. */
    renderer->stats.bloom_active = renderer->pool_used && renderer->pool[0].floating;
    if (renderer->stats.bloom_active) {
        display.source = render_draw_bloom(renderer, pass->env.bloom_strength);
        next = RENDER_BLOOM_STAGES;
    }

    render_draw_output(renderer, pass, display, next);
    if (display.stage_count > 0) {
        render_draw_stages(renderer, pass, display.destination, next);
    }
    render_bind_texture(renderer, GL_TEXTURE_2D, 0);
    glBindVertexArray(0);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
}

void render_output_deinit(renderer_t *renderer)
{
    assert(renderer != NULL);
    for (size_t i = 0; i < PERF_POST_GROUPS; i++)
        render_timer_deinit(&renderer->stage_timers[i]);
    for (size_t i = 0; i < RENDER_POOL_TARGETS; i++)
        render_target_deinit(renderer, &renderer->pool[i]);
    render_aa_deinit(renderer);
    render_target_deinit(renderer, &renderer->post_target);
    render_target_deinit(renderer, &renderer->scene_target);
    render_target_deinit(renderer, &renderer->meter.previous);
    render_target_deinit(renderer, &renderer->meter.next);
    render_post_deinit(&renderer->meter.program);
    renderer->meter.valid = false;
    render_post_deinit(&renderer->downsample);
    render_post_deinit(&renderer->upsample);
    render_post_deinit(&renderer->output);
    renderer->pool_used = 0;
    assert(renderer->target_objects == 0);
}

static render_status_t render_post_prepare_scene(renderer_t *renderer, const render_pass_t *pass)
{
    assert(renderer != NULL && pass != NULL);
    bool floating = renderer->float_supported && !pass->force_rgba8;
    render_target_t *scene = &renderer->scene_target;
    render_status_t status = render_post_fit(renderer, scene, pass, floating);
    if (floating && status != RENDER_OK) {
        status = render_post_fit(renderer, scene, pass, false);
        /* If both replacements fail, the old float target is still usable. */
        if (status == RENDER_OK)
            renderer->float_supported = false;
    }
    if (status == RENDER_OK && !scene->floating && !renderer->fallback_logged) {
        fprintf(stderr, "Using RGBA8 scene colour (%s)\n",
                pass->force_rgba8 ? "forced" : "RGBA16F unavailable");
        renderer->fallback_logged = true;
    }
    return status;
}

static render_status_t render_post_fit(renderer_t *renderer, render_target_t *target,
                                         const render_pass_t *pass, bool floating)
{
    assert(renderer != NULL && target != NULL && pass != NULL);
    if (render_is_target_match(target, render_plan_target(pass, 1, floating)))
        return RENDER_OK;
    bool scene = target == &renderer->scene_target;
    render_target_t replacement = {.floating = floating};
    render_status_t status = render_post_allocate(renderer, &replacement, pass, scene);
    if (status != RENDER_OK) {
        render_target_deinit(renderer, &replacement);
        return status;
    }
    render_target_deinit(renderer, target);
    *target = replacement;
    if (scene)
        renderer->meter.valid = false;
    return RENDER_OK;
}

static bool render_meter_enabled(const render_pass_t *pass)
{
    assert(pass);
    return pass->visual && pass->visual->adaptation > 0 && !pass->visual->false_color;
}

static render_status_t render_prepare_meter(renderer_t *renderer, const render_pass_t *pass)
{
    assert(renderer && pass);
    render_meter_t *meter = &renderer->meter;
    if (!render_meter_enabled(pass)) {
        meter->valid = false;
        return RENDER_OK;
    }
    if (!render_post_is_live(&meter->program)) {
        render_status_t status = render_post_init(&meter->program, RENDER_METER_FRAGMENT);
        if (status != RENDER_OK)
            return status;
        meter->previous_sampler = shader_uniform(meter->program.shader, "u_previous");
        meter->elapsed = shader_uniform(meter->program.shader, "u_elapsed");
    }
    const render_pass_t pixel = {.width_px = 1, .height_px = 1};
    render_status_t status = render_post_fit(renderer, &meter->previous, &pixel, false);
    if (status != RENDER_OK)
        return status;
    return render_post_fit(renderer, &meter->next, &pixel, false);
}

static float render_meter_interval(const render_meter_t *meter, const render_pass_t *pass)
{
    assert(meter && pass && pass->camera);
    nn_ref_t camera = pass->camera->node;
    if (!meter->valid || pass->time_s == 0 || meter->scene_id != (uintptr_t)pass->scene ||
        meter->camera.slot != camera.slot || meter->camera.generation != camera.generation)
        return RENDER_METER_CUT;
    double dt = (double)pass->time_s - meter->time_s;
    return dt < 0 || dt > RENDER_METER_MAX_GAP_S ? RENDER_METER_CUT : (float)dt;
}

static void render_draw_meter(renderer_t *renderer, const render_pass_t *pass)
{
    assert(renderer && render_meter_enabled(pass));
    render_meter_t *meter = &renderer->meter;
    float dt = render_meter_interval(meter, pass);
    render_bind_destination(&meter->next);
    render_bind_program(renderer, meter->program.shader);
    glUniform1f(meter->elapsed, dt);
    glUniform1i(meter->previous_sampler, RENDER_UNIT_DETAIL);
    glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_DETAIL);
    render_bind_texture(renderer, GL_TEXTURE_2D, meter->previous.color);
    render_post_draw_triangle(renderer, &meter->program, renderer->scene_target.color);

    render_target_t saved = meter->previous;
    meter->previous = meter->next;
    meter->next = saved;
    meter->scene_id = (uintptr_t)pass->scene;
    meter->camera = pass->camera->node;
    meter->time_s = pass->time_s;
    meter->valid = true;
    glViewport(0, 0, pass->width_px, pass->height_px);
    glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_DETAIL);
    render_bind_texture(renderer, GL_TEXTURE_2D, meter->previous.color);
}

static render_status_t render_prepare_bloom(renderer_t *renderer)
{
    assert(renderer != NULL);
    if (render_post_is_live(&renderer->upsample))
        return RENDER_OK;
    render_status_t status = render_post_init(&renderer->downsample, GLSL_BLOOM_DOWN);
    if (status != RENDER_OK)
        return status;
    status = render_post_init(&renderer->upsample, GLSL_BLOOM_UP);
    if (status != RENDER_OK) {
        render_post_deinit(&renderer->downsample);
        return status;
    }
    shader_t up = renderer->upsample.shader;
    renderer->first_level = shader_uniform(renderer->downsample.shader, "u_first");
    renderer->detail_sampler = shader_uniform(up, "u_detail");
    renderer->blend_weight = shader_uniform(up, "u_weight");
    return RENDER_OK;
}

static render_status_t render_prepare_targets(renderer_t *renderer, const render_pass_t *pass)
{
    assert(renderer != NULL && pass != NULL);
    assert(pass->stage_count <= RENDER_GAME_STAGES);
    renderer->pool_used = 0;
    render_request_t requests[RENDER_POOL_TARGETS] = {0};
    size_t count = 0;
    render_status_t status = RENDER_OK;
    if (pass->env.bloom_strength > 0 && renderer->scene_target.floating) {
        status = render_prepare_bloom(renderer);
        if (status != RENDER_OK)
            return status;
        count = RENDER_BLOOM_STAGES;
        render_collect_bloom(requests, count, pass);
    }
    bool game = render_count_stages(pass) != 0;
    if (game || pass->fxaa) {
        status = render_post_fit(renderer, &renderer->post_target, pass, false);
        if (status != RENDER_OK)
            return status;
    }
    if (game && pass->fxaa)
        requests[count++] = render_plan_target(pass, 1, false);
    const render_stage_t *stages = pass->stages;
    for (size_t i = 0; i < pass->stage_count; i++) {
        if (i + 1 < pass->stage_count || pass->post != NULL)
            requests[count++] = render_plan_target(pass, stages[i].divisor, false);
    }
    return render_fit_pool(renderer, pass, requests, count);
}

static void render_collect_bloom(render_request_t *requests, size_t count,
                                  const render_pass_t *pass)
{
    assert(requests != NULL && pass != NULL && count == RENDER_BLOOM_STAGES);
    for (size_t i = 0; i < count; ++i) {
        size_t level = i < RENDER_BLOOM_LEVELS ? i + 1 : count - i - 1;
        requests[i] = render_plan_target(pass, 1u << level, true);
    }
}

static render_request_t render_plan_target(const render_pass_t *pass, uint32_t divisor,
                                           bool floating)
{
    assert(pass != NULL && divisor > 0);
    return (render_request_t){
        .width_px = 1 + (pass->width_px - 1) / (int32_t)divisor,
        .height_px = 1 + (pass->height_px - 1) / (int32_t)divisor,
        .floating = floating
    };
}

static render_status_t render_fit_pool(renderer_t *renderer, const render_pass_t *pass,
                                       const render_request_t *requests, size_t count)
{
    assert(renderer != NULL && requests != NULL && pass != NULL);
    assert(count <= RENDER_POOL_TARGETS);
    bool reserved[RENDER_POOL_TARGETS] = {false};
    for (size_t i = 0; i < count; i++)
        reserved[i] = render_reserve_target(renderer, reserved, i, requests[i]);

    size_t skip = 0;
    for (size_t i = 0; i < count; i++) {
        if (reserved[i] || (skip && requests[i].floating))
            continue;
        render_preserve_target(renderer, i, count, requests[i].floating);
        render_status_t status = render_fit_output(renderer, pass, i, requests[i]);
        if (status != RENDER_OK && !requests[i].floating)
            return status;
        if (status != RENDER_OK)
            skip = RENDER_BLOOM_STAGES;
    }
    /* An incomplete optional pyramid leaves the HDR scene and game stages usable. */
    if (skip) {
        for (size_t i = skip; i < count; i++)
            render_swap_targets(renderer, i - skip, i);
    }
    renderer->pool_used = count - skip;
    return RENDER_OK;
}

static void render_swap_targets(renderer_t *renderer, size_t left, size_t right)
{
    assert(renderer != NULL && left < RENDER_POOL_TARGETS && right < RENDER_POOL_TARGETS);
    render_target_t target = renderer->pool[left];
    renderer->pool[left] = renderer->pool[right];
    renderer->pool[right] = target;
}

static bool render_is_target_match(const render_target_t *target, render_request_t request)
{
    assert(target != NULL && request.width_px > 0 && request.height_px > 0);
    return target->width_px == request.width_px && target->height_px == request.height_px &&
           target->floating == request.floating;
}

static bool render_reserve_target(renderer_t *renderer, const bool *reserved, size_t slot,
                                  render_request_t request)
{
    assert(renderer != NULL && reserved != NULL && slot < RENDER_POOL_TARGETS);
    assert(!reserved[slot]);
    /* A stable chain already owns the right output in every slot. */
    if (render_is_target_match(&renderer->pool[slot], request))
        return true;
    for (size_t i = 0; i < RENDER_POOL_TARGETS; i++) {
        if (reserved[i] || !render_is_target_match(&renderer->pool[i], request))
            continue;
        render_swap_targets(renderer, slot, i);
        return true;
    }
    return false;
}

static render_status_t render_fit_output(renderer_t *renderer, const render_pass_t *pass,
                                          size_t slot, render_request_t request)
{
    assert(renderer != NULL && pass != NULL && slot < RENDER_POOL_TARGETS);
    render_pass_t size = *pass;
    size.width_px = request.width_px;
    size.height_px = request.height_px;
    return render_post_fit(renderer, &renderer->pool[slot], &size, request.floating);
}

static void render_preserve_target(renderer_t *renderer, size_t slot, size_t count, bool floating)
{
    assert(renderer != NULL && slot < count && count <= RENDER_POOL_TARGETS);
    const render_target_t *old = &renderer->pool[slot];
    if (!old->framebuffer || old->floating == floating)
        return;
    for (size_t i = count; i < RENDER_POOL_TARGETS; i++) {
        if (!renderer->pool[i].framebuffer) {
            render_swap_targets(renderer, slot, i);
            return;
        }
    }
}

static bool render_begin_group(renderer_t *renderer, perf_post_group_t group)
{
    assert(renderer != NULL && group < PERF_POST_GROUPS);
    return renderer->stats.stages_requested &&
           render_measure_begin(renderer, &renderer->stage_timers[group],
                                &renderer->stats.stages[group]);
}

static void render_bind_destination(const render_target_t *target)
{
    assert(target != NULL && target->framebuffer != 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target->framebuffer);
    glViewport(0, 0, target->width_px, target->height_px);
}

static GLuint render_draw_bloom(renderer_t *renderer, float strength)
{
    assert(renderer != NULL && renderer->pool_used >= RENDER_BLOOM_STAGES);
    assert(strength > 0 && strength <= 1);
    bool timing = render_begin_group(renderer, PERF_BLOOM);
    GLuint source = renderer->scene_target.color;
    render_bind_program(renderer, renderer->downsample.shader);
    for (size_t i = 0; i < RENDER_BLOOM_LEVELS; i++) {
        render_bind_destination(&renderer->pool[i]);
        glUniform1i(renderer->first_level, i == 0);
        render_post_draw_triangle(renderer, &renderer->downsample, source);
        source = renderer->pool[i].color;
    }
    render_bind_program(renderer, renderer->upsample.shader);
    glUniform1i(renderer->detail_sampler, RENDER_UNIT_DETAIL);
    for (size_t i = RENDER_BLOOM_LEVELS; i < RENDER_BLOOM_STAGES; i++)
        source = render_upscale_level(renderer, source, i, strength);
    glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_DETAIL);
    render_bind_texture(renderer, GL_TEXTURE_2D, 0);
    if (timing)
        render_timer_end(&renderer->stage_timers[PERF_BLOOM]);
    return source;
}

static GLuint render_upscale_level(renderer_t *renderer, GLuint source, size_t index,
                                    float strength)
{
    assert(renderer != NULL && source != 0);
    assert(index >= RENDER_BLOOM_LEVELS && index < RENDER_BLOOM_STAGES);
    size_t level = RENDER_BLOOM_STAGES - index - 1;
    GLuint detail = level ? renderer->pool[level - 1].color : renderer->scene_target.color;
    /* Mean of levels seen so far. The last pass mixes into the original HDR scene. */
    float levels = (float)(RENDER_BLOOM_LEVELS - level);
    glUniform1f(renderer->blend_weight, level ? levels / (levels + 1) : strength);
    render_bind_destination(&renderer->pool[index]);
    glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_DETAIL);
    render_bind_texture(renderer, GL_TEXTURE_2D, detail);
    render_post_draw_triangle(renderer, &renderer->upsample, source);
    return renderer->pool[index].color;
}

static void render_draw_link(renderer_t *renderer, const render_pass_t *pass,
                             render_link_t link, GLuint destination)
{
    assert(renderer != NULL && pass != NULL);
    assert(link.program != NULL);
    int32_t width = pass->width_px;
    int32_t height = pass->height_px;
    const render_target_t *target = link.target;
    if (target != NULL) {
        width = target->width_px;
        height = target->height_px;
        destination = target->framebuffer;
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, destination);
    glViewport(0, 0, width, height);
    const render_post_t *program = link.program;
    render_bind_program(renderer, program->shader);
    if (program->resolution >= 0)
        glUniform2f(program->resolution, (float)width, (float)height);
    if (program->time >= 0)
        glUniform1f(program->time, pass->time_s);
    render_post_draw_triangle(renderer, link.program, link.source);
}

static void render_draw_output(renderer_t *renderer, const render_pass_t *pass,
                               render_display_t display, size_t next)
{
    assert(renderer != NULL && pass != NULL);
    assert(next <= RENDER_BLOOM_STAGES);
    bool timing = render_begin_group(renderer, PERF_OUTPUT);
    render_draw_display(renderer, pass, display);
    if (pass->fxaa) {
        render_link_t filter = {
            .program = &renderer->fxaa,
            .source = renderer->post_target.color,
            .target = display.stage_count ? &renderer->pool[next] : NULL
        };
        render_draw_link(renderer, pass, filter, display.destination);
    }
    if (timing) {
        render_timer_end(&renderer->stage_timers[PERF_OUTPUT]);
    }
}

static void render_draw_display(renderer_t *renderer, const render_pass_t *pass,
                                render_display_t display)
{
    assert(renderer != NULL && pass != NULL);
    assert(display.source != 0);
    bool intermediate = pass->fxaa || display.stage_count != 0;
    GLuint target = intermediate ? renderer->post_target.framebuffer : display.destination;
    bool adapt = render_meter_enabled(pass);
    if (adapt)
        render_draw_meter(renderer, pass);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target);
    render_bind_program(renderer, renderer->output.shader);
    glUniform1i(renderer->meter.output_sampler, adapt ? RENDER_UNIT_DETAIL : RENDER_UNIT_SCENE);
    glUniform1f(renderer->output_exposure, pass->env.exposure);
    glUniform1i(renderer->output_tone, (GLint)pass->env.tone);
    render_bind_visual(renderer->output_visual, pass, display.view_projection);
    render_post_draw_triangle(renderer, &renderer->output, display.source);
    if (adapt) {
        glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_DETAIL);
        render_bind_texture(renderer, GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_SCENE);
    }
}

static void render_bind_visual(int32_t location, const render_pass_t *pass, mat4_t clip)
{
    assert(pass != NULL);
    assert(location >= 0);
    const visual_settings_t *visual = pass->visual;
    if (visual == NULL) {
        /* Clear the enable flag even after a graded frame used this program. */
        glUniform4f(location, 0, 0, 0, 0);
        return;
    }
    vec3_t sun = render_project_sun(clip, pass->env.light_dir);
    vec3_t power = vec_scale(pass->env.sun_color, pass->env.sun_intensity);
    float peak = fmaxf(power.x, fmaxf(power.y, power.z));
    const float controls[] = {
        1, visual->exposure, visual->temperature, visual->tint,
        visual->highlights, visual->shadows, visual->contrast, visual->saturation,
        visual->filmic, visual->sharpen, visual->halation, visual->aberration,
        visual->grain, visual->vignette, visual->glare, visual->shafts,
        sun.x, sun.y, sun.z, peak,
        visual->shoulder, visual->false_color ? 1 : 0, visual->adaptation, visual->diffusion
    };
    _Static_assert(sizeof(controls) == RENDER_VISUAL_FLOATS * sizeof(float), "grade layout");
    glUniform4fv(location, RENDER_VISUAL_ROWS, controls);
}

static vec3_t render_project_sun(mat4_t clip, vec3_t incoming)
{
    vec3_t toward = vec_scale(vec_normalize(incoming), -1);
    vec3_t projected = mat_mul_dir(clip, toward);
    vec3_t weight = vec_make(clip.m[RENDER_WEIGHT_X], clip.m[RENDER_WEIGHT_Y],
                             clip.m[RENDER_WEIGHT_Z]);
    return vec_make(projected.x, projected.y, vec_dot(weight, toward));
}

static void render_draw_stages(renderer_t *renderer, const render_pass_t *pass,
                               GLuint destination, size_t next)
{
    assert(renderer != NULL && pass != NULL && next <= renderer->pool_used);
    bool timing = render_begin_group(renderer, PERF_EFFECTS);
    size_t count = render_count_stages(pass);
    GLuint display = renderer->post_target.color;
    if (pass->fxaa) {
        assert(next < renderer->pool_used);
        display = renderer->pool[next].color;
        next++;
    }
    GLuint previous = display;
    for (size_t i = 0; i < count; i++) {
        render_stage_t stage = render_choose_stage(pass, i);
        render_link_t link = {
            .program = stage.program,
            .source = stage.input == RENDER_DISPLAY ? display : previous,
            .target = i + 1 == count ? NULL : &renderer->pool[next + i]
        };
        render_draw_link(renderer, pass, link, destination);
        if (link.target != NULL)
            previous = link.target->color;
    }
    if (timing)
        render_timer_end(&renderer->stage_timers[PERF_EFFECTS]);
    assert(next + count == renderer->pool_used + 1);
}

static render_stage_t render_choose_stage(const render_pass_t *pass, size_t index)
{
    assert(pass != NULL && index < render_count_stages(pass));
    if (index < pass->stage_count) {
        const render_stage_t *stages = pass->stages;
        return stages[index];
    }
    return (render_stage_t){.program = pass->post, .input = RENDER_PREVIOUS, .divisor = 1};
}

static size_t render_count_stages(const render_pass_t *pass)
{
    assert(pass != NULL);
    return pass->stage_count + (pass->post != NULL);
}

static void render_post_draw_triangle(renderer_t *renderer, const render_post_t *post,
                                      GLuint texture)
{
    assert(renderer != NULL && post != NULL && texture != 0);
    glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_SCENE);
    render_bind_texture(renderer, GL_TEXTURE_2D, texture);
    glUniform1i(post->scene_sampler, RENDER_UNIT_SCENE);
    glDrawArrays(GL_TRIANGLES, 0, RENDER_POST_TRIANGLE_VERTICES);
    renderer->stats.draw_calls++;
    renderer->stats.triangles++;
}

static size_t render_count_objects(const render_target_t *target)
{
    assert(target != NULL);
    size_t names = target->framebuffer != 0;
    names += target->color != 0;
    names += target->depth != 0;
    return names;
}

static void render_target_deinit(renderer_t *renderer, render_target_t *target)
{
    assert(renderer != NULL && target != NULL);
    size_t owned = render_count_objects(target);
    assert(renderer->target_objects >= owned);
    renderer->target_objects -= owned;
    glDeleteFramebuffers(1, &target->framebuffer);
    glDeleteRenderbuffers(1, &target->depth);
    glDeleteTextures(1, &target->color);
    *target = (render_target_t){0};
}

static render_status_t render_post_allocate(renderer_t *renderer, render_target_t *target,
                                            const render_pass_t *pass, bool scene)
{
    assert(renderer != NULL && pass != NULL);
    int32_t width = pass->width_px;
    int32_t height = pass->height_px;
    assert(target != NULL && !target->framebuffer && !target->color && !target->depth);
    glGenFramebuffers(1, &target->framebuffer);
    glGenTextures(1, &target->color);
    if (scene)
        glGenRenderbuffers(1, &target->depth);
    renderer->target_objects += render_count_objects(target);
    if (target->framebuffer == 0 || target->color == 0 || (scene && target->depth == 0))
        return RENDER_ERR_GL;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target->framebuffer);
    render_bind_texture(renderer, GL_TEXTURE_2D, target->color);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    GLint format = target->floating ? GL_RGBA16F : GL_RGBA8;
    GLenum type = target->floating ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE;
    glTexImage2D(GL_TEXTURE_2D, 0, format, width, height, 0, GL_RGBA, type, NULL);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           target->color, 0);
    if (scene) {
        glBindRenderbuffer(GL_RENDERBUFFER, target->depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
        glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER,
                                  target->depth);
    }
    if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        return RENDER_ERR_GL;
    target->width_px = width;
    target->height_px = height;
    return RENDER_OK;
}
