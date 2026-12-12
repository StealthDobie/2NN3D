#ifndef NN_TEXTURE_H
#define NN_TEXTURE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { TEXTURE_CUBE_FACES = 6 };

typedef enum {
    TEXTURE_OK = 0,
    TEXTURE_ERR_ARG = -1,
    TEXTURE_ERR_DECODE = -2,
    TEXTURE_ERR_LIMIT = -3,
    TEXTURE_ERR_GL = -4
} texture_status_t;

/* Non-owning GPU handle. The loader calls texture_deinit once. */
typedef struct {
    uint32_t id;
    int32_t width_px;
    int32_t height_px;
} texture_t;

/* Clears a GPU handle. Does not touch the device. */
texture_t texture_empty(void);

/* True when the handle names a texture object. */
bool texture_is_live(texture_t texture);

/* Loads an 8-bit image file as an RGBA 2D texture.
 * Fails with TEXTURE_ERR_ARG on a NULL argument, TEXTURE_ERR_DECODE when
 * the file is unreadable, TEXTURE_ERR_LIMIT when a dimension is too large,
 * TEXTURE_ERR_GL when the device refuses the texture. */
texture_status_t texture_load_2d(texture_t *out_texture, const char *path);

/* Uploads tightly packed RGBA8 rows in the supplied order. The pixels remain caller-owned. */
texture_status_t texture_upload_rgba(texture_t *out, const uint8_t *pixels,
                                     int32_t width_px, int32_t height_px);

/* Loads six image files as a cubemap. Order is +X, -X, +Y, -Y, +Z, -Z.
 * paths holds TEXTURE_CUBE_FACES strings. Failure modes match texture_load_2d.
 * Fails with TEXTURE_ERR_ARG when paths is NULL. */
texture_status_t texture_load_cube(texture_t *out_texture, const char *const *paths);

/* Binds the texture to a unit. */
void texture_bind(texture_t texture, uint32_t unit);

/* Deletes the texture object. Safe on an empty handle. */
void texture_deinit(texture_t *texture);

#endif /* NN_TEXTURE_H */
