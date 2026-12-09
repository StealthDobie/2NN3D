/* shader.c: owns GLSL program files, compile, and link. */

#include <stdio.h>
#include <string.h>

#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h>

#include "shader.h"

enum {
    SHADER_SOURCE_BYTES = 8192,
    SHADER_LOG_BYTES = 1024,
    SHADER_ATTRIB_POSITION = 0,
    SHADER_ATTRIB_NORMAL = 1,
    SHADER_ATTRIB_UV = 2
};

/* Propagates any non-OK status. Permitted only in functions that acquire nothing. */
#define SHADER_TRY(expr)                        \
    do {                                        \
        shader_status_t shader_try_s_ = (expr); \
        if (shader_try_s_ != SHADER_OK)         \
            return shader_try_s_;               \
    } while (0)

/* Reads a whole text file into buf. Fails when the file does not fit. */
static shader_status_t shader_read(const char *path, char *buf, size_t buf_len);

/* Compiles one shader stage. Returns 0 on failure. */
static uint32_t shader_compile(uint32_t stage, const char *source);

/* Writes a GL info log. The log is the foreign compiler's only error channel. */
static void shader_log_text(const char *label, const char *text, int32_t len);

/* Links a program from two compiled stages. Deletes the stages either way. */
static shader_status_t shader_link(shader_t *out_shader, uint32_t vert, uint32_t frag);

static shader_status_t shader_read(const char *path, char *buf, size_t buf_len)
{
    FILE *file = fopen(path, "r");
    size_t count = 0;

    if (file == NULL)
        return SHADER_ERR_FILE;
    count = fread(buf, 1, buf_len - 1, file);
    if (ferror(file) != 0) {
        fclose(file);
        return SHADER_ERR_FILE;
    }
    fclose(file);
    if (count == 0 || count == buf_len - 1)
        return SHADER_ERR_LIMIT;
    buf[count] = '\0';
    return SHADER_OK;
}

static void shader_log_text(const char *label, const char *text, int32_t len)
{
    if (len <= 0)
        return;
    fprintf(stderr, "%s: %s\n", label, text);
}

static uint32_t shader_compile(uint32_t stage, const char *source)
{
    GLuint shader = glCreateShader((GLenum)stage);
    GLint ok = 0;
    GLsizei len = 0;
    char log[SHADER_LOG_BYTES];
    const GLchar *text = source;

    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok == 0) {
        glGetShaderInfoLog(shader, SHADER_LOG_BYTES, &len, log);
        shader_log_text("shader", log, (int32_t)len);
        glDeleteShader(shader);
        return 0;
    }
    return (uint32_t)shader;
}

static shader_status_t shader_link(shader_t *out_shader, uint32_t vert, uint32_t frag)
{
    GLuint program = glCreateProgram();
    GLint ok = 0;

    glAttachShader(program, (GLuint)vert);
    glAttachShader(program, (GLuint)frag);
    glBindAttribLocation(program, SHADER_ATTRIB_POSITION, "a_position");
    glBindAttribLocation(program, SHADER_ATTRIB_NORMAL, "a_normal");
    glBindAttribLocation(program, SHADER_ATTRIB_UV, "a_uv");
    glLinkProgram(program);
    glDeleteShader((GLuint)vert);
    glDeleteShader((GLuint)frag);
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (ok == 0) {
        GLsizei len = 0;
        char log[SHADER_LOG_BYTES];

        glGetProgramInfoLog(program, SHADER_LOG_BYTES, &len, log);
        shader_log_text("link", log, (int32_t)len);
        glDeleteProgram(program);
        return SHADER_ERR_LINK;
    }
    out_shader->program = (uint32_t)program;
    return SHADER_OK;
}

shader_t shader_empty(void)
{
    shader_t shader;

    shader.program = 0;
    return shader;
}

shader_status_t shader_build(shader_t *out_shader, const char *vert_path, const char *frag_path)
{
    char vert_source[SHADER_SOURCE_BYTES];
    char frag_source[SHADER_SOURCE_BYTES];
    uint32_t vert = 0;
    uint32_t frag = 0;

    if (out_shader == NULL || vert_path == NULL || frag_path == NULL)
        return SHADER_ERR_ARG;
    *out_shader = shader_empty();
    SHADER_TRY(shader_read(vert_path, vert_source, sizeof(vert_source)));
    SHADER_TRY(shader_read(frag_path, frag_source, sizeof(frag_source)));
    vert = shader_compile(GL_VERTEX_SHADER, vert_source);
    if (vert == 0)
        return SHADER_ERR_COMPILE;
    frag = shader_compile(GL_FRAGMENT_SHADER, frag_source);
    if (frag == 0) {
        glDeleteShader((GLuint)vert);
        return SHADER_ERR_COMPILE;
    }
    return shader_link(out_shader, vert, frag);
}

void shader_use(shader_t shader)
{
    glUseProgram((GLuint)shader.program);
}

int32_t shader_uniform(shader_t shader, const char *name)
{
    GLint location = -1;

    if (name == NULL || shader.program == 0)
        return -1;
    location = glGetUniformLocation((GLuint)shader.program, name);
    return (int32_t)location;
}

void shader_destroy(shader_t *shader)
{
    if (shader == NULL)
        return;
    if (shader->program != 0)
        glDeleteProgram((GLuint)shader->program);
    *shader = shader_empty();
}
