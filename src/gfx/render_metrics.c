/* Tracks submitted work and asynchronous elapsed-time queries without nesting them. */

#include <assert.h>
#include <math.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/html5_webgl.h>
#endif

#include "render_metrics.h"
#include "render_units.h"

enum { RENDER_TRIANGLE_INDICES = 3, RENDER_ROW_STEP = 14, RENDER_ROW_SWING = 15 };

/* Select the WebGL extension tokens only after enabling the extension on the current context. */
#ifdef __EMSCRIPTEN__
#define RENDER_TIME_ELAPSED GL_TIME_ELAPSED_EXT
#define RENDER_COUNTER_BITS GL_QUERY_COUNTER_BITS_EXT
#else
#define RENDER_TIME_ELAPSED GL_TIME_ELAPSED
#define RENDER_COUNTER_BITS GL_QUERY_COUNTER_BITS
#endif

#ifndef NN3D_NO_INSTANCES
/* Submit a validated row. The bound mesh VAO leaves both row attributes disabled. */
static void render_submit_row(renderer_t *renderer, mesh_t mesh, const scene_repeat_t *repeat,
                              float time_s);
#endif

/* Record one draw of the supplied mesh, repeated count times in that draw. */
static void render_count_draw(renderer_t *renderer, mesh_t mesh, size_t count);

/* Allocates a reusable query only when the elapsed-time counter has usable bits. */
static void render_timer_probe(render_timer_t *timer);

/* Discard every pending interval on WebGL disjoint, otherwise poll just this query. */
static bool render_timer_poll(renderer_t *renderer, render_timer_t *timer);

/* Polls a timer, returns whether another interval started, and reports freshness separately. */
static bool render_measure_start(renderer_t *renderer, render_timer_t *timer,
                                 perf_stage_t *sample, bool *fresh);

#ifdef __EMSCRIPTEN__
/* Discard invalid samples from a borrowed timer without releasing its query. */
static void render_timer_reset(render_timer_t *timer);
#endif

void render_submit(renderer_t *renderer, render_bindings_t *bindings, mesh_t mesh,
                   texture_t texture)
{
    assert(renderer && bindings);
    assert(mesh_is_live(mesh));
    if (texture.id != 0 && bindings->texture != texture.id) {
        texture_bind(texture, RENDER_UNIT_ALBEDO);
        renderer->stats.texture_binds++;
        bindings->texture = texture.id;
    }
    if (bindings->vao != mesh.vao) {
        glBindVertexArray(mesh.vao);
        bindings->vao = mesh.vao;
    }
#ifndef NN3D_NO_INSTANCES
    if (bindings->repeat && bindings->repeat->count) {
        render_submit_row(renderer, mesh, bindings->repeat, bindings->time_s);
        return;
    }
#endif
    glDrawElements(GL_TRIANGLES, (GLsizei)mesh.index_count, GL_UNSIGNED_INT, 0);
    render_count_mesh(renderer, mesh);
}

#ifndef NN3D_NO_INSTANCES
static void render_submit_row(renderer_t *renderer, mesh_t mesh, const scene_repeat_t *repeat,
                              float time_s)
{
    static const double tau = 6.283185307179586;
    assert(renderer && repeat && repeat->count > 1 && repeat->count <= SCENE_MAX_REPEATS);
    vec3_t step = repeat->step_m;
    vec3_t swing = repeat->excursion_m;
    /* Reduce before uploading so even large finite time and speed cannot overflow. */
    float phase = (float)fmod((double)time_s * (double)repeat->speed_rad_s, tau);
    float stride = (float)fmod((double)repeat->stride_rad, tau);
    glVertexAttrib4f(RENDER_ROW_STEP, step.x, step.y, step.z, phase);
    glVertexAttrib4f(RENDER_ROW_SWING, swing.x, swing.y, swing.z, stride);
    glDrawElementsInstanced(GL_TRIANGLES, (GLsizei)mesh.index_count, GL_UNSIGNED_INT, NULL,
                            (GLsizei)repeat->count);
    render_count_instances(renderer, mesh, repeat->count);
}
#endif

void render_bind_program(renderer_t *renderer, shader_t shader)
{
    assert(renderer != NULL);
    shader_use(shader);
    renderer->stats.program_binds++;
}

void render_bind_texture(renderer_t *renderer, GLenum target, GLuint name)
{
    assert(renderer != NULL);
    glBindTexture(target, name);
    renderer->stats.texture_binds++;
}

void render_count_mesh(renderer_t *renderer, mesh_t mesh)
{
    render_count_draw(renderer, mesh, 1);
}

void render_count_instances(renderer_t *renderer, mesh_t mesh, size_t count)
{
    assert(renderer && count);
    render_count_draw(renderer, mesh, count);
    renderer->stats.instances_drawn += count;
}

bool render_timer_begin(renderer_t *renderer)
{
    assert(renderer != NULL);
    perf_stage_t sample = {0};
    bool fresh = false;
    bool active = render_measure_start(renderer, &renderer->timer, &sample, &fresh);
    renderer->stats.gpu_available = sample.available;
    renderer->stats.gpu_ns = sample.ns;
    renderer->stats.gpu_fresh = fresh;
    renderer->stats.gpu_supported = renderer->timer.query != 0;
    return active;
}

bool render_measure_begin(renderer_t *renderer, render_timer_t *timer, perf_stage_t *sample)
{
    bool fresh = false;
    return render_measure_start(renderer, timer, sample, &fresh);
}

static bool render_measure_start(renderer_t *renderer, render_timer_t *timer,
                                 perf_stage_t *sample, bool *fresh)
{
    assert(renderer != NULL && timer != NULL && sample != NULL && fresh != NULL);
    if (!timer->probed)
        render_timer_probe(timer);
    if (timer->query == 0)
        return false;
    *fresh = render_timer_poll(renderer, timer);
    *sample = (perf_stage_t){.ns = timer->last_ns, .available = timer->has_result};
    if (timer->pending)
        return false;
    glBeginQuery(RENDER_TIME_ELAPSED, timer->query);
    return true;
}

void render_timer_end(render_timer_t *timer)
{
    assert(timer != NULL && timer->query != 0 && !timer->pending);
    glEndQuery(RENDER_TIME_ELAPSED);
    timer->pending = true;
}

void render_timer_deinit(render_timer_t *timer)
{
    assert(timer != NULL);
    if (timer->query != 0)
        glDeleteQueries(1, &timer->query);
    *timer = (render_timer_t){0};
}

static void render_count_draw(renderer_t *renderer, mesh_t mesh, size_t count)
{
    assert(renderer && count && mesh.index_count >= 0);
    renderer->stats.draw_calls++;
    renderer->stats.triangles += count * ((uint64_t)mesh.index_count / RENDER_TRIANGLE_INDICES);
}

static void render_timer_probe(render_timer_t *timer)
{
    assert(timer != NULL && !timer->probed);
    timer->probed = true;
#ifdef __EMSCRIPTEN__
    if (!emscripten_webgl_enable_extension(emscripten_webgl_get_current_context(),
                                           "EXT_disjoint_timer_query_webgl2"))
        return;
#endif
    GLint bits = 0;
    glGetQueryiv(RENDER_TIME_ELAPSED, RENDER_COUNTER_BITS, &bits);
    if (bits > 0)
        glGenQueries(1, &timer->query);
}

static bool render_timer_poll(renderer_t *renderer, render_timer_t *timer)
{
    assert(renderer != NULL && timer != NULL && timer->query != 0);
#ifdef __EMSCRIPTEN__
    GLboolean disjoint = GL_FALSE;
    glGetBooleanv(GL_GPU_DISJOINT_EXT, &disjoint);
    if (disjoint) {
        /* Reading the disjoint flag consumes it for the context, not just this query. */
        render_timer_reset(&renderer->timer);
        for (size_t i = 0; i < PERF_POST_GROUPS; i++) {
            render_timer_reset(&renderer->stage_timers[i]);
            renderer->stats.stages[i] = (perf_stage_t){0};
        }
        return false;
    }
#else
    (void)renderer;
#endif
    if (!timer->pending)
        return false;
    GLuint available = GL_FALSE;
    glGetQueryObjectuiv(timer->query, GL_QUERY_RESULT_AVAILABLE, &available);
    if (!available)
        return false;
    timer->pending = false;
    if (timer->discard_pending) {
        timer->discard_pending = false;
        return false;
    }
    GLuint64 elapsed = 0;
#ifdef __EMSCRIPTEN__
    glGetQueryObjectui64vEXT(timer->query, GL_QUERY_RESULT, &elapsed);
#else
    glGetQueryObjectui64v(timer->query, GL_QUERY_RESULT, &elapsed);
#endif
    timer->last_ns = elapsed;
    timer->has_result = true;
    return true;
}

#ifdef __EMSCRIPTEN__
static void render_timer_reset(render_timer_t *timer)
{
    assert(timer != NULL);
    timer->pending = false;
    timer->has_result = false;
    timer->discard_pending = false;
    timer->last_ns = 0;
}
#endif
