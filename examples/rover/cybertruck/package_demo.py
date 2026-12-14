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
    nodes = json.loads(data[20:20 + size])["nodes"]
    pivots = [node for node in nodes if node.get("name", "").startswith("Wheel_")]
    if len(pivots) != expected:
        raise ValueError(f"Missing wheel pivots in {path}")
    for pivot in pivots:
        names = [nodes[i].get("name") for i in pivot["children"]]
        if "Cyber" + pivot["name"] not in names:
            raise ValueError(f"Missing cover on {pivot['name']} in {path}")


def package(generator, orbit, three, build):
    sys.path.insert(0, str(generator))
    from engine_2nn import convert

    models = build / "models"
    dest = build / "Cybertruck"
    dest.mkdir(parents=True, exist_ok=True)
    subprocess.run(["node", HERE / "export_model.mjs", orbit, three, models], check=True)
    files = {"Cybertruck.html": build / "web/examples/rover/cybertruck.html",
             "Drive.txt": HERE / "Drive.txt"}
    for name, count in (("Cybertruck", 4), ("CyberWheel", 1)):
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
    archive = build / "Cybertruck-Demo.zip"
    with ZipFile(archive, "w", ZIP_DEFLATED) as z:
        for filename in [*files, "Notices.txt"]:
            z.write(dest / filename, "Cybertruck/" + filename)
    with ZipFile(archive) as z:
        if z.testzip() is not None:
            raise ValueError("Archive verification failed")
    print(archive)


if __name__ == "__main__":
    package(*(Path(arg).resolve() for arg in sys.argv[1:]))
