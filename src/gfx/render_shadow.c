/* One depth target, one or several orthographic passes for a directional light. */

#include <assert.h>

#include "gl.h"
#include "nn3d/mesh_gpu.h"
#include "render_shadow.h"
#include "render_metrics.h"
#include "render_units.h"

enum { ATLAS_SIDE = 2, DEPTH_SLOT = 2, UNIFORM_WIDTH = 4 };
static const float HALF = 0.5f;

_Static_assert(SHADOW_MAX_CASCADES == ATLAS_SIDE * ATLAS_SIDE, "One tile per cascade");

static const float RENDER_SHADOW_SLOPE_FACTOR = 3.0f;
static const float RENDER_SHADOW_DEPTH_UNITS = 4.0f;

/* Allocates a depth-only framebuffer on first use. Caller restores framebuffer bindings. */
static render_status_t render_shadow_target(renderer_t *renderer, unsigned size);

/* Use the first slice for receiver coordinates. Other slices differ by a uniform
 * scale and a translation, so no extra per-draw matrices or varyings are needed. */
static void render_shadow_splits(renderer_t *renderer, shadow_cfg_t cfg);

/* Writes nearest caster depths, including meshes outside the camera frustum. */
static void render_shadow_casters(renderer_t *renderer, const scene_t *scene, unsigned count);

render_status_t render_shadow_map(renderer_t *renderer, const render_pass_t *pass,
                                   mat4_t view)
{
    assert(renderer != NULL && pass != NULL);
    if (pass->env.shadow.strength == 0)
        return RENDER_OK;
    shadow_cfg_t cfg = pass->env.shadow;
    unsigned tile = cfg.size_px ? cfg.size_px : SHADOW_DEFAULT_SIZE;
    if (tile > INT32_MAX / ATLAS_SIDE)
        return RENDER_ERR_ARG;
    if (cfg.cascades) {
        camera_lens_t lens = pass->camera->cfg.lens;
        mat_perspective_t frustum = {
            .near_m = lens.near_m, .far_m = lens.far_m, .fov_y_rad = lens.fov_y_rad,
            .aspect = (float)pass->width_px / (float)pass->height_px
        };
        mat4_t camera;
        if (mat_rigid_inverse(&camera, view) != MAT_OK ||
            shadow_fit(&renderer->shadow_fit, cfg, pass->env.light_dir, frustum, camera)
                != SHADOW_OK)
            return RENDER_ERR_ARG;
        renderer->shadow_clip = renderer->shadow_fit.slices[0].clip;
    } else if (shadow_projection(&renderer->shadow_clip, cfg, pass->env.light_dir) != SHADOW_OK) {
        return RENDER_ERR_ARG;
    }
    renderer->shadow_tile_px = (int32_t)tile;
    GLint draw = 0;
    GLint read = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    unsigned size = cfg.cascades ? tile * ATLAS_SIDE : tile;
    render_status_t status = render_shadow_target(renderer, size);
    if (status == RENDER_OK)
        render_shadow_casters(renderer, pass->scene, cfg.cascades);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)draw);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)read);
    return status;
}

void render_shadow_bind(renderer_t *renderer, shadow_cfg_t cfg)
{
    assert(renderer != NULL);
    glUniform1f(renderer->mesh_shadow_strength, cfg.strength);
    glUniform1i(renderer->mesh_shadow_layers, (GLint)cfg.cascades);
    glUniform1i(renderer->mesh_shadow_debug, cfg.cascades && cfg.debug_cascades);
    if (cfg.strength == 0) {
        /* Both samplers may use the complete albedo texture when depth is unused. */
        glUniform1i(renderer->mesh_shadow_map, RENDER_UNIT_ALBEDO);
        return;
    }
    /* Bias represents a fraction of a texel in world space. A cascade has twice
     * the fixed cube's depth for the same width, so its depth increment halves. */
    float bias = cfg.bias * ((float)SHADOW_DEFAULT_SIZE / (float)renderer->shadow_tile_px);
    glUniform1f(renderer->mesh_shadow_bias, cfg.cascades ? bias * HALF : bias);
    if (cfg.cascades)
        render_shadow_splits(renderer, cfg);
    glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_SHADOW);
    render_bind_texture(renderer, GL_TEXTURE_2D, renderer->shadow_depth);
    glUniform1i(renderer->mesh_shadow_map, RENDER_UNIT_SHADOW);
    glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_ALBEDO);
}

void render_shadow_deinit(renderer_t *renderer)
{
    assert(renderer != NULL);
    glDeleteFramebuffers(1, &renderer->shadow_framebuffer);
    glDeleteTextures(1, &renderer->shadow_depth);
    renderer->shadow_framebuffer = 0;
    renderer->shadow_depth = 0;
    renderer->shadow_atlas_px = 0;
}

static void render_shadow_splits(renderer_t *renderer, shadow_cfg_t cfg)
{
    const shadow_slice_t *first = renderer->shadow_fit.slices;
    float splits[SHADOW_MAX_CASCADES] = {0};
    float map[SHADOW_MAX_CASCADES][UNIFORM_WIDTH] = {{0}};
    for (unsigned i = 0; i < cfg.cascades; ++i) {
        const shadow_slice_t *s = first + i;
        float scale = first->radius_m / s->radius_m;
        vec3_t center = i ? mat_mul_point(s->clip, first->center) : vec_zero();
        map[i][0] = HALF * (center.x + 1 - scale);
        map[i][1] = HALF * (center.y + 1 - scale);
        map[i][DEPTH_SLOT] = HALF * (center.z + 1 - scale);
        map[i][UNIFORM_WIDTH - 1] = scale;
        splits[i] = s->far_m;
    }
    glUniform4fv(renderer->mesh_shadow_splits, 1, splits);
    glUniform4fv(renderer->mesh_shadow_transform, (GLsizei)cfg.cascades, map[0]);
}

static render_status_t render_shadow_target(renderer_t *renderer, unsigned size)
{
    assert(renderer != NULL);
    if (renderer->shadow_atlas_px == (int32_t)size)
        return RENDER_OK;
    GLint limit = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
    if (limit <= 0 || size > (unsigned)limit)
        return RENDER_ERR_ARG;
    if (renderer->shadow_framebuffer)
        render_shadow_deinit(renderer);
    glGenTextures(1, &renderer->shadow_depth);
    glGenFramebuffers(1, &renderer->shadow_framebuffer);
    if (renderer->shadow_depth == 0 || renderer->shadow_framebuffer == 0) {
        render_shadow_deinit(renderer);
        return RENDER_ERR_GL;
    }
    render_bind_texture(renderer, GL_TEXTURE_2D, renderer->shadow_depth);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, (GLsizei)size, (GLsizei)size, 0,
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
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
        renderer->shadow_atlas_px = (int32_t)size;
        return RENDER_OK;
    }
    render_shadow_deinit(renderer);
    return RENDER_ERR_GL;
}

static void render_shadow_casters(renderer_t *renderer, const scene_t *scene, unsigned count)
{
    assert(renderer != NULL && scene != NULL);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, renderer->shadow_framebuffer);
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
    /* The flat shader needs only position and a matrix. This target discards its colour. */
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(RENDER_SHADOW_SLOPE_FACTOR, RENDER_SHADOW_DEPTH_UNITS);
    render_bind_program(renderer, renderer->line);
    int side = renderer->shadow_tile_px;
    for (unsigned layer = 0; layer < (count ? count : 1); ++layer) {
        mat4_t light = count ? renderer->shadow_fit.slices[layer].clip : renderer->shadow_clip;
        glViewport((int)(layer % ATLAS_SIDE) * side, (int)(layer / ATLAS_SIDE) * side, side, side);
        for (size_t idx = 0; idx < scene->count; idx++) {
            const scene_node_t *node = &scene->nodes[idx];
            if (!node->occupied || !node->visible || !mesh_is_live(node->mesh) ||
                !texture_is_live(node->texture))
                continue;
            mat4_t clip = mat_mul(light, node->world);
            if (count && !mat_is_sphere_visible(clip, node->mesh.radius_m))
                continue;
            glUniformMatrix4fv(renderer->line_mvp, 1, GL_FALSE, clip.m);
            mesh_draw(node->mesh);
            render_count_mesh(renderer, node->mesh);
        }
    }
    glDisable(GL_POLYGON_OFFSET_FILL);
}
