/* glsl.c: owns the source text of the scene programs. */

#include "glsl.h"

/* The renderer substitutes the queried palette capacity for the array bound.
 * Attribute locations are shared with the separate stream in mesh_gpu.c. */
#define GLSL_SKIN                                                                 \
    "layout(location=4) in vec4 a_joints;\n"                                     \
    "layout(location=5) in vec4 a_weights;\n"                                    \
    "uniform bool u_skinned;\n"                                                 \
    "uniform mat4 u_skin[%zu];\n"                                                \
    "mat4 skin_matrix() {\n"                                                    \
    "    ivec4 j = ivec4(a_joints);\n"                                          \
    "    return u_skin[j.x] * a_weights.x + u_skin[j.y] * a_weights.y +\n"        \
    "           u_skin[j.z] * a_weights.z + u_skin[j.w] * a_weights.w;\n"          \
    "}\n"

const char GLSL_MESH_VERT[] =
    GLSL_SKIN
    "in vec3 a_position;\n"
    /* Singular blended transforms have no inverse. Keep the original normal. */
    "const float SKIN_MIN_DETERMINANT = 1e-8;\n"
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
    "    vec4 position = vec4(a_position, 1.0);\n"
    "    vec3 normal = a_normal;\n"
    "    if (u_skinned) {\n"
    "        mat4 skin = skin_matrix();\n"
    "        position = skin * position;\n"
    "        mat3 basis = mat3(skin);\n"
    "        if (abs(determinant(basis)) > SKIN_MIN_DETERMINANT)\n"
    "            normal = transpose(inverse(basis)) * normal;\n"
    "    }\n"
    "    v_shadow = (u_shadow_clip * position).xyz * 0.5 + 0.5;\n"
    "    v_normal = u_normal * normal;\n"
    "    v_uv = a_uv;\n"
    "    gl_Position = u_mvp * position;\n"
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
    "uniform int u_shadow_layers;\n"
    "uniform bool u_shadow_debug;\n"
    "uniform vec4 u_shadow_splits;\n"
    "uniform vec4 u_shadow_transform[4];\n"
    "uniform float u_shadow_strength;\n"
    "uniform float u_shadow_bias;\n"
    "uniform bool u_shadow_filtered;\n"
    "uniform sampler2D u_albedo;\n"
    "uniform float u_cutoff;\n"
    "uniform float u_opacity;\n"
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
    /* A dry surface skips fog, but still needs premultiplied alpha in the blended pass. */
    "vec3 fog_surface(vec3 surface) {\n"
    "    if (u_fog_density == 0.0) return surface;\n"
    "    vec3 fog = u_fog_color;\n"
    "    float dy = 0.0;\n"
    "    if (u_day) {\n"
    "        vec3 ray = u_rays * vec3(gl_FragCoord.xy, 1.0);\n"
    "        dy = ray.y / gl_FragCoord.w;\n"
    "        vec3 flatRay = vec3(ray.x, 0.0, ray.z);\n"
    "        fog = sky_radiance(flatRay / max(length(flatRay), 1e-20));\n"
    "    }\n"
    "    float visibility = u_day && u_falloff > 0.0 ?\n"
    "        height_visibility(dy) : exp(-u_fog_density / gl_FragCoord.w);\n"
    "    return mix(fog, surface, visibility);\n"
    "}\n"
    "out vec4 f_color;\n"
    /* Derivatives must precede the per-fragment cascade selection. Each tile
     * scales xy and depth by the same factor, so the depth gradient is invariant. */
    "vec2 shadow_gradient()\n"
    "{\n"
    "    vec3 dx = dFdx(v_shadow);\n"
    "    vec3 dy = dFdy(v_shadow);\n"
    "    float det = dx.x * dy.y - dx.y * dy.x;\n"
    "    if (det == 0.0) return vec2(0.0);\n"
    "    return vec2(dy.y * dx.z - dx.y * dy.z, dx.x * dy.z - dy.x * dx.z) / det;\n"
    "}\n"
    /* Clamp each comparison to its own tile before applying the atlas origin.
     * Correct depth at the actual sampled centre, including duplicated edge taps. */
    "float shadow_tap(vec3 pos, ivec2 p, ivec2 dim, ivec2 origin, vec2 gradient)\n"
    "{\n"
    "    p = clamp(p, ivec2(0), dim - 1);\n"
    "    vec2 offset = (vec2(p) + 0.5) / vec2(dim) - pos.xy;\n"
    "    float receiver = pos.z + min(dot(gradient, offset), 0.0);\n"
    "    float z = texelFetch(u_shadow_map, p + origin, 0).r;\n"
    "    return receiver - u_shadow_bias > z ? 1.0 : 0.0;\n"
    "}\n"
    "float shadow_coverage(vec3 pos, ivec2 dim, ivec2 origin, vec2 gradient)\n"
    "{\n"
    "    vec2 grid = pos.xy * vec2(dim);\n"
    "    if (!u_shadow_filtered) return shadow_tap(pos, ivec2(grid), dim, origin, gradient);\n"
    "    ivec2 low = ivec2(floor(grid - 0.5));\n"
    "    vec2 f = fract(grid - 0.5);\n"
    "    float a = shadow_tap(pos, low, dim, origin, gradient);\n"
    "    float b = shadow_tap(pos, low + ivec2(1, 0), dim, origin, gradient);\n"
    "    float c = shadow_tap(pos, low + ivec2(0, 1), dim, origin, gradient);\n"
    "    float d = shadow_tap(pos, low + ivec2(1, 1), dim, origin, gradient);\n"
    "    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);\n"
    "}\n"
    "void main()\n"
    "{\n"
    "    vec3 normal = normalize(v_normal);\n"
    "    vec3 travel = u_light_dir / max(length(u_light_dir), 1e-20);\n"
    "    float ndotl = max(dot(normal, -travel), 0.0);\n"
    "    int layer = 0;\n"
    "    if (u_shadow_strength > 0.0) {\n"
    "        vec2 gradient = shadow_gradient();\n"
    "        vec3 pos = v_shadow;\n"
    "        ivec2 dim = textureSize(u_shadow_map, 0);\n"
    "        ivec2 origin = ivec2(0);\n"
    "        if (u_shadow_layers > 0) {\n"
    "            float depth = 1.0 / gl_FragCoord.w;\n"
    "            vec4 crossed = vec4(greaterThan(vec4(depth), u_shadow_splits));\n"
    "            layer = int(dot(crossed, vec4(1.0)));\n"
    "            vec4 m = u_shadow_transform[min(layer, u_shadow_layers - 1)];\n"
    "            pos = pos * m.w + m.xyz;\n"
    "            dim /= 2;\n"
    "            origin = dim * ivec2(layer % 2, layer / 2);\n"
    "        }\n"
    "        if ((u_shadow_layers == 0 || layer < u_shadow_layers) &&\n"
    "            all(greaterThanEqual(pos, vec3(0.0))) && all(lessThanEqual(pos, vec3(1.0)))) {\n"
    "            float coverage = shadow_coverage(pos, dim, origin, gradient);\n"
    "            ndotl *= 1.0 - u_shadow_strength * coverage;\n"
    "        }\n"
    "    }\n"
    "    vec3 ambient = u_day ? mix(u_ground, u_zenith, normal.y * 0.5 + 0.5) :\n"
    "        vec3(u_ambient);\n"
    "    vec3 light = ambient + u_sun * ndotl;\n"
    "    vec4 texel = texture(u_albedo, v_uv);\n"
    "    if (texel.a < u_cutoff) discard;\n"
    "    vec3 albedo = texel.rgb * u_tint;\n"
    "    if (u_shadow_debug && layer < u_shadow_layers && u_shadow_strength > 0.0) {\n"
    "        vec3 tint = layer == 0 ? vec3(1,0,0) : layer == 1 ? vec3(0,1,0)\n"
    "                  : layer == 2 ? vec3(0,0,1) : vec3(1,1,0);\n"
    "        albedo = mix(albedo, tint, 0.4);\n"
    "    }\n"
    "    f_color = vec4(fog_surface(albedo * light), 1.0);\n"
    "    if (u_opacity >= 0.0) f_color *= texel.a * u_opacity;\n"
    "}\n";

/* Both shadow programs clamp only after skinning and projection. */
#define GLSL_SHADOW_POSITION                                                       \
    "    vec4 position = vec4(a_position, 1.0);\n"                                \
    "    if (u_skinned) position = skin_matrix() * position;\n"                   \
    "    gl_Position = u_mvp * position;\n"                                      \
    "    if (u_clamp_near) gl_Position.z = max(gl_Position.z, -gl_Position.w);\n"

const char GLSL_CUTOUT_VERT[] =
    GLSL_SKIN
    "in vec3 a_position;\n"
    "in vec2 a_uv;\n"
    "uniform mat4 u_mvp;\n"
    "uniform bool u_clamp_near;\n"
    "out vec2 v_uv;\n"
    "void main()\n"
    "{\n"
    "    v_uv = a_uv;\n"
    GLSL_SHADOW_POSITION
    "}\n";

const char GLSL_CUTOUT_FRAG[] =
    "in vec2 v_uv;\n"
    "uniform sampler2D u_albedo;\n"
    "uniform float u_cutoff;\n"
    "void main()\n"
    "{\n"
    "    if (texture(u_albedo, v_uv).a < u_cutoff) discard;\n"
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
    GLSL_SKIN
    "in vec3 a_position;\n"
    "uniform mat4 u_mvp;\n"
    "uniform bool u_clamp_near;\n"
    "void main()\n"
    "{\n"
    GLSL_SHADOW_POSITION
    "}\n";

const char GLSL_LINE_FRAG[] =
    "uniform vec3 u_color;\n"
    "out vec4 f_color;\n"
    "void main()\n"
    "{\n"
    "    f_color = vec4(u_color, 1.0);\n"
    "}\n";

/* Five overlapping 2x2 groups from the Call of Duty 13-tap footprint. Karis weighting
 * suppresses bright outliers only on the first level. Normalize to preserve flat fields. */
const char GLSL_BLOOM_DOWN[] =
    "in vec2 v_uv;\n"
    "uniform highp sampler2D u_scene;\n"
    "uniform bool u_first;\n"
    "out vec4 f_color;\n"
    "vec4 group_weight(vec3 rgb, float area)\n"
    "{\n"
    "    float luma = dot(rgb, vec3(0.2126, 0.7152, 0.0722));\n"
    "    float weight = u_first ? area / (1.0 + max(luma, 0.0)) : area;\n"
    "    return vec4(rgb * weight, weight);\n"
    "}\n"
    "vec3 tap(vec2 offset)\n"
    "{\n"
    "    vec2 size = vec2(textureSize(u_scene, 0));\n"
    "    return texture(u_scene, v_uv + offset / size).rgb;\n"
    "}\n"
    "void main()\n"
    "{\n"
    "    vec3 nw = tap(vec2(-2, 2));\n"
    "    vec3 n  = tap(vec2( 0, 2));\n"
    "    vec3 ne = tap(vec2( 2, 2));\n"
    "    vec3 w  = tap(vec2(-2, 0));\n"
    "    vec3 c  = tap(vec2( 0, 0));\n"
    "    vec3 e  = tap(vec2( 2, 0));\n"
    "    vec3 sw = tap(vec2(-2,-2));\n"
    "    vec3 s  = tap(vec2( 0,-2));\n"
    "    vec3 se = tap(vec2( 2,-2));\n"
    "    vec3 inner = tap(vec2(-1,1)) + tap(vec2(1,1)) + tap(vec2(-1,-1)) + tap(vec2(1,-1));\n"
    "    vec4 sum = group_weight(inner * 0.25, 0.5);\n"
    "    sum += group_weight((nw+n+w+c) * 0.25, 0.125);\n"
    "    sum += group_weight((ne+n+e+c) * 0.25, 0.125);\n"
    "    sum += group_weight((sw+s+w+c) * 0.25, 0.125);\n"
    "    sum += group_weight((se+s+e+c) * 0.25, 0.125);\n"
    "    f_color = vec4(sum.rgb / sum.a, 1.0);\n"
    "}\n";

/* Separable [1 2 1] weights reconstructed in one draw. The caller supplies the relative
 * weight of the accumulated coarse levels, then the requested mix for the final draw. */
const char GLSL_BLOOM_UP[] =
    "in vec2 v_uv;\n"
    "uniform highp sampler2D u_scene;\n"
    "uniform highp sampler2D u_detail;\n"
    "uniform float u_weight;\n"
    "out vec4 f_color;\n"
    "void main()\n"
    "{\n"
    "    vec2 p = 1.0 / vec2(textureSize(u_scene, 0));\n"
    "    vec2 dx = vec2(p.x, 0.0);\n"
    "    vec2 dy = vec2(0.0, p.y);\n"
    "    vec3 tent = 4.0 * texture(u_scene, v_uv).rgb;\n"
    "    tent += 2.0 * (texture(u_scene, v_uv + dx).rgb + texture(u_scene, v_uv - dx).rgb);\n"
    "    tent += 2.0 * (texture(u_scene, v_uv + dy).rgb + texture(u_scene, v_uv - dy).rgb);\n"
    "    tent += texture(u_scene, v_uv + dx + dy).rgb + texture(u_scene, v_uv - dx + dy).rgb;\n"
    "    tent += texture(u_scene, v_uv + dx - dy).rgb + texture(u_scene, v_uv - dx - dy).rgb;\n"
    "    vec3 detail = texture(u_detail, v_uv).rgb;\n"
    "    f_color = vec4(mix(detail, tent / 16.0, u_weight), 1.0);\n"
    "}\n";
