/* texture.c: owns image-file decoding and GPU texture objects. */

#include <stdlib.h>

#include "gl.h"
#include "stb_image.h"
#include "nn3d/texture.h"

enum {
    TEXTURE_MAX_DIM_PX = 4096,
    TEXTURE_CHANNELS = 4
};

/* Propagates any non-OK status. Permitted only in functions that acquire nothing. */
#define TEXTURE_TRY(expr)                         \
    do {                                          \
        texture_status_t texture_try_s_ = (expr); \
        if (texture_try_s_ != TEXTURE_OK)         \
            return texture_try_s_;                \
    } while (0)

typedef struct {
    unsigned char *pixels;
    int32_t width_px;
    int32_t height_px;
} texture_image_t;

/* Decodes an image to owned RGBA pixels. The caller frees pixels. */
static texture_status_t texture_decode(const char *path, texture_image_t *out_image);

/* Rejects a decoded image that is empty or too large. */
static texture_status_t texture_validate_image(const texture_image_t *image);

/* Creates one texture object. Fails with TEXTURE_ERR_GL when the name is 0. */
static texture_status_t texture_alloc(texture_t *out_texture, int32_t width_px, int32_t height_px);

/* Sets repeat sampling with mipmaps on the bound texture target. */
static void texture_set_repeat(uint32_t target);

/* Sets clamp sampling with mipmaps on the bound texture target. */
static void texture_set_clamp(uint32_t target);

/* Decodes one file into a face of the bound cubemap. face counts from +X. */
static texture_status_t texture_load_face(uint32_t face, const char *path,
                                          texture_space_t space);

texture_t texture_empty(void)
{
    return (texture_t){0};
}

bool texture_is_live(texture_t texture)
{
    return texture.id != 0;
}

texture_status_t texture_load_2d(texture_t *out_texture, const char *path,
                                 texture_space_t space)
{
    if (out_texture == NULL || path == NULL ||
        (space != TEXTURE_SRGB && space != TEXTURE_LINEAR))
        return TEXTURE_ERR_ARG;
    *out_texture = texture_empty();
    texture_image_t image = {0};
    TEXTURE_TRY(texture_decode(path, &image));
    texture_status_t status = texture_validate_image(&image);
    if (status != TEXTURE_OK) {
        stbi_image_free(image.pixels);
        return status;
    }
    size_t bytes = (size_t)image.width_px * (size_t)image.height_px * TEXTURE_CHANNELS;
    status = texture_init_rgba8(out_texture, image.pixels, bytes,
                                image.width_px, image.height_px, space);
    stbi_image_free(image.pixels);
    return status;
}

texture_status_t texture_load_cube(texture_t *out_texture, const char *const *paths,
                                   texture_space_t space)
{
    if (out_texture == NULL || paths == NULL ||
        (space != TEXTURE_SRGB && space != TEXTURE_LINEAR))
        return TEXTURE_ERR_ARG;
    *out_texture = texture_empty();
    texture_status_t status = texture_alloc(out_texture, 0, 0);
    if (status != TEXTURE_OK)
        return status;
    glBindTexture(GL_TEXTURE_CUBE_MAP, (GLuint)out_texture->id);
    for (uint32_t face = 0; face < (uint32_t)TEXTURE_CUBE_FACES; face++) {
        if (paths[face] == NULL) {
            texture_deinit(out_texture);
            return TEXTURE_ERR_ARG;
        }
        status = texture_load_face(face, paths[face], space);
        if (status != TEXTURE_OK) {
            texture_deinit(out_texture);
            return status;
        }
    }
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
    texture_set_clamp(GL_TEXTURE_CUBE_MAP);
    return TEXTURE_OK;
}

void texture_bind(texture_t texture, uint32_t unit)
{
    glActiveTexture(GL_TEXTURE0 + (GLenum)unit);
    glBindTexture(GL_TEXTURE_2D, (GLuint)texture.id);
}

void texture_deinit(texture_t *texture)
{
    if (texture == NULL)
        return;
    if (texture->id != 0) {
        GLuint name = (GLuint)texture->id;
        glDeleteTextures(1, &name);
    }
    *texture = texture_empty();
}

static texture_status_t texture_decode(const char *path, texture_image_t *out_image)
{
    stbi_set_flip_vertically_on_load(1);
    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char *pixels = stbi_load(path, &width, &height, &channels, TEXTURE_CHANNELS);
    if (pixels == NULL)
        return TEXTURE_ERR_DECODE;
    out_image->pixels = pixels;
    out_image->width_px = (int32_t)width;
    out_image->height_px = (int32_t)height;
    return TEXTURE_OK;
}

static texture_status_t texture_validate_image(const texture_image_t *image)
{
    if (image->width_px <= 0 || image->height_px <= 0)
        return TEXTURE_ERR_DECODE;
    if (image->width_px > TEXTURE_MAX_DIM_PX || image->height_px > TEXTURE_MAX_DIM_PX)
        return TEXTURE_ERR_LIMIT;
    return TEXTURE_OK;
}

static texture_status_t texture_alloc(texture_t *out_texture, int32_t width_px, int32_t height_px)
{
    GLuint name = 0;

    glGenTextures(1, &name);
    if (name == 0)
        return TEXTURE_ERR_GL;
    out_texture->id = (uint32_t)name;
    out_texture->width_px = width_px;
    out_texture->height_px = height_px;
    return TEXTURE_OK;
}

texture_status_t texture_init_rgba8(texture_t *out_texture, const uint8_t *pixels, size_t bytes,
                                    int32_t width_px, int32_t height_px, texture_space_t space)
{
    if (out_texture == NULL || pixels == NULL ||
        (space != TEXTURE_SRGB && space != TEXTURE_LINEAR))
        return TEXTURE_ERR_ARG;
    *out_texture = texture_empty();
    if (width_px <= 0 || height_px <= 0 ||
        width_px > TEXTURE_MAX_DIM_PX || height_px > TEXTURE_MAX_DIM_PX)
        return TEXTURE_ERR_LIMIT;
    if (bytes < (size_t)width_px * (size_t)height_px * TEXTURE_CHANNELS)
        return TEXTURE_ERR_ARG;
    texture_status_t status = texture_alloc(out_texture, width_px, height_px);
    if (status != TEXTURE_OK)
        return status;
    glBindTexture(GL_TEXTURE_2D, out_texture->id);
    GLint format = space == TEXTURE_SRGB ? GL_SRGB8_ALPHA8 : GL_RGBA8;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, format, width_px, height_px, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glGenerateMipmap(GL_TEXTURE_2D);
    texture_set_repeat(GL_TEXTURE_2D);
    return TEXTURE_OK;
}

static void texture_set_repeat(uint32_t target)
{
    glTexParameteri((GLenum)target, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri((GLenum)target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri((GLenum)target, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri((GLenum)target, GL_TEXTURE_WRAP_T, GL_REPEAT);
}

static texture_status_t texture_load_face(uint32_t face, const char *path,
                                          texture_space_t space)
{
    texture_image_t image = {0};
    texture_status_t status = texture_decode(path, &image);
    if (status != TEXTURE_OK)
        return status;
    status = texture_validate_image(&image);
    if (status != TEXTURE_OK) {
        stbi_image_free(image.pixels);
        return status;
    }
    GLint format = space == TEXTURE_SRGB ? GL_SRGB8_ALPHA8 : GL_RGBA8;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D((GLenum)(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face), 0, format,
                 image.width_px, image.height_px, 0, GL_RGBA, GL_UNSIGNED_BYTE, image.pixels);
    stbi_image_free(image.pixels);
    return TEXTURE_OK;
}

static void texture_set_clamp(uint32_t target)
{
    glTexParameteri((GLenum)target, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri((GLenum)target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri((GLenum)target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri((GLenum)target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri((GLenum)target, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
}
