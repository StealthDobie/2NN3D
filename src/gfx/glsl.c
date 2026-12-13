/* glsl.c: owns the source text of the scene programs. */

#include "glsl.h"
#include "nn3d/light.h"

#define GLSL_TEXT_IMPL(value) #value
#define GLSL_TEXT(value) GLSL_TEXT_IMPL(value)
#define GLSL_LOCAL_PREFIX "#define LOCAL_LIGHTS " GLSL_TEXT(LIGHTS_PER_DRAW) "\n"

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
    "in vec4 a_tangent;\n"
    "uniform mat4 u_model;\n"
    "out vec3 v_world;\n"
    "out vec4 v_tangent;\n"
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
    "    vec4 tangent = a_tangent;\n"
    "    if (u_skinned) {\n"
    "        mat4 skin = skin_matrix();\n"
    "        position = skin * position;\n"
    "        mat3 basis = mat3(skin);\n"
    "        tangent.xyz = basis * tangent.xyz;\n"
    "        tangent.w *= determinant(basis) < 0.0 ? -1.0 : 1.0;\n"
    "        if (abs(determinant(basis)) > SKIN_MIN_DETERMINANT)\n"
    "            normal = transpose(inverse(basis)) * normal;\n"
    "    }\n"
    "    v_shadow = (u_shadow_clip * position).xyz * 0.5 + 0.5;\n"
    "    v_normal = u_normal * normal;\n"
    "    v_world = (u_model * position).xyz;\n"
    "    mat3 model = mat3(u_model);\n"
    "    float handedness = tangent.w * sign(determinant(model));\n"
    "    v_tangent = vec4(model * tangent.xyz, handedness);\n"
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

const char GLSL_LOCAL_FRAG[] =
    GLSL_LOCAL_PREFIX
    "#ifdef LOCAL_LIGHTS\n"
    "const int rows = " GLSL_TEXT(GLSL_VECTORS_PER_LIGHT) ";\n"
    "const float minDistance = " GLSL_TEXT(LIGHT_MIN_DISTANCE_M) ";\n"
    "const float pointMarker = " GLSL_TEXT(GLSL_POINT_MARKER) ";\n"
    "uniform vec4 u_local[LOCAL_LIGHTS * rows];\n"
    "uniform int u_local_count;\n"
    "#endif\n"
    "in vec3 v_normal;\n"
    "in vec3 v_world;\n"
    "in vec4 v_tangent;\n"
    "uniform vec3 u_eye;\n"
    "uniform vec3 u_sky_ambient;\n"
    "uniform samplerCube u_reflection_probe;\n"
    "uniform float u_reflection_strength;\n"
    "uniform float u_occlusion_strength;\n"
    "uniform bool u_ggx;\n"
    "uniform float u_metallic;\n"
    "uniform float u_roughness;\n"
    "uniform vec3 u_emissive;\n"
    "uniform highp sampler2D u_emissive_map;\n"
    "uniform bool u_has_emissive;\n"
    "uniform float u_normal_scale;\n"
    "uniform highp sampler2D u_packed_map;\n"
    "uniform highp sampler2D u_normal_map;\n"
    "uniform bool u_has_packed;\n"
    "uniform bool u_has_normal;\n"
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
    "uniform float u_falloff;\n"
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
    "    float lower = u_eye.y + min(dy, 0.0);\n"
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
    /* Light intensities are normalized to a white Lambert receiver at normal incidence.
     * Multiply the BRDF by pi to preserve that convention. The two square roots in
     * visibility are the height-correlated Smith masking and shadowing terms. */
    "const float PI = 3.14159265;\n"
    "const float MIN_ROUGHNESS = 0.089;\n"
    "const float EPS = 1e-7;\n"
    "vec3 material_emission()\n"
    "{\n"
    "    if (!u_has_emissive) return u_emissive;\n"
    "    return u_emissive * texture(u_emissive_map, v_uv).rgb;\n"
    "}\n"
    "vec3 mapped_normal(vec3 n)\n"
    "{\n"
    "    if (!u_has_normal || u_normal_scale == 0.0) return n;\n"
    "    vec3 data = texture(u_normal_map, v_uv).rgb;\n"
    "    vec2 xy = clamp((data.xy * 255.0 - 128.0) / 127.0, -1.0, 1.0);\n"
    "    if (max(abs(xy.x), abs(xy.y)) < EPS && data.z > 0.5) return n;\n"
    "    vec3 t = v_tangent.xyz - n * dot(n, v_tangent.xyz);\n"
    "    if (dot(t, t) < EPS || abs(v_tangent.w) < EPS) return n;\n"
    "    t = normalize(t);\n"
    "    vec3 b = sign(v_tangent.w) * cross(n, t);\n"
    "    float divisor = max(1.0, abs(u_normal_scale));\n"
    "    vec3 local = vec3(xy * (u_normal_scale / divisor), (data.z * 2.0 - 1.0) / divisor);\n"
    "    vec3 mapped = mat3(t, b, n) * local;\n"
    "    return dot(mapped, mapped) > EPS ? normalize(mapped) : n;\n"
    "}\n"
    "vec3 reflected_sky(vec3 v, vec3 n, float rough, vec3 ambient)\n"
    "{\n"
    "    vec3 fallback = u_day ? ambient : u_sky_ambient;\n"
    "    if (u_reflection_strength == 0.0) return fallback;\n"
    "    const float PROBE_BLUR_LEVELS = 6.0;\n"
    "    vec3 direction = reflect(-v, n);\n"
    "    vec3 probe = textureLod(u_reflection_probe, direction, rough * PROBE_BLUR_LEVELS).rgb;\n"
    "    return mix(fallback, probe, u_reflection_strength);\n"
    "}\n"
    /* Resolve material textures once, even when several emitters overlap. */
    "struct Surface { vec3 diffuse, f0, v; float a2; };\n"
    "vec3 direct_light(Surface s, vec3 n, vec3 l, vec3 energy, float weight)\n"
    "{\n"
    "    if (!u_ggx) return s.diffuse * energy * (max(dot(n, l), 0.0) * weight);\n"
    "    vec3 v = s.v;\n"
    "    float a2 = s.a2;\n"
    "    float nl = clamp(dot(n, l), 0.0, 1.0);\n"
    "    float nv = clamp(dot(n, v), 0.0, 1.0);\n"
    "    if (nl <= 0.0 || nv <= 0.0) return vec3(0.0);\n"
    "    vec3 h = normalize(v + l);\n"
    "    float nh = clamp(dot(n, h), 0.0, 1.0);\n"
    "    float vh = clamp(dot(v, h), 0.0, 1.0);\n"
    "    float d = (1.0 - nh * nh) + nh * nh * a2;\n"
    "    float distribution = a2 / (PI * d * d);\n"
    "    float smithV = nl * sqrt(nv * nv * (1.0 - a2) + a2);\n"
    "    float smithL = nv * sqrt(nl * nl * (1.0 - a2) + a2);\n"
    "    float visibility = 0.5 / max(smithV + smithL, EPS);\n"
    "    vec3 f = s.f0 + (1.0 - s.f0) * pow(1.0 - vh, 5.0);\n"
    "    vec3 brdf = (1.0 - f) * s.diffuse / PI + distribution * visibility * f;\n"
    "    return energy * (PI * nl * weight) * brdf;\n"
    "}\n"
    "#ifdef LOCAL_LIGHTS\n"
    "vec3 local_lights(Surface s, vec3 normal)\n"
    "{\n"
    "    vec3 sum = vec3(0.0);\n"
    "    for (int i = 0; i < u_local_count; i++) {\n"
    "        vec4 p = u_local[i * rows];\n"
    "        vec4 energy = u_local[i * rows + 1];\n"
    "        vec4 axis = u_local[i * rows + 2];\n"
    "        vec3 delta = p.xyz - v_world;\n"
    "        float d = length(delta);\n"
    "        if (d >= p.w) continue;\n"
    /* A coincident emitter has no incident direction. Use normal incidence at the cap. */
    "        vec3 L = d > 0.0 ? delta / d : normal;\n"
    "        float cone = energy.w == pointMarker ? 1.0 :\n"
    "            smoothstep(axis.w, energy.w, dot(axis.xyz, -L));\n"
    "        float ratio = d / p.w;\n"
    "        float q = ratio * ratio;\n"
    "        float window = 1.0 - q * q;\n"
    "        float falloff = window / max(d, minDistance);\n"
    "        sum += direct_light(s, normal, L, energy.rgb, cone * falloff * falloff);\n"
    "    }\n"
    "    return sum;\n"
    "}\n"
    "#endif\n"
    "void main()\n"
    "{\n"
    "    vec3 normal = normalize(v_normal);\n"
    "    vec3 travel = u_light_dir / max(length(u_light_dir), 1e-20);\n"
    "    float shadow = 1.0;\n"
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
    "            shadow -= u_shadow_strength * coverage;\n"
    "        }\n"
    "    }\n"
    "    if (u_ggx) normal = mapped_normal(normal);\n"
    "    vec3 ambient = u_day ? mix(u_ground, u_zenith, normal.y * 0.5 + 0.5) :\n"
    "        vec3(u_ambient);\n"
    "    vec4 texel = texture(u_albedo, v_uv);\n"
    "    vec3 base = texel.rgb * u_tint;\n"
    "    if (u_shadow_debug && layer < u_shadow_layers && u_shadow_strength > 0.0) {\n"
    "        vec3 tint = layer == 0 ? vec3(1,0,0) : layer == 1 ? vec3(0,1,0)\n"
    "                  : layer == 2 ? vec3(0,0,1) : vec3(1,1,0);\n"
    "        base = mix(base, tint, 0.4);\n"
    "    }\n"
    "    Surface surface = Surface(base, vec3(0.0), vec3(0.0), 1.0);\n"
    "    vec3 lit;\n"
    "    if (u_ggx) {\n"
    "        base = clamp(base, 0.0, 1.0);\n"
    "        vec2 factors = vec2(u_roughness, u_metallic);\n"
    "        float occlusion = 1.0;\n"
    "        if (u_has_packed) {\n"
    "            vec3 orm = texture(u_packed_map, v_uv).rgb;\n"
    "            factors *= orm.gb;\n"
    "            occlusion = mix(1.0, orm.r, u_occlusion_strength);\n"
    "        }\n"
    "        float rough = max(factors.x, MIN_ROUGHNESS);\n"
    "        float alpha = rough * rough;\n"
    "        surface.a2 = alpha * alpha;\n"
    "        surface.f0 = mix(vec3(0.04), base, factors.y);\n"
    "        surface.diffuse = base * (1.0 - factors.y);\n"
    "        vec3 eye = u_eye - v_world;\n"
    "        surface.v = eye / max(length(eye), EPS);\n"
    "        vec3 specular = reflected_sky(surface.v, normal, rough, ambient);\n"
    "        lit = (surface.diffuse * ambient + surface.f0 * specular) * occlusion;\n"
    "        lit += material_emission();\n"
    "        lit += direct_light(surface, normal, -travel, u_sun, shadow);\n"
    "    } else {\n"
    "        float ndotl = max(dot(normal, -travel), 0.0) * shadow;\n"
    "        lit = base * (ambient + u_sun * ndotl);\n"
    "    }\n"
    /* Sample all maps before a cutout discards neighbours needed for mip derivatives. */
    "    if (texel.a < u_cutoff) discard;\n"
    "#ifdef LOCAL_LIGHTS\n"
    "    lit += local_lights(surface, normal);\n"
    "#endif\n"
    "    f_color = vec4(fog_surface(lit), 1.0);\n"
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

/* Skip the definition of LOCAL_LIGHTS to compile out the entire loop for empty views. */
const char *const GLSL_MESH_FRAG = GLSL_LOCAL_FRAG + (sizeof(GLSL_LOCAL_PREFIX) - 1);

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
