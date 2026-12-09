/* glsl.c: owns the source text of the renderer's three built-in programs. */

#include "glsl.h"

const char GLSL_MESH_VERT[] =
    "in vec3 a_position;\n"
    "in vec3 a_normal;\n"
    "in vec2 a_uv;\n"
    "uniform mat4 u_mvp;\n"
    "uniform mat3 u_normal;\n"
    "out vec3 v_normal;\n"
    "out vec2 v_uv;\n"
    "void main()\n"
    "{\n"
    "    v_normal = u_normal * a_normal;\n"
    "    v_uv = a_uv;\n"
    "    gl_Position = u_mvp * vec4(a_position, 1.0);\n"
    "}\n";

const char GLSL_MESH_FRAG[] =
    "in vec3 v_normal;\n"
    "in vec2 v_uv;\n"
    "uniform sampler2D u_albedo;\n"
    "uniform vec3 u_light_dir;\n"
    "uniform vec3 u_fog_color;\n"
    "uniform float u_fog_density;\n"
    "uniform vec3 u_tint;\n"
    "uniform float u_ambient;\n"
    "out vec4 f_color;\n"
    "void main()\n"
    "{\n"
    "    vec3 normal = normalize(v_normal);\n"
    "    vec3 travel = normalize(u_light_dir);\n"
    "    float ndotl = max(dot(normal, -travel), 0.0);\n"
    "    float light = u_ambient + (1.0 - u_ambient) * ndotl;\n"
    "    vec3 albedo = texture(u_albedo, v_uv).rgb * u_tint;\n"
    "    float visibility = exp(-u_fog_density / gl_FragCoord.w);\n"
    "    f_color = vec4(mix(u_fog_color, albedo * light, visibility), 1.0);\n"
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
    "out vec4 f_color;\n"
    "void main()\n"
    "{\n"
    "    f_color = texture(u_sky, normalize(v_dir));\n"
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
