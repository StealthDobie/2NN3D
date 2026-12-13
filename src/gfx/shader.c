/* shader.c: owns GLSL program compile and link behind one version prelude. */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "gl.h"
#include "nn3d/shader.h"

enum {
    SHADER_SOURCE_BYTES = 8192,
    SHADER_LOG_BYTES = 1024,
    SHADER_PARTS = 2,
    SHADER_ATTRIB_POSITION = 0,
    SHADER_ATTRIB_NORMAL = 1,
    SHADER_ATTRIB_UV = 2,
    SHADER_ATTRIB_TANGENT = 3
};

/* The GLSL dialect line every stage starts with. Sources carry no #version
 * so one body compiles as desktop GLSL 3.30 and as GLSL ES 3.00 (WebGL 2). */
#if defined(__EMSCRIPTEN__)
static const char SHADER_PRELUDE[] = "#version 300 es\nprecision highp float;\n";
#else
static const char SHADER_PRELUDE[] = "#version 330 core\n";
#endif

/* Propagates any non-OK status. Permitted only in functions that acquire nothing. */
#define SHADER_TRY(expr)                        \
    do {                                        \
        shader_status_t shader_try_s_ = (expr); \
        if (shader_try_s_ != SHADER_OK)         \
            return shader_try_s_;               \
    } while (0)

/* Reads a whole text file into buf. Fails with SHADER_ERR_FILE when it
 * cannot be read and SHADER_ERR_LIMIT when it is empty or does not fit. */
static shader_status_t shader_read(const char *path, char *buf, size_t buf_len);

/* Compiles one stage from the prelude plus source. Returns 0 on failure. */
static uint32_t shader_compile(uint32_t stage, const char *source);

/* Links a program from two compiled stages. Deletes the stages either way. */
static shader_status_t shader_link(shader_t *out_shader, uint32_t vert, uint32_t frag);

/* Writes a GL info log. The log is the foreign compiler's only error channel. */
static void shader_log_text(const char *label, const char *text, int32_t len);

shader_t shader_empty(void)
{
    return (shader_t){ .program = 0 };
}

shader_status_t shader_build(shader_t *out_shader, const char *vert_source,
                             const char *frag_source)
{
    if (out_shader == NULL || vert_source == NULL || frag_source == NULL)
        return SHADER_ERR_ARG;
    *out_shader = shader_empty();

    uint32_t vert = shader_compile(GL_VERTEX_SHADER, vert_source);
    if (vert == 0)
        return SHADER_ERR_COMPILE;
    uint32_t frag = shader_compile(GL_FRAGMENT_SHADER, frag_source);
    if (frag == 0) {
        glDeleteShader((GLuint)vert);
        return SHADER_ERR_COMPILE;
    }
    return shader_link(out_shader, vert, frag);
}

shader_status_t shader_build_files(shader_t *out_shader, const char *vert_path,
                                   const char *frag_path)
{
    char vert_source[SHADER_SOURCE_BYTES];
    char frag_source[SHADER_SOURCE_BYTES];

    if (out_shader == NULL || vert_path == NULL || frag_path == NULL)
        return SHADER_ERR_ARG;
    *out_shader = shader_empty();
    SHADER_TRY(shader_read(vert_path, vert_source, sizeof(vert_source)));
    SHADER_TRY(shader_read(frag_path, frag_source, sizeof(frag_source)));
    return shader_build(out_shader, vert_source, frag_source);
}

void shader_use(shader_t shader)
{
    glUseProgram((GLuint)shader.program);
}

int32_t shader_uniform(shader_t shader, const char *name)
{
    if (name == NULL || shader.program == 0)
        return -1;
    return (int32_t)glGetUniformLocation((GLuint)shader.program, name);
}

void shader_deinit(shader_t *shader)
{
    if (shader == NULL)
        return;
    if (shader->program != 0)
        glDeleteProgram((GLuint)shader->program);
    *shader = shader_empty();
}

static shader_status_t shader_read(const char *path, char *buf, size_t buf_len)
{
    FILE *file = fopen(path, "r");

    assert(buf_len > 1);
    if (file == NULL)
        return SHADER_ERR_FILE;

    size_t count = fread(buf, 1, buf_len - 1, file);
    bool failed = ferror(file) != 0;
    fclose(file);
    if (failed)
        return SHADER_ERR_FILE;
    if (count == 0 || count == buf_len - 1)
        return SHADER_ERR_LIMIT;
    buf[count] = '\0';
    return SHADER_OK;
}

static uint32_t shader_compile(uint32_t stage, const char *source)
{
    const GLchar *parts[SHADER_PARTS] = { SHADER_PRELUDE, source };
    GLuint shader = glCreateShader((GLenum)stage);
    GLint ok = 0;

    assert(source != NULL);
    glShaderSource(shader, SHADER_PARTS, parts, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok != 0)
        return (uint32_t)shader;

    GLsizei len = 0;
    char log[SHADER_LOG_BYTES];
    glGetShaderInfoLog(shader, SHADER_LOG_BYTES, &len, log);
    shader_log_text("shader", log, (int32_t)len);
    glDeleteShader(shader);
    return 0;
}

static shader_status_t shader_link(shader_t *out_shader, uint32_t vert, uint32_t frag)
{
    GLuint program = glCreateProgram();
    GLint ok = 0;

    assert(vert != 0);
    assert(frag != 0);
    glAttachShader(program, (GLuint)vert);
    glAttachShader(program, (GLuint)frag);
    glBindAttribLocation(program, SHADER_ATTRIB_POSITION, "a_position");
    glBindAttribLocation(program, SHADER_ATTRIB_NORMAL, "a_normal");
    glBindAttribLocation(program, SHADER_ATTRIB_UV, "a_uv");
    glBindAttribLocation(program, SHADER_ATTRIB_TANGENT, "a_tangent");
    glLinkProgram(program);
    glDeleteShader((GLuint)vert);
    glDeleteShader((GLuint)frag);
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (ok != 0) {
        out_shader->program = (uint32_t)program;
        return SHADER_OK;
    }

    GLsizei len = 0;
    char log[SHADER_LOG_BYTES];
    glGetProgramInfoLog(program, SHADER_LOG_BYTES, &len, log);
    shader_log_text("link", log, (int32_t)len);
    glDeleteProgram(program);
    return SHADER_ERR_LINK;
}

static void shader_log_text(const char *label, const char *text, int32_t len)
{
    if (len <= 0)
        return;
    fprintf(stderr, "%s: %s\n", label, text);
}
