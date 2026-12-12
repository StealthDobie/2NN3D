/* Tracks submitted work and one asynchronous elapsed-time query per renderer. */

#include <assert.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/html5_webgl.h>
#endif

#include "render_metrics.h"
#include "render_units.h"

enum { RENDER_TRIANGLE_INDICES = 3 };

/* Select the WebGL extension tokens only after enabling the extension on the current context. */
#ifdef __EMSCRIPTEN__
#define RENDER_TIME_ELAPSED GL_TIME_ELAPSED_EXT
#define RENDER_COUNTER_BITS GL_QUERY_COUNTER_BITS_EXT
#else
#define RENDER_TIME_ELAPSED GL_TIME_ELAPSED
#define RENDER_COUNTER_BITS GL_QUERY_COUNTER_BITS
#endif

/* Record one draw of the supplied mesh, repeated count times in that draw. */
static void render_count_draw(renderer_t *renderer, mesh_t mesh, size_t count);

/* Allocates a reusable query only when the elapsed-time counter has usable bits. */
static void render_timer_probe(render_timer_t *timer);

/* Discards invalid WebGL intervals or consumes an available 64-bit time. */
static void render_timer_poll(render_timer_t *timer);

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
    glDrawElements(GL_TRIANGLES, (GLsizei)mesh.index_count, GL_UNSIGNED_INT, 0);
    render_count_mesh(renderer, mesh);
}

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
    render_timer_t *timer = &renderer->timer;
    if (!timer->probed)
        render_timer_probe(timer);
    if (timer->query == 0)
        return false;
    render_timer_poll(timer);
    renderer->stats.gpu_available = timer->has_result;
    renderer->stats.gpu_ns = timer->last_ns;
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

static void render_timer_poll(render_timer_t *timer)
{
    assert(timer != NULL && timer->query != 0);
#ifdef __EMSCRIPTEN__
    GLboolean disjoint = GL_FALSE;
    glGetBooleanv(GL_GPU_DISJOINT_EXT, &disjoint);
    if (disjoint) {
        timer->pending = false;
        timer->has_result = false;
        timer->last_ns = 0;
        return;
    }
#endif
    if (!timer->pending)
        return;
    GLuint available = GL_FALSE;
    glGetQueryObjectuiv(timer->query, GL_QUERY_RESULT_AVAILABLE, &available);
    if (!available)
        return;
    GLuint64 elapsed = 0;
#ifdef __EMSCRIPTEN__
    glGetQueryObjectui64vEXT(timer->query, GL_QUERY_RESULT, &elapsed);
#else
    glGetQueryObjectui64v(timer->query, GL_QUERY_RESULT, &elapsed);
#endif
    timer->last_ns = elapsed;
    timer->has_result = true;
    timer->pending = false;
}
