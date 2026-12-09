/* hud.c: draws opaque pixel-space quads with the renderer's flat-colour program. */

#include <assert.h>

#include "gl.h"
#include "nn3d/hud.h"

enum {
    HUD_ROWS = 5, HUD_COLS = 3, HUD_ADVANCE = HUD_COLS + 1, HUD_TRIANGLE_VERTS = 6,
    HUD_GLYPH_VERTS = HUD_ROWS * HUD_COLS * HUD_TRIANGLE_VERTS, HUD_MAX_CHARS = 120,
    HUD_VIEWPORT_COMPONENTS = 4, HUD_WIDTH = 2, HUD_HEIGHT = 3
};

static const float HUD_CLIP_SPAN = 2.0f;
static const uint8_t HUD_FONT[][HUD_ROWS] = {
    {2,5,7,5,5}, {6,5,6,5,6}, {3,4,4,4,3}, {6,5,5,5,6}, {7,4,6,4,7},
    {7,4,6,4,4}, {3,4,5,5,3}, {5,5,7,5,5}, {7,2,2,2,7}, {1,1,1,5,2},
    {5,5,6,5,5}, {4,4,4,4,7}, {5,7,7,5,5}, {5,7,7,7,5}, {2,5,5,5,2},
    {6,5,6,4,4}, {2,5,5,7,3}, {6,5,6,5,5}, {3,4,2,1,6}, {7,2,2,2,2},
    {5,5,5,5,7}, {5,5,5,5,2}, {5,5,7,7,5}, {5,5,2,5,5}, {5,5,2,2,2},
    {7,1,2,4,7}, {7,5,5,5,7}, {2,6,2,2,7}, {6,1,2,4,7}, {6,1,2,1,6},
    {5,5,7,1,1}, {7,4,6,1,6}, {3,4,6,5,2}, {7,1,2,2,2}, {2,5,2,5,2},
    {2,5,3,1,6}, {0,0,7,0,0}, {0,0,0,0,0}
};

/* Enables the renderer's flat program for top-left pixel coordinates. */
static void hud_begin(const renderer_t *renderer, vec3_t color);

/* Writes two counterclockwise triangles after projection flips the Y axis. */
static void hud_vertices(render_vert_t *out, hud_rect_t rect);

/* Looks up one five-row glyph. Unsupported characters are blanks. */
static const uint8_t *hud_glyph(char letter);

/* Uploads the borrowed triangle vertices to the renderer's streaming buffer. */
static void hud_draw(const render_vert_t *vertices, size_t count);

/* Draws one glyph with at most one upload. */
static void hud_letter(hud_text_t style, char letter);

render_status_t hud_quad(renderer_t *renderer, hud_rect_t rect, vec3_t color)
{
    if (renderer == NULL || rect.width <= 0 || rect.height <= 0)
        return RENDER_ERR_ARG;
    render_vert_t vertices[HUD_TRIANGLE_VERTS] = {0};
    hud_vertices(vertices, rect);
    hud_begin(renderer, color);
    hud_draw(vertices, HUD_TRIANGLE_VERTS);
    glEnable(GL_DEPTH_TEST);
    return RENDER_OK;
}

render_status_t hud_text(renderer_t *renderer, const char *text, hud_text_t style)
{
    if (renderer == NULL || text == NULL || style.pixel_size <= 0)
        return RENDER_ERR_ARG;
    size_t len = 0;
    while (len <= HUD_MAX_CHARS && text[len] != '\0')
        len++;
    if (len > HUD_MAX_CHARS)
        return RENDER_ERR_ARG;
    hud_begin(renderer, style.color);
    for (size_t idx = 0; idx < len; idx++) {
        hud_letter(style, text[idx]);
        style.x += (float)HUD_ADVANCE * style.pixel_size;
    }
    glEnable(GL_DEPTH_TEST);
    return RENDER_OK;
}

static void hud_begin(const renderer_t *renderer, vec3_t color)
{
    assert(renderer != NULL);
    GLint viewport[HUD_VIEWPORT_COMPONENTS] = {0};
    glGetIntegerv(GL_VIEWPORT, viewport);
    mat4_t scale = mat_scale(vec_make(HUD_CLIP_SPAN / (float)viewport[HUD_WIDTH],
                                      -HUD_CLIP_SPAN / (float)viewport[HUD_HEIGHT], 1));
    mat4_t clip = mat_mul(mat_translate(vec_make(-1, 1, 0)), scale);
    glDisable(GL_DEPTH_TEST);
    shader_use(renderer->line);
    glUniformMatrix4fv(renderer->line_mvp, 1, GL_FALSE, clip.m);
    glUniform3f(renderer->line_color, color.x, color.y, color.z);
    glBindVertexArray(renderer->line_vao);
    glBindBuffer(GL_ARRAY_BUFFER, renderer->line_vbo);
}

static void hud_vertices(render_vert_t *out, hud_rect_t rect)
{
    static const float corners[HUD_TRIANGLE_VERTS][2] = {{0,0},{0,1},{1,1},{0,0},{1,1},{1,0}};
    assert(out != NULL);
    for (size_t idx = 0; idx < HUD_TRIANGLE_VERTS; idx++) {
        out[idx] = (render_vert_t){ .x = rect.x + corners[idx][0] * rect.width,
                                    .y = rect.y + corners[idx][1] * rect.height };
    }
}

static const uint8_t *hud_glyph(char letter)
{
    enum { DIGITS = 'Z' - 'A' + 1, DASH = DIGITS + 10, BLANK = DASH + 1 };
    if (letter >= 'a' && letter <= 'z')
        letter = (char)(letter - 'a' + 'A');
    if (letter >= 'A' && letter <= 'Z')
        return HUD_FONT[letter - 'A'];
    if (letter >= '0' && letter <= '9')
        return HUD_FONT[DIGITS + letter - '0'];
    return HUD_FONT[letter == '-' ? DASH : BLANK];
}

static void hud_draw(const render_vert_t *vertices, size_t count)
{
    assert(vertices != NULL && count <= HUD_GLYPH_VERTS);
    GLsizeiptr bytes = (GLsizeiptr)(count * sizeof(*vertices));
    glBufferData(GL_ARRAY_BUFFER, bytes, vertices, GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)count);
}

static void hud_letter(hud_text_t style, char letter)
{
    render_vert_t vertices[HUD_GLYPH_VERTS];
    size_t count = 0;
    const uint8_t *rows = hud_glyph(letter);
    for (size_t y = 0; y < HUD_ROWS; y++) {
        for (size_t x = 0; x < HUD_COLS; x++) {
            if ((rows[y] & (1u << (HUD_COLS - 1 - x))) == 0)
                continue;
            hud_rect_t pixel = { .x = style.x + (float)x * style.pixel_size,
                                 .y = style.y + (float)y * style.pixel_size,
                                 .width = style.pixel_size, .height = style.pixel_size };
            hud_vertices(&vertices[count], pixel);
            count += HUD_TRIANGLE_VERTS;
        }
    }
    if (count > 0)
        hud_draw(vertices, count);
}
