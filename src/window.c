/* window.c: owns the SDL window and the OpenGL context. */

#include <stdio.h>
#include <stdlib.h>

#include <SDL.h>

#include "window.h"

enum {
    WINDOW_ERROR_BYTES = 256,
    WINDOW_GL_MAJOR = 3,
    WINDOW_GL_MINOR = 2,
    WINDOW_DEPTH_BITS = 24
};

struct window {
    SDL_Window *sdl;
    SDL_GLContext gl;
    bool started;
};

static char window_error[WINDOW_ERROR_BYTES];

/* Copies the platform error into window_error. */
static void window_store_error(void);

/* Selects a 3.2 core framebuffer. Fails with WINDOW_ERR_VIDEO. */
static window_status_t window_set_gl(void);

/* Sets one GL attribute. Fails with WINDOW_ERR_VIDEO. */
static window_status_t window_attribute(SDL_GLattr attr, int value);

/* Creates the SDL window and context. The caller frees the struct. */
static window_status_t window_open(window_t *window, window_cfg_t cfg);

static void window_store_error(void)
{
    const char *text = SDL_GetError();

    if (text == NULL || text[0] == '\0')
        text = "video failed";
    snprintf(window_error, (size_t)WINDOW_ERROR_BYTES, "%s", text);
}

static window_status_t window_attribute(SDL_GLattr attr, int value)
{
    if (SDL_GL_SetAttribute(attr, value) != 0)
        return WINDOW_ERR_VIDEO;
    return WINDOW_OK;
}

static window_status_t window_set_gl(void)
{
    if (window_attribute(SDL_GL_CONTEXT_MAJOR_VERSION, WINDOW_GL_MAJOR) != WINDOW_OK)
        return WINDOW_ERR_VIDEO;
    if (window_attribute(SDL_GL_CONTEXT_MINOR_VERSION, WINDOW_GL_MINOR) != WINDOW_OK)
        return WINDOW_ERR_VIDEO;
    if (window_attribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE) != WINDOW_OK)
        return WINDOW_ERR_VIDEO;
    if (window_attribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG) != WINDOW_OK)
        return WINDOW_ERR_VIDEO;
    if (window_attribute(SDL_GL_DOUBLEBUFFER, 1) != WINDOW_OK)
        return WINDOW_ERR_VIDEO;
    if (window_attribute(SDL_GL_DEPTH_SIZE, WINDOW_DEPTH_BITS) != WINDOW_OK)
        return WINDOW_ERR_VIDEO;
    return WINDOW_OK;
}

static window_status_t window_open(window_t *window, window_cfg_t cfg)
{
    Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI
                 | SDL_WINDOW_SHOWN;

    if (window_set_gl() != WINDOW_OK) {
        window_store_error();
        return WINDOW_ERR_VIDEO;
    }
    window->sdl = SDL_CreateWindow(cfg.title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                   (int)cfg.width_px, (int)cfg.height_px, flags);
    if (window->sdl == NULL) {
        window_store_error();
        return WINDOW_ERR_VIDEO;
    }
    window->gl = SDL_GL_CreateContext(window->sdl);
    if (window->gl == NULL) {
        window_store_error();
        return WINDOW_ERR_VIDEO;
    }
    SDL_GL_SetSwapInterval(1);
    if (cfg.grab_mouse)
        SDL_SetRelativeMouseMode(SDL_TRUE);
    return WINDOW_OK;
}

window_status_t window_create(window_t **out_window, window_cfg_t cfg)
{
    window_t *window = NULL;

    window_error[0] = '\0';
    if (out_window == NULL || cfg.title == NULL)
        return WINDOW_ERR_ARG;
    if (cfg.width_px <= 0 || cfg.height_px <= 0)
        return WINDOW_ERR_ARG;
    *out_window = NULL;
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        window_store_error();
        return WINDOW_ERR_VIDEO;
    }
    window = calloc(1, sizeof(*window));
    if (window == NULL) {
        SDL_Quit();
        return WINDOW_ERR_ALLOC;
    }
    window->started = true;
    if (window_open(window, cfg) != WINDOW_OK) {
        window_destroy(window);
        return WINDOW_ERR_VIDEO;
    }
    *out_window = window;
    return WINDOW_OK;
}

void window_destroy(window_t *window)
{
    bool started = false;

    if (window == NULL)
        return;
    started = window->started;
    if (window->gl != NULL)
        SDL_GL_DeleteContext(window->gl);
    if (window->sdl != NULL)
        SDL_DestroyWindow(window->sdl);
    free(window);
    if (started)
        SDL_Quit();
}

void window_drawable_size(const window_t *window, int32_t *out_width_px, int32_t *out_height_px)
{
    int width = 0;
    int height = 0;

    if (out_width_px == NULL || out_height_px == NULL)
        return;
    *out_width_px = 0;
    *out_height_px = 0;
    if (window == NULL || window->sdl == NULL)
        return;
    SDL_GL_GetDrawableSize(window->sdl, &width, &height);
    *out_width_px = (int32_t)width;
    *out_height_px = (int32_t)height;
}

void window_swap(window_t *window)
{
    if (window == NULL || window->sdl == NULL)
        return;
    SDL_GL_SwapWindow(window->sdl);
}

uint64_t window_counter(void)
{
    return (uint64_t)SDL_GetPerformanceCounter();
}

uint64_t window_frequency(void)
{
    return (uint64_t)SDL_GetPerformanceFrequency();
}

void window_set_title(window_t *window, const char *title)
{
    if (window == NULL || window->sdl == NULL || title == NULL)
        return;
    SDL_SetWindowTitle(window->sdl, title);
}

const char *window_last_error(void)
{
    return window_error;
}
