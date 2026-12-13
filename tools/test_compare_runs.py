"""Headless comparison regressions using synthetic native run records."""

from copy import deepcopy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from compare_runs import Rejected, compare, digest, record_pair


class CompareRunsTests(unittest.TestCase):
    def setUp(self):
        self.spec = {
            "version": 1,
            "fixture": "fixture.nnrp",
            "ticks": 3,
            "action_ids": [7, 3, 12],
            "settings": {"speed": 4},
            "variable": {"name": "filter", "baseline": "warm", "candidate": "cool", "visual": True},
            "baseline_args": [],
            "candidate_args": ["--cool"],
            "match_fields": ["device", "vsync"],
            "budget_fps": [60],
        }
        self.fixture = b"synthetic fixture"
        self.baseline_capture = b"P6\n2 1\n255\n\xff\x00\x00\x08\x08\x08"
        self.candidate_capture = b"P6\n2 1\n255\n\x00\x00\xff\x08\x08\x08"
        self.baseline = {
            "version": 1,
            "revision": "exact-revision",
            "target": "unit-test",
            "build": "release",
            "device": "unit-test device",
            "resolution_px": [2, 1],
            "vsync": False,
            "scene": "example.scene",
            "assets": {"example.scene": "1234567890abcdef", "other.scene": "1111111111111111"},
            "initial_scene_hash": "abababababababab",
            "action_ids": [7, 3, 12],
            "settings": {"filter": "warm", "speed": 4},
            "gameplay_hashes": ["1111111111111111", "2222222222222222", "3333333333333333"],
            "frame_times_ns": [800, 300, 500],
            "swap_intervals_ns": [16_000_000, 17_000_000],
            "draw_calls": [2, 3, 4],
            "triangles": [8, 10, 12],
            "binary_sha256": "a" * 64,
            "replay_sha256": digest(self.fixture),
            "capture_sha256": digest(self.baseline_capture),
        }
        self.candidate = deepcopy(self.baseline)
        self.candidate["settings"]["filter"] = "cool"
        self.candidate["capture_sha256"] = digest(self.candidate_capture)

    def run_cli(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            (directory / "fixture.nnrp").write_bytes(self.fixture)
            (directory / "baseline.ppm").write_bytes(self.baseline_capture)
            (directory / "candidate.ppm").write_bytes(self.candidate_capture)
            for name, data in (("spec", self.spec), ("baseline", self.baseline), ("candidate", self.candidate)):
                (directory / f"{name}.json").write_text(json.dumps(data), encoding="utf-8")
            result = subprocess.run(
                [sys.executable, str(Path(__file__).with_name("compare_runs.py")), "compare",
                 "--spec", str(directory / "spec.json"), "--baseline", str(directory / "baseline.json"),
                 "--candidate", str(directory / "candidate.json")],
                text=True, capture_output=True, check=False, timeout=20,
            )
        return result.returncode, json.loads(result.stdout)

    def reject(self, field):
        code, result = self.run_cli()
        self.assertEqual(code, 1)
        self.assertEqual(result["status"], "rejected")
        self.assertEqual(result["field"], field)

    def test_matched_pair(self):
        code, result = self.run_cli()
        self.assertEqual(code, 0)
        self.assertEqual(result["status"], "matched")
        self.assertEqual(result["spec"], self.spec)
        self.assertEqual(result["matched_ticks"], 3)
        self.assertEqual(result["changed_pixels"], 1)
        measured = result["candidate"]
        self.assertEqual(measured["frame_times_ns"], {"median": 500, "p95": 800, "p99": 800, "worst": 800})
        self.assertEqual(measured["swap_intervals_ns"]["median"], 16_500_000)
        self.assertEqual(measured["frame_budgets"]["60"]["strictly_over"], 1)
        self.assertEqual(measured["draw_calls"], [2, 3, 4])
        self.assertEqual(measured["triangles"], [8, 10, 12])

    def test_numeric_settings_accept_integer_and_float_representations(self):
        self.spec["variable"].update(baseline=1.0, candidate=1.5)
        self.spec["settings"]["speed"] = 4.0
        self.spec["match_fields"].append("settings.speed")
        self.baseline["settings"]["filter"] = 1
        self.candidate["settings"].update(filter=1.5, speed=4.0)
        code, result = self.run_cli()
        self.assertEqual(code, 0)
        self.assertEqual(result["status"], "matched")

    def test_boolean_setting_is_distinct_from_number(self):
        self.spec["settings"]["speed"] = 1
        self.baseline["settings"]["speed"] = True
        self.candidate["settings"]["speed"] = 1
        self.reject("settings.speed")

    def test_action_ids_require_integers(self):
        self.baseline["action_ids"][1] = 3.0
        self.reject("action_ids[1]")

    def test_record_rejects_binary_or_fixture_changed_during_execution(self):
        for relative, field in (("native", "binary_sha256"), ("fixture.nnrp", "replay_sha256")):
            with self.subTest(field=field), tempfile.TemporaryDirectory() as temporary:
                directory = Path(temporary)
                binary = directory / "native"
                fixture = directory / "fixture.nnrp"
                binary.write_bytes(b"original executable")
                fixture.write_bytes(self.fixture)

                def change_input(*args, **kwargs):
                    (directory / relative).write_bytes(b"changed input")
                    return subprocess.CompletedProcess(args[0], 0, stdout="{}")

                with patch("compare_runs.subprocess.run", side_effect=change_input) as runner:
                    with self.assertRaises(Rejected) as rejection:
                        record_pair(self.spec, fixture, digest(self.fixture), binary, directory)
                self.assertEqual(rejection.exception.field, field)
                self.assertEqual(runner.call_count, 1)
                self.assertFalse((directory / "baseline.json").exists())

    def test_record_rejects_fixture_changed_before_launch(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            binary = directory / "native"
            fixture = directory / "fixture.nnrp"
            binary.write_bytes(b"original executable")
            fixture.write_bytes(b"changed fixture")
            with patch("compare_runs.subprocess.run") as runner:
                with self.assertRaises(Rejected) as rejection:
                    record_pair(self.spec, fixture, digest(self.fixture), binary, directory)
            self.assertEqual(rejection.exception.field, "replay_sha256")
            runner.assert_not_called()

    def test_budgets_are_optional(self):
        del self.spec["budget_fps"]
        result = compare(self.spec, self.baseline, self.candidate, self.baseline_capture,
                         self.candidate_capture, digest(self.fixture))
        self.assertEqual(result["baseline"]["frame_budgets"], {})

    def test_swapped_actions(self):
        self.candidate["action_ids"] = [3, 7, 12]
        self.reject("action_ids[0]")

    def test_same_swapped_actions_in_both_records(self):
        self.baseline["action_ids"] = self.candidate["action_ids"] = [3, 7, 12]
        self.reject("action_ids[0]")

    def test_different_scene(self):
        self.candidate["scene"] = "other.scene"
        self.reject("scene")

    def test_different_initial_state(self):
        self.candidate["initial_scene_hash"] = "0000000000000000"
        self.reject("initial_scene_hash")

    def test_second_changed_setting(self):
        self.candidate["settings"]["speed"] = 5
        self.reject("settings.speed")

    def test_same_hidden_setting_in_both_records(self):
        self.baseline["settings"]["speed"] = self.candidate["settings"]["speed"] = 5
        self.reject("settings.speed")

    def test_second_undeclared_setting(self):
        self.candidate["settings"]["fog"] = True
        self.reject("settings.fog")

    def test_reversed_variable(self):
        self.baseline["settings"]["filter"] = "cool"
        self.candidate["settings"]["filter"] = "warm"
        self.reject("settings.filter")

    def test_unchanged_variable(self):
        self.candidate["settings"]["filter"] = "warm"
        self.reject("settings.filter")

    def test_empty_gameplay_hashes_in_both_records(self):
        self.baseline["gameplay_hashes"] = self.candidate["gameplay_hashes"] = []
        self.reject("gameplay_hashes")

    def test_mismatched_gameplay_hashes(self):
        self.candidate["gameplay_hashes"][1] = "3333333333333333"
        self.reject("gameplay_hashes[1]")

    def test_identical_captures(self):
        self.candidate_capture = self.baseline_capture
        self.candidate["capture_sha256"] = self.baseline["capture_sha256"]
        self.reject("changed_pixels")

    def test_spec_selected_match_field(self):
        self.candidate["device"] = "different device"
        self.reject("device")


if __name__ == "__main__":
    unittest.main()
