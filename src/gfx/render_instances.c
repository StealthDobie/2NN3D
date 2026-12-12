/* render_instances.c: stream consecutive visible spans through a private vertex array. */

#include <assert.h>
#include <math.h>

#include "gl.h"
#include "glsl.h"
#include "mesh_layout.h"
#include "render_instances.h"
#include "render_metrics.h"
#include "render_units.h"

enum {
    INSTANCE_ROOT = 6,
    INSTANCE_SCALE = 7,
    INSTANCE_COMPONENTS = 4
};

_Static_assert(offsetof(instance_t, yaw_rad) == sizeof(vec3_t), "packed yaw");
_Static_assert(offsetof(instance_t, scale) == INSTANCE_COMPONENTS * sizeof(float), "packed root");
_Static_assert(offsetof(instance_t, tint) == offsetof(instance_t, scale) + sizeof(float),
               "packed tint");

/* A draw pass shares its borrowed lighting data, clip matrix and eye across batches.
 * Setup and target sample detection are deferred until the first visible cell. */
typedef struct {
    const render_pass_t *pass;
    scatter_view_t view;
    vec3_t wind;
    float bend_m;
    bool bound;
    bool multisampled;
} render_field_t;

/* Resolve all uniform locations once for a linked instance program. */
static void render_cache_instances(render_instances_t *state);

/* Checks finite coordinates before computing a conservative bound. */
static bool render_is_finite(vec3_t v);

/* Validates a nonempty batch and each instance span without scanning individual blades. */
static render_status_t render_check_batch(const render_batch_t *batch);

/* Configures an attribute that advances once per instance. */
static void render_divisor(GLuint slot, size_t offset);

/* Configure shared state once, after locating the first visible cell. */
static void render_batch_view(renderer_t *renderer, render_field_t *field);

/* Select the visible part of a batch. Empty batches leave all GL state alone. */
static void render_batch(renderer_t *renderer, render_field_t *field,
                         const render_batch_t *batch);

/* Bind the borrowed batch's texture, mesh attributes and material for this view. */
static void render_batch_material(renderer_t *renderer, const render_batch_t *batch,
                                  bool multisampled);

/* Merge adjacent visible spans starting at a known visible cell. */
static void render_batch_cells(renderer_t *renderer, const scatter_view_t *view,
                               const render_batch_t *batch, size_t start);

/* Uploads only the consecutive visible range and counts the resulting triangles. */
static void render_run(renderer_t *renderer, const render_batch_t *batch, size_t first,
                       size_t count);

render_status_t render_instances_init(render_instances_t *state)
{
    if (state == NULL)
        return RENDER_ERR_ARG;
    shader_status_t built = shader_build(&state->shader, GLSL_INSTANCE_VERT, GLSL_INSTANCE_FRAG);
    if (built != SHADER_OK)
        return RENDER_ERR_SHADER;
    glGenVertexArrays(1, &state->vao);
    glGenBuffers(1, &state->vbo);
    if (state->vao == 0 || state->vbo == 0) {
        render_instances_deinit(state);
        return RENDER_ERR_GL;
    }
    glBindVertexArray(state->vao);
    glBindBuffer(GL_ARRAY_BUFFER, state->vbo);
    render_divisor(INSTANCE_ROOT, offsetof(instance_t, position));
    render_divisor(INSTANCE_SCALE, offsetof(instance_t, scale));
    glBindVertexArray(0);
    render_cache_instances(state);
    return RENDER_OK;
}

void render_instances_deinit(render_instances_t *state)
{
    if (state == NULL)
        return;
    shader_deinit(&state->shader);
    glDeleteVertexArrays(1, &state->vao);
    glDeleteBuffers(1, &state->vbo);
    *state = (render_instances_t){0};
}

render_status_t render_instances_validate(const render_pass_t *pass)
{
    if (pass == NULL)
        return RENDER_ERR_ARG;
    if (pass->batch_count == 0)
        return RENDER_OK;
    if (pass->batch_count > SIZE_MAX / sizeof(render_batch_t))
        return RENDER_ERR_LIMIT;
    if (pass->batches == NULL || !render_is_finite(pass->env.wind_dir) ||
        !isfinite(pass->env.wind_time_s) || !isfinite(pass->env.wind_strength_m) ||
        pass->env.wind_strength_m < 0)
        return RENDER_ERR_ARG;
    for (size_t i = 0; i < pass->batch_count; i++) {
        const render_batch_t *batch = &pass->batches[i];
        if (batch->count == 0 && batch->cell_count == 0)
            continue;
        render_status_t status = render_check_batch(batch);
        if (status != RENDER_OK)
            return status;
    }
    return RENDER_OK;
}

void render_instances_draw(renderer_t *renderer, const render_pass_t *pass, mat4_t view_proj,
                           vec3_t eye)
{
    assert(renderer && pass);
    const render_env_t *env = &pass->env;
    vec3_t direction = vec_normalize(vec_make(env->wind_dir.x, 0, env->wind_dir.z));
    vec3_t wind = vec_scale(direction, env->wind_strength_m);
    render_field_t field = {
        .pass = pass, .view = {.view_proj = view_proj, .eye = eye},
        .wind = wind, .bend_m = vec_length(wind)
    };
    for (size_t i = 0; i < pass->batch_count; i++)
        render_batch(renderer, &field, &pass->batches[i]);
    if (!field.bound)
        return;
    glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    glEnable(GL_CULL_FACE);
    glBindVertexArray(0);
}

static void render_cache_instances(render_instances_t *state)
{
    assert(state && state->shader.program);
    state->view_proj = shader_uniform(state->shader, "u_view_proj");
    state->eye = shader_uniform(state->shader, "u_eye");
    state->wind = shader_uniform(state->shader, "u_wind");
    state->time = shader_uniform(state->shader, "u_time");
    state->distance = shader_uniform(state->shader, "u_distance");
    state->grass = shader_uniform(state->shader, "u_grass");
    state->light = shader_uniform(state->shader, "u_light");
    state->ambient = shader_uniform(state->shader, "u_ambient");
    state->albedo = shader_uniform(state->shader, "u_albedo");
    state->tint = shader_uniform(state->shader, "u_tint");
    state->cutoff = shader_uniform(state->shader, "u_cutoff");
    state->coverage = shader_uniform(state->shader, "u_coverage");
    state->fog_color = shader_uniform(state->shader, "u_fog_color");
    state->fog_density = shader_uniform(state->shader, "u_fog_density");
    state->shadow_clip = shader_uniform(state->shader, "u_shadow_clip");
    state->shadow_map = shader_uniform(state->shader, "u_shadow_map");
    state->shadow_strength = shader_uniform(state->shader, "u_shadow_strength");
    state->shadow_bias = shader_uniform(state->shader, "u_shadow_bias");
    state->shadow_filtered = shader_uniform(state->shader, "u_shadow_filtered");
}

static bool render_is_finite(vec3_t v)
{
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

static render_status_t render_check_batch(const render_batch_t *batch)
{
    assert(batch != NULL);
    if (batch->count > INT32_MAX || batch->count > (size_t)PTRDIFF_MAX / sizeof(instance_t))
        return RENDER_ERR_LIMIT;
    mesh_t mesh = batch->mesh;
    scene_material_t mat = batch->material;
    if (batch->instances == NULL || batch->cells == NULL || batch->cell_count == 0 ||
        batch->cell_count > batch->count || !mesh_is_live(mesh) || !mesh.vbo || !mesh.ebo ||
        mesh.index_count <= 0 || !isfinite(mesh.radius_m) || mesh.radius_m < 0 ||
        !batch->texture.id || !isfinite(batch->max_distance_m) || batch->max_distance_m < 0 ||
        (mat.blend != SCENE_OPAQUE && mat.blend != SCENE_CUTOUT) ||
        !(mat.cutoff >= 0 && mat.cutoff <= 1) || !render_is_finite(mat.tint) ||
        !isfinite(mat.fog_per_m) || mat.fog_per_m < 0)
        return RENDER_ERR_ARG;
    size_t end = 0;
    for (size_t i = 0; i < batch->cell_count; i++) {
        instance_cell_t cell = batch->cells[i];
        if (cell.first < end || cell.first >= batch->count || cell.count == 0 ||
            cell.count > batch->count - cell.first || !render_is_finite(cell.centre) ||
            !isfinite(cell.radius_m) || cell.radius_m < 0 ||
            !isfinite(cell.max_scale) || cell.max_scale <= 0)
            return RENDER_ERR_ARG;
        end = cell.first + cell.count;
    }
    return RENDER_OK;
}

static void render_divisor(GLuint slot, size_t offset)
{
    assert(offset < sizeof(instance_t));
    glEnableVertexAttribArray(slot);
    glVertexAttribPointer(slot, INSTANCE_COMPONENTS, GL_FLOAT, GL_FALSE,
                          (GLsizei)sizeof(instance_t), (const void *)offset);
    glVertexAttribDivisor(slot, 1);
}

static void render_batch_view(renderer_t *renderer, render_field_t *field)
{
    assert(renderer && field && !field->bound);
    GLint samples = 0;
    glGetIntegerv(GL_SAMPLES, &samples);
    field->multisampled = samples > 1;
    field->bound = true;
    const render_instances_t *state = &renderer->instances;
    render_bind_program(renderer, state->shader);
    glBindVertexArray(state->vao);
    const render_pass_t *pass = field->pass;
    const render_env_t *env = &pass->env;
    vec3_t wind = field->wind;
    mat4_t clip = field->view.view_proj;
    vec3_t eye = field->view.eye;
    glUniform3f(state->wind, wind.x, 0, wind.z);
    glUniform1f(state->time, env->wind_time_s);
    glUniformMatrix4fv(state->view_proj, 1, GL_FALSE, clip.m);
    glUniform3f(state->eye, eye.x, eye.y, eye.z);
    glUniform3f(state->light, env->light_dir.x, env->light_dir.y, env->light_dir.z);
    glUniform3f(state->fog_color, env->fog_color.x, env->fog_color.y, env->fog_color.z);
    glUniform1f(state->ambient, env->ambient);
    glUniform1f(state->shadow_strength, env->shadow.strength);
    glUniform1f(state->shadow_bias, env->shadow.bias);
    glUniform1i(state->shadow_filtered, env->shadow.filtered);
    if (env->shadow.strength > 0) {
        glUniformMatrix4fv(state->shadow_clip, 1, GL_FALSE, renderer->shadow_clip.m);
        glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_SHADOW);
        render_bind_texture(renderer, GL_TEXTURE_2D, renderer->shadow_depth);
        glUniform1i(state->shadow_map, RENDER_UNIT_SHADOW);
    } else {
        glUniform1i(state->shadow_map, RENDER_UNIT_ALBEDO);
    }
    glActiveTexture(GL_TEXTURE0 + RENDER_UNIT_ALBEDO);
    glUniform1i(state->albedo, RENDER_UNIT_ALBEDO);
}

static void render_batch(renderer_t *renderer, render_field_t *field, const render_batch_t *batch)
{
    assert(renderer && field && batch);
    scatter_view_t *view = &field->view;
    view->extent_m = batch->mesh.radius_m + (batch->grass ? field->bend_m : 0);
    view->max_distance_m = batch->max_distance_m;
    size_t start = 0;
    while (start < batch->cell_count && !scatter_is_visible(view, batch->cells[start]))
        start++;
    if (start == batch->cell_count)
        return;
    if (!field->bound)
        render_batch_view(renderer, field);
    render_batch_material(renderer, batch, field->multisampled);
    render_batch_cells(renderer, view, batch, start);
}

static void render_batch_material(renderer_t *renderer, const render_batch_t *batch,
                                  bool multisampled)
{
    assert(renderer && batch);
    const render_instances_t *state = &renderer->instances;
    scene_material_t mat = batch->material;
    bool cutout = mat.blend == SCENE_CUTOUT;
    bool coverage = cutout && multisampled;
    if (coverage)
        glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    else
        glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    if (batch->grass)
        glDisable(GL_CULL_FACE);
    else
        glEnable(GL_CULL_FACE);
    glUniform1i(state->grass, batch->grass);
    glUniform1i(state->coverage, coverage);
    glUniform1f(state->distance, batch->max_distance_m);
    glUniform1f(state->cutoff, cutout ? mat.cutoff : 0);
    glUniform1f(state->fog_density, mat.fog_per_m);
    glUniform3f(state->tint, mat.tint.x, mat.tint.y, mat.tint.z);
    render_bind_texture(renderer, GL_TEXTURE_2D, batch->texture.id);
    glBindBuffer(GL_ARRAY_BUFFER, batch->mesh.vbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, batch->mesh.ebo);
    mesh_bind_attribs();
    glBindBuffer(GL_ARRAY_BUFFER, state->vbo);
}

static void render_batch_cells(renderer_t *renderer, const scatter_view_t *view,
                               const render_batch_t *batch, size_t start)
{
    assert(renderer && view && batch && start < batch->cell_count);
    /* The caller has already tested the first visible cell. */
    size_t first = batch->cells[start].first;
    size_t count = batch->cells[start].count;
    renderer->stats.cells_visible++;
    for (size_t i = start + 1; i < batch->cell_count; i++) {
        instance_cell_t cell = batch->cells[i];
        if (!scatter_is_visible(view, cell))
            continue;
        if (first + count != cell.first) {
            render_run(renderer, batch, first, count);
            count = 0;
            first = cell.first;
        }
        count += cell.count;
        renderer->stats.cells_visible++;
    }
    render_run(renderer, batch, first, count);
}

static void render_run(renderer_t *renderer, const render_batch_t *batch, size_t first,
                       size_t count)
{
    assert(renderer && batch && first <= batch->count && count <= batch->count - first);
    GLsizeiptr bytes = (GLsizeiptr)(count * sizeof(instance_t));
    glBufferData(GL_ARRAY_BUFFER, bytes, batch->instances + first, GL_STREAM_DRAW);
    glDrawElementsInstanced(GL_TRIANGLES, batch->mesh.index_count, GL_UNSIGNED_INT, NULL,
                            (GLsizei)count);
    render_count_instances(renderer, batch->mesh, count);
}
