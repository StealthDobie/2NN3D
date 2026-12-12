/* render_instances.c: stream consecutive visible spans through a private vertex array. */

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
    INSTANCE_COMPONENTS = 4,
    INSTANCE_TRIANGLE = 3
};

_Static_assert(offsetof(instance_t, yaw_rad) == sizeof(vec3_t), "packed yaw");
_Static_assert(offsetof(instance_t, scale) == INSTANCE_COMPONENTS * sizeof(float), "packed root");
_Static_assert(offsetof(instance_t, tint) == offsetof(instance_t, scale) + sizeof(float),
               "packed tint");

/* Checks finite coordinates before computing a conservative bound. */
static bool render_finite(vec3_t v);

/* Validates a nonempty batch and each instance span without scanning individual blades. */
static render_status_t render_check_batch(const render_batch_t *batch);

/* Configures an attribute that advances once per instance. */
static void render_divisor(GLuint slot, size_t offset);

/* Apply pass-wide lighting, shadow sampling and wind at the first visible batch. */
static void render_batch_view(renderer_t *renderer, const render_pass_t *pass, mat4_t clip,
                              vec3_t eye, vec3_t wind);

/* Issues one mesh and material, merging adjacent visible cells. */
static void render_batch(renderer_t *renderer, const render_batch_t *batch, mat4_t clip,
                         vec3_t eye, size_t start, float extent, bool multisampled);

/* Uploads only the consecutive visible range and counts the resulting triangles. */
static void render_run(renderer_t *renderer, const render_batch_t *batch, size_t first,
                       size_t count);

render_status_t render_instances_init(render_instances_t *state)
{
    if (shader_build(&state->shader, GLSL_INSTANCE_VERT, GLSL_INSTANCE_FRAG) != SHADER_OK)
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
    return RENDER_OK;
}

void render_instances_deinit(render_instances_t *state)
{
    shader_deinit(&state->shader);
    glDeleteVertexArrays(1, &state->vao);
    glDeleteBuffers(1, &state->vbo);
    *state = (render_instances_t){0};
}

render_status_t render_instances_validate(const render_pass_t *pass)
{
    if (pass->batch_count == 0)
        return RENDER_OK;
    if (pass->batch_count > SIZE_MAX / sizeof(render_batch_t))
        return RENDER_ERR_LIMIT;
    if (pass->batches == NULL || !render_finite(pass->env.wind_dir) ||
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
    const render_env_t *env = &pass->env;
    vec3_t wind = vec_normalize(vec_make(env->wind_dir.x, 0, env->wind_dir.z));
    wind = vec_scale(wind, env->wind_strength_m);
    float bend = vec_length(wind);
    bool bound = false;
    GLint samples = 0;
    for (size_t i = 0; i < pass->batch_count; i++) {
        const render_batch_t *batch = &pass->batches[i];
        if (!batch->cell_count)
            continue;
        float extent = batch->mesh.radius_m + (batch->grass ? bend : 0);
        size_t start = 0;
        while (start < batch->cell_count &&
               !scatter_visible(batch->cells[start], view_proj, eye, extent, batch->max_distance_m))
            start++;
        if (start == batch->cell_count)
            continue;
        if (!bound) {
            glGetIntegerv(GL_SAMPLES, &samples);
            render_bind_program(renderer, renderer->instances.shader);
            glBindVertexArray(renderer->instances.vao);
            render_batch_view(renderer, pass, view_proj, eye, wind);
            bound = true;
        }
        render_batch(renderer, batch, view_proj, eye, start, extent, samples > 1);
    }
    if (!bound)
        return;
    glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    glEnable(GL_CULL_FACE);
    glBindVertexArray(0);
}

static bool render_finite(vec3_t v)
{
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

static render_status_t render_check_batch(const render_batch_t *batch)
{
    if (batch->count > INT32_MAX || batch->count > (size_t)PTRDIFF_MAX / sizeof(instance_t))
        return RENDER_ERR_LIMIT;
    mesh_t mesh = batch->mesh;
    scene_material_t mat = batch->material;
    if (batch->instances == NULL || batch->cells == NULL || batch->cell_count == 0 ||
        batch->cell_count > batch->count || !mesh_is_live(mesh) || !mesh.vbo || !mesh.ebo ||
        mesh.index_count <= 0 || !isfinite(mesh.radius_m) || mesh.radius_m < 0 ||
        !batch->texture.id || !isfinite(batch->max_distance_m) || batch->max_distance_m < 0 ||
        (mat.blend != SCENE_OPAQUE && mat.blend != SCENE_CUTOUT) ||
        !(mat.cutoff >= 0 && mat.cutoff <= 1) || !render_finite(mat.tint) ||
        !isfinite(mat.fog_per_m) || mat.fog_per_m < 0)
        return RENDER_ERR_ARG;
    size_t end = 0;
    for (size_t i = 0; i < batch->cell_count; i++) {
        instance_cell_t cell = batch->cells[i];
        if (cell.first < end || cell.first >= batch->count || cell.count == 0 ||
            cell.count > batch->count - cell.first || !render_finite(cell.centre) ||
            !isfinite(cell.radius_m) || cell.radius_m < 0 ||
            !isfinite(cell.max_scale) || cell.max_scale <= 0)
            return RENDER_ERR_ARG;
        end = cell.first + cell.count;
    }
    return RENDER_OK;
}

static void render_divisor(GLuint slot, size_t offset)
{
    glEnableVertexAttribArray(slot);
    glVertexAttribPointer(slot, INSTANCE_COMPONENTS, GL_FLOAT, GL_FALSE,
                          (GLsizei)sizeof(instance_t), (const void *)offset);
    glVertexAttribDivisor(slot, 1);
}

static void render_batch_view(renderer_t *renderer, const render_pass_t *pass, mat4_t clip,
                              vec3_t eye, vec3_t wind)
{
    const render_instances_t *state = &renderer->instances;
    const render_env_t *env = &pass->env;
    glUniform3f(state->wind, wind.x, 0, wind.z);
    glUniform1f(state->time, env->wind_time_s);
    glUniformMatrix4fv(state->view_proj, 1, GL_FALSE, clip.m);
    glUniform3f(state->eye, eye.x, eye.y, eye.z);
    glUniform3f(state->light, env->light_dir.x, env->light_dir.y, env->light_dir.z);
    glUniform3f(state->fog_color, env->fog_color.x, env->fog_color.y, env->fog_color.z);
    glUniform1f(state->ambient, env->ambient);
    glUniform1f(state->shadow_strength, env->shadow.strength);
    glUniform1f(state->shadow_bias, env->shadow.bias);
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

static void render_batch(renderer_t *renderer, const render_batch_t *batch, mat4_t clip,
                         vec3_t eye, size_t start, float extent, bool multisampled)
{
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
    /* The caller has already tested the first visible cell. */
    size_t first = batch->cells[start].first;
    size_t count = batch->cells[start].count;
    renderer->stats.cells_visible++;
    for (size_t i = start + 1; i < batch->cell_count; i++) {
        instance_cell_t cell = batch->cells[i];
        if (!scatter_visible(cell, clip, eye, extent, batch->max_distance_m))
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
    GLsizeiptr bytes = (GLsizeiptr)(count * sizeof(instance_t));
    glBufferData(GL_ARRAY_BUFFER, bytes, batch->instances + first, GL_STREAM_DRAW);
    glDrawElementsInstanced(GL_TRIANGLES, batch->mesh.index_count, GL_UNSIGNED_INT, NULL,
                            (GLsizei)count);
    renderer->stats.draw_calls++;
    renderer->stats.instances_drawn += count;
    renderer->stats.triangles += (uint64_t)count *
                                  (uint64_t)(batch->mesh.index_count / INSTANCE_TRIANGLE);
}
