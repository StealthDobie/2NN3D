#ifndef NN_GFX_GLSL_SURFACE_H
#define NN_GFX_GLSL_SURFACE_H

/* The shader array bound needs a stringifiable count shared with glUniform4fv. */
#define GLSL_SURFACE_VECTORS 3
#define GLSL_SURFACE_LOCATION "u_surface[0]"

/* Shared appearance for mesh draws and instanced geometry. The pattern follows the
 * original vertex coordinates through animation. Its height derivatives perturb the
 * normal in world space, even on meshes with no tangent frame or texture coordinates.
 * Keep footprint weights outside height derivatives to avoid second derivatives.
 * The three rows match render_upload_surface. A negative wetness bypasses the layer. */
#define GLSL_SURFACE \
    "uniform vec4 u_surface[" GLSL_TEXT(GLSL_SURFACE_VECTORS) "];\n"                            \
    "in vec3 v_surface;\n"                                                                      \
    "bool surface_enabled() {\n"                                                                \
    "    return u_surface[0].x >= 0.0;\n"                                                       \
    "}\n"                                                                                       \
    "vec3 surface_seed(vec2 cell) {\n"                                                          \
    "    vec3 p = fract(cell.xyx * vec3(0.1031,0.11369,0.13787));\n"                            \
    "    p += dot(p, p.yzx + 19.19);\n"                                                         \
    "    return fract((p.xxy + p.yxx) * p.zyx);\n"                                              \
    "}\n"                                                                                       \
    "vec2 bead_profile(vec2 p) {\n"                                                             \
    "    vec3 seed = surface_seed(floor(p));\n"                                                 \
    "    vec2 d = (fract(p) - 0.5) - (seed.xy - 0.5) * 0.46;\n"                                 \
    "    float radius = mix(0.08, 0.26, seed.z);\n"                                             \
    "    float edge = 1.0 - smoothstep(0.3, 1.8, length(fwidth(p)) / radius);\n"                \
    "    float r2 = dot(d,d) / (radius*radius);\n"                                              \
    "    return vec2(max(0.0, 1.0 - r2) * smoothstep(0.14, 0.6, seed.z), edge);\n"              \
    "}\n"                                                                                       \
    "vec3 film_normal(vec3 n, vec2 profile, vec2 weights) {\n"                                  \
    "    vec3 dx = dFdx(v_world);\n"                                                            \
    "    vec3 dy = dFdy(v_world);\n"                                                            \
    "    vec3 tx = cross(dy,n);\n"                                                              \
    "    vec3 ty = cross(n,dx);\n"                                                              \
    "    float area = dot(tx,dx);\n"                                                            \
    "    float du = dot(dFdx(profile), weights);\n"                                             \
    "    float dv = dot(dFdy(profile), weights);\n"                                             \
    "    vec3 slope = (tx*du + ty*dv) * sign(area);\n"                                          \
    "    return normalize(n - slope / max(abs(area), EPS));\n"                                  \
    "}\n"                                                                                       \
    "float surface_shadow(float shadow) {\n"                                                    \
    "    return surface_enabled() ? mix(1.0, shadow, u_surface[1].z) : shadow;\n"               \
    "}\n"                                                                                       \
    "float prepare_surface(inout vec3 base, inout vec3 n) {\n"                                  \
    "    if (!surface_enabled()) return 0.0;\n"                                                 \
    "    vec4 coat = u_surface[0];\n"                                                           \
    "    vec4 finish = u_surface[1];\n"                                                         \
    "    vec2 p = v_surface.xz + v_surface.y * vec2(0.47,0.94);\n"                              \
    "    vec2 phase = mat2(17.0, 23.0, 31.0, -19.0) * p;\n"                                     \
    "    float fade = 1.0 - smoothstep(1.0, 3.0, length(fwidth(phase)));\n"                     \
    "    float detail = sin(phase.x) * cos(phase.y) * finish.w;\n"                              \
    "    float grain = detail * fade;\n"                                                        \
    "    float patchiness = 0.5 + 0.5 * sin(dot(p,vec2(5.3,3.4))) * cos(7.8*p.y);\n"            \
    "    float moss = coat.w * smoothstep(0.25,0.82,patchiness + 0.25*grain);\n"                \
    "    moss *= smoothstep(-0.35, 0.95, n.y);\n"                                               \
    "    float wet = coat.x * (0.72 + 0.28*patchiness);\n"                                      \
    "    vec2 bead = bead_profile(p * 7.0);\n"                                                  \
    "    float coverage = wet * coat.z * bead.y;\n"                                             \
    "    float film = clamp(wet * coat.y + bead.x * coverage, 0.0, 1.0);\n"                     \
    "    vec2 heights = vec2(0.002 * fade * (1.0 - 0.6 * film), 0.018 * coverage);\n"           \
    "    n = film_normal(n, vec2(detail,bead.x), heights);\n"                                   \
    "    base = mix(base, vec3(0.072,0.115,0.034), moss);\n"                                    \
    "    base *= (1.0 + grain * 0.18) * (1.0 - wet * 0.36);\n"                                  \
    "    return film;\n"                                                                        \
    "}\n"                                                                                       \
    "vec2 surface_factors(vec2 factors, float film) {\n"                                        \
    "    if (!surface_enabled()) return factors;\n"                                             \
    "    vec2 response = u_surface[1].yx;\n"                                                    \
    "    float rough = mix(factors.x, response.x, 0.55) * (1.0 - 0.72*film);\n"                 \
    "    float metal = mix(factors.y, response.y, 0.35);\n"                                     \
    "    return vec2(rough, metal);\n"                                                          \
    "}\n"                                                                                       \
    "vec3 surface_light(vec3 lit, vec3 base, vec3 n, float shadow, float film) {\n"             \
    "    if (!surface_enabled()) return lit;\n"                                                 \
    "    vec3 eye = u_eye - v_world;\n"                                                         \
    "    vec3 v = eye / max(length(eye), EPS);\n"                                               \
    "    vec3 ray = reflect(-v,n);\n"                                                           \
    "    float angle = 1.0 - clamp(abs(dot(v,n)),0.0,1.0);\n"                                   \
    "    float fresnel = 0.0204 + 0.9796 * pow(angle,5.0);\n"                                   \
    "    float metal = u_surface[1].x;\n"                                                       \
    "    float rough = u_surface[1].y;\n"                                                       \
    "    float wrap = 0.5 + 0.5*n.y;\n"                                                         \
    "    float fill = u_surface[2].z * (0.07 + 0.19*wrap);\n"                                   \
    "    float rim = u_surface[2].w * angle*angle*angle;\n"                                     \
    "    vec3 sky = ambient_light(ray);\n"                                                      \
    "    vec3 sun = -u_light_dir / max(length(u_light_dir), EPS);\n"                            \
    "    float glint = pow(clamp(dot(ray,sun),0.0,1.0), mix(224.0,6.0,rough));\n"               \
    "    vec3 gloss = sky + glint * u_sun * shadow;\n"                                          \
    "    lit += base * fill * vec3(0.75,0.86,1.0) + rim * u_sun * 0.4;\n"                       \
    "    lit += metal * 0.25 * (min(base, 1.0) * gloss - lit);\n"                               \
    "    return mix(lit, gloss, film*fresnel);\n"                                               \
    "}\n"

#endif /* NN_GFX_GLSL_SURFACE_H */
