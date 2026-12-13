/* render_post.c: maps linear scene light to display space before an optional game effect. */

#include <assert.h>
#include <stdio.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/html5_webgl.h>
#endif

#include "gl.h"
#include "render_metrics.h"
#include "render_post.h"
#include "render_units.h"

enum { RENDER_POST_TRIANGLE_VERTICES = 3 };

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

/* The scene has a depth buffer in both formats. The display target never does. */
typedef enum {
    RENDER_POST_SCENE_FLOAT,
    RENDER_POST_SCENE_BYTE,
    RENDER_POST_DISPLAY
} render_post_kind_t;

/* Keep an existing float scene usable if neither replacement format succeeds. */
static render_status_t render_post_prepare_scene(renderer_t *renderer, const render_pass_t *pass);

/* Reuse a complete target or replace it only after its new attachments validate. */
static render_status_t render_post_fit(renderer_t *renderer, render_target_t *target,
                                         const render_pass_t *pass, render_post_kind_t kind);

/* Create a linear or display attachment. Only the scene needs a depth buffer. */
static render_status_t render_post_allocate(renderer_t *renderer, render_target_t *target,
                                            const render_pass_t *pass, bool scene);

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
    render_status_t status = render_post_prepare_scene(renderer, pass);
    if (status == RENDER_OK && pass->post != NULL)
        status = render_post_fit(renderer, &renderer->post_target, pass, RENDER_POST_DISPLAY);
    if (status != RENDER_OK) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)*out_destination);
        return status;
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, renderer->scene_target.framebuffer);
    return RENDER_OK;
}

void render_post_present(renderer_t *renderer, const render_pass_t *pass,
                         int32_t destination)
{
    assert(renderer != NULL && pass != NULL && renderer->scene_target.color != 0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    GLuint target = pass->post ? renderer->post_target.framebuffer : (GLuint)destination;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target);
    render_bind_program(renderer, renderer->output.shader);
    glUniform1f(renderer->output_exposure, pass->env.exposure);
    glUniform1i(renderer->output_tone, (GLint)pass->env.tone);
    render_post_draw_triangle(renderer, &renderer->output, renderer->scene_target.color);
    const render_post_t *post = pass->post;
    if (post != NULL) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)destination);
        render_bind_program(renderer, post->shader);
        render_post_draw_triangle(renderer, post, renderer->post_target.color);
    }
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
}

void render_target_deinit(render_target_t *target)
{
    assert(target != NULL);
    glDeleteFramebuffers(1, &target->framebuffer);
    glDeleteRenderbuffers(1, &target->depth);
    glDeleteTextures(1, &target->color);
    *target = (render_target_t){0};
}

static render_status_t render_post_prepare_scene(renderer_t *renderer, const render_pass_t *pass)
{
    assert(renderer != NULL && pass != NULL);
    bool floating = renderer->float_supported && !pass->force_rgba8;
    render_post_kind_t kind = floating ? RENDER_POST_SCENE_FLOAT : RENDER_POST_SCENE_BYTE;
    render_target_t *scene = &renderer->scene_target;
    render_status_t status = render_post_fit(renderer, scene, pass, kind);
    if (floating && status != RENDER_OK) {
        status = render_post_fit(renderer, scene, pass, RENDER_POST_SCENE_BYTE);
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
                                         const render_pass_t *pass, render_post_kind_t kind)
{
    assert(renderer != NULL && target != NULL && pass != NULL);
    bool floating = kind == RENDER_POST_SCENE_FLOAT;
    if (target->width_px == pass->width_px && target->height_px == pass->height_px &&
        target->floating == floating)
        return RENDER_OK;
    render_target_t replacement = {.floating = floating};
    bool scene = kind != RENDER_POST_DISPLAY;
    render_status_t status = render_post_allocate(renderer, &replacement, pass, scene);
    if (status != RENDER_OK) {
        render_target_deinit(&replacement);
        return status;
    }
    render_target_deinit(target);
    *target = replacement;
    return RENDER_OK;
}

static render_status_t render_post_allocate(renderer_t *renderer, render_target_t *target,
                                            const render_pass_t *pass, bool scene)
{
    assert(renderer != NULL && target != NULL && pass != NULL);
    assert(!target->framebuffer && !target->color && !target->depth);
    int32_t width = pass->width_px;
    int32_t height = pass->height_px;
    glGenFramebuffers(1, &target->framebuffer);
    glGenTextures(1, &target->color);
    if (scene)
        glGenRenderbuffers(1, &target->depth);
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

static void render_post_draw_triangle(renderer_t *renderer, const render_post_t *post,
                                      GLuint texture)
{
    assert(renderer != NULL && post != NULL && texture != 0);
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
