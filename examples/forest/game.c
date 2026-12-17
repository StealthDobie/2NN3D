#include "nn3d/game.h"
#include "nn3d/host.h"
#include "nn3d/mesh_gpu.h"
#include "nn3d/render.h"
#include "nn3d/surface.h"
#include "nn3d/texture.h"
#include "nn3d/window.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    WIDTH = 1280, HEIGHT = 720, PATH_SIZE = 2048, SHADOW_SIZE = 3072,
    PROBE_SIZE = 640, COLUMNS = 3, ROWS = 2,
    HISTORY = 2, JITTER = 8, CAPTURE_FRAME = 12, CHANNELS = 4,
    MAX_VERTICES = 4000000, MAX_INDICES = 18000000,
    ARG_PATH = 2, ARG_VIEW, WALK_FRAMES = 42, ROUTE_LIMIT = 160,
    SUPER_DIVISOR = 2, SHADER_ROOM = 32768, FILTER_LEVEL = 8,
    LEAVES = 0, FINISH, SUN, COLOR, DEPTH, PREVIOUS, MATERIAL, DETAIL, PROBE, SKY
};
static const float offsets[JITTER][2] = {
    {0,-.167f}, {-.25f,.167f}, {.25f,-.389f}, {-.375f,-.056f},
    {.125f,.278f}, {-.125f,-.278f}, {.375f,.056f}, {-.4375f,.389f}
};
static const float bob_rate = 2.6f, response = 9;
static const float walk_step = 1.0f/60, test_pan = 1.35f, head_start = 3;
static const float overlook = -14, overlook_yaw = -.38f, gate = -26;
static const float slope = .064f, frequency = .28f, bend = 2, drift = .34f;
static const float uphill_start = 5, uphill_radius = 6, uphill_rate = .148f;
static const float station_span = 4, approach = .06f;
static const float start = 6.5f, eye_height = 1.56f, speed = 3.6f, sprint = 6.4f;
static const float turn = .0021f, limit = 1.46f, pitch = -.093f, yaw = .084f;
static const float ndc_span = 2;
static const float max_step = .075f, seconds = 1e-9f, edge = 2.75f, west = -2.58f;
static const float min_z = -38, max_z = 15, near_plane = .08f, far_plane = 230, fov = .96f;
static const float survey_x = -.43f, survey_z = 4.18f;
static const float service_yaw = .71f, service_x = 1.49f, service_z = 10;
static const float turn_delay = 2.4f, patrol_start = 2.45f;
static const float range = 36, span = 85, center = -9, cycles_per_meter = 1.25f, pace = .149f;
static const float robot_lane = -.29f, sole = .01f, skew = .9f;
static const vec3_t sunlight = {.49f, .8f, -.16f};
static const vec3_t probe_eye = {-.7f, 1.36f, 1.1f};
static const float quarter = .5f, close_z = 5.11f, close_yaw = -.034f, close_pitch = -.33f;

struct game {
    window_t *window;
    input_t input;
    mesh_t valley, scout, triangle, hands;
    texture_t leaves, finish, material, detail, fabric, sky;
    shader_t depth, light, resolve, display;
    surface_t sun, scene, history[HISTORY], probe;
    mat4_t previous, shadow;
    float x, z, yaw, pitch, time, bob, amount;
    uint64_t ticks;
    unsigned frame;
    bool scripted, route_test, reached, finished;
    const char *capture;
};

/* Resolve one sibling file by name. */
static bool asset(char *path, const char *name);
/* Validate and upload the offline interleaved buffers. */
static bool load(mesh_t *mesh, const char *name);
/* Compile a shader pair beside the executable. */
static bool program(shader_t *shader, const char *vertex, const char *fragment);
/* Prepare fixed GPU resources after opening the window. */
static bool prepare(game_t *g);
/* Replace size-dependent targets and invalidate history. */
static bool resize(game_t *g, int width, int height);
/* Centre of the walkable lane. */
static float road(float z);
/* Integrate mouse look, walking and the patrol clock. */
static void walk(game_t *g);
/* Draw the same posed geometry into either light or eye space. */
static void geometry(game_t *g, shader_t shader, mat4_t clip);
/* Cache the static surroundings in six square perspective tiles. */
static void capture_probe(game_t *g);
/* Bind the shared material and illumination inputs for the current eye. */
static void lighting(game_t *g, vec3_t eye, bool baking);
/* Read a diagnostic frame before swapping. */
static bool capture(const char *path, int width, int height);

game_status_t game_create(game_t **out, int argc, char **argv)
{
    game_t *g = calloc(1, sizeof(*g));
    *out = g;
    if (!g)
        return GAME_ERR;
    g->z = start;
    g->yaw = yaw;
    g->pitch = pitch;
    if (argc >= ARG_PATH && !strcmp(argv[1], "--self-test")) {
        g->capture = argc > ARG_PATH ? argv[ARG_PATH] : "station.ppm";
        const char *view = argc > ARG_VIEW ? argv[ARG_VIEW] : "";
        g->scripted = !strcmp(view, "walk");
        g->route_test = !strcmp(view, "route");
        if (g->scripted)
            g->time = turn_delay + head_start;
        if (!strcmp(view, "valley")) {
            g->z = overlook;
            g->x = road(g->z);
            g->yaw = overlook_yaw;
            g->pitch = 0;
        } else if (!strcmp(view, "close")) {
            g->z = close_z;
            g->yaw = close_yaw;
            g->pitch = close_pitch;
        } else if (!strcmp(view, "team")) {
            g->z = survey_z;
            g->x = survey_x;
            g->yaw = MAT_PI;
        } else if (!strcmp(view, "service")) {
            g->z = service_z;
            g->x = service_x;
            g->yaw = service_yaw;
        } else if (!strcmp(view, "reverse")) {
            g->z = -start;
            g->x = road(g->z);
            g->yaw = MAT_PI;
        }
    }
    window_cfg_t cfg = {"Northfall   /   Station 07", WIDTH, HEIGHT, !g->capture};
    if (input_init(&g->input, (input_map_t){0}) != INPUT_OK ||
        window_create(&g->window, cfg) != WINDOW_OK || !prepare(g)) {
        fprintf(stderr, "Station startup failed: %s\n", window_last_error());
        return GAME_ERR;
    }
    g->ticks = host_ticks_ns();
    return GAME_OK;
}

static bool asset(char *path, const char *name)
{
    const char *base = host_base_path();
    if (!base)
        return false;
    int len = snprintf(path, PATH_SIZE, "%s%s", base, name);
    return len > 0 && len < PATH_SIZE;
}

static bool load(mesh_t *mesh, const char *name)
{
    char path[PATH_SIZE];
    FILE *f = asset(path, name) ? fopen(path, "rb") : NULL;
    if (!f)
        return false;
    uint32_t nv = 0, ni = 0;
    mesh_cpu_t cpu = {0};
    bool ok = fread(&nv, sizeof nv, 1, f) && fread(&ni, sizeof ni, 1, f)
           && nv && nv <= MAX_VERTICES && ni && ni <= MAX_INDICES;
    if (ok) {
        cpu.vertex_count = nv;
        cpu.index_count = ni;
        cpu.vertices = calloc(nv, sizeof(*cpu.vertices));
        cpu.indices = calloc(ni, sizeof(*cpu.indices));
        ok = cpu.vertices && cpu.indices &&
             fread(cpu.vertices, sizeof(*cpu.vertices), nv, f) == nv &&
             fread(cpu.indices, sizeof(*cpu.indices), ni, f) == ni;
        for (size_t i = 0; ok && i < ni; ++i)
            ok = cpu.indices[i] < nv;
        if (ok)
            ok = mesh_upload(mesh, &cpu) == MESH_OK;
    }
    mesh_cpu_deinit(&cpu);
    fclose(f);
    return ok;
}

static bool program(shader_t *shader, const char *vertex, const char *fragment)
{
    char v[PATH_SIZE], f[PATH_SIZE];
    size_t n = 0;
    char *vs = calloc(SHADER_ROOM, 1);
    char *fs = calloc(SHADER_ROOM, 1);
    bool ok = vs && fs && asset(v, vertex) && asset(f, fragment) &&
              host_read_file(vs, &n, SHADER_ROOM-1, v) == HOST_OK &&
              host_read_file(fs, &n, SHADER_ROOM-1, f) == HOST_OK &&
              shader_build(shader, vs, fs) == SHADER_OK;
    free(vs);
    free(fs);
    return ok;
}

static bool prepare(game_t *g)
{
    char path[PATH_SIZE];
    mesh_vertex_t vertices[] = {{.px=-1,.py=-1}, {.px=3,.py=-1}, {.px=-1,.py=3}};
    uint32_t indices[] = {0, 1, 2};
    mesh_cpu_t tri = {vertices, indices, MESH_TRIANGLE_CORNERS, MESH_TRIANGLE_CORNERS};
    mat4_t camera, view;
    vec3_t target = vec_make(0, 0, center);
    mat_camera_world(&camera, vec_add(target, sunlight), target, vec_up());
    mat_rigid_inverse(&view, camera);
    g->shadow = mat_mul(mat_scale(vec_make(1/range, 1/range, -1/span)), view);
    g->previous = mat_identity();
    return program(&g->depth, "world.vert", "sun.frag") &&
           program(&g->light, "world.vert", "light.frag") &&
           program(&g->resolve, "screen.vert", "resolve.frag") &&
           program(&g->display, "screen.vert", "display.frag") &&
           asset(path, "overcast.jpg") &&
           texture_load_2d(&g->sky, path, TEXTURE_LINEAR) == TEXTURE_OK &&
           asset(path, "material.png") &&
           texture_load_2d(&g->material, path, TEXTURE_LINEAR) == TEXTURE_OK &&
           asset(path, "detail.png") &&
           texture_load_2d(&g->detail, path, TEXTURE_LINEAR) == TEXTURE_OK &&
           texture_set_anisotropy(g->material, FILTER_LEVEL) == TEXTURE_OK &&
           texture_set_anisotropy(g->detail, FILTER_LEVEL) == TEXTURE_OK &&
           asset(path, "leaves.png") &&
           texture_load_2d(&g->leaves, path, TEXTURE_LINEAR) == TEXTURE_OK &&
           asset(path, "finish.png") &&
           texture_load_2d(&g->finish, path, TEXTURE_LINEAR) == TEXTURE_OK &&
           asset(path, "hands.jpg") &&
           texture_load_2d(&g->fabric, path, TEXTURE_LINEAR) == TEXTURE_OK &&
           load(&g->hands, "hands.bin") &&
           load(&g->valley, "valley.bin") && load(&g->scout, "scout.bin") &&
           mesh_upload(&g->triangle, &tri) == MESH_OK &&
           surface_init(&g->probe, COLUMNS*PROBE_SIZE, ROWS*PROBE_SIZE) == SURFACE_OK &&
           surface_init(&g->sun, SHADOW_SIZE, SHADOW_SIZE) == SURFACE_OK;
}

static bool resize(game_t *g, int width, int height)
{
    surface_deinit(&g->scene);
    for (int i = 0; i < HISTORY; ++i) {
        surface_deinit(&g->history[i]);
        if (surface_init(&g->history[i], width, height) != SURFACE_OK)
            return false;
    }
    g->frame = 0;
    /* Keep the temporal buffers at drawable size. The higher-resolution
     * coverage pass reduces crawling edges on thin foliage and moving silhouettes. */
#ifndef __EMSCRIPTEN__
    if (width <= WIDTH && height <= HEIGHT) {
        width += width/SUPER_DIVISOR;
        height += height/SUPER_DIVISOR;
    }
#endif
    return surface_init(&g->scene, width, height) == SURFACE_OK;
}

input_t *game_input(game_t *g)
{
    return &g->input;
}

static float road(float z)
{
    float arc = fmaxf(0, z-uphill_start)*uphill_rate;
    if (z > 0)
        return approach*z + uphill_radius*(1-cosf(arc));
    return -drift*z - bend*(1-cosf(z*frequency));
}

static void walk(game_t *g)
{
    uint64_t now = host_ticks_ns();
    float dt = fminf(max_step, (float)(now - g->ticks)*seconds);
    g->ticks = now;
    if (g->capture && !g->scripted && !g->route_test)
        return;
    if (g->scripted) {
        dt = walk_step;
        g->input.held[INPUT_KEY_W] = true;
        g->input.delta_x = test_pan;
        g->input.delta_y = 0;
    }
    if (g->route_test) {
        dt = max_step;
        g->input.held[INPUT_KEY_W] = !g->reached;
        g->input.held[INPUT_KEY_S] = g->reached;
        g->input.held[INPUT_KEY_LSHIFT] = true;
    }
    g->time += dt;
    g->yaw -= g->input.delta_x*turn;
    g->pitch = fmaxf(-limit, fminf(limit, g->pitch - g->input.delta_y*turn));
    bool *key = g->input.held;
    float a = (float)(key[INPUT_KEY_W] - key[INPUT_KEY_S]);
    float b = (float)(key[INPUT_KEY_D] - key[INPUT_KEY_A]);
    float step = dt*(key[INPUT_KEY_LSHIFT] ? sprint : speed)/fmaxf(1, hypotf(a, b));
    float movement = fminf(1, hypotf(a, b));
    g->amount += (movement-g->amount)*fminf(1, response*dt);
    g->bob += step*movement*bob_rate;
    float c = cosf(g->yaw), s = sinf(g->yaw);
    g->z = fminf(max_z, fmaxf(min_z, g->z - step*(a*c + b*s)));
    float lane = road(g->z);
    float left = lane - edge;
    if (fabsf(g->z) < station_span)
        left = fmaxf(left, west);
    g->x = fmaxf(left, fminf(lane + edge, g->x + step*(b*c - a*s)));
    if (!g->reached && g->z <= gate) {
        g->reached = true;
        window_set_title(g->window, "Northfall   /   Return to Station 07");
    }
    if (g->reached && !g->finished && g->z >= 0) {
        g->finished = true;
        window_set_title(g->window, "Northfall   /   Survey complete   /   R to restart");
    }
    if (key[INPUT_KEY_R]) {
        g->reached = g->finished = false;
        window_set_title(g->window, "Northfall   /   Station 07");
        g->x = g->time = g->amount = g->bob = 0;
        g->z = start;
        g->pitch = pitch;
        g->yaw = yaw;
        g->frame = 0;
    }
}

static void geometry(game_t *g, shader_t shader, mat4_t clip)
{
    float t = fmaxf(0, g->time-turn_delay);
    float z = center + (patrol_start-center)*cosf(t*pace);
    surface_matrix(shader, "clip", clip);
    surface_vector(shader, "clockSec", vec_make(g->time, 0, 0));
    float x = road(z) + robot_lane;
    float gait = (patrol_start-z)*cycles_per_meter;
    float swing = fminf(1, skew*fabsf(sinf(t*pace))*bend);
    surface_vector(shader, "patrol", vec_make(x, slope*z+sole, z));
    surface_vector(shader, "motion", vec_make(gait, t*pace, swing));
    surface_sampler(shader, "leaves", LEAVES, g->leaves.id);
    mesh_draw(g->valley);
    mesh_draw(g->scout);
}

static void lighting(game_t *g, vec3_t eye, bool baking)
{
    surface_matrix(g->light, "shadow", g->shadow);
    surface_vector(g->light, "eye", eye);
    surface_vector(g->light, "sun", sunlight);
    surface_sampler(g->light, "clouds", SKY, g->sky.id);
    surface_sampler(g->light, "sunMap", SUN, g->sun.depth);
    surface_sampler(g->light, "finishMap", FINISH, g->finish.id);
    surface_sampler(g->light, "albedoAO", MATERIAL, g->material.id);
    surface_sampler(g->light, "normalRough", DETAIL, g->detail.id);
    surface_vector(g->light, "bake", vec_make(baking ? 1 : 0, 0, 0));
    surface_vector(g->light, "origin", probe_eye);
    surface_sampler(g->light, "environment", PROBE, baking ? g->finish.id : g->probe.color);
}

static void capture_probe(game_t *g)
{
    static const vec3_t axes[] = {
        {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}
    };
    mat4_t projection;
    mat_perspective_t lens = {MAT_PI*quarter, 1, near_plane, far_plane};
    mat_perspective(&projection, lens);
    surface_begin(g->probe, g->light, true);
    lighting(g, probe_eye, true);
    surface_sampler(g->light, "leaves", LEAVES, g->leaves.id);
    for (int i = 0; i < TEXTURE_CUBE_FACES; ++i) {
        mat4_t world, view;
        vec3_t up = axes[i].y != 0 ? vec_make(0, 0, -axes[i].y) : vec_up();
        mat_camera_world(&world, probe_eye, vec_add(probe_eye, axes[i]), up);
        mat_rigid_inverse(&view, world);
        surface_viewport((i%COLUMNS)*PROBE_SIZE, (i/COLUMNS)*PROBE_SIZE, PROBE_SIZE, PROBE_SIZE);
        surface_matrix(g->light, "clip", mat_mul(projection, view));
        mesh_draw(g->valley);
    }
}

game_status_t game_frame(game_t *g)
{
    if (input_has_quit(&g->input) || g->input.held[INPUT_KEY_ESCAPE])
        return GAME_DONE;
    int width, height;
    window_drawable_size(g->window, &width, &height);
    if (width < 1 || height < 1)
        return GAME_OK;
    bool resized = width != g->history[0].width || height != g->history[0].height;
    if (resized && !resize(g, width, height))
        return GAME_ERR;
    walk(g);
    vec3_t eye = vec_make(g->x, slope*g->z + eye_height, g->z);
    mat4_t view, projection;
    mat4_t camera = mat_from_trs(eye, vec_make(g->pitch, g->yaw, 0), vec_make(1, 1, 1));
    mat_rigid_inverse(&view, camera);
    mat_perspective_t lens = {fov, (float)width/(float)height, near_plane, far_plane};
    mat_perspective(&projection, lens);
    const float *sample = offsets[g->frame % JITTER];
    vec3_t offset = vec_make(ndc_span*sample[0]/(float)width,
                             ndc_span*sample[1]/(float)height, 0);
    mat4_t jitter = mat_translate(offset);
    mat4_t clip = mat_mul(jitter, mat_mul(projection, view));
    surface_begin(g->sun, g->depth, true);
    geometry(g, g->depth, g->shadow);
    if (!g->frame)
        capture_probe(g);
    surface_begin(g->scene, g->light, true);
    lighting(g, eye, false);
    surface_matrix(g->light, "camera", camera);
    surface_vector(g->light, "walk", vec_make(g->bob, g->amount, g->time));
    surface_sampler(g->light, "fabric", COLOR, g->fabric.id);
    geometry(g, g->light, clip);
    mesh_draw(g->hands);
    unsigned index = g->frame % HISTORY;
    shader_t r = g->resolve;
    surface_begin(g->history[index], r, false);
    surface_matrix(r, "clip", clip);
    surface_matrix(r, "previous", g->previous);
    surface_matrix(r, "shadow", g->shadow);
    surface_vector(r, "eye", eye);
    surface_vector(r, "sun", sunlight);
    surface_vector(r, "phase", vec_make((float)(g->frame % JITTER), g->frame ? 1 : 0, 0));
    float route = g->reached ? (g->z-gate)/(-gate) : (start-g->z)/(start-gate);
    surface_sampler(r, "clouds", SKY, g->sky.id);
    surface_sampler(r, "sunMap", SUN, g->sun.depth);
    surface_sampler(r, "imageMap", COLOR, g->scene.color);
    surface_sampler(r, "depthMap", DEPTH, g->scene.depth);
    surface_sampler(r, "historyMap", PREVIOUS, g->history[1-index].color);
    mesh_draw(g->triangle);
    surface_t window = {.width = width, .height = height};
    surface_begin(window, g->display, false);
    vec3_t state = vec_make(route, g->reached ? 1 : 0, g->finished ? 1 : 0);
    surface_vector(g->display, "survey", state);
    surface_sampler(g->display, "imageMap", COLOR, g->history[index].color);
    mesh_draw(g->triangle);
    g->previous = clip;
    ++g->frame;
    if (g->route_test && g->frame >= ROUTE_LIMIT)
        return GAME_ERR;
    bool snapshot = g->route_test ? g->finished :
                    g->frame == (g->scripted ? WALK_FRAMES : CAPTURE_FRAME);
    if (g->capture && snapshot) {
        if (g->scripted && (g->z >= start-1 || g->yaw >= yaw || g->time <= turn_delay+head_start))
            return GAME_ERR;
        bool ok = render_device_is_ok() && capture(g->capture, width, height);
        return ok ? GAME_DONE : GAME_ERR;
    }
    window_swap(g->window);
    return GAME_OK;
}

static bool capture(const char *path, int width, int height)
{
    size_t row = (size_t)width * CHANNELS;
    uint8_t *pixels = calloc((size_t)height, row);
    bool ok = pixels && render_read_rgba(pixels, width, height) == RENDER_OK;
    FILE *file = ok ? fopen(path, "wb") : NULL;
    ok = file != NULL;
    if (file) {
        fprintf(file, "P6\n%d %d\n255\n", width, height);
        for (int y = height-1; y >= 0; --y)
            for (size_t x = 0; x < row; x += CHANNELS)
                fwrite(pixels + (size_t)y*row + x, 1, CHANNELS-1, file);
        ok = !ferror(file);
        ok = fclose(file) == 0 && ok;
    }
    free(pixels);
    return ok;
}

void game_destroy(game_t *g)
{
    if (!g)
        return;
    if (g->window) {
        surface_deinit(&g->probe);
        surface_deinit(&g->sun);
        surface_deinit(&g->scene);
        for (int i = 0; i < HISTORY; ++i)
            surface_deinit(&g->history[i]);
        shader_deinit(&g->light);
        shader_deinit(&g->depth);
        shader_deinit(&g->resolve);
        shader_deinit(&g->display);
        texture_deinit(&g->sky);
        mesh_deinit(&g->valley);
        mesh_deinit(&g->scout);
        mesh_deinit(&g->triangle);
        mesh_deinit(&g->hands);
        texture_deinit(&g->fabric);
        texture_deinit(&g->material);
        texture_deinit(&g->detail);
        texture_deinit(&g->leaves);
        texture_deinit(&g->finish);
        window_destroy(g->window);
    }
    free(g);
}
