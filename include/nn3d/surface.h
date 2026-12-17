#ifndef NN_SURFACE_H
#define NN_SURFACE_H

#include "nn3d/mat.h"
#include "nn3d/shader.h"

/* Caller-owned RGBA8 render surface with sampleable depth. Zero is the window. */
typedef struct {
    uint32_t framebuffer, color, depth;
    int32_t width, height;
} surface_t;

typedef enum {
    SURFACE_OK = 0,
    SURFACE_ERR = -1
} surface_status_t;

/* Allocate into empty storage in the current context. */
surface_status_t surface_init(surface_t *out, int32_t width, int32_t height);
void surface_deinit(surface_t *target);

/* Bind and clear the destination. Use drawable dimensions for the window. */
void surface_begin(surface_t target, shader_t program, bool depth_test);
/* Restrict subsequent draws to a rectangular tile on the bound surface. */
void surface_viewport(int32_t x, int32_t y, int32_t width, int32_t height);
/* Bind inputs on the current program. Units must be distinct and in [0, 15]. */
void surface_sampler(shader_t program, const char *name, uint32_t unit, uint32_t texture);
void surface_matrix(shader_t program, const char *name, mat4_t matrix);
void surface_vector(shader_t program, const char *name, vec3_t value);
/* Copy colour to the equally sized window back buffer. */
void surface_present(surface_t source);

#endif
