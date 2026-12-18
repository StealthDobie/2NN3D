/* test_hud.c: verifies logical HUD coordinates and bounded glyph geometry without GL. */

#include <math.h>
#include <string.h>

#include "nn3d/hud.h"
#include "test.h"

static const float HUD_QUARTER_TURN_RAD = 1.57079633f;
static const vec3_t HUD_TEST_FORWARD = {.z = -1};

/* Verifies that display density changes pixel coverage while logical positions stay put. */
static void test_hud_projection(void);

/* Verifies font lookup, cursor advance and rollback on a full batch. */
static void test_hud_text(void);

/* Every supported character must fit a single glyph slot. */
static void test_hud_glyph_capacity(void);

/* Check nonempty borrowed glyph geometry without changing its vertices. */
static void test_hud_strokes(const vec3_t *vertices, size_t count);

/* Checks reference scaling, a phone aspect ratio, display density and safe margins. */
static void test_hud_anchors(void);

/* Check one reference size at its measured display density. */
static void test_hud_anchor_view(hud_layout_cfg_t cfg, hud_view_t view, float k);

/* Check the signed camera heading including invalid input. */
static void test_hud_bearing(vec3_t front);

/* Check bearings near the axis directly behind a rotated camera. */
static void test_hud_rotated(hud_layout_t layout, mat_perspective_t lens);

/* Tests a homogeneous projection in front, behind, outside and on the camera plane. */
static void test_hud_markers(void);

/* Labels resolve the current borrowed bindings on every call. */
static void test_hud_labels(void);

/* Every capturable button must have its own nonempty display name. */
static void test_hud_pad_names(void);

void test_hud_run(void)
{
    test_hud_projection();
    test_hud_text();
    test_hud_glyph_capacity();
    test_hud_anchors();
    test_hud_markers();
    test_hud_bearing(HUD_TEST_FORWARD);
    test_hud_labels();
    test_hud_pad_names();
}

static void test_hud_anchors(void)
{
    const hud_view_t views[] = {
        {.width_px = 1280, .height_px = 720, .scale = 1},
        {.width_px = 1920, .height_px = 1080, .scale = 1},
        {.width_px = 375, .height_px = 812, .scale = 1},
        {.width_px = 3840, .height_px = 2160, .scale = 2}
    };
    const float scales[] = {2.0f / 3, 1, 375.0f / 1920, 1};
    hud_layout_cfg_t cfg = {
        .reference_width = 1920, .reference_height = 1080, .user_scale = 1,
        .inset = {.left = 10, .top = 24, .right = 20, .bottom = 30}
    };
    for (size_t i = 0; i < sizeof(views) / sizeof(views[0]); ++i) {
        test_hud_anchor_view(cfg, views[i], scales[i]);
    }
    hud_layout_t layout = {0};
    cfg.user_scale = 2;
    test_check(hud_layout_init(&layout, views[1], cfg) == HUD_OK &&
               hud_pixel_size(&layout, 6) == 12, "user scaling doubles the font");
    cfg.inset.left = 2000;
    test_check(hud_layout_init(&layout, views[1], cfg) == HUD_ERR_ARG, "empty safe area");
}

static void test_hud_anchor_view(hud_layout_cfg_t cfg, hud_view_t view, float k)
{
    hud_layout_t layout = {0};
    if (!test_check(hud_layout_init(&layout, view, cfg) == HUD_OK, "layout setup"))
        return;
    hud_rect_t rect = {.x = 12, .y = 18, .width = 120, .height = 48};
    hud_rect_t out = {0};
    test_check(hud_anchor(&out, &layout, HUD_BOTTOM_RIGHT, rect) == HUD_OK &&
               test_near(out.x, layout.width - 20 - 132 * k) &&
               test_near(out.y, layout.height - 30 - 66 * k) &&
               test_near(out.width, 120 * k) && test_near(out.height, 48 * k),
               "bottom right stays inside safe margins");
    test_check(hud_anchor(&out, &layout, HUD_TOP, rect) == HUD_OK &&
               test_near(out.x, 10 + layout.safe.width / 2 - 48 * k) &&
               test_near(out.y, 24 + 18 * k), "centred top edge with signed offset");
    float pixels = hud_pixel_size(&layout, 6) * view.scale;
    test_check(pixels >= 1 && pixels == roundf(6 * k * view.scale),
               "bitmap cells snap to whole drawable pixels");
}

static void test_hud_markers(void)
{
    hud_layout_t layout = {0};
    hud_layout_cfg_t cfg = {
        .reference_width = 800, .reference_height = 600, .user_scale = 1,
        .inset = {.left = 20, .top = 30, .right = 40, .bottom = 10}
    };
    mat4_t clip = {0};
    mat_perspective_t lens = {.fov_y_rad = HUD_QUARTER_TURN_RAD, .aspect = 4.0f / 3,
                              .near_m = 0.1f, .far_m = 100};
    hud_view_t viewport = {.width_px = 800, .height_px = 600, .scale = 1};
    hud_status_t ready = hud_layout_init(&layout, viewport, cfg);
    mat_status_t perspective = mat_perspective(&clip, lens);
    if (!test_check(ready == HUD_OK && perspective == MAT_OK, "marker setup"))
        return;
    hud_marker_t marker = {0};
    hud_marker_view_t field = {.clip = clip, .padding = 10};
    test_check(hud_project(&marker, &layout, field, HUD_TEST_FORWARD) == HUD_OK &&
               !marker.clamped && !marker.behind &&
               test_near(marker.x, 400) && test_near(marker.y, 300),
               "straight ahead uses the optical centre even with uneven insets");
    test_check(hud_project(&marker, &layout, field, vec_make(1, 0, -2)) == HUD_OK &&
               !marker.clamped && test_near(marker.x, 550), "right of centre");
    test_check(hud_project(&marker, &layout, field, vec_make(0, 1, -2)) == HUD_OK &&
               !marker.clamped && test_near(marker.y, 150), "above the optical axis");
    test_check(hud_project(&marker, &layout, field, vec_make(20, 0, -1)) == HUD_OK &&
               marker.clamped && !marker.behind && test_near(marker.x, 750), "far right border");
    test_check(hud_project(&marker, &layout, field, vec_make(-1, 0, 1)) == HUD_OK &&
               marker.clamped && marker.behind &&
               test_near(marker.x, 30) && test_near(marker.arrow_x, -1),
               "behind left keeps its direction");
    test_check(hud_project(&marker, &layout, field, vec_zero()) == HUD_OK &&
               marker.clamped && marker.behind && test_near(marker.y, 580),
               "zero w has a finite fallback");
    field.padding = 300;
    test_check(hud_project(&marker, &layout, field, HUD_TEST_FORWARD) == HUD_ERR_ARG,
               "reject padding that consumes the safe area");
    test_hud_rotated(layout, lens);
}

static void test_hud_bearing(vec3_t front)
{
    float right = hud_bearing(vec_zero(), front, vec_make(1, 4, 0));
    float left = hud_bearing(vec_zero(), front, vec_make(-1, 0, 0));
    test_check(hud_bearing(vec_zero(), front, front) == 0 &&
               test_near(right, -HUD_QUARTER_TURN_RAD) && test_near(left, HUD_QUARTER_TURN_RAD),
               "bearing follows positive left yaw and ignores altitude");

    test_check(hud_bearing(vec_zero(), front, vec_make(NAN, 1, 1)) == 0,
               "invalid horizontal bearing returns zero");
}

static void test_hud_rotated(hud_layout_t layout, mat_perspective_t lens)
{
    hud_marker_t marker = {0};
    mat4_t camera = {0};
    mat4_t view = {0};
    mat4_t projection = {0};
    vec3_t heading = vec_make(1, 2, -3);
    if (!test_check(mat_camera_world(&camera, vec_zero(), heading, vec_up()) == MAT_OK &&
                    mat_rigid_inverse(&view, camera) == MAT_OK &&
                    mat_perspective(&projection, lens) == MAT_OK, "rotated camera"))
        return;
    hud_marker_view_t field = {.clip = mat_mul(projection, view), .padding = 10};
    vec3_t back = vec_scale(heading, -5);
    test_check(hud_project(&marker, &layout, field, back) == HUD_OK &&
               marker.behind && marker.clamped &&
               test_near(marker.x, 390) && test_near(marker.y, 580) &&
               marker.arrow_x == 0 && marker.arrow_y == 1,
               "directly behind a rotated camera points down");
    vec3_t side = vec_add(back, vec_scale(mat_right(camera), 0.01f));
    test_check(hud_project(&marker, &layout, field, side) == HUD_OK &&
               marker.behind && marker.clamped &&
               marker.arrow_x > 0.99f && test_near(marker.x, 750),
               "a small lateral offset behind the camera still points right");
}

static void test_hud_labels(void)
{
    input_edge_bind_t key = {.key = INPUT_KEY_SPACE};
    input_axis_bind_t axis = {.action = 1, .source = INPUT_SOURCE_KEYS,
                              .positive = INPUT_KEY_UP, .negative = INPUT_KEY_DOWN};
    input_map_t map = { .edges = &key, .edge_count = 1, .axes = &axis, .axis_count = 1 };
    test_check(strcmp(hud_binding_label(&map, 0), "Space") == 0, "space label");
    key.key = INPUT_KEY_F12;
    test_check(strcmp(hud_binding_label(&map, 0), "F12") == 0 &&
               strcmp(hud_binding_label(&map, 1), "Up") == 0, "updated edge and axis labels");
    key.key = INPUT_PAD_SOUTH;
    const char *south = hud_binding_label(&map, 0);
    const char *right = hud_key_name(INPUT_PAD_RIGHT);
    test_check(south && right && strcmp(south, "South") == 0 && strcmp(right, "Pad Right") == 0,
               "first and last gamepad buttons have distinct labels");
    key.key = (input_key_t)INPUT_DIGITAL_COUNT;
    test_check(hud_binding_label(&map, 0) == NULL && hud_key_name(key.key) == NULL &&
               hud_binding_label(&map, 3) == NULL && hud_key_name(INPUT_KEY_NONE) == NULL,
               "no label for keys outside the live input array or missing actions");
}

static void test_hud_pad_names(void)
{
    for (size_t i = INPUT_PAD_SOUTH; i < INPUT_DIGITAL_COUNT; ++i) {
        const char *label = hud_key_name((input_key_t)i);
        if (!test_check(label != NULL && label[0] != '\0', "gamepad label is not empty"))
            return;
        for (size_t j = INPUT_PAD_SOUTH; j < i; ++j) {
            const char *other = hud_key_name((input_key_t)j);
            test_check(strcmp(label, other) != 0, "gamepad label identifies a single button");
        }
    }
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
    test_hud_strokes(vertices, batch.count);
    batch.count = 0;
    test_check(hud_append_text(&batch, "./", 2, style) == HUD_OK &&
               batch.count == 4 * HUD_RECT_VERTICES &&
               test_near_vec(vertices[0], vec_make(3, 10, 0)), "decimal point and slash");
    size_t saved = batch.count;
    status = hud_append_text(&batch, "88", 2, style);
    test_check(status == HUD_ERR_LIMIT && batch.count == saved, "HUD rolls back on overflow");
}

static void test_hud_glyph_capacity(void)
{
    static const char glyphs[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789./-";
    vec3_t vertices[HUD_GLYPH_VERTICES] = {0};
    hud_text_style_t style = {.pixel_size = 1};
    for (size_t i = 0; glyphs[i]; ++i) {
        hud_batch_t batch = {.vertices = vertices, .capacity = HUD_GLYPH_VERTICES};
        hud_status_t status = hud_append_text(&batch, &glyphs[i], 1, style);
        test_check(status == HUD_OK && batch.count > 0 && batch.count <= batch.capacity,
                   "each nonblank glyph fits one slot");
    }
}

static void test_hud_strokes(const vec3_t *vertices, size_t count)
{
    if (!test_check(count == 4 * HUD_RECT_VERTICES, "A uses four vertical strokes"))
        return;
    const hud_rect_t expected[] = {
        {.x = 1, .y = 4, .width = 2, .height = 8},
        {.x = 3, .y = 2, .width = 2, .height = 2},
        {.x = 3, .y = 6, .width = 2, .height = 2},
        {.x = 5, .y = 4, .width = 2, .height = 8}
    };
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        hud_rect_t r = expected[i];
        const vec3_t *v = vertices + i * HUD_RECT_VERTICES;
        test_check(test_near_vec(v[0], vec_make(r.x, r.y, 0)) &&
                   test_near_vec(v[2], vec_make(r.x + r.width, r.y + r.height, 0)),
                   "A joins adjacent lit cells without filling the gaps");
    }
}
