"""Exercise the real native pair and negative controls in disposable storage."""

import json
from pathlib import Path
import sys
import tempfile
import unittest

import compare


class ReplayComparison(unittest.TestCase):
    def test_budget_math(self):
        intervals = [17_000_000, 8_000_000, 16_000_000, 10_000_000]
        cadence, budgets = compare.swap_summary(intervals, 4, (120, 60, 100))
        self.assertEqual(cadence, {"median": 13_000_000, "p95": 17_000_000,
                                   "p99": 17_000_000, "worst": 17_000_000})
        self.assertEqual({fps: row["strictly_over"] for fps, row in budgets.items()},
                         {"120": 3, "60": 1, "100": 2})
        old_record = {"measurements": {
            "scene_draw_calls": 42, "tick_through_swap_ns": {"median": 1, "p99": 2, "worst": 3},
        }}
        self.assertEqual(compare.report_measurements(old_record, ()), old_record["measurements"])
        with self.assertRaisesRegex(ValueError, "record this pair again"):
            compare.report_measurements(old_record, (120,))

    def test_invalid_shared_hashes(self):
        with self.assertRaisesRegex(ValueError, "invalid gameplay hash"):
            compare.check_gameplay([None] * 300, [None] * 300)

    def test_pair(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp) / "pair"
            compare.record(BINARY, directory)
            result = compare.compare(directory)
            self.assertEqual(result["matched_ticks"], 300)
            self.assertGreater(result["changed_pixels"], 0)
            self.assertEqual(result["grayscale"]["scene_draw_calls"]
                             - result["color"]["scene_draw_calls"], result["last_frames"])
            budget_result = compare.compare(directory, budgets=(120, 60))
            for name in compare.NAMES:
                record = json.loads((directory / f"{name}.json").read_text())
                self.assertEqual(len(record["swap_intervals_ns"]), result["last_frames"])
                self.assertGreater(budget_result[name]["scene_triangles"], 0)
                self.assertGreater(budget_result[name]["swap_cadence_ns"]["median"], 0)
                budgets = budget_result[name]["frame_budgets"]
                over_60 = budgets["60"]["strictly_over"]
                self.assertLessEqual(over_60, budgets["120"]["strictly_over"])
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
            original_hash = changed["gameplay_hashes"][135]
            changed["gameplay_hashes"][135] = f"{int(original_hash, 16) ^ 1:016x}"
            path.write_text(json.dumps(changed))
            with self.assertRaisesRegex(ValueError, "gameplay diverged at tick 136"):
                compare.compare(directory)
            changed = json.loads(original)
            changed["swap_intervals_ns"].pop()
            path.write_text(json.dumps(changed))
            with self.assertRaisesRegex(ValueError, "invalid swap interval"):
                compare.compare(directory, budgets=(120, 60))
            for key in ("tick_through_swap_ns", "scene_draw_calls", "scene_triangles"):
                with self.subTest(missing_measurement=key):
                    changed = json.loads(original)
                    del changed["measurements"][key]
                    path.write_text(json.dumps(changed))
                    with self.assertRaisesRegex(ValueError, "missing"):
                        compare.compare(directory)
            changed = json.loads(original)
            changed["measurements"]["tick_through_swap_ns"]["median"] = float("nan")
            path.write_text(json.dumps(changed))
            with self.assertRaisesRegex(ValueError, "invalid tick timing"):
                compare.compare(directory)
            path.write_text(original)
            (directory / "grayscale.ppm").write_bytes(b"truncated")
            with self.assertRaisesRegex(ValueError, "capture digest"):
                compare.compare(directory)


if __name__ == "__main__":
    BINARY = Path(sys.argv.pop())
    unittest.main()
