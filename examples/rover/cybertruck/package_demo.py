"""Package one offline HTML build with its PBR models and 2NN3D palette variants."""

import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from zipfile import ZIP_DEFLATED, ZipFile

from bundle import HERE, notices


def check_wheels(path, expected):
    data = path.read_bytes()
    magic, version, length, size, chunk = struct.unpack_from("<4sIII4s", data)
    if (magic, version, length, chunk) != (b"glTF", 2, len(data), b"JSON"):
        raise ValueError(f"Invalid GLB in {path}")
    doc = json.loads(data[20:20 + size])
    nodes = doc["nodes"]
    pivots = [node for node in nodes if node.get("name", "").startswith("Wheel_")]
    if len(pivots) != expected:
        raise ValueError(f"Missing wheel pivots in {path}")
    for pivot in pivots:
        names = [nodes[i].get("name") for i in pivot["children"]]
        if "Cyber" + pivot["name"] not in names:
            raise ValueError(f"Missing cover on {pivot['name']} in {path}")
    if expected == 4:
        names = {node.get("name") for node in nodes}
        if not {"Panoramic glazing", "Cabin", "Light guides"} <= names:
            raise ValueError(f"Missing body parts in {path}")
        blend = any(m.get("alphaMode") == "BLEND" for m in doc["materials"])
        if blend == path.stem.endswith("-2NN3D"):
            raise ValueError(f"Wrong glazing format for {path}")


def package(generator, orbit, three, build, studio=False):
    sys.path.insert(0, str(generator))
    from engine_2nn import convert

    models = build / "models"
    dest = build / "Cybertruck"
    dest.mkdir(parents=True, exist_ok=True)
    subprocess.run(["node", HERE / "export_model.mjs", orbit, three, models], check=True)
    files = {"Cybertruck.html": build / "web/examples/rover/cybertruck.html",
             "Drive.txt": HERE / "Drive.txt"}
    for name, count in (("Cybertruck", 4), ("Cybertruck-Satin", 4), ("CyberWheel", 1)):
        pbr = models / (name + ".glb")
        runtime = models / (name + "-2NN3D.glb")
        shutil.copyfile(models / "palette-input" / pbr.name, runtime)
        report = convert(runtime)
        print(name, report["triangles"], "triangles")
        for path in (pbr, runtime):
            check_wheels(path, count)
            files[path.name] = path
    for name in ("trail", "fir", "talus"):
        filename = name + "-prop.glb"
        files["Props/" + filename] = build / "props" / filename
    (dest / "Notices.txt").write_text(notices(orbit), encoding="utf8")
    for filename, source in files.items():
        target = dest / filename
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
    if studio:
        (dest / "Studio").mkdir(exist_ok=True)
        for model, view in (("Cybertruck", "hero"), ("Cybertruck-Satin", "hero"),
                            ("Cybertruck-Satin", "side"), ("Cybertruck", "wheel"),
                            ("Cybertruck", "rear"), ("Cybertruck", "front")):
            stem = "Studio/" + model + "-" + view
            command = ["blender", "--background", "--factory-startup", "--python-exit-code", "1",
                       "--python", HERE / "studio.py", "--", dest / (model + ".glb"),
                       dest / stem, "1920", "48", view]
            if view == "hero":
                command.append("save")
                files[stem + ".blend"] = dest / (stem + ".blend")
            subprocess.run(command, check=True)
            files[stem + ".png"] = dest / (stem + ".png")
    archive = build / "Cybertruck-Demo.zip"
    with ZipFile(archive, "w", ZIP_DEFLATED) as z:
        for filename in [*files, "Notices.txt"]:
            z.write(dest / filename, "Cybertruck/" + filename)
    with ZipFile(archive) as z:
        if z.testzip() is not None:
            raise ValueError("Archive verification failed")
    print(archive)


if __name__ == "__main__":
    package(*(Path(arg).resolve() for arg in sys.argv[1:5]), studio="--studio" in sys.argv[5:])
