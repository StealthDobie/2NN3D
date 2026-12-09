/* shadow.c: builds the world-to-clip projection for a directional light. */

#include <math.h>

#include "nn3d/shadow.h"

bool shadow_is_valid(shadow_cfg_t cfg, vec3_t light_dir)
{
    if (!isfinite(cfg.strength) || cfg.strength < 0 || cfg.strength > 1)
        return false;
    if (!isfinite(cfg.bias) || cfg.bias < 0 || cfg.bias > 1)
        return false;
    if (!isfinite(cfg.radius_m) || cfg.radius_m <= 0 || !isfinite(1 / cfg.radius_m))
        return false;
    if (!isfinite(cfg.center.x) || !isfinite(cfg.center.y) || !isfinite(cfg.center.z))
        return false;
    float length = vec_length(light_dir);
    return isfinite(length) && vec_length(vec_normalize(light_dir)) > 0;
}

shadow_status_t shadow_projection(mat4_t *out, shadow_cfg_t cfg, vec3_t light_dir)
{
    if (out == NULL || !shadow_is_valid(cfg, light_dir))
        return SHADOW_ERR_ARG;
    mat4_t basis = mat_identity();
    if (mat_camera_world(&basis, vec_zero(), light_dir, vec_up()) != MAT_OK)
        return SHADOW_ERR_ARG;
    mat4_t view = mat_identity();
    if (mat_rigid_inverse(&view, basis) != MAT_OK)
        return SHADOW_ERR_ARG;
    float scale = 1 / cfg.radius_m;
    mat4_t projection = mat_scale(vec_make(scale, scale, -scale));
    *out = mat_mul(projection, mat_mul(view, mat_translate(vec_scale(cfg.center, -1))));
    return SHADOW_OK;
}
