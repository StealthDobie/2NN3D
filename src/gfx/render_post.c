/* render_post.c: captures a view to a texture for a game-supplied fullscreen shader. */

#include <assert.h>

#include "gl.h"
#include "render_post.h"
#include "render_metrics.h"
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

/* Creates a complete colour/depth pair for one size. Caller cleans up partial allocations. */
static render_status_t render_post_allocate(renderer_t *renderer, render_target_t *target,
                                            int32_t width, int32_t height);

/* Allocates an RGBA8 colour attachment with edge-clamped sampling. */
static void render_post_color(renderer_t *renderer, uint32_t texture, int32_t width,
                              int32_t height);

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
    render_target_t *target = &renderer->post_target;
    if (!render_post_is_live(pass->post))
        return RENDER_ERR_ARG;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, out_destination);
    if (target->width_px == pass->width_px && target->height_px == pass->height_px) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target->framebuffer);
        return RENDER_OK;
    }
    render_target_t replacement = {0};
    render_status_t status = render_post_allocate(renderer, &replacement, pass->width_px,
                                                  pass->height_px);
    if (status != RENDER_OK) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)*out_destination);
        render_target_deinit(&replacement);
        return status;
    }
    render_target_deinit(target);
    *target = replacement;
    return RENDER_OK;
}

void render_post_present(renderer_t *renderer, const render_post_t *post,
                         int32_t destination)
{
    assert(renderer != NULL && post != NULL && renderer->post_target.color != 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)destination);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    render_bind_program(renderer, post->shader);
    glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_SCENE);
    render_bind_texture(renderer, GL_TEXTURE_2D, renderer->post_target.color);
    glUniform1i(post->scene_sampler, RENDER_UNIT_SCENE);
    /* A core profile needs a VAO even when every vertex comes from gl_VertexID. */
    glBindVertexArray(renderer->line_vao);
    glDrawArrays(GL_TRIANGLES, 0, RENDER_POST_TRIANGLE_VERTICES);
    renderer->stats.draw_calls++;
    renderer->stats.triangles++;
    glBindVertexArray(0);
    render_bind_texture(renderer, GL_TEXTURE_2D, 0);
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

static render_status_t render_post_allocate(renderer_t *renderer, render_target_t *target,
                                            int32_t width, int32_t height)
{
    assert(target != NULL && width > 0 && height > 0);
    glGenFramebuffers(1, &target->framebuffer);
    glGenTextures(1, &target->color);
    glGenRenderbuffers(1, &target->depth);
    if (target->framebuffer == 0 || target->color == 0 || target->depth == 0)
        return RENDER_ERR_GL;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target->framebuffer);
    render_post_color(renderer, target->color, width, height);
    glBindRenderbuffer(GL_RENDERBUFFER, target->depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
    glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER,
                              target->depth);
    if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        return RENDER_ERR_GL;
    target->width_px = width;
    target->height_px = height;
    return RENDER_OK;
}

static void render_post_color(renderer_t *renderer, uint32_t texture, int32_t width,
                              int32_t height)
{
    assert(texture != 0 && width > 0 && height > 0);
    render_bind_texture(renderer, GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
}
