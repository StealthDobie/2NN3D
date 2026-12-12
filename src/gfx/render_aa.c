/* render_aa.c: multisample linear geometry, then filter display-space edges. */

#include <assert.h>

#include "gl.h"
#include "render_aa.h"

/* One framebuffer name and two renderbuffer names. */
enum { RENDER_MSAA_OBJECTS = 3, RENDER_SAMPLE_COUNTS = 16 };

/* Compact FXAA using diagonal luma gradients. Explicit LOD avoids implicit derivatives
 * in divergent branches. Flat areas keep the exact dithered centre texel. */
static const char RENDER_FXAA_FRAGMENT[] =
    "in vec2 v_uv;\n"
    "uniform highp sampler2D u_scene;\n"
    "out vec4 f_color;\n"
    "const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);\n"
    "const float EDGE_MIN = 1.0 / 24.0;\n"
    "const float EDGE_RELATIVE = 0.125;\n"
    "const float REDUCE_MIN = 1.0 / 128.0;\n"
    "const float REDUCE_SCALE = 0.125;\n"
    "const float SPAN_PX = 8.0;\n"
    "vec3 sample_rgb(vec2 offset)\n"
    "{\n"
    "    return textureLod(u_scene, v_uv + offset, 0.0).rgb;\n"
    "}\n"
    "void main()\n"
    "{\n"
    "    vec2 px = 1.0 / vec2(textureSize(u_scene, 0));\n"
    "    vec4 center = texelFetch(u_scene, ivec2(gl_FragCoord.xy), 0);\n"
    "    float m = dot(center.rgb, LUMA);\n"
    "    float nw = dot(sample_rgb(vec2(-px.x, px.y)), LUMA);\n"
    "    float ne = dot(sample_rgb(px), LUMA);\n"
    "    float sw = dot(sample_rgb(-px), LUMA);\n"
    "    float se = dot(sample_rgb(vec2(px.x, -px.y)), LUMA);\n"
    "    float lo = min(m, min(min(nw, ne), min(sw, se)));\n"
    "    float hi = max(m, max(max(nw, ne), max(sw, se)));\n"
    "    if (hi - lo < max(EDGE_MIN, hi * EDGE_RELATIVE)) {\n"
    "        f_color = center;\n"
    "        return;\n"
    "    }\n"
    "    vec2 dir = vec2((sw + se) - (nw + ne), (nw + sw) - (ne + se));\n"
    "    float reduce = max(REDUCE_MIN, REDUCE_SCALE * 0.25 * (nw + ne + sw + se));\n"
    "    dir /= min(abs(dir.x), abs(dir.y)) + reduce;\n"
    "    dir = clamp(dir, -SPAN_PX, SPAN_PX) * px;\n"
    "    vec3 inner = 0.5 * (sample_rgb(-dir / 6.0) + sample_rgb(dir / 6.0));\n"
    "    vec3 outer = 0.5 * inner + 0.25 * (sample_rgb(-0.5 * dir) + sample_rgb(0.5 * dir));\n"
    "    float y = dot(outer, LUMA);\n"
    "    f_color = vec4(y < lo || y > hi ? inner : outer, center.a);\n"
    "}\n";

#ifdef __EMSCRIPTEN__
/* WebGL exposes per-format sample counts. Two requested samples may round up to four. */
static int32_t render_choose_samples(GLenum color, int32_t requested, int32_t maximum);

/* Is this colour sample count also supported by the depth format? */
static bool render_has_depth_count(const GLint *depths, size_t count, int32_t samples);
#endif

/* Cache a complete draw framebuffer or a known unsupported format and count. */
static render_status_t render_msaa_fit(renderer_t *renderer, int32_t requested);

/* Fill a fresh target. RENDER_ERR_LIMIT means unsupported coverage. The caller
 * frees any names in the target on failure, including a partially allocated pair. */
static render_status_t render_msaa_allocate(render_msaa_t *target, GLenum format, int32_t samples);

/* Attach one renderbuffer using the same dimensions and count as its partner. */
static void render_msaa_attach(const render_msaa_t *target, GLenum attachment,
                               GLenum format, int32_t samples);

/* Retire the cached pair and account for its three GL names exactly once. */
static void render_msaa_release(renderer_t *renderer);

/* Delete the names in a complete or partially constructed target. */
static void render_msaa_delete(render_msaa_t *target);

render_status_t render_aa_begin(renderer_t *renderer, const render_pass_t *pass)
{
    assert(renderer != NULL && pass != NULL);
    if (pass->fxaa && !render_post_is_live(&renderer->fxaa)) {
        render_status_t status = render_post_init(&renderer->fxaa, RENDER_FXAA_FRAGMENT);
        if (status != RENDER_OK)
            return status;
    }
    renderer->scene_samples = 0;
    /* Preserve the pair across toggles but release obsolete storage on resize,
     * even if MSAA is now off. */
    const render_msaa_t *cached = &renderer->msaa;
    if (cached->framebuffer &&
        (cached->width_px != pass->width_px || cached->height_px != pass->height_px))
        render_msaa_release(renderer);
    if (pass->samples != 0 && renderer->max_samples >= RENDER_MSAA_2X) {
        int32_t count = pass->samples;
        if (count > renderer->max_samples)
            count = RENDER_MSAA_2X;
        render_status_t status = render_msaa_fit(renderer, count);
        if (status != RENDER_OK)
            return status;
        renderer->scene_samples = renderer->msaa.actual;
    }
    GLuint draw = renderer->scene_samples ? renderer->msaa.framebuffer :
                                           renderer->scene_target.framebuffer;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw);
    return RENDER_OK;
}

void render_aa_resolve(renderer_t *renderer)
{
    assert(renderer != NULL);
    if (renderer->scene_samples == 0)
        return;
    const render_msaa_t *target = &renderer->msaa;
    int32_t width = target->width_px;
    int32_t height = target->height_px;
    GLint read = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, target->framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, renderer->scene_target.framebuffer);
    glBlitFramebuffer(0, 0, width, height, 0, 0, width, height,
                      GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)read);
}

void render_aa_deinit(renderer_t *renderer)
{
    assert(renderer != NULL);
    render_msaa_release(renderer);
    renderer->scene_samples = 0;
    render_post_deinit(&renderer->fxaa);
}

#ifdef __EMSCRIPTEN__
static int32_t render_choose_samples(GLenum color, int32_t requested, int32_t maximum)
{
    GLint colors[RENDER_SAMPLE_COUNTS] = {0};
    GLint depths[RENDER_SAMPLE_COUNTS] = {0};
    glGetInternalformativ(GL_RENDERBUFFER, color, GL_SAMPLES, RENDER_SAMPLE_COUNTS, colors);
    glGetInternalformativ(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, GL_SAMPLES,
                          RENDER_SAMPLE_COUNTS, depths);
    int32_t best = 0;
    for (size_t i = 0; i < RENDER_SAMPLE_COUNTS && colors[i]; i++) {
        int32_t samples = colors[i];
        if (samples < RENDER_MSAA_2X || samples > maximum || samples > RENDER_MSAA_4X)
            continue;
        if (!render_has_depth_count(depths, RENDER_SAMPLE_COUNTS, samples))
            continue;
        if (samples == requested)
            return samples;
        if (!best || samples < best)
            best = samples;
    }
    return best;
}

static bool render_has_depth_count(const GLint *depths, size_t count, int32_t samples)
{
    assert(depths != NULL && count <= RENDER_SAMPLE_COUNTS);
    for (size_t i = 0; i < count && depths[i]; i++) {
        if (samples == depths[i])
            return true;
    }
    return false;
}
#endif

static render_status_t render_msaa_fit(renderer_t *renderer, int32_t requested)
{
    assert(renderer != NULL && requested >= RENDER_MSAA_2X);
    const render_target_t *scene = &renderer->scene_target;
    render_msaa_t *old = &renderer->msaa;
    bool fits = old->floating == scene->floating && old->width_px == scene->width_px &&
                old->height_px == scene->height_px;
    /* Keep both the original request and the rounded sample count as cache hits. */
    if (fits && (old->requested == requested || old->actual == requested))
        return RENDER_OK;
    const render_msaa_t shape = {
        .width_px = scene->width_px, .height_px = scene->height_px,
        .floating = scene->floating, .requested = requested
    };
    GLenum format = scene->floating ? GL_RGBA16F : GL_RGBA8;
    int32_t samples = requested;
#ifdef __EMSCRIPTEN__
    samples = render_choose_samples(format, requested, renderer->max_samples);
    if (fits && samples == old->actual) {
        /* Distinct settings can select the same shared count in either direction. */
        old->requested = requested;
        return RENDER_OK;
    }
#endif
    render_msaa_t target = shape;
    render_status_t status = RENDER_ERR_LIMIT;
    if (samples)
        status = render_msaa_allocate(&target, format, samples);
    if (status != RENDER_OK) {
        render_msaa_delete(&target);
        if (status != RENDER_ERR_LIMIT)
            return status;
        target = shape;
    }
    render_msaa_release(renderer);
    *old = target;
    if (old->framebuffer)
        renderer->target_objects += RENDER_MSAA_OBJECTS;
    return RENDER_OK;
}

static render_status_t render_msaa_allocate(render_msaa_t *target, GLenum format, int32_t samples)
{
    assert(target != NULL && samples >= RENDER_MSAA_2X);
    glGenFramebuffers(1, &target->framebuffer);
    glGenRenderbuffers(1, &target->color);
    glGenRenderbuffers(1, &target->depth);
    if (!target->framebuffer || !target->color || !target->depth)
        return RENDER_ERR_GL;
    GLint binding = 0;
    glGetIntegerv(GL_RENDERBUFFER_BINDING, &binding);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target->framebuffer);
    render_msaa_attach(target, GL_COLOR_ATTACHMENT0, format, samples);
    render_msaa_attach(target, GL_DEPTH_ATTACHMENT, GL_DEPTH_COMPONENT24, samples);
    glBindRenderbuffer(GL_RENDERBUFFER, (GLuint)binding);
    /* Drivers can round the two formats differently even below GL_MAX_SAMPLES. */
    GLenum status = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);
    if (status == GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE || status == GL_FRAMEBUFFER_UNSUPPORTED)
        return RENDER_ERR_LIMIT;
    if (status != GL_FRAMEBUFFER_COMPLETE)
        return RENDER_ERR_GL;
    glGetIntegerv(GL_SAMPLES, &target->actual);
    return target->actual >= RENDER_MSAA_2X ? RENDER_OK : RENDER_ERR_GL;
}

static void render_msaa_attach(const render_msaa_t *target, GLenum attachment,
                               GLenum format, int32_t samples)
{
    assert(target != NULL && samples >= RENDER_MSAA_2X);
    assert(attachment == GL_COLOR_ATTACHMENT0 || attachment == GL_DEPTH_ATTACHMENT);
    GLuint name = attachment == GL_DEPTH_ATTACHMENT ? target->depth : target->color;
    glBindRenderbuffer(GL_RENDERBUFFER, name);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, format,
                                     target->width_px, target->height_px);
    glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, attachment, GL_RENDERBUFFER, name);
}

static void render_msaa_release(renderer_t *renderer)
{
    assert(renderer != NULL);
    if (renderer->msaa.framebuffer) {
        assert(renderer->target_objects >= RENDER_MSAA_OBJECTS);
        renderer->target_objects -= RENDER_MSAA_OBJECTS;
    }
    render_msaa_delete(&renderer->msaa);
}

static void render_msaa_delete(render_msaa_t *target)
{
    assert(target != NULL);
    if (target->framebuffer || target->color || target->depth) {
        glDeleteFramebuffers(1, &target->framebuffer);
        glDeleteRenderbuffers(1, &target->color);
        glDeleteRenderbuffers(1, &target->depth);
    }
    *target = (render_msaa_t){0};
}
