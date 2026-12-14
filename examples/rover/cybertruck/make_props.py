"""Build trail props with the local 420NN3D world exporter and check the runtime GLBs."""

import json
from pathlib import Path
import shutil
import sys


def build(generator, dest):
    sys.path.insert(0, str(generator.resolve()))
    from pipeline.world_export import export
    from engine_2nn import convert

    dest.mkdir(parents=True, exist_ok=True)
    items = [
        ("trail", "Timber signpost", 1.68, [.1, .31, .22, .74]),
        ("talus", "Weathered boulders", 1.15, [.27, .56, .57, .79]),
        ("fir", "Tall pine tree", 7.2, [.65, .06, .83, .76]),
    ]
    manifest = {
        "environment": "outdoor mountain trail at sunset",
        "items": [dict(id=name, label=label, kind="object", height=h, box=box, yaw=0)
                  for name, label, h, box in items]
    }
    world = dest / "trail.glb"
    result = export(dest, manifest, {}, world)
    checks = {}
    for name, *_ in items:
        target = dest / (name + "-prop.glb")
        shutil.copyfile(world, target)
        checks[name] = convert(target, item=name)
    print(json.dumps(checks, indent=2))
    (dest / "report.json").write_text(json.dumps(dict(world=result, checks=checks,
                                                       manifest=manifest), indent=2))


if __name__ == "__main__":
    build(Path(sys.argv[1]), Path(sys.argv[2]).resolve())
