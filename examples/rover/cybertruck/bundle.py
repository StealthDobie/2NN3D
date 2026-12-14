"""Assemble an offline demo. No private sources or generated bundles belong in Git."""

import base64
import json
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
FILES = ("vendor/three.min.js", "rangeTerrain.js", "rangeScenery.js", "rangeSky.js",
         "truckDrive.js", "expeditionTruck.js", "truckBodyDetail.js", "truckWheels.js",
         "wheelFinish.js", "dynamicPaint.js", "finish.js", "truckFinish.js", "sunShadows.js")


def data(path):
    return base64.b64encode(path.read_bytes()).decode("ascii")


def script(source):
    return "<script>" + source.replace("</script", r"<\/script") + "</script>\n"


def notices(orbit):
    repo = HERE.parents[2]
    cgltf = (repo / "third_party/cgltf.h").read_text(encoding="utf8")
    stb = (repo / "third_party/stb_image.h").read_text(encoding="utf8")
    return "\n\n".join([
        "2NN3D\n" + (repo / "LICENSE").read_text(encoding="utf8"),
        "Three.js\n" + (orbit / "vendor/LICENSE-three").read_text(encoding="utf8"),
        cgltf[cgltf.index("cgltf is distributed under MIT"):].split("*/")[0],
        cgltf[cgltf.index("Source: https://github.com/zserge/jsmn"):].split("*/")[0],
        "stb_image\n" + stb[stb.index("ALTERNATIVE A - MIT License"):].split("-----")[0]
    ])


def bundle(orbit, props, engine, page):
    template = (HERE / "index.html").read_text(encoding="utf8")
    manifest = json.loads((props / "report.json").read_text())
    assets = {}
    for item in manifest["manifest"]["items"]:
        name = item["id"]
        assets[name] = [item["height"], data(props / (name + "-prop.glb"))]
    code = "".join(script((orbit / name).read_text(encoding="utf8")) for name in FILES)
    code += script(engine.read_text(encoding="utf8"))
    code += script("const trailAssets = " + json.dumps(assets) + ";")
    for name in ("terrain.js", "surface.js", "cyberwheel.js", "coachwork.js", "lighting.js", "drive.js"):
        code += script((HERE / name).read_text(encoding="utf8"))
    license_text = notices(orbit)
    style = (HERE / "style.css").read_text(encoding="utf8")
    page.write_text(template.replace("/*STYLE*/", style).replace("<!--CODE-->", code)
                    .replace("<!--LICENSE-->", "<!--\n" + license_text + "\n-->"), encoding="utf8")


if __name__ == "__main__":
    bundle(*map(Path, sys.argv[1:]))
