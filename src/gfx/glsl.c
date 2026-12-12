/* glsl.c: owns the source text of the scene programs. */

#include "glsl.h"

const char GLSL_MESH_VERT[] =
    "in vec3 a_position;\n"
    "in vec3 a_normal;\n"
    "in vec2 a_uv;\n"
    "uniform mat4 u_mvp;\n"
    "uniform mat4 u_shadow_clip;\n"
    "out vec3 v_shadow;\n"
    "uniform mat3 u_normal;\n"
    "out vec3 v_normal;\n"
    "out vec2 v_uv;\n"
    "void main()\n"
    "{\n"
    "    v_shadow = (u_shadow_clip * vec4(a_position, 1.0)).xyz * 0.5 + 0.5;\n"
    "    v_normal = u_normal * a_normal;\n"
    "    v_uv = a_uv;\n"
    "    gl_Position = u_mvp * vec4(a_position, 1.0);\n"
    "}\n";

/* Project the fragment centre onto the world camera plane. The same sky radiance
 * function serves the background and the horizon colour seen through distance fog. */
#define GLSL_DAY_RADIANCE                                                      \
    "uniform mat3 u_rays;\n"                                                  \
    "uniform vec3 u_zenith, u_horizon;\n"                                     \
    "vec3 sky_radiance(vec3 ray) {\n"                                         \
    "    float height = clamp(ray.y, 0.0, 1.0);\n"                            \
    "    float facing = max(dot(ray, -u_light_dir), 0.0);\n"                  \
    "    float glow = 0.24 * pow(facing, 12.0);\n"                           \
    "    float disc = smoothstep(0.9992, 0.9998, facing);\n"                  \
    "    return mix(u_horizon, u_zenith, height) + u_sun * (glow + disc);\n"  \
    "}\n"

const char GLSL_DAY_VERT[] =
    "void main() {\n"
    "    const vec2 p[3] = vec2[3](vec2(-1,-1), vec2(3,-1), vec2(-1,3));\n"
    "    gl_Position = vec4(p[gl_VertexID], 1.0, 1.0);\n"
    "}\n";

const char GLSL_DAY_FRAG[] =
    "uniform vec3 u_light_dir, u_sun;\n"
    GLSL_DAY_RADIANCE
    "out vec4 f_color;\n"
    "void main() {\n"
    "    vec3 ray = normalize(u_rays * vec3(gl_FragCoord.xy, 1.0));\n"
    "    f_color = vec4(sky_radiance(ray), 1.0);\n"
    "}\n";

const char GLSL_MESH_FRAG[] =
    "in vec3 v_normal;\n"
    "in vec2 v_uv;\n"
    "in vec3 v_shadow;\n"
    "uniform highp sampler2D u_shadow_map;\n"
    "uniform float u_shadow_strength;\n"
    "uniform float u_shadow_bias;\n"
    "uniform bool u_shadow_filtered;\n"
    "uniform sampler2D u_albedo;\n"
    "uniform vec3 u_light_dir;\n"
    "uniform vec3 u_fog_color;\n"
    "uniform float u_fog_density;\n"
    "uniform vec3 u_tint;\n"
    "uniform float u_ambient;\n"
    "uniform vec3 u_sun;\n"
    "uniform bool u_day;\n"
    "uniform vec3 u_ground;\n"
    "uniform float u_eye, u_falloff;\n"
    GLSL_DAY_RADIANCE
    /* The first omitted term of log((1 - exp(-q)) / q) is -q^4 / 2880,
     * below 3.5e-8 in magnitude over this interval. As in daylight_fog,
     * optical depth exp(3) leaves less than 2e-9 of the surface visible. */
    "float height_visibility(float dy) {\n"
    "    const float SERIES_LIMIT = 0.1;\n"
    "    const float LOG_LINEAR = -0.5;\n"
    "    const float LOG_QUADRATIC = 1.0 / 24.0;\n"
    "    const float LOG_OPAQUE = 3.0;\n"
    "    float q = abs(u_falloff * dy);\n"
    "    float logMean = q < SERIES_LIMIT ? q * (q * LOG_QUADRATIC + LOG_LINEAR) :\n"
    "        log(1.0 - exp(-q)) - log(u_falloff) - log(abs(dy));\n"
    "    float lower = u_eye + min(dy, 0.0);\n"
    "    float logDepth = log(u_fog_density) - log(gl_FragCoord.w) + logMean;\n"
    "    return exp(-exp(min(logDepth - u_falloff * lower, LOG_OPAQUE)));\n"
    "}\n"
    "out vec4 f_color;\n"
    /* Compute derivatives before the per-fragment bounds check. */
    "vec2 shadow_gradient()\n"
    "{\n"
    "    vec3 dx = dFdx(v_shadow);\n"
    "    vec3 dy = dFdy(v_shadow);\n"
    "    float det = dx.x * dy.y - dx.y * dy.x;\n"
    "    if (det == 0.0) return vec2(0.0);\n"
    "    return vec2(dy.y * dx.z - dx.y * dy.z, dx.x * dy.z - dy.x * dx.z) / det;\n"
    "}\n"
    /* A neighbour can be farther uphill. Correct at each texel centre, only subtracting bias. */
    "float shadow_tap(vec2 texel, vec2 size, vec2 gradient)\n"
    "{\n"
    "    texel = clamp(texel, vec2(0.0), size - 1.0);\n"
    "    vec2 offset = (texel + 0.5) / size - v_shadow.xy;\n"
    "    float receiver = v_shadow.z + min(dot(gradient, offset), 0.0);\n"
    "    float depth = texelFetch(u_shadow_map, ivec2(texel), 0).r;\n"
    "    return receiver - u_shadow_bias > depth ? 1.0 : 0.0;\n"
    "}\n"
    "float shadow_coverage(vec2 gradient)\n"
    "{\n"
    "    vec2 size = vec2(textureSize(u_shadow_map, 0));\n"
    "    vec2 grid = v_shadow.xy * size;\n"
    "    if (!u_shadow_filtered) return shadow_tap(floor(grid), size, gradient);\n"
    "    vec2 low = floor(grid - 0.5);\n"
    "    vec2 high = low + 1.0;\n"
    "    vec2 f = fract(grid - 0.5);\n"
    "    float a = shadow_tap(low, size, gradient);\n"
    "    float b = shadow_tap(vec2(high.x, low.y), size, gradient);\n"
    "    float c = shadow_tap(vec2(low.x, high.y), size, gradient);\n"
    "    float d = shadow_tap(high, size, gradient);\n"
    "    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);\n"
    "}\n"
    "void main()\n"
    "{\n"
    "    vec3 normal = normalize(v_normal);\n"
    "    vec3 travel = u_light_dir / max(length(u_light_dir), 1e-20);\n"
    "    float ndotl = max(dot(normal, -travel), 0.0);\n"
    "    if (u_shadow_strength > 0.0) {\n"
    "        vec2 gradient = shadow_gradient();\n"
    "        if (all(greaterThanEqual(v_shadow, vec3(0.0))) &&\n"
    "            all(lessThanEqual(v_shadow, vec3(1.0)))) {\n"
    "            ndotl *= 1.0 - u_shadow_strength * shadow_coverage(gradient);\n"
    "        }\n"
    "    }\n"
    "    vec3 ambient = u_day ? mix(u_ground, u_zenith, normal.y * 0.5 + 0.5) :\n"
    "        vec3(u_ambient);\n"
    "    vec3 light = ambient + u_sun * ndotl;\n"
    "    vec3 surface = texture(u_albedo, v_uv).rgb * u_tint * light;\n"
    /* Fog density is uniform per draw. Dry surfaces need neither sky rays nor fog. */
    "    if (u_fog_density == 0.0) {\n"
    "        f_color = vec4(surface, 1.0);\n"
    "        return;\n"
    "    }\n"
    "    vec3 fog = u_fog_color;\n"
    "    float dy = 0.0;\n"
    "    if (u_day) {\n"
    "        vec3 ray = u_rays * vec3(gl_FragCoord.xy, 1.0);\n"
    "        dy = ray.y / gl_FragCoord.w;\n"
    "        vec3 flatRay = vec3(ray.x, 0.0, ray.z);\n"
    "        fog = sky_radiance(flatRay / max(length(flatRay), 1e-20));\n"
    "    }\n"
    "    float visibility = u_day && u_falloff > 0.0 && u_fog_density > 0.0 ?\n"
    "        height_visibility(dy) : exp(-u_fog_density / gl_FragCoord.w);\n"
    "    f_color = vec4(mix(fog, surface, visibility), 1.0);\n"
    "}\n";

const char GLSL_SKY_VERT[] =
    "in vec3 a_position;\n"
    "uniform mat4 u_view_proj;\n"
    "out vec3 v_dir;\n"
    "void main()\n"
    "{\n"
    "    v_dir = a_position;\n"
    "    vec4 clip = u_view_proj * vec4(a_position, 1.0);\n"
    "    gl_Position = clip.xyww;\n"
    "}\n";

const char GLSL_SKY_FRAG[] =
    "in vec3 v_dir;\n"
    "uniform samplerCube u_sky;\n"
    "uniform float u_sky_intensity;\n"
    "out vec4 f_color;\n"
    "void main()\n"
    "{\n"
    "    f_color = vec4(texture(u_sky, normalize(v_dir)).rgb * u_sky_intensity, 1.0);\n"
    "}\n";

const char GLSL_LINE_VERT[] =
    "in vec3 a_position;\n"
    "uniform mat4 u_mvp;\n"
    "void main()\n"
    "{\n"
    "    gl_Position = u_mvp * vec4(a_position, 1.0);\n"
    "}\n";

const char GLSL_LINE_FRAG[] =
    "uniform vec3 u_color;\n"
    "out vec4 f_color;\n"
    "void main()\n"
    "{\n"
    "    f_color = vec4(u_color, 1.0);\n"
    "}\n";
