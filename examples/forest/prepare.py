"""Bake immutable draw buffers for this scene. Python 3.10+, Pillow and NumPy."""
import io
import json
import math
from pathlib import Path
import random
import struct
import sys

import numpy as np
from PIL import Image, ImageDraw

out = Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)
assets = Path(__file__).parent / "assets"
library = np.load(assets / "templates.npz")
rng = random.Random(420)
uniform = rng.uniform
vertices, indices = [], []
count = 0


def add(points, faces, kind, color, uv=(0, 0), normals=(0, 1, 0)):
    global count
    v = np.empty((len(points), 12), "<f4")
    v[:, :3], v[:, 3:6], v[:, 6:8] = points, normals, uv
    v[:, 8:11], v[:, 11] = color, kind
    vertices.append(v)
    indices.append(np.asarray(faces, "<u4").reshape(-1) + count)
    count += len(v)


def save(name):
    global count
    with (out / name).open("wb") as f:
        f.write(struct.pack("<II", count, sum(map(len, indices))))
        np.concatenate(vertices).tofile(f)
        np.concatenate(indices).tofile(f)
    count = 0
    vertices.clear()
    indices.clear()


def place(key, location, scale, kind, tint, angle=0):
    c, s = math.cos(angle), math.sin(angle)
    p = (library[key] * scale) @ [[c, 0, s], [0, 1, 0], [-s, 0, c]]
    normals = (0, 1, 0)
    if key == "stone":
        normals = p / np.maximum(.001, np.linalg.norm(p, axis=1, keepdims=True))
    add(p + location, library[key + "_faces"], kind, tint, normals=normals)


def road(z):
    return 4 * np.sin(z * .115) - .34 * z


def height(x, z):
    d = np.abs(x - road(z))
    bank = np.clip((d - 2.55) / 5, 0, 1)
    hills = np.maximum(d - 11, 0)
    # Stagger crests across the sight line. Let the swales fill with mist.
    ridges = sum((high + amp*np.sin(x*.061+phase) + 1.3*np.sin(x*.173+phase))
                 * np.exp(-((z+depth+5*np.sin(.04*x+phase))/spread)**2)
                 for depth, high, amp, phase, spread in
                 [(74, 6, 3, 1.9, 10), (104, 14, 6, 4.8, 14), (147, 38, 9, 2.7, 19)])
    return (.064 * z + bank * (1.17 + .52 * np.sin(x + z * .52) + .38 * np.cos(2 * x))
            + ridges + hills * np.clip((z+67)/25, 0, 1)
            * (.14 + .09 * np.sin(z * .124) + .045 * np.cos(x * .24))
            + .027 * np.sin(x * 8 + z) * np.cos(z * 3)
            - .20 * np.exp(-((d - 2.9) / .45) ** 2)
            - .05 * np.exp(-((d - 1.12) / .29) ** 2))


# Closely spaced samples in the walking corridor, wider intervals on distant slopes.
axis = np.r_[np.arange(-160, -50, 2), np.arange(-50, 50, .24), np.arange(50, 161, 2)]
x, z = np.meshgrid(axis, axis)
n = len(axis)
i = np.arange(n*n).reshape(n, n)[:-1, :-1].reshape(-1, 1)
add(np.stack([x, height(x, z), z], -1).reshape(-1, 3),
    i + [0, n, 1, 1, n, n+1], 0, (1, 1, 1))

# A roadside station assembled from stock generator blocks.
def block(pos, size, color, kind=1):
    place("block", pos, size, kind, np.array(color) / 255)


cement, iron = (172, 162, 138), (41, 46, 44)
block((-5.25, .35, 0), (4.6, 2.45, 6), cement)
block((-5.25, 2.16, 0), (4.45, 1.22, 5.84), (41, 64, 65), 2)
block((-5.25, 2.95, 0), (4.6, .45, 6), cement)
block((-5.25, 3.29, 0), (5.85, .25, 7.32), iron)
block((-5.25, 1.58, 0), (4.8, .1, 6.16), iron)
for j in range(7):
    block((-5.25, 2.14, j-3), (4.6, 1.2, .11), iron)
for j in range(5):
    block((-7.4+j, 2.14, 0), (.085, 1.2, 6), iron)
block((-2.93, .7, 1.98), (.11, 1.6, 1.72), (205, 141, 33))
for dz, y, w, h in [(0, 1.14, .57, .11), (.21, .81, .11, .72)]:
    if dz:
        # The diagonal numeral uses the same unit block rotated onto the wall.
        p = library["block"] * (.022, h, w)
        p[:, 2] -= .48*p[:, 1]
        add(p + (-2.86, y, 1.98-dz*.4), library["block_faces"], 1, (.97, .96, .88))
    else:
        block((-2.86, y, 1.98), (.02, h, w), (252, 248, 218))
for j in range(3):
    block((-2.18, .13, j*2-2), (.12, 1.48, .12), iron)
    block((-2.18, .78, j*2-2), (.13, .18, .13), (247, 177, 44))


# Fixtures on the service side, built from the same stock blocks.
block((-4.55, 1.2, 3.04), (1.27, 2.52, .14), iron)
block((-4.55, 1.16, 3.12), (1.07, 2.35, .055), (78, 89, 78))
block((-4.19, 1.12, 3.17), (.19, .05, .07), cement)
block((-3.5, 1.22, 3.11), (.43, .65, .18), iron)
block((-3.5, 1.22, 3.21), (.37, .58, .05), (130, 134, 116))
block((-3.52, 2.23, 3.12), (.046, 1.47, .06), iron)
block((-3.52, .45, 3.12), (.046, .94, .06), iron)
block((-3.42, 2.87, 3.13), (.82, .18, .18), iron)
block((-3.42, 2.84, 3.24), (.69, .095, .075), (255, 193, 97), 13)

# Trail turnaround. Repeat the station's yellow bollards at the survey line.
for side in (-1, 1):
    x = float(road(-26)) + side*2.18
    block((x, -1.15, -26), (.16, 1.36, .16), iron)
    block((x, -.54, -26), (.17, .26, .17), (247, 177, 44))

# Use the generator's tapered trunk and the actual centre lines of its main
# boughs. Replace the solid filler cones with a pair of cutouts per bough.
fir = library["fir"]
trunk = fir[:18]
trunk_faces = library["fir_faces"][np.max(library["fir_faces"], axis=1) < len(trunk)]
# 9- and 8-sided stem sections, followed by 15 tiers of 12 branch sprays.
tiers = fir[34:].reshape(15, 20+12*52, 3)
sprays = tiers[:, 20:].reshape(180, 52, 3)
roots = sprays[:, :6].mean(1)
tips = sprays[:, 6:12].mean(1)
atlas = Image.new("RGBA", (2048, 1024))
draw = ImageDraw.Draw(atlas)


def needles(canvas, start, end, width):
    """Paint a twig with drooping, forked secondary sprays and sparse tips."""
    x, y = start
    dx, dy = end[0]-x, end[1]-y
    canvas.line((*start, *end), (65, 65, 65, 255), max(1, int(width*.04)))
    for j in range(44):
        t = uniform(.03, 1)
        ax, ay = x+t*dx, y+t*dy
        side = (-1 if j%2 else 1)
        length = width*uniform(.3, 1.13)*(1-t**3)
        bx = ax+dx*uniform(.015, .12)
        by = ay+length*side
        light = rng.randint(95, 175) + (41 if side < 0 else 0)
        canvas.line((ax, ay, bx, by), (light,)*3+(255,), max(1, int(width*.047)))
        for k in range(17):
            f = uniform(.05, 1)
            px, py = ax+(bx-ax)*f, ay+(by-ay)*f
            vx = uniform(-.16, .22)*width
            vy = side*uniform(.04, .32)*width
            tone = min(255, light+rng.randint(-40, 39))
            canvas.line((px, py, px+vx, py+vy), (tone,)*3+(255,), max(1, int(width*.024)))


# The left half holds the distant crown, grasses and ferns. The right half
# holds four independent needle textures for close branches.
draw.polygon([(251, 1023), (261, 1023), (256, 1)], (92,)*3+(255,))
for root, tip in zip(roots, tips):
    x, y = 256+1190*tip[0], 1016-1008*tip[1]
    needles(draw, (256, 1016-1008*root[1]), (x, y), 5+19*(1-tip[1]))
for row in range(4):
    mid = 128+256*row
    needles(draw, (1030, mid), (1950, mid+uniform(-28, 28)), 72)
    for k in range(25):
        t = uniform(.12, .91)
        x = 1030+920*t
        needles(draw, (x, mid), (x+uniform(48, 134), mid+uniform(-86, 86)), 17)

for j in range(96):
    x, y = uniform(560, 976), uniform(560, 998)
    w = uniform(1, 3)
    shade = rng.randint(105, 252)
    draw.polygon([(x-w, 1024), (x+w, 1024), (x+uniform(-42, 42), y)],
                 (shade,)*3 + (255,))
for j in range(9):
    angle = uniform(-1.22, 1.22)
    length = uniform(180, 370)
    for k in range(29):
        t = k / 29
        x, y = 768 + .61*length*t*math.sin(angle), 510-length*t*math.cos(angle)
        w = 25*math.sin(math.pi*t)
        for side in (-1, 1):
            draw.line((x, y, x+side*w, y-w*.63), (rng.randint(122, 245),)*3+(255,), 3)
        draw.ellipse((x-2, y-4, x+2, y+4), (182,)*3+(255,))
atlas.save(out / "leaves.png")


def cards(x, y, z, w, h, kind, tint):
    angle = uniform(0, math.pi)
    for a in (angle, angle + math.pi/2):
        u, v = math.cos(a)*w/2, math.sin(a)*w/2
        add([(x-u, y, z-v), (x+u, y, z+v), (x+u, y+h, z+v), (x-u, y+h, z-v)],
            [0, 1, 2, 0, 2, 3], kind, tint, [(0, 1), (1, 1), (1, 0), (0, 0)])


def conifer(x, y, z, h, width, tint, sapling=False):
    angle = uniform(0, math.tau)
    c, s = math.cos(angle), math.sin(angle)
    rotation = np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]])
    lean = np.array([uniform(-.055, .055), 0, uniform(-.055, .055)])
    scale = np.array([width, h, width])
    base = np.array([x, y, z])
    pale = not sapling and (rng.random() < .19 or (x, z) in {(6, -4), (-5.7, -8)})
    bark = np.array([.73, .695, .61] if pale else [.36, .225, .156])*uniform(.78, 1.22)
    radius = uniform(.32, .61)*h
    p = trunk*[radius, h, radius]
    add(p + base + p[:, 1:2]*lean, trunk_faces, 6, bark)
    # Lift the live crown on older trees. Random thinning varies the openings
    # between the generator's whorls without replacing their branch pattern.
    lift = uniform(-.12, .04) if sapling else uniform(.04, .38)
    density = uniform(.42, .79) if not sapling else uniform(.58, .83)
    keep = np.array([rng.random() < density for _ in roots])
    if sapling:
        keep[-36:] = True
    a, b = roots[keep]*scale, tips[keep]*scale
    a[:, 1] += (h-a[:, 1])*lift
    b[:, 1] += (h-b[:, 1])*lift
    b[:, 1] += np.array([uniform(-.023, .032)*h for _ in b])
    # Shorter tips point upwards and keep the leader attached to its stem.
    b[:, 1] += np.maximum(0, roots[keep, 1]-.89)*h*.26
    a = a@rotation + base + a[:, 1:2]*lean
    b = b@rotation + base + b[:, 1:2]*lean
    d = b-a
    cross = np.column_stack((-d[:, 2], np.zeros(len(d)), d[:, 0]))
    down = np.zeros_like(cross)
    down[:, 1] = np.linalg.norm(d, axis=1)
    for across in (.41*cross+.07*down, .32*down-.08*cross):
        p = np.stack((a-across, b-across, b+across, a+across), 1).reshape(-1, 3)
        uv = np.tile([[0, 1], [1, 1], [1, 0], [0, 0]], (len(a), 1)).astype(float)
        uv[:, 1] = (uv[:, 1]*.98+.01+np.repeat([rng.randrange(4) for _ in a], 4))/4
        colors = np.repeat([uniform(.67, 1.25)*tint for _ in a], 4, axis=0)
        ids = np.arange(len(a))[:, None]*4 + [0, 1, 2, 0, 2, 3]
        add(p, ids, 7, colors, uv)
        # Fan out the uppermost whorls around their original trunk attachments.
        top = roots[keep, 1] > .76
        for shift in (-1, 1):
            branch = (p.reshape(-1, 4, 3)[top]-a[top, None])
            branch = branch @ [[.76, 0, .72*shift], [0, .77, 0], [-.72*shift, 0, .76]]
            branch += a[top, None]
            branch[:, :, 1] += shift*.008*h
            select = np.repeat(top, 4)
            add(branch.reshape(-1, 3), ids[:len(branch)], 7, colors[select], uv[select])


for j in range(4700):
    x, z = uniform(-125, 125), uniform(-155, 74)
    if j < 118:
        x, z = uniform(-26, 26), uniform(-52, 24)
    if (abs(x-road(z)) < 4.6 and z > -49) or (-10 < x < -1 and abs(z) < 5):
        continue
    if -54 < z < -10 and -.13*(5-z) < x < .66*(5-z):
        continue
    if 4 < x < 17 and -11 < z < 5 and x+.8*z < 12:
        continue
    y = height(x, z) - .41
    h = uniform(11, 24) if z > -53 else uniform(3, 7)
    tint = np.array([uniform(.17, .26), .302, uniform(.17, .24)])*uniform(.69, 1.22)
    width = h*uniform(.62, 1.18)
    if abs(x-road(z)) < 16 and -46 < z < 20:
        conifer(x, y, z, h, width, tint)
    else:
        cards(x, y, z, .43*width, h, 3, tint)

# Seed the far slopes separately so the foreground need not be overdrawn.
for j in range(5300):
    x, z = uniform(-86, 121), uniform(-156, -54)
    h = uniform(2.6, 7.1)
    tint = np.array([.19, .28, .21])*uniform(.59, 1.16)
    cards(x, height(x, z)-.53, z, h*uniform(.4, .68), h, 3, tint)

# Break the transition from closed canopy to the lookout with scattered stands.
for x, z, h in [(6, -4, 16), (8, -6, 19), (-5.7, -8, 13), (7, -12, 11),
                (-1.5, -23, 14), (3, -27, 12), (4, -33, 10), (26, -34, 13),
                (25, -31, 9), (29, -37, 16), (8, -42, 14), (28, -42, 9)]:
    conifer(x, height(x, z)-.3, z, h, h*.92, np.array([.22, .315, .19]))

for j in range(18700):
    z = uniform(-49, 19)
    x = road(z) + rng.choice([-1, 1])*uniform(2.26, 12)
    if -8 < x < -2 and abs(z) < 3.3:
        continue
    y = height(x, z)
    h = uniform(.14, .48) * (1.32 if j%4 == 0 else 1)
    if j >= 209 and math.sin(x*2+z)+math.cos(x-z*2) > .88:
        continue
    if j < 118:
        r = uniform(.14, 1.07)
        place("stone", (x, y, z), (r, r, r), 8, (.34, .33, .3), x)
    elif j < 209:
        h = uniform(.64, 2.85)
        tint = np.array([.224, .312, .169])*uniform(.73, 1.18)
        conifer(x, y-.1, z, h, h*uniform(.96, 1.74), tint, True)
    else:
        cards(x, y-.08, z, h*1.6, h, 4 if j % 4 else 5,
              np.array([.35, .404, .21])*uniform(.48, 1.32))
for j in range(2800):
    z = uniform(-32, 13)
    x = road(z)+uniform(-2.65, 2.65)
    r = uniform(.012, .064)
    place("stone", (x, height(x, z), z), (r, r*.43, r), 12, (.44, .39, .32), z)
# Clumps of ferns in the moister ditch floor.
for _ in range(740):
    z = uniform(-36, 12)
    x = road(z) + rng.choice([-1, 1])*uniform(2.85, 4.5)
    if -8 < x < -2 and abs(z) < 3.3:
        continue
    h = uniform(.32, .77)
    cards(x, height(x, z)-.055, z, h*1.62, h, 5,
          np.array([.32, .446, .194])*uniform(.7, 1.24))
save("valley.bin")

# Only the known, tightly packed Blender export is read here.
glb = (assets / "Kite07-Lite.glb").read_bytes()
length, = struct.unpack_from("<I", glb, 12)
doc = json.loads(glb[20:20+length])
blob = memoryview(glb)[28+length:]


def view(index):
    info = doc["bufferViews"][index]
    start = info.get("byteOffset", 0)
    return blob[start:start+info["byteLength"]]


def read(index):
    a = doc["accessors"][index]
    dtype = {5123: "<u2", 5125: "<u4", 5126: "<f4"}[a["componentType"]]
    return np.frombuffer(view(a["bufferView"]), dtype).reshape(a["count"], -1)


Image.open(io.BytesIO(view(doc["images"][0]["bufferView"]))).save(out / "finish.png")
for prim in doc["meshes"][0]["primitives"]:
    attr = prim["attributes"]
    material = doc["materials"][prim["material"]]
    pbr = material["pbrMetallicRoughness"]
    color = np.sqrt(pbr.get("baseColorFactor", [1, 1, 1])[:3])
    kind = 10 if "baseColorTexture" in pbr else 9
    if material["name"] in ("Headlight", "Scanner", "Signal", "Amber"):
        kind = 11
    add(read(attr["POSITION"]), read(prim["indices"]), kind, color,
        read(attr["TEXCOORD_0"]) if "TEXCOORD_0" in attr else (0, 0), read(attr["NORMAL"]))
save("scout.bin")
