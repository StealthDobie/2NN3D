"""World-space material masks for the Rover practice terrain."""

import math


def smoothstep(low, high, value):
    t = max(0.0, min(1.0, (value - low) / (high - low)))
    return t * t * (3.0 - 2.0 * t)


def lerp(start, end, t):
    return start + (end - start) * t


def lattice(x, z, seed):
    bits = (x * 0x45D9F3B + z * 0x27D4EB2D + seed) & 0xFFFFFFFF
    bits = ((bits ^ (bits >> 16)) * 0x45D9F3B) & 0xFFFFFFFF
    return (bits ^ (bits >> 16)) / 0xFFFFFFFF


def noise(x, z, seed):
    ix, iz = math.floor(x), math.floor(z)
    tx = smoothstep(0.0, 1.0, x - ix)
    tz = smoothstep(0.0, 1.0, z - iz)
    near = lerp(lattice(ix, iz, seed), lattice(ix + 1, iz, seed), tx)
    far = lerp(lattice(ix, iz + 1, seed), lattice(ix + 1, iz + 1, seed), tx)
    return lerp(near, far, tz)


def strata(x_m, z_m):
    """Use independent world-space scales so the landscape has no tile grid."""
    broad = noise(x_m * 0.16, z_m * 0.16, 83)
    clumps = noise(x_m * 0.73 + 5.0, z_m * 0.92, 192)
    grit = noise(x_m * 2.85, z_m * 2.3 - 7.0, 953)
    return broad, clumps, grit


def road_mask(x_m, z_m, broad):
    edge_distance = min(5.0 - abs(x_m), z_m - 4.0, 22.0 - z_m)
    return smoothstep(-0.7, 0.5, edge_distance + (broad - 0.5) * 0.7)


def surface(x_m, z_m, height, practice):
    """Return an sRGB albedo and a GGX perceptual roughness for the same point."""
    broad, clumps, grit = strata(x_m, z_m)
    road = road_mask(x_m, z_m, broad)
    plateau = practice(x_m, z_m)
    step_m = 0.5
    rise = math.hypot(
        height(x_m + step_m, z_m) - height(x_m - step_m, z_m),
        height(x_m, z_m + step_m) - height(x_m, z_m - step_m),
    )
    rock = smoothstep(0.35, 1.1, rise + clumps * 0.24)
    earth = smoothstep(0.28, 0.66, broad * 0.65 + clumps * 0.35)
    wetness = smoothstep(0.40, 0.75, broad * 0.3 + clumps * 0.7)
    field = tuple(lerp(green, loam, earth)
                  for green, loam in zip((53, 91, 48), (116, 99, 58)))
    ground = tuple(lerp(field_tint, stone, rock)
                   for field_tint, stone in zip(field, (117, 113, 99)))
    ground = tuple(lerp(tint, clay, plateau * (1.0 - road))
                   for tint, clay in zip(ground, (147, 103, 66)))
    asphalt = tuple(lerp(gravel, damp, wetness)
                    for gravel, damp in zip((101, 100, 85), (57, 62, 60)))
    shade = (grit - 0.5) * 17.0 + (clumps - 0.5) * 10.0
    rgb = tuple(round(lerp(tint, pavement, road) + shade)
                for tint, pavement in zip(ground, asphalt))
    roughness = lerp(lerp(0.94, 0.77, rock), lerp(0.74, 0.27, wetness), road)
    return rgb, roughness

def material_at(x, y, width, height, extent_m, elevation, plateau):
    """Convert a top-down texture pixel center to the terrain mesh UV footprint."""
    x_m = extent_m * (2.0 * (x + 0.5) / width - 1.0)
    z_m = extent_m * (1.0 - 2.0 * (y + 0.5) / height)
    return surface(x_m, z_m, elevation, plateau)
