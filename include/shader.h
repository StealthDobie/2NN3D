#ifndef NN_SHADER_H
#define NN_SHADER_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    SHADER_OK = 0,
    SHADER_ERR_ARG = -1,
    SHADER_ERR_FILE = -2,
    SHADER_ERR_LIMIT = -3,
    SHADER_ERR_COMPILE = -4,
    SHADER_ERR_LINK = -5
} shader_status_t;

/* program is the GL program name. Zero is empty. */
typedef struct {
    uint32_t program;
} shader_t;

/* Empty program handle. */
shader_t shader_empty(void);

/* Compiles a vertex shader and a fragment shader from files.
 * Binds a_position, a_normal, and a_uv before linking.
 * Fails with SHADER_ERR_FILE when a file is missing, SHADER_ERR_LIMIT when
 * a file does not fit the source buffer, SHADER_ERR_COMPILE on a shader
 * error, SHADER_ERR_LINK when the program will not link. */
shader_status_t shader_build(shader_t *out_shader, const char *vert_path, const char *frag_path);

/* Makes the program current. */
void shader_use(shader_t shader);

/* Returns the uniform location. -1 when the name is absent. */
int32_t shader_uniform(shader_t shader, const char *name);

/* Deletes the program. Safe on an empty handle. */
void shader_destroy(shader_t *shader);

#endif /* NN_SHADER_H */
