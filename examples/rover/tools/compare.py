"""Record or recheck a matched color/grayscale Rover replay. See README.md."""

import argparse
from collections import defaultdict
import hashlib
import json
from pathlib import Path
import platform
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
FIXTURE = ROOT / "tests/replay/push-jump.nnrp"
TICKS = 300
NAMES = ("color", "grayscale")
RUN_FIELDS = {
    "version", "variable", "grayscale", "checkout_revision", "binary_sha256", "build", "target",
    "device", "resolution_px", "vsync", "scene", "assets_sha256", "initial_scene_hash",
    "action_ids", "tuning", "replay", "capture_tick", "last_frames",
}
TUNING_FIELDS = {"simulation_hz", "accel_mps2", "max_speed_mps", "jump_mps", "fov_y_rad"}


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def replay_identity():
    return {"file": FIXTURE.name, "sha256": digest(FIXTURE)}


def measure(binary, directory, name):
    assets = binary.parent / "assets"
    capture = directory / f"{name}.ppm"
    # CI mounts the checkout under a different owner. Trust just this script's
    # checkout for this one revision query without changing the user's Git config.
    revision = subprocess.check_output(
        ["git", "-c", f"safe.directory={ROOT}", "describe", "--always", "--abbrev=40",
         "--exclude=*", "--dirty"],
        text=True, cwd=ROOT).strip()
    run = {
        "version": 1,
        "variable": "grayscale",
        "checkout_revision": revision,
        "binary_sha256": digest(binary),
        "target": "native-" + platform.platform(),
        "scene": "course.txt",
        "assets_sha256": {p.relative_to(assets).as_posix(): digest(p)
                          for p in sorted(assets.rglob("*")) if p.is_file()},
        "replay": replay_identity(),
        "capture_tick": TICKS,
    }
    command = [str(binary), "--self-test", str(capture), f"--replay={FIXTURE}"]
    if name == "grayscale":
        command.append("--grayscale")
    output = subprocess.check_output(command, text=True, timeout=180)
    rows = defaultdict(list)
    for line in output.splitlines():
        key, tab, value = line.partition("\t")
        if tab:
            rows[key].append(value)

    def field(key):
        if len(rows[key]) != 1:
            raise ValueError(f"expected one {key} record from the native Rover benchmark")
        return rows[key][0]

    width, height, vsync = map(int, field("window").split())
    hz, acceleration, speed, jump, fov = map(float, field("tuning").split())
    count, median, p99, worst, draws = field("window_stats").split()
    run.update({
        "build": field("build") or "unspecified",
        "device": field("device"),
        "resolution_px": [width, height],
        "vsync": bool(vsync),
        "initial_scene_hash": field("initial"),
        "action_ids": list(map(int, rows["action"])),
        "tuning": {"simulation_hz": hz, "accel_mps2": acceleration, "max_speed_mps": speed,
                   "jump_mps": jump, "fov_y_rad": fov},
        "grayscale": bool(int(field("grayscale"))),
        "last_frames": int(count),
    })
    evidence = {
        "run": run,
        "gameplay_hashes": rows["hash"],
        "capture_sha256": digest(capture),
        "measurements": {"tick_through_swap_ns": {"median": float(median), "p99": int(p99),
                                                  "worst": int(worst)},
                         "scene_draw_calls": int(draws)},
    }
    (directory / f"{name}.json").write_text(json.dumps(evidence, indent=2) + "\n")


def record(binary, directory):
    directory.mkdir()  # Never replace earlier measurements or captures.
    for name in NAMES:
        measure(binary.resolve(), directory, name)


def pixels(directory, name, evidence):
    data = (directory / f"{name}.ppm").read_bytes()
    if hashlib.sha256(data).hexdigest() != evidence["capture_sha256"]:
        raise ValueError(f"{name} capture digest mismatch")
    width, height = evidence["run"]["resolution_px"]
    header = f"P6\n{width} {height}\n255\n".encode()
    if not data.startswith(header) or len(data) != len(header) + width * height * 3:
        raise ValueError(f"{name} capture dimensions mismatch")
    return data[len(header):]


def check_runs(first, second):
    for run in (first, second):
        if not isinstance(run, dict) or run.keys() != RUN_FIELDS:
            raise ValueError("expected every v1 run field")
        if run["version"] != 1 or run["variable"] != "grayscale":
            raise ValueError("unsupported run description")
        if not isinstance(run["tuning"], dict) or run["tuning"].keys() != TUNING_FIELDS:
            raise ValueError("incomplete tuning")
        if any(not run[key] for key in RUN_FIELDS - {"grayscale", "vsync"}):
            raise ValueError("empty run setting")
    if first["grayscale"] is not False or second["grayscale"] is not True:
        raise ValueError("expected color then grayscale")
    for key in sorted(RUN_FIELDS - {"grayscale"}):
        if first[key] != second[key]:
            raise ValueError(f"unmatched run setting: {key}")
    if first["replay"] != replay_identity():
        raise ValueError("replay does not match the checked-in fixture")
    if first["capture_tick"] != TICKS or first["action_ids"] != [0, 1, 5]:
        raise ValueError("wrong push-jump route or action order")
    if not 0 < first["last_frames"] <= TICKS or first["scene"] not in first["assets_sha256"]:
        raise ValueError("missing timing history or course")


def compare(directory):
    color, gray = [json.loads((directory / f"{name}.json").read_text()) for name in NAMES]
    check_runs(color["run"], gray["run"])
    if len(color["gameplay_hashes"]) != TICKS or len(gray["gameplay_hashes"]) != TICKS:
        raise ValueError("incomplete replay")
    for tick, (a, b) in enumerate(zip(color["gameplay_hashes"], gray["gameplay_hashes"]), 1):
        if a != b:
            raise ValueError(f"gameplay diverged at tick {tick}")
    before = pixels(directory, "color", color)
    after = pixels(directory, "grayscale", gray)
    changed = sum(before[i:i + 3] != after[i:i + 3] for i in range(0, len(before), 3))
    if not changed:
        raise ValueError("grayscale did not change the capture")
    return {"matched_ticks": TICKS, "changed_pixels": changed,
            "last_frames": color["run"]["last_frames"],
            "color": color["measurements"], "grayscale": gray["measurements"]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="evidence directory")
    parser.add_argument("--record", type=Path, metavar="ROVER",
                        help="create a new directory using this native Rover executable")
    args = parser.parse_args()
    try:
        if args.record:
            record(args.record, args.directory)
        print(json.dumps(compare(args.directory), indent=2))
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as error:
        sys.exit(f"comparison rejected: {error}")


if __name__ == "__main__":
    main()
