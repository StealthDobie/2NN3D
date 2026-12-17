"""Bake immutable draw buffers for this scene. Python 3.10+, Pillow and NumPy."""
import io
import json
import math
from pathlib import Path
import random
import struct
import sys

import numpy as np
from PIL import Image
from vegetation import populate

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
    up = np.maximum(0, z-5)
    down = np.minimum(z, 0)
    return (.06*np.maximum(z, 0) + 6*(1-np.cos(.148*up))
            - .34*down - 2*(1-np.cos(.28*down)))


def height(x, z):
    d = np.abs(x - road(z))
    apron = np.clip((x+10)/1.4,0,1)*np.clip((-x-1.65)/.92,0,1)
    apron *= np.clip((6.1-np.abs(z))/1.55,0,1)
    bank = np.clip((d - 2.86) / 3.15, 0, 1) * (1-apron)
    ditch = d - 2.89 + .12*np.sin(z*1.34+x*.4) + .06*np.cos(3.6*z)
    shoulder = np.clip((d - 2.19)*2, 0, 1)
    wear = np.exp(-((d - 1.07 + .06*np.sin(z*.9)) / .26)**2)
    hills = np.maximum(d - 11, 0)
    # Stagger crests across the sight line. Let the swales fill with mist.
    ridges = sum((high + amp*np.sin(x*.061+phase) + 1.3*np.sin(x*.173+phase))
                 * np.exp(-((z+depth+5*np.sin(.04*x+phase))/spread)**2)
                 for depth, high, amp, phase, spread in
                 [(74, 3, 3, 1.9, 10), (104, 12, 5, 4.8, 14), (147, 34, 8, 2.7, 19)])
    # Narrow rocky spine exposed above the mist. Layered height bands break
    # the ridge into escarpments instead of a smooth sinusoidal hill.
    crest = np.exp(-((z+99+6*np.sin(.062*x))/8.2)**2)
    fault = 3.1*np.sin(x*.161)+1.8*np.sin(x*.39)+.74*np.cos(x*.87+z*.59)
    cliff = crest*(9.9 + fault + 2.1*np.sin(.093*x+2) + .87*np.sin(x*1.7+z))
    verge = (1.43-.97*np.exp(-((z+10)/9)**2) + .35*np.sin(x*.65 + z*.54)
             + .19*np.cos(1.38*x))
    return (cliff + .064 * z + .055*np.maximum(0, z-11) + bank * verge
            + ridges + hills * np.clip((z+67)/25, 0, 1)
            * (.14 + .09 * np.sin(z * .124) + .045 * np.cos(x * .24))
            + .013*np.sin(8*x+z)*np.cos(3*z)
            + (1-apron)*shoulder*(.045*np.cos(x*5 + z*3) + .028*np.sin(z*9 + x*4))
            - .34*np.exp(-(ditch/.47)**2)*(1-.92*np.exp(-((x+3)/.95)**2-(z/4)**4))
            - .064*wear)


# Closely spaced samples in the walking corridor, wider intervals on distant slopes.
axis = np.r_[np.arange(-160, -115, 2), np.arange(-115, -80, .86),
             np.arange(-80, -50, 2), np.arange(-50, -12, .34), np.arange(-12, 18, .115),
             np.arange(18, 50, .35), np.arange(50, 161, 2)]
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
block((-5.25, 3.23, 0), (5.65, .17, 7.12), iron)
block((-5.25, 3.355, 0), (5.81, .09, 7.26), (62, 65, 58))
block((-5.25, 3.416, 0), (5.71, .035, 7.16), (37, 41, 36))
block((-5.25, 1.49, 0), (4.65, .05, 6.09), (78, 79, 72))
block((-5.25, 1.58, 0), (4.8, .1, 6.16), iron)
for z in (-2.96, -1.75, -.04, .74, 2.17, 2.96):
    block((-5.25, 2.14, z), (4.6, 1.2, .082), iron)
    block((-5.25, 2.14, z), (4.63, 1.15, .036), (60, 65, 60))
for j in range(5):
    block((-7.4+j, 2.14, 0), (.085, 1.2, 6), iron)
block((-2.947, .68, 1.98), (.012, 1.64, 1.45), (205, 141, 33), 14)
for dz, y, w, h in [(0, 1.14, .57, .11), (.21, .81, .11, .72)]:
    if dz:
        # The diagonal numeral uses the same unit block rotated onto the wall.
        p = library["block"] * (.006, h, w)
        p[:, 2] -= .48*p[:, 1]
        add(p + (-2.938, y, 1.98-dz*.4), library["block_faces"], 1, (.97, .96, .88))
    else:
        block((-2.938, y, 1.98), (.006, h, w), (252, 248, 218))
# Steel corner guards, exposed service conduits and clips.
for z in (-2.94, 2.94):
    block((-2.92, .54, z), (.1, 1.31, .12), iron)
    block((-2.911, 2.09, z), (.047, 1.84, .065), (69, 73, 65))
for y in (2.83, 2.925):
    block((-5.1, y, 3.061), (3.64, .028, .027), iron)
    block((-2.914, y, 0), (.03, .025, 5.87), iron)
    for z in (-2.57, -.81, .81, 2.57):
        block((-2.91, y, z), (.04, .068, .026), (118, 116, 104))
block((-5.55, 1.07, 3.05), (.34, 2.45, .03), (205, 141, 33), 14)
block((-6.48, 1.45, 3.15), (.59, .96, .21), iron)
block((-6.48, 1.45, 3.26), (.53, .89, .04), (89, 91, 81))
for x in (-6.61, -6.41):
    block((x, 2.38, 3.09), (.03, 1.02, .05), iron)
    block((x, .62, 3.09), (.03, .8, .05), iron)
for y in (2.1, 2.31, 2.52):
    block((-6.48, y, 3.11), (.34, .024, .04), iron)
for y in (.68, 1.33, 1.96):
    block((-5.077, y, 3.16), (.055, .15, .06), (102, 99, 87))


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

populate(add, place, library, rng, height, road, assets, out)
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
# Estimate ambient visibility at the rest pose. Project triangle samples
# along Fibonacci directions and weight occluders by the surface cosine.
mesh = np.concatenate(vertices)
triangles = mesh[np.concatenate(indices).reshape(-1, 3), :3]
samples = [mesh[:, :3]]
for i in range(4):
    for j in range(4-i):
        weights = np.array([i, j, 4-i-j])/4
        samples.append((triangles*weights[None, :, None]).sum(axis=1))
cloud = np.concatenate(samples)
normal = mesh[:, 3:6]
blocked = np.zeros(count)
total = np.zeros(count)
for i in range(32):
    y = (i+.5)/16-1
    r = math.sqrt(1-y*y)
    angle = i*math.pi*(3-math.sqrt(5))
    axis = np.array([r*math.cos(angle), y, r*math.sin(angle)])
    side = np.array([-math.sin(angle), 0, math.cos(angle)])
    image = cloud @ np.stack([side, np.cross(axis, side), axis]).T
    cells = np.floor((image[:, :2]-image[:, :2].min(axis=0))*76).astype(int)
    address = cells[:, 0]*(cells[:, 1].max()+1)+cells[:, 1]
    depth = np.full(address.max()+1, -np.inf)
    np.maximum.at(depth, address, image[:, 2])
    weight = np.maximum(0, normal@axis)
    total += weight
    blocked += weight*(depth[address[:count]]-image[:count, 2] > .022)
visibility = 1-.74*blocked/np.maximum(.001, total)
for v in vertices:
    if v[0, 11] == 10:
        v[:, 8:11] = 1
    if v[0, 11] != 11:
        v[:, 8:11] *= visibility[:len(v), None]
    visibility = visibility[len(v):]
save("scout.bin")
