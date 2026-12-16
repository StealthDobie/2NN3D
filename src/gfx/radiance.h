#ifndef NN_GFX_RADIANCE_H
#define NN_GFX_RADIANCE_H

#include <stdbool.h>

#include "nn3d/radiance.h"
#include "nn3d/shader.h"

/* Accept NULL for conventional shading. Otherwise require a live field and unit gains. */
bool radiance_is_valid(const radiance_pass_t *pass);

/* Cache locations for a linked mesh shader. */
radiance_uniforms_t radiance_cache(shader_t shader);

/* Set uniforms on the active mesh shader. NULL disables every term. */
void radiance_bind(const radiance_uniforms_t *uniforms, const radiance_pass_t *pass);

#endif /* NN_GFX_RADIANCE_H */
