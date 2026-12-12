"""Exercise the real native pair and negative controls in disposable storage."""

import json
from pathlib import Path
import sys
import tempfile
import unittest

import compare


class ReplayComparison(unittest.TestCase):
    def test_pair(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp) / "pair"
            compare.record(BINARY, directory)
            result = compare.compare(directory)
            self.assertEqual(result["matched_ticks"], 300)
            self.assertGreater(result["changed_pixels"], 0)
            self.assertEqual(result["grayscale"]["scene_draw_calls"]
                             - result["color"]["scene_draw_calls"], result["last_frames"])
            with self.assertRaises(FileExistsError):
                compare.record(BINARY, directory)

            path = directory / "grayscale.json"
            original = path.read_text()
            first = json.loads((directory / "color.json").read_text())["run"]
            second = json.loads(original)["run"]
            for key in ("device", "target", "binary_sha256", "checkout_revision", "tuning",
                        "scene", "replay", "resolution_px", "assets_sha256"):
                with self.subTest(missing=key), self.assertRaisesRegex(ValueError, "v1 run field"):
                    compare.check_runs(*({k: v for k, v in run.items() if k != key}
                                         for run in (first, second)))
            stale = dict(first["replay"], sha256="different")
            with self.assertRaisesRegex(ValueError, "fixture"):
                compare.check_runs(dict(first, replay=stale), dict(second, replay=stale))
            for key, value in (("action_ids", [1, 0, 5]), ("initial_scene_hash", "different"),
                               ("tuning", dict(first["tuning"], jump_mps=9))):
                with self.subTest(key=key):
                    changed = json.loads(original)
                    changed["run"][key] = value
                    path.write_text(json.dumps(changed))
                    with self.assertRaisesRegex(ValueError, key):
                        compare.compare(directory)
            changed = json.loads(original)
            changed["gameplay_hashes"][135] = "different"
            path.write_text(json.dumps(changed))
            with self.assertRaisesRegex(ValueError, "tick 136"):
                compare.compare(directory)
            path.write_text(original)
            (directory / "grayscale.ppm").write_bytes(b"truncated")
            with self.assertRaisesRegex(ValueError, "capture digest"):
                compare.compare(directory)


if __name__ == "__main__":
    BINARY = Path(sys.argv.pop())
    unittest.main()
