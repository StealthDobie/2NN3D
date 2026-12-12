/* texture.c: owns image-file decoding and GPU texture objects. */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/html5_webgl.h>
#endif

#include "gl.h"
#include "stb_image.h"
#include "nn3d/texture.h"

enum {
    /* Shared EXT and ARB tokens, absent from some core headers. */
    TEXTURE_ANISOTROPY = 0x84FE,
    TEXTURE_ANISOTROPY_LIMIT = 0x84FF,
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

/* Check the current context on asset setup. Never cache support across contexts. */
static bool texture_has_anisotropy(void);

/* Decodes an image to owned RGBA pixels. The caller frees pixels. */
static texture_status_t texture_decode(const char *path, texture_image_t *out_image);

/* Rejects a decoded image that is empty or too large. */
static texture_status_t texture_validate_image(const texture_image_t *image);

/* Creates one texture object. Fails with TEXTURE_ERR_GL when the name is 0. */
static texture_status_t texture_alloc(texture_t *out_texture, int32_t width_px, int32_t height_px);

/* Uploads RGBA pixels into the bound 2D texture. */
static void texture_upload_2d(const texture_image_t *image, texture_space_t space);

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
    status = texture_alloc(out_texture, image.width_px, image.height_px);
    if (status != TEXTURE_OK) {
        stbi_image_free(image.pixels);
        return status;
    }
    glBindTexture(GL_TEXTURE_2D, (GLuint)out_texture->id);
    texture_upload_2d(&image, space);
    texture_set_repeat(GL_TEXTURE_2D);
    stbi_image_free(image.pixels);
    return TEXTURE_OK;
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

static bool texture_has_anisotropy(void)
{
#ifdef __EMSCRIPTEN__
    return emscripten_webgl_enable_extension(emscripten_webgl_get_current_context(),
                                             "EXT_texture_filter_anisotropic");
#else
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (GLint i = 0; i < count; i++) {
        const char *name = (const char *)glGetStringi(GL_EXTENSIONS, (GLuint)i);
        if (name && (strcmp(name, "GL_EXT_texture_filter_anisotropic") == 0 ||
                     strcmp(name, "GL_ARB_texture_filter_anisotropic") == 0))
            return true;
    }
    return false;
#endif
}

float texture_anisotropy_limit(void)
{
    float limit = 1;
    if (texture_has_anisotropy())
        glGetFloatv(TEXTURE_ANISOTROPY_LIMIT, &limit);
    return limit;
}

texture_status_t texture_set_anisotropy(texture_t texture, float requested)
{
    if (!texture_is_live(texture) || texture.width_px <= 0 || texture.height_px <= 0 ||
        !isfinite(requested) || requested < 0)
        return TEXTURE_ERR_ARG;
    float limit = texture_anisotropy_limit();
    if (limit <= 1)
        return TEXTURE_OK;
    GLint previous = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    glBindTexture(GL_TEXTURE_2D, texture.id);
    glTexParameterf(GL_TEXTURE_2D, TEXTURE_ANISOTROPY, fminf(limit, fmaxf(1, requested)));
    glBindTexture(GL_TEXTURE_2D, (GLuint)previous);
    return TEXTURE_OK;
}

float texture_anisotropy(texture_t texture)
{
    if (!texture_is_live(texture) || texture.width_px <= 0 || texture.height_px <= 0)
        return 0;
    if (!texture_has_anisotropy())
        return 1;
    GLint previous = 0;
    float value = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    glBindTexture(GL_TEXTURE_2D, texture.id);
    glGetTexParameterfv(GL_TEXTURE_2D, TEXTURE_ANISOTROPY, &value);
    glBindTexture(GL_TEXTURE_2D, (GLuint)previous);
    return value;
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

static void texture_upload_2d(const texture_image_t *image, texture_space_t space)
{
    GLint format = space == TEXTURE_SRGB ? GL_SRGB8_ALPHA8 : GL_RGBA8;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, format, image->width_px, image->height_px, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, image->pixels);
    glGenerateMipmap(GL_TEXTURE_2D);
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
