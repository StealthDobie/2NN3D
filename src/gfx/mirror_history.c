/* mirror_history.c: tracks the inputs to a reflected scene independently of its camera. */

#include <assert.h>
#include <string.h>

#include "mirror_history.h"
#include "radiance.h"
#include "render_visual.h"

_Static_assert(sizeof(mat4_t) == MAT_FLOATS * sizeof(float),
               "Skin palettes must contain contiguous matrix components.");

/* Reject unbounded instance data or borrowed arrays outside our fixed budgets. */
static bool mirror_history_can_track(const render_pass_t *pass);

/* A new wind time matters only if bound surfaces can actually move. */
static bool mirror_history_has_wind(const mirror_history_t *history, const render_pass_t *pass);

/* Compare only settings used to shade the reflected scene. The mix may be absent. */
static bool mirror_history_has_visual(const mirror_history_t *history,
                                      const visual_settings_t *visual);

/* Compare the shader gains of two required surfaces. */
static bool mirror_history_has_surface(const visual_surface_t *a, const visual_surface_t *b);

/* Store the optional mix by value in the required snapshot. */
static void mirror_history_store_visual(mirror_history_t *history,
                                        const visual_settings_t *visual);

/* Compare the sky, probe, environment and optional daylight of a borrowed pass. */
static bool mirror_history_has_sky(const mirror_history_t *history, const render_pass_t *pass);

/* Read the borrowed probe name, using zero for an absent probe. */
static uint32_t mirror_history_probe(const skybox_t *probe);

/* Compare the mesh and sky shader inputs of two required environments. */
static bool mirror_history_has_environment(const render_env_t *a, const render_env_t *b);

/* Compare the borrowed shadow settings that affect reflected geometry. */
static bool mirror_history_has_shadow(const shadow_cfg_t *a, const shadow_cfg_t *b);

/* Compare both required daylight samples by value. */
static bool mirror_history_has_daylight(const daylight_t *a, const daylight_t *b);

/* Compare the bounded list of borrowed local lights in submission order. */
static bool mirror_history_has_lights(const mirror_history_t *history, light_list_t list);

/* Compare the active fields of two required emitters. */
static bool mirror_history_has_light(const light_t *a, const light_t *b);

/* Compare every occupied slot, including off-screen shadow casters. */
static bool mirror_history_has_scene(const mirror_history_t *history, const scene_t *scene);

/* Compare a required slot with the same index in the captured scene. */
static bool mirror_history_has_node(const mirror_history_node_t *saved, const scene_node_t *node);

/* Return whether a required slot could contribute geometry to the capture. */
static bool mirror_history_is_drawable(const scene_node_t *node);

/* Compare mesh identity including the bounds used for culling. */
static bool mirror_history_has_mesh(mesh_t a, mesh_t b);

/* Compare the shader inputs in two borrowed materials. */
static bool mirror_history_has_material(const scene_material_t *a, const scene_material_t *b);

/* Compare the borrowed detail table with the captured levels, when present. */
static bool mirror_history_has_detail(const mirror_history_node_t *saved,
                                      const scene_detail_t *detail);

/* Compare the borrowed main pass skin bindings with the captured poses. */
static bool mirror_history_has_skins(const mirror_history_t *history, const render_pass_t *pass);

/* Snapshot all drawables without retaining a borrowed detail table. */
static void mirror_history_store_scene(mirror_history_t *history, const scene_t *scene);

/* Copy a required slot without reading the contents of a vacant node. */
static void mirror_history_store_node(mirror_history_node_t *saved, const scene_node_t *node);

/* Copy the bounded skin matrices from the borrowed pass into owned storage. */
static void mirror_history_store_skins(mirror_history_t *history, const render_pass_t *pass);

bool mirror_history_matches(const mirror_history_t *history, const render_pass_t *pass)
{
    assert(history && pass && pass->scene);
    if (!history->valid || !mirror_history_can_track(pass))
        return false;
    if (history->width_px != pass->width_px || history->height_px != pass->height_px ||
        history->force_rgba8 != pass->force_rgba8)
        return false;
    const radiance_pass_t *light = pass->radiance;
    if (history->field_revision != radiance_revision(light))
        return false;
    if (light && (history->baked != light->baked || history->realtime != light->realtime ||
                  history->traced != light->traced))
        return false;
    return history->cloud_phase == visual_cloud_phase(pass) &&
           mirror_history_has_wind(history, pass) &&
           mirror_history_has_visual(history, pass->visual) &&
           mirror_history_has_sky(history, pass) &&
           mirror_history_has_lights(history, pass->local_lights) &&
           mirror_history_has_scene(history, pass->scene) &&
           mirror_history_has_skins(history, pass);
}

void mirror_history_store(mirror_history_t *history, const render_pass_t *pass)
{
    assert(history && pass && pass->scene);
    history->valid = mirror_history_can_track(pass);
    if (!history->valid)
        return;
    history->width_px = pass->width_px;
    history->height_px = pass->height_px;
    history->force_rgba8 = pass->force_rgba8;
    const radiance_pass_t *light = pass->radiance;
    history->field_revision = radiance_revision(light);
    if (light) {
        history->baked = light->baked;
        history->realtime = light->realtime;
        history->traced = light->traced;
    }
    history->cloud_phase = visual_cloud_phase(pass);
    mirror_history_store_visual(history, pass->visual);
    history->env = pass->env;
    history->wind_node_count = pass->wind_node_count;
    for (size_t i = 0; i < pass->wind_node_count; ++i) {
        history->wind_nodes[i] = pass->wind_nodes[i];
    }
    history->has_daylight = pass->daylight != NULL;
    if (pass->daylight)
        history->daylight = *pass->daylight;
    history->has_sky = pass->sky != NULL;
    if (pass->sky)
        history->sky = *pass->sky;
    history->probe = mirror_history_probe(pass->reflection_probe);
    history->light_count = pass->local_lights.count;
    for (size_t i = 0; i < history->light_count; ++i) {
        history->lights[i] = pass->local_lights.lights[i];
    }
    mirror_history_store_scene(history, pass->scene);
    mirror_history_store_skins(history, pass);
}

static bool mirror_history_can_track(const render_pass_t *pass)
{
    assert(pass && pass->scene);
    const scene_t *scene = pass->scene;
    if (pass->batch_count || scene->count > SCENE_MAX_NODES)
        return false;
    light_list_t list = pass->local_lights;
    if (list.count > MIRROR_HISTORY_LIGHTS || (list.count && !list.lights))
        return false;
    if (pass->wind_node_count > scene->count || (pass->wind_node_count && !pass->wind_nodes))
        return false;
    if (pass->skin_count > MIRROR_HISTORY_SKINS || pass->skin_count > scene->count ||
        (pass->skin_count && !pass->skins))
        return false;
    for (size_t i = 0; i < pass->skin_count; ++i) {
        const render_skin_t *skin = &pass->skins[i];
        if (!skin->matrices || !skin->count || skin->count > MIRROR_HISTORY_JOINTS)
            return false;
    }
    return true;
}

static bool mirror_history_has_wind(const mirror_history_t *history, const render_pass_t *pass)
{
    assert(history && pass);
    if (history->wind_node_count != pass->wind_node_count)
        return false;
    if (!pass->wind_node_count)
        return true;
    for (size_t i = 0; i < pass->wind_node_count; ++i) {
        if (history->wind_nodes[i].slot != pass->wind_nodes[i].slot ||
            history->wind_nodes[i].generation != pass->wind_nodes[i].generation)
            return false;
    }
    const render_env_t *a = &history->env;
    const render_env_t *b = &pass->env;
    if (a->wind_strength_m != b->wind_strength_m || a->wind_dir.x != b->wind_dir.x ||
        a->wind_dir.z != b->wind_dir.z)
        return false;
    return b->wind_strength_m == 0 || (b->wind_dir.x == 0 && b->wind_dir.z == 0) ||
           a->wind_time_s == b->wind_time_s;
}

static bool mirror_history_has_visual(const mirror_history_t *history,
                                      const visual_settings_t *visual)
{
    assert(history);
    if (!visual)
        return !history->has_visual;
    assert(visual->override_count <= SCENE_MAX_NODES);
    if (!history->has_visual || history->fill != visual->fill || history->rim != visual->rim ||
        history->haze != visual->haze || history->volumetrics != visual->volumetrics ||
        history->cloudshadow != visual->cloudshadow ||
        history->override_count != visual->override_count ||
        !mirror_history_has_surface(&history->surface, &visual->surface))
        return false;
    for (size_t i = 0; i < history->override_count; ++i) {
        const visual_override_t *saved = &history->overrides[i];
        const visual_override_t *current = &visual->overrides[i];
        if (saved->node.slot != current->node.slot ||
            saved->node.generation != current->node.generation ||
            !mirror_history_has_surface(&saved->surface, &current->surface))
            return false;
    }
    return true;
}

static bool mirror_history_has_surface(const visual_surface_t *a, const visual_surface_t *b)
{
    assert(a && b);
    return a->wet == b->wet && a->sheen == b->sheen && a->beads == b->beads &&
           a->moss == b->moss && a->metal == b->metal && a->roughness == b->roughness &&
           a->shadow == b->shadow && a->detail == b->detail && a->emission == b->emission &&
           a->spill == b->spill && a->baked == b->baked && a->realtime == b->realtime &&
           a->traced == b->traced && a->microrelief == b->microrelief &&
           a->crevice == b->crevice && a->bounce == b->bounce && a->probes == b->probes;
}

static void mirror_history_store_visual(mirror_history_t *history,
                                        const visual_settings_t *visual)
{
    assert(history);
    history->has_visual = visual != NULL;
    if (!visual)
        return;
    assert(visual->override_count <= SCENE_MAX_NODES);
    history->surface = visual->surface;
    history->fill = visual->fill;
    history->rim = visual->rim;
    history->haze = visual->haze;
    history->volumetrics = visual->volumetrics;
    history->cloudshadow = visual->cloudshadow;
    history->override_count = visual->override_count;
    for (size_t i = 0; i < visual->override_count; ++i) {
        history->overrides[i] = visual->overrides[i];
    }
}

static bool mirror_history_has_sky(const mirror_history_t *history, const render_pass_t *pass)
{
    assert(history && pass);
    if (!mirror_history_has_environment(&history->env, &pass->env) ||
        history->probe != mirror_history_probe(pass->reflection_probe))
        return false;
    if (history->has_daylight != (pass->daylight != NULL))
        return false;
    if (pass->daylight)
        return mirror_history_has_daylight(&history->daylight, pass->daylight);
    const skybox_t *sky = pass->sky;
    if (history->has_sky != (sky != NULL))
        return false;
    return !sky || (history->sky.texture.id == sky->texture.id &&
                    mirror_history_has_mesh(history->sky.mesh, sky->mesh));
}

static uint32_t mirror_history_probe(const skybox_t *probe)
{
    return probe ? probe->texture.id : 0;
}

static bool mirror_history_has_environment(const render_env_t *a, const render_env_t *b)
{
    assert(a && b);
    /* Post effects and receiver time run after reflection sampling. Wind belongs
     * to instance batches, which always redraw. */
    return vec_near(a->clear_color, b->clear_color, 0) &&
           vec_near(a->fog_color, b->fog_color, 0) && vec_near(a->light_dir, b->light_dir, 0) &&
           vec_near(a->sun_color, b->sun_color, 0) && a->sun_intensity == b->sun_intensity &&
           a->ambient == b->ambient && a->sky_intensity == b->sky_intensity &&
           vec_near(a->sky_ambient, b->sky_ambient, 0) &&
           a->reflection_strength == b->reflection_strength &&
           mirror_history_has_shadow(&a->shadow, &b->shadow);
}

static bool mirror_history_has_shadow(const shadow_cfg_t *a, const shadow_cfg_t *b)
{
    assert(a && b);
    if (a->strength != b->strength)
        return false;
    if (a->strength == 0)
        return true;
    if (a->bias != b->bias || a->filtered != b->filtered || a->size_px != b->size_px ||
        a->cascades != b->cascades)
        return false;
    if (!a->cascades)
        return vec_near(a->center, b->center, 0) && a->radius_m == b->radius_m;
    return a->distance_m == b->distance_m && a->split_blend == b->split_blend &&
           a->debug_cascades == b->debug_cascades;
}

static bool mirror_history_has_daylight(const daylight_t *a, const daylight_t *b)
{
    assert(a && b);
    const daylight_colors_t *left = &a->colors;
    const daylight_colors_t *right = &b->colors;
    return a->cloud_cover == b->cloud_cover && vec_near(a->direction, b->direction, 0) &&
           vec_near(left->zenith, right->zenith, 0) && vec_near(left->horizon, right->horizon, 0) &&
           vec_near(left->ground, right->ground, 0) && vec_near(left->sun, right->sun, 0) &&
           left->intensity == right->intensity && left->falloff_per_m == right->falloff_per_m;
}

static bool mirror_history_has_lights(const mirror_history_t *history, light_list_t list)
{
    assert(history && list.count <= MIRROR_HISTORY_LIGHTS);
    if (history->light_count != list.count)
        return false;
    for (size_t i = 0; i < list.count; ++i) {
        if (!mirror_history_has_light(&history->lights[i], &list.lights[i]))
            return false;
    }
    return true;
}

static bool mirror_history_has_light(const light_t *a, const light_t *b)
{
    assert(a && b);
    if (a->type != b->type || !vec_near(a->position, b->position, 0) ||
        !vec_near(a->color, b->color, 0) || a->intensity != b->intensity ||
        a->range_m != b->range_m)
        return false;
    if (a->type == LIGHT_POINT)
        return true;
    return vec_near(a->direction, b->direction, 0) && a->inner_rad == b->inner_rad &&
           a->outer_rad == b->outer_rad;
}

static bool mirror_history_has_scene(const mirror_history_t *history, const scene_t *scene)
{
    assert(history && scene && scene->count <= SCENE_MAX_NODES);
    if (history->node_count != scene->count)
        return false;
    for (size_t i = 0; i < scene->count; ++i) {
        if (!mirror_history_has_node(&history->nodes[i], &scene->nodes[i]))
            return false;
    }
    return true;
}

static bool mirror_history_has_node(const mirror_history_node_t *saved, const scene_node_t *node)
{
    assert(saved && node);
    if (!mirror_history_is_drawable(node))
        return !saved->drawable;
    return saved->drawable && saved->generation == node->generation &&
           saved->texture == node->texture.id && mirror_history_has_mesh(saved->mesh, node->mesh) &&
           memcmp(saved->world.m, node->world.m, sizeof saved->world.m) == 0 &&
           mirror_history_has_material(&saved->material, &node->material) &&
           mirror_history_has_detail(saved, node->detail);
}

static bool mirror_history_is_drawable(const scene_node_t *node)
{
    assert(node);
    if (!node->occupied || !node->visible || !node->mesh.vao || !node->texture.id)
        return false;
    return node->material.blend != SCENE_BLENDED || node->material.opacity != 0;
}

static bool mirror_history_has_mesh(mesh_t a, mesh_t b)
{
    return a.vao == b.vao && a.vbo == b.vbo && a.ebo == b.ebo && a.index_count == b.index_count &&
           a.radius_m == b.radius_m && a.skin_vbo == b.skin_vbo && a.joint_count == b.joint_count;
}

static bool mirror_history_has_material(const scene_material_t *a, const scene_material_t *b)
{
    assert(a && b);
    return vec_near(a->tint, b->tint, 0) && a->fog_per_m == b->fog_per_m &&
           a->blend == b->blend && a->cutoff == b->cutoff && a->opacity == b->opacity &&
           a->no_shadow == b->no_shadow && a->ggx == b->ggx &&
           a->metallic == b->metallic && a->roughness == b->roughness &&
           a->metallic_roughness.id == b->metallic_roughness.id &&
           a->occlusion_strength == b->occlusion_strength &&
           a->normal_map.id == b->normal_map.id && a->normal_scale == b->normal_scale &&
           vec_near(a->emissive, b->emissive, 0) && a->emissive_strength == b->emissive_strength &&
           a->emissive_map.id == b->emissive_map.id;
}

static bool mirror_history_has_detail(const mirror_history_node_t *saved,
                                      const scene_detail_t *detail)
{
    assert(saved);
    if (!detail)
        return !saved->has_detail;
    const scene_detail_t *old = &saved->detail;
    if (!saved->has_detail || detail->count >= SCENE_MAX_LODS || old->count != detail->count ||
        old->finest != detail->finest || old->min_radius_px != detail->min_radius_px ||
        old->max_distance_m != detail->max_distance_m)
        return false;
    for (size_t i = 0; i < detail->count; ++i) {
        if (old->levels[i].below_px != detail->levels[i].below_px ||
            !mirror_history_has_mesh(old->levels[i].mesh, detail->levels[i].mesh))
            return false;
    }
    return true;
}

static bool mirror_history_has_skins(const mirror_history_t *history, const render_pass_t *pass)
{
    assert(history && pass && pass->skin_count <= MIRROR_HISTORY_SKINS);
    if (history->skin_count != pass->skin_count)
        return false;
    for (size_t i = 0; i < pass->skin_count; ++i) {
        const render_skin_t *skin = &pass->skins[i];
        const mirror_history_skin_t *saved = &history->skins[i];
        if (skin->node.slot != saved->node.slot ||
            skin->node.generation != saved->node.generation || skin->count != saved->count ||
            memcmp(saved->matrices, skin->matrices, skin->count * sizeof(mat4_t)))
            return false;
    }
    return true;
}

static void mirror_history_store_scene(mirror_history_t *history, const scene_t *scene)
{
    assert(history && scene && scene->count <= SCENE_MAX_NODES);
    history->node_count = scene->count;
    for (size_t i = 0; i < scene->count; ++i) {
        mirror_history_store_node(&history->nodes[i], &scene->nodes[i]);
    }
}

static void mirror_history_store_node(mirror_history_node_t *saved, const scene_node_t *node)
{
    assert(saved && node);
    saved->drawable = mirror_history_is_drawable(node);
    if (!saved->drawable)
        return;
    saved->generation = node->generation;
    saved->world = node->world;
    saved->mesh = node->mesh;
    saved->texture = node->texture.id;
    saved->material = node->material;
    saved->has_detail = node->detail != NULL;
    if (node->detail)
        saved->detail = *node->detail;
}

static void mirror_history_store_skins(mirror_history_t *history, const render_pass_t *pass)
{
    assert(history && pass && pass->skin_count <= MIRROR_HISTORY_SKINS);
    history->skin_count = pass->skin_count;
    for (size_t i = 0; i < pass->skin_count; ++i) {
        const render_skin_t *skin = &pass->skins[i];
        mirror_history_skin_t *saved = &history->skins[i];
        assert(skin->count <= MIRROR_HISTORY_JOINTS);
        saved->node = skin->node;
        saved->count = skin->count;
        memcpy(saved->matrices, skin->matrices, skin->count * sizeof(mat4_t));
    }
}
