/* test_hud.c: verifies logical HUD coordinates and bounded glyph geometry without GL. */

#include <string.h>

#include "nn3d/hud.h"
#include "test.h"

/* Verifies that display density changes pixel coverage while logical positions stay put. */
static void test_hud_projection(void);

/* Verifies font lookup, cursor advance and rollback on a full batch. */
static void test_hud_text(void);

void test_hud_run(void)
{
    test_hud_projection();
    test_hud_text();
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
    test_check(status == HUD_OK && upper == HUD_OK && batch.count == 10 * HUD_RECT_VERTICES &&
               memcmp(lower, vertices, bytes) == 0, "HUD case-insensitive A");
    batch.count = 0;
    test_check(hud_append_text(&batch, "./", 2, style) == HUD_OK &&
               batch.count == 6 * HUD_RECT_VERTICES &&
               test_near_vec(vertices[0], vec_make(3, 10, 0)), "decimal point and slash");
    size_t saved = batch.count;
    status = hud_append_text(&batch, "88", 2, style);
    test_check(status == HUD_ERR_LIMIT && batch.count == saved, "HUD rolls back on overflow");
}
