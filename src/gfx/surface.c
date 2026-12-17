#include "nn3d/surface.h"
#include "gl.h"

enum { SURFACE_UNITS = 16 };

/* Allocate a clamp-to-edge attachment on the bound framebuffer. */
static void attach_texture(GLuint *texture, bool depth, int32_t width, int32_t height);

surface_status_t surface_init(surface_t *out, int32_t width, int32_t height)
{
    if (!out || width <= 0 || height <= 0)
        return SURFACE_ERR;
    *out = (surface_t){.width = width, .height = height};
    glGenFramebuffers(1, &out->framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, out->framebuffer);
    attach_texture(&out->color, false, width, height);
    attach_texture(&out->depth, true, width, height);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE || glGetError() != GL_NO_ERROR) {
        surface_deinit(out);
        return SURFACE_ERR;
    }
    return SURFACE_OK;
}

static void attach_texture(GLuint *texture, bool depth, int32_t width, int32_t height)
{
    GLint filter = depth ? GL_NEAREST : GL_LINEAR;
    glGenTextures(1, texture);
    glBindTexture(GL_TEXTURE_2D, *texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, depth ? GL_DEPTH_COMPONENT24 : GL_RGBA8, width, height, 0,
                 depth ? GL_DEPTH_COMPONENT : GL_RGBA, depth ? GL_UNSIGNED_INT : GL_UNSIGNED_BYTE,
                 NULL);
    glFramebufferTexture2D(GL_FRAMEBUFFER, depth ? GL_DEPTH_ATTACHMENT : GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, *texture, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
}

void surface_deinit(surface_t *target)
{
    if (!target)
        return;
    glDeleteTextures(1, &target->color);
    glDeleteTextures(1, &target->depth);
    glDeleteFramebuffers(1, &target->framebuffer);
    *target = (surface_t){0};
}

void surface_begin(surface_t target, shader_t program, bool depth_test)
{
    glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
    glViewport(0, 0, target.width, target.height);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    if (depth_test)
        glEnable(GL_DEPTH_TEST);
    else
        glDisable(GL_DEPTH_TEST);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    shader_use(program);
}

void surface_viewport(int32_t x, int32_t y, int32_t width, int32_t height)
{
    glViewport(x, y, width, height);
}

void surface_sampler(shader_t program, const char *name, uint32_t unit, uint32_t texture)
{
    if (unit >= SURFACE_UNITS)
        return;
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, texture);
    glUniform1i(shader_uniform(program, name), (GLint)unit);
}

void surface_matrix(shader_t program, const char *name, mat4_t matrix)
{
    glUniformMatrix4fv(shader_uniform(program, name), 1, GL_FALSE, matrix.m);
}

void surface_vector(shader_t program, const char *name, vec3_t value)
{
    glUniform3f(shader_uniform(program, name), value.x, value.y, value.z);
}

void surface_present(surface_t source)
{
    glBindFramebuffer(GL_READ_FRAMEBUFFER, source.framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, source.width, source.height, 0, 0, source.width, source.height,
                      GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glActiveTexture(GL_TEXTURE0);
}
