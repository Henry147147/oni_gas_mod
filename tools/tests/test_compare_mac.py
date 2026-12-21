"""Controls for comparing clean solver builds without weakening the checks."""
from contextlib import redirect_stdout
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import compare_mac as mac


class CompareMacTests(unittest.TestCase):
    def test_timing_mask_is_specific_to_oracle_wall_times(self):
        output = b"ref_ms=10.4 prod_ms=1e-05 seconds=0.2 dM=0.012 budget_ms=2\n"
        self.assertEqual(mac.normalize("mac_production_kernel_oracle", output),
                         b"ref_ms=<time> prod_ms=<time> seconds=0.2 dM=0.012 budget_ms=2\n")
        self.assertEqual(mac.normalize("mac_game_kernel", output), output)

    def test_registration_and_worker_environment(self):
        root = Path.cwd()
        listing = {"tests": [
            {"name": "mac_worker", "command": ["ma_mac_worker"], "properties": [
                {"name": "ENVIRONMENT", "value": ["MA_MAC_WORKERS=4"]},
                {"name": "TIMEOUT", "value": 30}]},
            {"name": "mac_wrapper", "command": ["python", "review.py", "ma_mac_check"], "properties": []},
            {"name": "other", "command": ["other"], "properties": []},
        ]}
        with patch.object(subprocess, "check_output", return_value=json.dumps(listing)):
            checks = mac.discover(root)
        self.assertEqual(set(checks), {"mac_worker", "mac_wrapper"})
        with patch.object(subprocess, "run") as run:
            mac.run(checks["mac_worker"])
        self.assertEqual(run.call_args.kwargs["env"]["MA_MAC_WORKERS"], "4")
        self.assertEqual(run.call_args.kwargs["timeout"], 30)
        listing["tests"][0].pop("command")
        with patch.object(subprocess, "check_output", return_value=json.dumps(listing)), self.assertRaises(ValueError):
            mac.discover(root)

    def test_refuses_different_inputs_or_test_sets(self):
        with tempfile.TemporaryDirectory() as tmp:
            old, new = Path(tmp), Path(tmp) / "new"
            new.mkdir()
            left = {"mac_gate": mac.Check(("gate", "--quick"), old, (), None)}
            for right in ({}, {"mac_gate": mac.Check(("gate",), new, (), None)}):
                with patch.object(mac, "discover", side_effect=[left, right]), self.assertRaises(ValueError):
                    mac.compare(old, new, 1)

    def test_mismatch_and_identical_failures_both_fail(self):
        with tempfile.TemporaryDirectory() as tmp, redirect_stdout(io.StringIO()):
            old, new = Path(tmp), Path(tmp) / "new"
            new.mkdir()
            def checks(root):
                return {"mac_test": mac.Check((str(root / "test"),), root, (), None)}

            with patch.object(mac, "discover", side_effect=checks):
                for result, expected in (((0, b"1", b""), 0), ((0, b"2", b""), 1), ((0, b"1", b"extra"), 1)):
                    with patch.object(mac, "run", side_effect=[(0, b"1", b""), result]):
                        self.assertEqual(mac.compare(old, new, 1), expected)
                with patch.object(mac, "run", return_value=(1, b"", b"oops")):
                    self.assertEqual(mac.compare(old, new, 2), 1)


if __name__ == "__main__":
    unittest.main()
