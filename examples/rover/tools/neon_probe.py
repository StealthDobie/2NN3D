"""Bake Poly Haven Vignaioli Night in 2NN3D +X,-X,+Y,-Y,+Z,-Z order."""
import argparse
import subprocess
from pathlib import Path

import numpy as np
from PIL import Image

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("hdr", type=Path)
parser.add_argument("out", type=Path)
parser.add_argument("--size", type=int, default=192)
parser.add_argument("--yaw", type=float, default=0, help="Probe rotation in degrees")
args = parser.parse_args()
assert 32 <= args.size <= 256
args.out.mkdir(exist_ok=True, parents=True)
raw = subprocess.check_output(["ffmpeg", "-v", "error", "-i", str(args.hdr),
                               "-frames:v", "1", "-pix_fmt", "gbrpf32le",
                               "-f", "rawvideo", "-"])
width, height = 1024, 512
assert len(raw) == width * height * 3 * 4
panorama = np.frombuffer(raw, dtype="<f4").reshape(3, height, width)[[2, 0, 1]]
gain = 0.55 / np.percentile(panorama.max(axis=0), 99.5)
axis = (2 * np.arange(args.size) + 1 - args.size) / args.size
s, t = np.meshgrid(axis, -axis)
o = np.ones_like(s)
# Texture loader flips rows, so the top JPEG row has positive texture t.
faces = {"px": (o,-t,-s), "nx": (-o,-t,s), "py": (s,o,t),
         "ny": (s,-o,-t), "pz": (s,-t,o), "nz": (-s,-t,-o)}

def sample(x, y, z):
    u = (.5 + (np.arctan2(z, x)+np.radians(args.yaw))/(2*np.pi)) * width - .5
    v = (.5 - np.arcsin(y / np.sqrt(x*x+y*y+z*z))/np.pi) * height - .5
    ui = np.floor(u).astype(int)
    vi = np.floor(v).astype(int)
    a, b = u-ui, v-vi
    def pixel(dx,dy):
        return panorama[:, (vi+dy).clip(0,height-1), (ui+dx)%width]
    return (pixel(0,0)*(1-a)+pixel(1,0)*a)*(1-b)+(pixel(0,1)*(1-a)+pixel(1,1)*a)*b

# Verify matching mathematical directions along every shared edge.
def edge(name, u, v):
    a = np.ones_like(u)
    x, y, z = {"px":(a,-v,-u), "nx":(-a,-v,u), "py":(u,a,v),
               "ny":(u,-a,-v), "pz":(u,-v,a), "nz":(-u,-v,-a)}[name]
    return np.stack((x,y,z),axis=-1)

edges = {}
for name in faces:
    for u,v in ((o[0],axis),(-o[0],axis),(axis,o[0]),(axis,-o[0])):
        for vector in edge(name,u,v):
            edges.setdefault(tuple(vector), []).append(sample(*vector))
assert len(edges) == 12*args.size
assert all(len(pair)==2 and np.array_equal(pair[0],pair[1]) for pair in edges.values())
print(f"Verified all {len(edges)} paired edge directions before quantization")
for name, dirs in faces.items():
    linear = 1-np.exp(-sample(*dirs)*gain)
    srgb = np.where(linear < .0031308, linear*12.92, 1.055*linear**(1/2.4)-.055)
    im = Image.fromarray(np.rint(srgb.transpose(1,2,0)*255).clip(0,255).astype(np.uint8))
    p = args.out / f"reflection-{name}.jpg"
    im.save(p, quality=91, optimize=True, subsampling=0)
    decoded = Image.open(p)
    decoded.load()
    assert decoded.size == (args.size,args.size)
    print(p, p.stat().st_size)
