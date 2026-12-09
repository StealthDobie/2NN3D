/* render_shadow.c: owns the orthographic depth pass for one directional light. */

#include <assert.h>
#include <math.h>

#include "gl.h"
#include "nn3d/mesh_gpu.h"
#include "render_shadow.h"

enum { SHADOW_SIZE_PX = 1024, SHADOW_TEXTURE_UNIT = 1 };

/* Computes world-to-light clip coordinates. Rejects an invalid light or shadow volume. */
static render_status_t render_shadow_projection(mat4_t *out, const render_env_t *env);

/* Allocates a depth-only framebuffer on first use. Caller restores framebuffer bindings. */
static render_status_t render_shadow_target(renderer_t *renderer);

/* Writes nearest caster depths, including meshes outside the camera frustum. */
static void render_shadow_casters(const renderer_t *renderer, const scene_t *scene);

render_status_t render_shadow_map(renderer_t *renderer, const render_pass_t *pass)
{
    assert(renderer != NULL && pass != NULL);
    if (pass->env.shadow.strength == 0)
        return RENDER_OK;
    render_status_t status = render_shadow_projection(&renderer->shadow_clip, &pass->env);
    if (status != RENDER_OK)
        return status;
    GLint draw = 0;
    GLint read = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    status = render_shadow_target(renderer);
    if (status == RENDER_OK)
        render_shadow_casters(renderer, pass->scene);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)draw);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)read);
    return status;
}

void render_shadow_bind(const renderer_t *renderer, render_shadow_cfg_t cfg)
{
    assert(renderer != NULL);
    glUniform1f(renderer->mesh_shadow_strength, cfg.strength);
    glUniform1f(renderer->mesh_shadow_bias, cfg.bias);
    if (cfg.strength == 0) {
        /* Both samplers may use the complete albedo texture when depth is unused. */
        glUniform1i(renderer->mesh_shadow_map, 0);
        return;
    }
    glActiveTexture(GL_TEXTURE0 + SHADOW_TEXTURE_UNIT);
    glBindTexture(GL_TEXTURE_2D, renderer->shadow_depth);
    glUniform1i(renderer->mesh_shadow_map, SHADOW_TEXTURE_UNIT);
}

void render_shadow_deinit(renderer_t *renderer)
{
    assert(renderer != NULL);
    glDeleteFramebuffers(1, &renderer->shadow_framebuffer);
    glDeleteTextures(1, &renderer->shadow_depth);
    renderer->shadow_framebuffer = 0;
    renderer->shadow_depth = 0;
}

static render_status_t render_shadow_projection(mat4_t *out, const render_env_t *env)
{
    assert(out != NULL && env != NULL);
    render_shadow_cfg_t cfg = env->shadow;
    if (!isfinite(cfg.strength) || cfg.strength < 0 || cfg.strength > 1 ||
        !isfinite(cfg.bias) || cfg.bias < 0 || cfg.bias > 1 ||
        !isfinite(cfg.radius_m) || cfg.radius_m <= 0 ||
        !isfinite(cfg.center.x) || !isfinite(cfg.center.y) || !isfinite(cfg.center.z))
        return RENDER_ERR_ARG;
    float length = vec_length(env->light_dir);
    if (!isfinite(length) || length <= 0)
        return RENDER_ERR_ARG;
    mat4_t basis = mat_identity();
    if (mat_camera_world(&basis, vec_zero(), env->light_dir, vec_up()) != MAT_OK)
        return RENDER_ERR_ARG;
    mat4_t view = mat_identity();
    if (mat_rigid_inverse(&view, basis) != MAT_OK)
        return RENDER_ERR_ARG;
    float scale = 1 / cfg.radius_m;
    mat4_t projection = mat_scale(vec_make(scale, scale, -scale));
    *out = mat_mul(projection, mat_mul(view, mat_translate(vec_scale(cfg.center, -1))));
    return RENDER_OK;
}

static render_status_t render_shadow_target(renderer_t *renderer)
{
    assert(renderer != NULL);
    if (renderer->shadow_framebuffer != 0)
        return RENDER_OK;
    glGenTextures(1, &renderer->shadow_depth);
    glGenFramebuffers(1, &renderer->shadow_framebuffer);
    if (renderer->shadow_depth == 0 || renderer->shadow_framebuffer == 0) {
        render_shadow_deinit(renderer);
        return RENDER_ERR_GL;
    }
    glBindTexture(GL_TEXTURE_2D, renderer->shadow_depth);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, SHADOW_SIZE_PX, SHADOW_SIZE_PX, 0,
                 GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindFramebuffer(GL_FRAMEBUFFER, renderer->shadow_framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D,
                           renderer->shadow_depth, 0);
    const GLenum none = GL_NONE;
    glDrawBuffers(1, &none);
    glReadBuffer(GL_NONE);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)
        return RENDER_OK;
    render_shadow_deinit(renderer);
    return RENDER_ERR_GL;
}

static void render_shadow_casters(const renderer_t *renderer, const scene_t *scene)
{
    assert(renderer != NULL && scene != NULL);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, renderer->shadow_framebuffer);
    glViewport(0, 0, SHADOW_SIZE_PX, SHADOW_SIZE_PX);
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
    /* The flat shader needs only position and a matrix. This target discards its colour. */
    shader_use(renderer->line);
    for (size_t idx = 0; idx < scene->count; idx++) {
        const scene_node_t *node = &scene->nodes[idx];
        if (!node->occupied || !node->visible || !mesh_is_live(node->mesh) ||
            !texture_is_live(node->texture))
            continue;
        mat4_t clip = mat_mul(renderer->shadow_clip, node->world);
        glUniformMatrix4fv(renderer->line_mvp, 1, GL_FALSE, clip.m);
        mesh_draw(node->mesh);
    }
}
