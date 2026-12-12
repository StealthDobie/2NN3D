/* glsl.c: owns the source text of the scene programs. */

#include "glsl.h"
#include "nn3d/light.h"

#define GLSL_TEXT_IMPL(value) #value
#define GLSL_TEXT(value) GLSL_TEXT_IMPL(value)
#define GLSL_LOCAL_PREFIX "#define LOCAL_LIGHTS " GLSL_TEXT(LIGHTS_PER_DRAW) "\n"

const char GLSL_LOCAL_VERT[] =
    GLSL_LOCAL_PREFIX
    "#ifdef LOCAL_LIGHTS\n"
    "uniform mat4 u_model;\n"
    "out vec3 v_world;\n"
    "#endif\n"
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
    "#ifdef LOCAL_LIGHTS\n"
    "    v_world = (u_model * vec4(a_position, 1.0)).xyz;\n"
    "#endif\n"
    "    v_normal = u_normal * a_normal;\n"
    "    v_uv = a_uv;\n"
    "    gl_Position = u_mvp * vec4(a_position, 1.0);\n"
    "}\n";

const char GLSL_LOCAL_FRAG[] =
    GLSL_LOCAL_PREFIX
    "#ifdef LOCAL_LIGHTS\n"
    "const int rows = " GLSL_TEXT(GLSL_VECTORS_PER_LIGHT) ";\n"
    "const float minDistance = 0.01;\n"
    "in vec3 v_world;\n"
    "uniform vec4 u_local[LOCAL_LIGHTS * rows];\n"
    "uniform int u_local_count;\n"
    "vec3 local_lights(vec3 normal)\n"
    "{\n"
    "    vec3 sum = vec3(0.0);\n"
    "    for (int i = 0; i < u_local_count; i++) {\n"
    "        vec4 p = u_local[i * rows];\n"
    "        vec4 energy = u_local[i * rows + 1];\n"
    "        vec4 axis = u_local[i * rows + 2];\n"
    "        vec3 delta = p.xyz - v_world;\n"
    "        float d = length(delta);\n"
    "        if (d <= 0.0 || d >= p.w) continue;\n"
    "        vec3 L = delta / d;\n"
    "        float cone = energy.w < 0.0 ? 1.0 :\n"
    "            smoothstep(axis.w, energy.w, dot(axis.xyz, -L));\n"
    "        float ratio = d / p.w;\n"
    "        float q = ratio * ratio;\n"
    "        float window = 1.0 - q * q;\n"
    "        float falloff = window / max(d, minDistance);\n"
    "        sum += energy.rgb * max(dot(normal, L), 0.0) * cone * falloff * falloff;\n"
    "    }\n"
    "    return sum;\n"
    "}\n"
    "#endif\n"
    "in vec3 v_normal;\n"
    "in vec2 v_uv;\n"
    "in vec3 v_shadow;\n"
    "uniform highp sampler2D u_shadow_map;\n"
    "uniform float u_shadow_strength;\n"
    "uniform float u_shadow_bias;\n"
    "uniform sampler2D u_albedo;\n"
    "uniform vec3 u_light_dir;\n"
    "uniform vec3 u_fog_color;\n"
    "uniform float u_fog_density;\n"
    "uniform vec3 u_tint;\n"
    "uniform float u_ambient;\n"
    "uniform vec3 u_sun;\n"
    "out vec4 f_color;\n"
    /* On a steep face the nearest shadow texel can sample farther uphill than the fragment.
     * Use the receiver plane to find the depth at that texel's centre. Only subtract bias. */
    "float shadow_receiver_depth()\n"
    "{\n"
    "    vec3 dx = dFdx(v_shadow);\n"
    "    vec3 dy = dFdy(v_shadow);\n"
    "    float det = dx.x * dy.y - dx.y * dy.x;\n"
    "    if (det == 0.0) return v_shadow.z;\n"
    "    vec2 size = vec2(textureSize(u_shadow_map, 0));\n"
    "    vec2 texel = min(floor(v_shadow.xy * size), size - 1.0);\n"
    "    vec2 offset = (texel + 0.5) / size - v_shadow.xy;\n"
    "    vec2 gradient = vec2(dy.y * dx.z - dx.y * dy.z, dx.x * dy.z - dy.x * dx.z) / det;\n"
    "    return v_shadow.z + min(dot(gradient, offset), 0.0);\n"
    "}\n"
    "void main()\n"
    "{\n"
    "    vec3 normal = normalize(v_normal);\n"
    "    vec3 travel = u_light_dir / max(length(u_light_dir), 1e-20);\n"
    "    float ndotl = max(dot(normal, -travel), 0.0);\n"
    "    if (u_shadow_strength > 0.0) {\n"
    "        float receiver = shadow_receiver_depth();\n"
    "        if (all(greaterThanEqual(v_shadow, vec3(0.0))) &&\n"
    "            all(lessThanEqual(v_shadow, vec3(1.0)))) {\n"
    "            float depth = texture(u_shadow_map, v_shadow.xy).r;\n"
    "            if (receiver - u_shadow_bias > depth) ndotl *= 1.0 - u_shadow_strength;\n"
    "        }\n"
    "    }\n"
    "    vec3 light = vec3(u_ambient) + u_sun * ndotl;\n"
    "#ifdef LOCAL_LIGHTS\n"
    "    light += local_lights(normal);\n"
    "#endif\n"
    "    vec3 albedo = texture(u_albedo, v_uv).rgb * u_tint;\n"
    "    float visibility = exp(-u_fog_density / gl_FragCoord.w);\n"
    "    f_color = vec4(mix(u_fog_color, albedo * light, visibility), 1.0);\n"
    "}\n";

/* Both variants share one source. The prefix, when present, follows the dialect. */
const char *const GLSL_MESH_VERT = GLSL_LOCAL_VERT + (sizeof(GLSL_LOCAL_PREFIX) - 1);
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
