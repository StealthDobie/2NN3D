#ifndef NN_GFX_GLSL_SHADOW_H
#define NN_GFX_GLSL_SHADOW_H

/* Shared receiver shading. Call shadow_gradient before any alpha discard so
 * derivatives see all four fragments. Rejected texels can skip the taps. */
#define GLSL_SHADOW_TEST \
    "vec2 shadow_gradient()\n" \
    "{\n" \
    "    if (u_shadow_strength <= 0.0) return vec2(0.0);\n" \
    "    vec3 dx = dFdx(v_shadow);\n" \
    "    vec3 dy = dFdy(v_shadow);\n" \
    "    float det = dx.x * dy.y - dx.y * dy.x;\n" \
    "    if (det == 0.0) return vec2(0.0);\n" \
    "    return vec2(dy.y * dx.z - dx.y * dy.z, dx.x * dy.z - dy.x * dx.z) / det;\n" \
    "}\n" \
    /* A neighbour can be farther uphill. Correct at each texel centre, only subtracting bias. */ \
    "float shadow_tap(vec2 texel, vec2 size, vec2 gradient)\n" \
    "{\n" \
    "    texel = clamp(texel, vec2(0.0), size - 1.0);\n" \
    "    vec2 offset = (texel + 0.5) / size - v_shadow.xy;\n" \
    "    float receiver = v_shadow.z + min(dot(gradient, offset), 0.0);\n" \
    "    float depth = texelFetch(u_shadow_map, ivec2(texel), 0).r;\n" \
    "    return receiver - u_shadow_bias > depth ? 1.0 : 0.0;\n" \
    "}\n" \
    "float shadow_coverage(vec2 gradient)\n" \
    "{\n" \
    "    vec2 size = vec2(textureSize(u_shadow_map, 0));\n" \
    "    vec2 grid = v_shadow.xy * size;\n" \
    "    if (!u_shadow_filtered) return shadow_tap(floor(grid), size, gradient);\n" \
    "    vec2 low = floor(grid - 0.5);\n" \
    "    vec2 high = low + 1.0;\n" \
    "    vec2 f = fract(grid - 0.5);\n" \
    "    float a = shadow_tap(low, size, gradient);\n" \
    "    float b = shadow_tap(vec2(high.x, low.y), size, gradient);\n" \
    "    float c = shadow_tap(vec2(low.x, high.y), size, gradient);\n" \
    "    float d = shadow_tap(high, size, gradient);\n" \
    "    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);\n" \
    "}\n" \
    "float shadow_attenuation(vec2 gradient)\n" \
    "{\n" \
    "    if (u_shadow_strength > 0.0 && all(greaterThanEqual(v_shadow, vec3(0.0))) &&\n" \
    "        all(lessThanEqual(v_shadow, vec3(1.0))))\n" \
    "        return 1.0 - u_shadow_strength * shadow_coverage(gradient);\n" \
    "    return 1.0;\n" \
    "}\n" \
    "vec3 fog_color(vec3 lit)\n" \
    "{\n" \
    "    float visibility = exp(-u_fog_density / gl_FragCoord.w);\n" \
    "    return mix(u_fog_color, lit, visibility);\n" \
    "}\n"

#endif /* NN_GFX_GLSL_SHADOW_H */
