#ifndef NN_GFX_GLSL_CLOUD_H
#define NN_GFX_GLSL_CLOUD_H

/* Share the cloud field across the background, receivers and reflection camera.
 * An offset of zero and an unchanged phase recover the static sky. */
#define GLSL_CLOUD                                                                              \
    /* Hash all four lattice corners together. Full integer precision keeps adjacent            \
     * angular cells distinct in the ES shader. */                                              \
    "float cloud_noise(vec2 p) {\n"                                                             \
    "    highp ivec2 cell = ivec2(floor(p));\n"                                                 \
    "    highp uint seed = uint(cell.x) + 1543u * uint(cell.y);\n"                              \
    "    highp uvec4 bits = uvec4(seed) + uvec4(0u, 1u, 1543u, 1544u);\n"                       \
    "    bits = (bits ^ (bits >> 16u)) * 0x7feb352du;\n"                                        \
    "    bits = (bits ^ (bits >> 15u)) * 0x846ca68bu;\n"                                        \
    "    vec4 values = vec4(bits >> 8u) * (1.0 / 16777216.0);\n"                                \
    "    vec2 uv = smoothstep(vec2(0.0), vec2(1.0), fract(p));\n"                               \
    "    vec2 rows = mix(values.xz, values.yw, uv.x);\n"                                        \
    "    return mix(rows.x, rows.y, uv.y);\n"                                                   \
    "}\n"                                                                                       \
    /* Two sheared layers on a curved sky. Only ray direction enters the projection.            \
     * A translated camera or its mirrored eye sees the same distant structures. */             \
    "vec2 cloud_drift(float seconds) {\n"                                                       \
    "    return seconds * vec2(-0.0037, 0.0019);\n"                                             \
    "}\n"                                                                                       \
    "float cloud_density(vec3 ray, vec2 offset, float cover) {\n"                               \
    "    vec2 p = ray.xz / (ray.y + 0.18) + offset;\n"                                          \
    "    mat2 turn = mat2(1.63, -1.21, 1.21, 1.63);\n"                                          \
    "    vec2 drift = vec2(cloud_noise(1.6*p), cloud_noise(turn*p + 0.31));\n"                  \
    "    vec2 q = vec2(3.5, 4.8) * (p + 0.36 * drift);\n"                                       \
    "    float bank = 0.45 * cloud_noise(q) + 0.27 * cloud_noise(turn*q);\n"                    \
    "    vec2 knots = turn*turn*q;\n"                                                           \
    "    bank += 0.17 * cloud_noise(knots) + 0.11 * cloud_noise(turn*knots);\n"                 \
    "    vec2 streak = vec2(8.5, 34.0) * (p + 0.18 * drift);\n"                                 \
    "    float veil = 0.65 * cloud_noise(streak) + 0.35 * cloud_noise(2.13*streak);\n"          \
    "    float threshold = 0.84 - 0.62 * cover;\n"                                              \
    "    float body = smoothstep(threshold - 0.09, threshold + 0.20, bank + 0.24*(veil-0.5));\n"\
    "    return mix(body, 1.0, 0.35 * smoothstep(threshold, threshold + 0.32, veil));\n"        \
    "}\n"

#endif /* NN_GFX_GLSL_CLOUD_H */
