/* test_hud.c: verifies logical HUD coordinates and bounded glyph geometry without GL. */

#include <math.h>
#include <string.h>

#include "nn3d/hud.h"
#include "test.h"

/* Verifies that display density changes pixel coverage while logical positions stay put. */
static void test_hud_projection(void);

/* Verifies font lookup, cursor advance and rollback on a full batch. */
static void test_hud_text(void);

/* Checks reference scaling, a phone aspect ratio, display density and safe margins. */
static void test_hud_anchors(void);

/* Tests a homogeneous projection in front, behind, outside and on the camera plane. */
static void test_hud_markers(void);

/* Labels resolve the current borrowed bindings on every call. */
static void test_hud_labels(void);

void test_hud_run(void)
{
    test_hud_projection();
    test_hud_text();
    test_hud_anchors();
    test_hud_markers();
    test_hud_labels();
}

static void test_hud_anchors(void)
{
    const hud_view_t views[] = {{1280,720,1}, {1920,1080,1}, {375,812,1}, {3840,2160,2}};
    const float scales[] = {2.0f / 3, 1, 375.0f / 1920, 1};
    hud_layout_cfg_t cfg = {1920, 1080, 1, {10, 24, 20, 30}};
    for (size_t i = 0; i < sizeof(views) / sizeof(views[0]); i++) {
        hud_layout_t layout;
        if (!test_check(hud_layout_init(&layout, views[i], cfg) == HUD_OK, "layout setup"))
            return;
        hud_rect_t rect = {12, 18, 120, 48}, out;
        float k = scales[i];
        test_check(hud_anchor(&out, &layout, HUD_BOTTOM_RIGHT, rect) == HUD_OK &&
                   test_near(out.x, layout.width - 20 - 132 * k) &&
                   test_near(out.y, layout.height - 30 - 66 * k) &&
                   test_near(out.width, 120 * k) && test_near(out.height, 48 * k),
                   "bottom right stays inside safe margins");
        test_check(hud_anchor(&out, &layout, HUD_TOP, rect) == HUD_OK &&
                   test_near(out.x, 10 + layout.safe.width / 2 - 48 * k) &&
                   test_near(out.y, 24 + 18 * k), "centred top edge with signed offset");
        float pixels = hud_pixel_size(&layout, 6) * views[i].scale;
        test_check(pixels >= 1 && pixels == roundf(6 * k * views[i].scale),
                   "bitmap cells snap to whole drawable pixels");
    }
    hud_layout_t layout;
    cfg.user_scale = 2;
    test_check(hud_layout_init(&layout, views[1], cfg) == HUD_OK &&
               hud_pixel_size(&layout, 6) == 12, "user scaling doubles the font");
    cfg.inset.left = 2000;
    test_check(hud_layout_init(&layout, views[1], cfg) == HUD_ERR_ARG, "empty safe area");
}

static void test_hud_markers(void)
{
    hud_layout_t layout;
    hud_layout_cfg_t cfg = {800, 600, 1, {20, 30, 40, 10}};
    mat4_t clip = {0};
    mat_perspective_t lens = {1.57079633f, 4.0f / 3, 0.1f, 100};
    if (!test_check(hud_layout_init(&layout, (hud_view_t){800,600,1}, cfg) == HUD_OK &&
                    mat_perspective(&clip, lens) == MAT_OK, "marker setup"))
        return;
    hud_marker_t m;
    vec3_t front = vec_make(0, 0, -1);
    test_check(hud_project(&m, &layout, clip, front, 10) == HUD_OK &&
               !m.clamped && !m.behind && test_near(m.x, 400) && test_near(m.y, 300),
               "straight ahead uses the optical centre even with uneven insets");
    test_check(hud_project(&m, &layout, clip, vec_make(1, 0, -2), 10) == HUD_OK &&
               !m.clamped && test_near(m.x, 550), "right of centre");
    test_check(hud_project(&m, &layout, clip, vec_make(20, 0, -1), 10) == HUD_OK &&
               m.clamped && !m.behind && test_near(m.x, 750), "far right border");
    test_check(hud_project(&m, &layout, clip, vec_make(-1, 0, 1), 10) == HUD_OK &&
               m.clamped && m.behind && test_near(m.x, 30) && test_near(m.arrow_x, -1),
               "behind left keeps its direction");
    test_check(hud_project(&m, &layout, clip, vec_zero(), 10) == HUD_OK &&
               m.clamped && m.behind && test_near(m.y, 580), "zero w has a finite fallback");
    test_check(hud_project(&m, &layout, clip, front, 300) == HUD_ERR_ARG,
               "reject padding that consumes the safe area");
    test_check(hud_bearing(vec_zero(), front, front) == 0 &&
               test_near(hud_bearing(vec_zero(), front, vec_make(1, 4, 0)), 1.57079633f) &&
               test_near(hud_bearing(vec_zero(), front, vec_make(-1, 0, 0)), -1.57079633f),
               "bearing is signed and ignores altitude");

    mat4_t camera, view = {0}, projection = {0};
    vec3_t heading = vec_make(1, 2, -3);
    if (!test_check(mat_camera_world(&camera, vec_zero(), heading, vec_up()) == MAT_OK &&
                    mat_rigid_inverse(&view, camera) == MAT_OK &&
                    mat_perspective(&projection, lens) == MAT_OK, "rotated camera"))
        return;
    clip = mat_mul(projection, view);
    vec3_t back = vec_scale(heading, -5);
    test_check(hud_project(&m, &layout, clip, back, 10) == HUD_OK &&
               m.behind && m.clamped && test_near(m.x, 390) && test_near(m.y, 580) &&
               m.arrow_x == 0 && m.arrow_y == 1, "directly behind a rotated camera points down");
    vec3_t side = vec_add(back, vec_scale(mat_right(camera), 0.01f));
    test_check(hud_project(&m, &layout, clip, side, 10) == HUD_OK &&
               m.behind && m.clamped && m.arrow_x > 0.99f && test_near(m.x, 750),
               "a small lateral offset behind the camera still points right");
}

static void test_hud_labels(void)
{
    input_edge_bind_t key = {0, INPUT_KEY_SPACE};
    input_axis_bind_t axis = {1, INPUT_SOURCE_KEYS, INPUT_KEY_UP, INPUT_KEY_DOWN};
    input_map_t map = { .edges = &key, .edge_count = 1, .axes = &axis, .axis_count = 1 };
    test_check(strcmp(hud_binding_label(&map, 0), "Space") == 0, "space label");
    key.key = INPUT_KEY_F12;
    test_check(strcmp(hud_binding_label(&map, 0), "F12") == 0 &&
               strcmp(hud_binding_label(&map, 1), "Up") == 0, "updated edge and axis labels");
    key.key = (input_key_t)INPUT_KEY_COUNT;
    test_check(strcmp(hud_binding_label(&map, 0), "Pad South") == 0 &&
               hud_binding_label(&map, 3) == NULL && hud_key_name(INPUT_KEY_NONE) == NULL,
               "controller and unknown key labels");
}

static void test_hud_projection(void)
{
    hud_view_t normal = { .width_px = 200, .height_px = 100, .scale = 1 };
    hud_view_t dense = { .width_px = 400, .height_px = 200, .scale = 2 };
    mat4_t standard = {0};
    mat4_t retina = {0};
    hud_status_t first = hud_make_projection(&standard, normal);
    hud_status_t second = hud_make_projection(&retina, dense);
    test_check(first == HUD_OK && second == HUD_OK, "HUD accepts both densities");
    vec3_t end = vec_make(200, 100, 0);
    test_check(test_near_vec(mat_mul_point(standard, end), vec_make(1, -1, 0)), "HUD fills 1x");
    test_check(test_near_vec(mat_mul_point(retina, end), vec_make(1, -1, 0)), "HUD fills 2x");
    test_check(test_near_vec(mat_mul_point(retina, vec_zero()), vec_make(-1, 1, 0)), "HUD origin");
    dense.scale = 0;
    second = hud_make_projection(&retina, dense);
    test_check(second == HUD_ERR_ARG, "HUD rejects zero scale");
}

static void test_hud_text(void)
{
    vec3_t vertices[HUD_GLYPH_VERTICES] = {0};
    hud_batch_t batch = { .vertices = vertices, .capacity = HUD_GLYPH_VERTICES };
    hud_text_style_t style = { .x = 1, .y = 2, .pixel_size = 2 };
    hud_status_t status = hud_append_text(&batch, "? -", 3, style);
    test_check(status == HUD_OK && batch.count == 3 * HUD_RECT_VERTICES, "HUD draws dash only");
    test_check(test_near_vec(vertices[0], vec_make(17, 6, 0)), "HUD blank and unknown advance");
    test_check(test_near_vec(vertices[2], vec_make(19, 8, 0)), "HUD cell size");
    batch.count = 0;
    status = hud_append_text(&batch, "a", 1, style);
    vec3_t lower[HUD_GLYPH_VERTICES] = {0};
    size_t bytes = batch.count * sizeof(*vertices);
    memcpy(lower, vertices, bytes);
    batch.count = 0;
    hud_status_t upper = hud_append_text(&batch, "A", 1, style);
    test_check(status == HUD_OK && upper == HUD_OK && batch.count * sizeof(*vertices) == bytes &&
               memcmp(lower, vertices, bytes) == 0, "HUD case-insensitive A");
    if (!test_check(batch.count == 4 * HUD_RECT_VERTICES, "A uses four vertical strokes"))
        return;
    const hud_rect_t expected[] = {{1,4,2,8}, {3,2,2,2}, {3,6,2,2}, {5,4,2,8}};
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        hud_rect_t r = expected[i];
        const vec3_t *v = vertices + i * HUD_RECT_VERTICES;
        test_check(test_near_vec(v[0], vec_make(r.x, r.y, 0)) &&
                   test_near_vec(v[2], vec_make(r.x + r.width, r.y + r.height, 0)),
                   "A joins adjacent lit cells without filling the gaps");
    }
    batch.count = 0;
    test_check(hud_append_text(&batch, "./", 2, style) == HUD_OK &&
               batch.count == 4 * HUD_RECT_VERTICES &&
               test_near_vec(vertices[0], vec_make(3, 10, 0)), "decimal point and slash");
    size_t saved = batch.count;
    status = hud_append_text(&batch, "88", 2, style);
    test_check(status == HUD_ERR_LIMIT && batch.count == saved, "HUD rolls back on overflow");
}
