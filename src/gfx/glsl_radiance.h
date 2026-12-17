#ifndef NN_GFX_GLSL_RADIANCE_H
#define NN_GFX_GLSL_RADIANCE_H

#include "nn3d/radiance.h"

#define GLSL_TEXT_IMPL(value) #value
#define GLSL_TEXT(value) GLSL_TEXT_IMPL(value)

/* Both shader paths share these thresholds in world-space light calculations. */
#define GLSL_LIGHT_CONSTANTS \
    "const float PI = 3.14159265;\n"                                                             \
    "const float EPS = 1e-7;\n"

/* Horizontal slices are packed vertically in a linear RGBA8 atlas. The diffuse
 * form factor uses the projected disk area and Lambert sphere phase at the
 * current sun angle. Specular rays keep only the nearest positive entry. */
#define GLSL_RADIANCE \
    "uniform vec4 u_radiance;\n"                                                                 \
    "uniform vec4 u_radiance_bounds;\n"                                                          \
    "uniform highp sampler2D u_radiance_atlas;\n"                                                \
    "uniform vec4 u_radiance_centers[" GLSL_TEXT(RADIANCE_MAX_SPHERES) "];\n"                    \
    "uniform vec4 u_radiance_colors[" GLSL_TEXT(RADIANCE_MAX_SPHERES) "];\n"                     \
    "const int transferRow = " GLSL_TEXT(GLSL_SURFACE_VIEW_ROWS) ";\n"                           \
    /* A soft visibility test on the centre segment from each receiver to a proxy.              \
     * Overlapping source disks penumbra-filter nearby blockers. */                               \
    "float proxy_visibility(int target, vec3 direction, float distance_m) {\n"                  \
    "    float visibility = 1.0;\n"                                                             \
    "    for (int j = 0; j < int(u_radiance.w); ++j) {\n"                                       \
    "        if (j == target) continue;\n"                                                      \
    "        vec4 sphere = u_radiance_centers[j];\n"                                            \
    "        vec3 delta = sphere.xyz - v_world;\n"                                              \
    "        float along = dot(delta, direction);\n"                                            \
    "        if (along <= 0.0 || along >= distance_m) continue;\n"                              \
    "        float span = u_radiance_centers[target].w * (along / distance_m);\n"               \
    "        float width = max(0.1 * sphere.w, span);\n"                                        \
    "        float gap = length(delta - direction * along) - sphere.w;\n"                       \
    "        visibility *= smoothstep(-width, width, gap);\n"                                   \
    "    }\n"                                                                                   \
    "    return visibility;\n"                                                                  \
    "}\n"                                                                                       \
    "vec4 static_field(vec3 cell) {\n"                                                           \
    "    float side = float(textureSize(u_radiance_atlas, 0).x);\n"                              \
    "    vec3 p = clamp(cell * 0.5 + 0.5, 0.0, 1.0) * (side - 1.0);\n"                           \
    "    vec2 uv = (p.xz + 0.5) / side;\n"                                                       \
    "    vec2 low = vec2(uv.x, (uv.y + floor(p.y)) / side);\n"                                   \
    "    vec2 high = vec2(uv.x, (uv.y + ceil(p.y)) / side);\n"                                   \
    "    vec4 a = textureLod(u_radiance_atlas, low, 0.0);\n"                                     \
    "    vec4 b = textureLod(u_radiance_atlas, high, 0.0);\n"                                    \
    "    vec4 baked = mix(a, b, fract(p.y));\n"                                                  \
    "    return vec4(4.0 * baked.rgb * baked.rgb, baked.a);\n"                                   \
    "}\n"                                                                                        \
    "vec3 indirect_light(vec3 ambient, vec3 n, vec3 travel) {\n"                                 \
    "    vec3 cell = (v_world - u_radiance_bounds.xyz) / u_radiance_bounds.w;\n"                 \
    "    vec3 edge = abs(cell);\n"                                                               \
    "    float fade = 1.0 - smoothstep(0.85, 1.0, max(max(edge.x, edge.y), edge.z));\n"          \
    "    if (u_radiance.x > 0.0) {\n"                                                            \
    "        vec4 field = static_field(cell);\n"                                                 \
    "        ambient = mix(ambient, field.rgb + ambient * field.a, fade * u_radiance.x);\n"      \
    "    }\n"                                                                                    \
    "    float spill = surface_enabled() ? u_surface[2].y : 0.0;\n"                              \
    "    float extra = surface_enabled() ? u_surface[3].z : 0.0;\n"                             \
    "    if (u_radiance.y <= 0.0 && spill <= 0.0 && extra <= 0.0) return ambient;\n"            \
    "    vec3 emitted = vec3(0.0);\n"                                                            \
    "    vec3 bounce = vec3(0.0);\n"                                                             \
    "    for (int i = 0; i < int(u_radiance.w); ++i) {\n"                                        \
    "        vec4 proxy = u_radiance_centers[i];\n"                                              \
    "        vec4 finish = u_radiance_colors[i];\n"                                              \
    "        vec3 delta = proxy.xyz - v_world;\n"                                                \
    "        float d = max(length(delta), EPS);\n"                                               \
    "        vec3 toward = delta / d;\n"                                                         \
    "        float disk = min(1.0, proxy.w / d);\n"                                              \
    "        float facing = max(0.0, dot(n, toward));\n"                                         \
    "        float cosine = clamp(dot(toward, travel), -1.0, 1.0);\n"                            \
    "        float phase = sqrt(1.0 - cosine*cosine) + (PI - acos(cosine))*cosine;\n"            \
    "        float gain = dot(travel, travel) > 0.0 ? phase * 2.0 / (3.0 * PI) : 0.0;\n"         \
    "        vec3 incoming = finish.rgb * (u_sun * gain + finish.w);\n"                          \
    "        float solid_angle = disk * disk * facing;\n"                                        \
    "        bounce += incoming * solid_angle;\n"                                                \
    "        if (extra > 0.0) {\n"                                                              \
    "            float visibility = proxy_visibility(i, toward, d);\n"                          \
    "            float diskFacing = max(0.0, dot(n, toward) + 0.5 * disk) / (1.0 + 0.5 * disk);\n"\
    "            float share = disk * disk * diskFacing * visibility;\n"                        \
    "            ambient += u_surface[transferRow+i].rgb * (share * extra);\n"                  \
    "        }\n"                                                                               \
    "        emitted += finish.rgb * finish.w * solid_angle;\n"                                  \
    "    }\n"                                                                                    \
    "    return ambient + bounce * u_radiance.y + emitted * spill;\n"                            \
    "}\n"                                                                                        \
    "vec3 surface_ambient(vec3 normal, vec3 travel) {\n"                                         \
    "    vec3 ambient = ambient_light(normal);\n"                                                \
    "    if (u_radiance.w <= 0.0) return ambient;\n"                                             \
    "    return indirect_light(ambient, normal, travel);\n"                                      \
    "}\n"                                                                                        \
    "bool use_reflections() {\n"                                                                \
    "    return u_radiance.w > 0.0 &&\n"                                                        \
    "        (u_radiance.z > 0.0 || (surface_enabled() && u_surface[3].w > 0.0));\n"            \
    "}\n"                                                                                       \
    "vec3 local_probes(vec3 lit, vec3 ray, vec3 n, vec3 travel, float rough) {\n"               \
    "    if (!surface_enabled() || u_surface[3].w <= 0.0) return lit;\n"                        \
    "    vec3 energy = vec3(0.0);\n"                                                            \
    "    float weight = 0.0;\n"                                                                 \
    "    float spread = 0.006 + rough * rough * 0.78;\n"                                        \
    "    for (int i = 0; i < int(u_radiance.w); ++i) {\n"                                       \
    "        vec4 sphere = u_radiance_centers[i];\n"                                            \
    "        vec3 delta = sphere.xyz - v_world;\n"                                              \
    "        float d = length(delta);\n"                                                        \
    "        if (d <= sphere.w) continue;\n"                                                    \
    "        vec3 toward = delta / d;\n"                                                        \
    "        float disk = sphere.w / d;\n"                                                      \
    "        float angle = max(0.0, 1.0 - dot(toward, ray));\n"                                 \
    "        float cone = disk * disk + spread;\n"                                              \
    "        float coverage = exp(-2.0 * angle / cone) * disk * disk / cone;\n"                 \
    "        coverage *= smoothstep(-disk, disk, dot(toward, n));\n"                            \
    "        if (coverage < 0.0001) continue;\n"                                                \
    "        float share = coverage * proxy_visibility(i, toward, d);\n"                        \
    "        vec4 finish = u_radiance_colors[i];\n"                                             \
    "        float direct = max(0.0, dot(toward, travel));\n"                                   \
    "        vec3 source = finish.rgb * (u_sun * direct + finish.w);\n"                         \
    "        energy += share * (source + u_surface[transferRow+i].rgb);\n"                      \
    "        weight += share;\n"                                                                \
    "    }\n"                                                                                   \
    "    float grazing = pow(1.0 - clamp(dot(n, ray), 0.0, 1.0), 5.0);\n"                       \
    "    float fresnel = mix(mix(0.08, 0.68, u_surface[1].x), 1.0, grazing);\n"                 \
    "    float blend = fresnel * u_surface[3].w * min(1.0, weight);\n"                          \
    "    return mix(lit, energy / max(weight, EPS), blend);\n"                                  \
    "}\n"                                                                                       \
    "vec3 cast_reflection(vec3 lit, vec3 n, vec3 travel, float rough) {\n"                       \
    "    vec3 eye = u_eye - v_world;\n"                                                          \
    "    vec3 ray = reflect(-eye / max(length(eye), EPS), n);\n"                                 \
    "    lit = local_probes(lit, ray, n, travel, rough);\n"                                     \
    "    if (u_radiance.z <= 0.0) return lit;\n"                                                \
    "    float nearest = 1e20;\n"                                                                \
    "    vec3 result = lit;\n"                                                                   \
    "    for (int i = 0; i < int(u_radiance.w); ++i) {\n"                                        \
    "        vec4 proxy = u_radiance_centers[i];\n"                                              \
    "        vec3 delta = proxy.xyz - v_world;\n"                                                \
    "        float along = dot(delta, ray);\n"                                                   \
    "        vec3 radial = delta - along * ray;\n"                                               \
    "        float disc = proxy.w * proxy.w - dot(radial, radial);\n"                            \
    "        if (disc <= 0.0) continue;\n"                                                       \
    "        float t = along - sqrt(disc);\n"                                                    \
    "        if (t <= 0.0001 || t >= nearest) continue;\n"                                       \
    "        nearest = t;\n"                                                                     \
    "        vec3 outward = (t * ray - delta) / proxy.w;\n"                                      \
    "        vec4 finish = u_radiance_colors[i];\n"                                              \
    "        vec3 direct = u_sun * max(0.0, -dot(outward, travel));\n"                           \
    "        vec3 hit = finish.rgb * (finish.w + direct + ambient_light(outward));\n"            \
    "        float grazing = pow(1.0 - clamp(dot(n, ray), 0.0, 1.0), 5.0);\n"                    \
    "        float coat = mix(0.55, 0.2, rough);\n"                                              \
    "        float coverage = smoothstep(0.0, mix(0.05, 1.0, rough), disc / (proxy.w*proxy.w));\n" \
    "        result = mix(lit, hit, coverage * u_radiance.z * mix(coat, 1.0, grazing));\n"       \
    "    }\n"                                                                                    \
    "    return result;\n"                                                                       \
    "}\n"

#endif /* NN_GFX_GLSL_RADIANCE_H */
