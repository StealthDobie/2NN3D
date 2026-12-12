/* render_post.c: maps linear scene light to display space before an optional game effect. */

#include <assert.h>
#include <stdio.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/html5_webgl.h>
#endif

#include "gl.h"
#include "glsl.h"
#include "render_post.h"
#include "render_aa.h"
#include "render_metrics.h"
#include "render_units.h"

enum {
    RENDER_POST_TRIANGLE_VERTICES = 3,
    RENDER_DETAIL_UNIT = 1,
    RENDER_BLOOM_STAGES = 2 * RENDER_BLOOM_LEVELS
};

/* The source is always the preceding result unless the caller selected the original
 * display image. The destination is NULL only for the final full-size draw. */
typedef struct {
    const render_post_t *program;
    uint32_t source;
    const render_target_t *target;
} render_link_t;

/* The oversized triangle covers the viewport without an internal diagonal. */
static const char RENDER_POST_VERTEX[] =
    "out vec2 v_uv;\n"
    "void main() {\n"
    "    const vec2 uv[3] = vec2[3](vec2(0,0), vec2(2,0), vec2(0,2));\n"
    "    v_uv = uv[gl_VertexID];\n"
    "    gl_Position = vec4(v_uv * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

/* Narkowicz ACES fit and the minimal AgX approximation by Benjamin Wrensch.
 * AgX returns linear values so both operators share the same sRGB transfer.
 * Interleaved gradient noise is deterministic, with amplitude below half a code. */
static const char RENDER_OUTPUT_FRAGMENT[] =
    "in vec2 v_uv;\n"
    "uniform highp sampler2D u_scene;\n"
    "uniform float u_exposure;\n"
    "uniform int u_tone;\n"
    "out vec4 f_color;\n"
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
    "    vec3 x = clamp(texture(u_scene, v_uv).rgb * u_exposure, 0.0, 65504.0);\n"
    "    if (u_tone == 0)\n"
    "        x = x * (2.51*x + 0.03) / (x * (2.43*x + 0.59) + 0.14);\n"
    "    else if (u_tone == 1)\n"
    "        x = agx(x);\n"
    "    x = mix(1.055 * pow(x, vec3(1.0/2.4)) - 0.055, 12.92*x,\n"
    "            lessThanEqual(x, vec3(0.0031308)));\n"
    "    float phase = dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715));\n"
    "    float noise = fract(52.9829189 * fract(phase)) - 0.5;\n"
    "    f_color = vec4(x + noise * (0.98 / 255.0), 1.0);\n"
    "}\n";

_Static_assert(RENDER_TONE_ACES == 0 && RENDER_TONE_AGX == 1, "GLSL tone selectors");

/* Build bloom programs lazily on the first requested float-capable draw. */
static render_status_t render_bloom_init(renderer_t *renderer);

/* Prepare all intermediate targets before drawing into the scene. */
static render_status_t render_prepare(renderer_t *renderer, const render_pass_t *pass);

/* Acquire a matching unused texture by size and format, or fit a replacement at this slot. */
static render_status_t render_pool_take(renderer_t *renderer, const render_pass_t *pass,
                                        unsigned divisor, bool floating);

/* Count only allocated GL names, including partial allocations on a failed resize. */
static size_t render_target_objects(const render_target_t *target);

/* Retire every attachment of an allocated or partial framebuffer. */
static void render_target_deinit(renderer_t *renderer, render_target_t *target);

/* Reuse a complete target or replace it only after its new attachments validate. */
static render_status_t render_target_fit(renderer_t *renderer, render_target_t *target,
                                         const render_pass_t *pass, bool scene, bool floating);

/* Create a linear or display attachment. Only the scene needs a depth buffer. */
static render_status_t render_post_allocate(renderer_t *renderer, render_target_t *target,
                                            const render_pass_t *pass, bool scene);

/* One non-overlapping asynchronous query per group, only in stage timing mode. */
static bool render_group_begin(renderer_t *renderer, perf_post_group_t group);

/* Reconstruct the linear scene from the five levels into the last bloom target. */
static GLuint render_bloom(renderer_t *renderer, float strength);

/* Submit one data-defined display-space draw, setting the optional game uniforms. */
static void render_game_link(renderer_t *renderer, const render_pass_t *pass,
                             render_link_t link, GLuint destination);

/* Bind a target and its viewport for a fullscreen draw. */
static void render_destination(const render_target_t *target);

/* Draw the currently bound fullscreen program, sampling one colour texture. */
static void render_triangle(renderer_t *renderer, const render_post_t *post, GLuint texture);

render_status_t render_output_init(renderer_t *renderer)
{
    render_post_t *output = &renderer->output;
    render_status_t status = render_post_init(output, RENDER_OUTPUT_FRAGMENT);
    if (status != RENDER_OK)
        return status;
    glGetIntegerv(GL_MAX_SAMPLES, &renderer->max_samples);
    renderer->output_exposure = shader_uniform(output->shader, "u_exposure");
    renderer->output_tone = shader_uniform(output->shader, "u_tone");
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
                                    const render_pass_t *pass)
{
    assert(renderer != NULL && out_destination != NULL && pass != NULL);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, out_destination);
    bool floating = renderer->float_supported && !pass->force_rgba8;
    render_target_t *scene = &renderer->scene_target;
    render_status_t status = render_target_fit(renderer, scene, pass, true, floating);
    if (floating && status != RENDER_OK) {
        renderer->float_supported = false;
        status = render_target_fit(renderer, scene, pass, true, false);
    }
    if (status == RENDER_OK && !scene->floating && !renderer->fallback_logged) {
        fprintf(stderr, "Using RGBA8 scene colour (%s)\n",
                pass->force_rgba8 ? "forced" : "RGBA16F unavailable");
        renderer->fallback_logged = true;
    }
    if (status == RENDER_OK)
        status = render_prepare(renderer, pass);
    if (status == RENDER_OK)
        status = render_aa_begin(renderer, pass);
    if (status != RENDER_OK) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)*out_destination);
        return status;
    }
    return RENDER_OK;
}

static render_status_t render_target_fit(renderer_t *renderer, render_target_t *target,
                                         const render_pass_t *pass, bool scene, bool floating)
{
    if (target->width_px == pass->width_px && target->height_px == pass->height_px &&
        target->floating == floating)
        return RENDER_OK;
    render_target_t replacement = {.floating = floating};
    render_status_t status = render_post_allocate(renderer, &replacement, pass, scene);
    if (status != RENDER_OK) {
        render_target_deinit(renderer, &replacement);
        return status;
    }
    render_target_deinit(renderer, target);
    *target = replacement;
    return RENDER_OK;
}

static render_status_t render_bloom_init(renderer_t *renderer)
{
    if (render_post_is_live(&renderer->upsample))
        return RENDER_OK;
    if (render_post_init(&renderer->downsample, GLSL_BLOOM_DOWN) != RENDER_OK)
        return RENDER_ERR_SHADER;
    if (render_post_init(&renderer->upsample, GLSL_BLOOM_UP) != RENDER_OK) {
        render_post_deinit(&renderer->downsample);
        return RENDER_ERR_SHADER;
    }
    shader_t up = renderer->upsample.shader;
    renderer->first_level = shader_uniform(renderer->downsample.shader, "u_first");
    renderer->detail_sampler = shader_uniform(up, "u_detail");
    renderer->blend_weight = shader_uniform(up, "u_weight");
    return RENDER_OK;
}

static render_status_t render_prepare(renderer_t *renderer, const render_pass_t *pass)
{
    renderer->pool_used = 0;
    render_status_t status = RENDER_OK;
    if (pass->env.bloom_strength > 0 && renderer->scene_target.floating) {
        status = render_bloom_init(renderer);
        for (unsigned i = 0; i < RENDER_BLOOM_STAGES && status == RENDER_OK; i++) {
            unsigned level = i < RENDER_BLOOM_LEVELS ? i + 1 : RENDER_BLOOM_STAGES - i - 1;
            status = render_pool_take(renderer, pass, 1u << level, true);
        }
    }
    bool game = pass->post != NULL || pass->stage_count != 0;
    if (status == RENDER_OK && (game || pass->fxaa))
        status = render_target_fit(renderer, &renderer->post_target, pass, false, false);
    if (status == RENDER_OK && game && pass->fxaa)
        status = render_pool_take(renderer, pass, 1, false);
    for (size_t i = 0; i < pass->stage_count && status == RENDER_OK; i++) {
        if (i + 1 < pass->stage_count || pass->post != NULL)
            status = render_pool_take(renderer, pass, pass->stages[i].divisor, false);
    }
    return status;
}

static render_status_t render_pool_take(renderer_t *renderer, const render_pass_t *pass,
                                        unsigned divisor, bool floating)
{
    assert(renderer->pool_used < RENDER_POOL_TARGETS && divisor > 0);
    render_pass_t size = *pass;
    size.width_px = 1 + (pass->width_px - 1) / (int32_t)divisor;
    size.height_px = 1 + (pass->height_px - 1) / (int32_t)divisor;
    size_t index = renderer->pool_used;
    render_target_t *target = &renderer->pool[index];
    for (size_t i = index; i < RENDER_POOL_TARGETS; i++) {
        render_target_t *entry = &renderer->pool[i];
        if (entry->width_px == size.width_px && entry->height_px == size.height_px &&
            entry->floating == floating) {
            render_target_t swap = *target;
            *target = *entry;
            *entry = swap;
            break;
        }
    }
    render_status_t status = render_target_fit(renderer, target, &size, false, floating);
    if (status == RENDER_OK)
        renderer->pool_used++;
    return status;
}

static bool render_group_begin(renderer_t *renderer, perf_post_group_t group)
{
    return renderer->stats.stages_requested &&
           render_measure_begin(renderer, &renderer->stage_timers[group],
                                &renderer->stats.stages[group]);
}

static void render_destination(const render_target_t *target)
{
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target->framebuffer);
    glViewport(0, 0, target->width_px, target->height_px);
}

static GLuint render_bloom(renderer_t *renderer, float strength)
{
    GLuint source = renderer->scene_target.color;
    render_bind_program(renderer, renderer->downsample.shader);
    for (size_t i = 0; i < RENDER_BLOOM_LEVELS; i++) {
        render_destination(&renderer->pool[i]);
        glUniform1i(renderer->first_level, i == 0);
        render_triangle(renderer, &renderer->downsample, source);
        source = renderer->pool[i].color;
    }
    render_bind_program(renderer, renderer->upsample.shader);
    glUniform1i(renderer->detail_sampler, RENDER_DETAIL_UNIT);
    for (size_t i = RENDER_BLOOM_LEVELS; i < RENDER_BLOOM_STAGES; i++) {
        size_t level = RENDER_BLOOM_STAGES - i - 1;
        GLuint detail = level ? renderer->pool[level - 1].color : renderer->scene_target.color;
        /* Mean of all levels seen so far. The final pass mixes into the original HDR scene. */
        float levels = (float)(RENDER_BLOOM_LEVELS - level);
        glUniform1f(renderer->blend_weight, level ? levels / (levels + 1) : strength);
        render_destination(&renderer->pool[i]);
        glActiveTexture(GL_TEXTURE0 + RENDER_DETAIL_UNIT);
        render_bind_texture(renderer, GL_TEXTURE_2D, detail);
        render_triangle(renderer, &renderer->upsample, source);
        source = renderer->pool[i].color;
    }
    glActiveTexture(GL_TEXTURE0 + RENDER_DETAIL_UNIT);
    render_bind_texture(renderer, GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    return source;
}

static void render_game_link(renderer_t *renderer, const render_pass_t *pass,
                             render_link_t link, GLuint destination)
{
    int32_t width = pass->width_px, height = pass->height_px;
    if (link.target != NULL) {
        width = link.target->width_px;
        height = link.target->height_px;
        destination = link.target->framebuffer;
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, destination);
    glViewport(0, 0, width, height);
    render_bind_program(renderer, link.program->shader);
    if (link.program->resolution >= 0)
        glUniform2f(link.program->resolution, (float)width, (float)height);
    if (link.program->time >= 0)
        glUniform1f(link.program->time, pass->time_s);
    render_triangle(renderer, link.program, link.source);
}

void render_post_present(renderer_t *renderer, const render_pass_t *pass,
                         int32_t destination)
{
    assert(renderer != NULL && pass != NULL && renderer->scene_target.color != 0);
    render_aa_resolve(renderer);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    renderer->stats.stages_requested = pass->measure_stages;
    GLuint scene = renderer->scene_target.color;
    size_t next = 0;
    if (pass->env.bloom_strength > 0 && renderer->scene_target.floating) {
        bool timing = render_group_begin(renderer, PERF_BLOOM);
        scene = render_bloom(renderer, pass->env.bloom_strength);
        next = RENDER_BLOOM_STAGES;
        if (timing)
            render_timer_end(&renderer->stage_timers[PERF_BLOOM]);
    }

    size_t count = pass->stage_count + (pass->post != NULL);
    bool timing = render_group_begin(renderer, PERF_OUTPUT);
    GLuint target = count || pass->fxaa ? renderer->post_target.framebuffer : (GLuint)destination;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target);
    render_bind_program(renderer, renderer->output.shader);
    glUniform1f(renderer->output_exposure, pass->env.exposure);
    glUniform1i(renderer->output_tone, (GLint)pass->env.tone);
    render_triangle(renderer, &renderer->output, scene);
    GLuint display = renderer->post_target.color;
    if (pass->fxaa) {
        render_link_t aa = {
            .program = &renderer->fxaa,
            .source = display,
            .target = count ? &renderer->pool[next++] : NULL
        };
        render_game_link(renderer, pass, aa, (GLuint)destination);
        if (aa.target != NULL)
            display = aa.target->color;
    }
    if (timing)
        render_timer_end(&renderer->stage_timers[PERF_OUTPUT]);

    if (count > 0) {
        timing = render_group_begin(renderer, PERF_EFFECTS);
        GLuint previous = display;
        for (size_t i = 0; i < count; i++) {
            render_stage_t stage = i < pass->stage_count ? pass->stages[i] :
                                   (render_stage_t){pass->post, RENDER_PREVIOUS, 1};
            render_link_t link = {
                .program = stage.program,
                .source = stage.input == RENDER_DISPLAY ? display : previous,
                .target = i + 1 == count ? NULL : &renderer->pool[next++]
            };
            render_game_link(renderer, pass, link, (GLuint)destination);
            if (link.target != NULL)
                previous = link.target->color;
        }
        if (timing)
            render_timer_end(&renderer->stage_timers[PERF_EFFECTS]);
    }
    assert(next == renderer->pool_used);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
}

static void render_triangle(renderer_t *renderer, const render_post_t *post, GLuint texture)
{
    glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_SCENE);
    render_bind_texture(renderer, GL_TEXTURE_2D, texture);
    glUniform1i(post->scene_sampler, RENDER_UNIT_SCENE);
    /* A core profile needs a VAO even when every vertex comes from gl_VertexID. */
    glBindVertexArray(renderer->line_vao);
    glDrawArrays(GL_TRIANGLES, 0, RENDER_POST_TRIANGLE_VERTICES);
    renderer->stats.draw_calls++;
    renderer->stats.triangles++;
    glBindVertexArray(0);
    render_bind_texture(renderer, GL_TEXTURE_2D, 0);
}

void render_output_deinit(renderer_t *renderer)
{
    for (size_t i = 0; i < PERF_POST_GROUPS; i++)
        render_timer_deinit(&renderer->stage_timers[i]);
    for (size_t i = 0; i < RENDER_POOL_TARGETS; i++)
        render_target_deinit(renderer, &renderer->pool[i]);
    render_target_deinit(renderer, &renderer->post_target);
    render_target_deinit(renderer, &renderer->scene_target);
    render_post_deinit(&renderer->downsample);
    render_post_deinit(&renderer->upsample);
    render_aa_deinit(renderer);
    render_post_deinit(&renderer->output);
    renderer->pool_used = 0;
    assert(renderer->target_objects == 0);
}

static size_t render_target_objects(const render_target_t *target)
{
    size_t names = target->framebuffer != 0;
    names += target->color != 0;
    names += target->depth != 0;
    return names;
}

static void render_target_deinit(renderer_t *renderer, render_target_t *target)
{
    assert(target != NULL);
    renderer->target_objects -= render_target_objects(target);
    glDeleteFramebuffers(1, &target->framebuffer);
    glDeleteRenderbuffers(1, &target->depth);
    glDeleteTextures(1, &target->color);
    *target = (render_target_t){0};
}

static render_status_t render_post_allocate(renderer_t *renderer, render_target_t *target,
                                            const render_pass_t *pass, bool scene)
{
    int32_t width = pass->width_px, height = pass->height_px;
    glGenFramebuffers(1, &target->framebuffer);
    glGenTextures(1, &target->color);
    if (scene)
        glGenRenderbuffers(1, &target->depth);
    renderer->target_objects += render_target_objects(target);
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
