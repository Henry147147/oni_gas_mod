"""Attempt to make a missing, stale or mismatched continuation look green."""
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).parents[1]))
import acceptance_suite as suite


class FixturePlanTests(unittest.TestCase):
    def test_both_stages_run_on_the_intended_player(self):
        for tier in ("quick", "patch", "release"):
            steps = suite.plan(tier, suite.PLATFORMS, ("phase-sensors", "mixed-pipe-disconnected-save")
                               if tier == "patch" else ())
            by_name = {s.name: s for s in steps}
            sources = ["linux-b16", "windows-b16", "moono-b16"]
            if tier != "quick":
                sources += ["linux-x53", "moono-x53"]
            self.assertCountEqual([s.name for s in steps if s.kind == "fixture-reload"],
                                  [name + "-reload" for name in sources])
            for name in sources:
                with self.subTest(tier=tier, source=name):
                    load = by_name[name + "-reload"]
                    self.assertEqual(load.deps, (name,))
                    self.assertEqual(load.platform, by_name[name].platform)
                    self.assertEqual(suite.select(steps, load.name)[-2:], [by_name[name], load])
                    self.assertIn("--save-colony", suite.describe(by_name[name])["command"])
                    args = suite.describe(load)["command"]
                    self.assertIn("--reload-in-process", args)
                    self.assertIn("--load-save", args)
                    self.assertEqual(args[args.index("--mode") + 1], "colony-owner-load")
                    self.assertEqual(args[args.index("--scenario") + 1],
                                     "share-persistence" if name.endswith("b16") else "mixed-pipe-disconnected-save")
                    self.assertNotIn("--verified-exit", args)

    def test_scenarios_are_not_replayed_on_arbitrary_loads(self):
        import oni_headless
        self.assertEqual(set(oni_headless.LOAD_SCENARIOS), {"share-persistence", "mixed-pipe-disconnected-save"})
        self.assertTrue(set(oni_headless.LOAD_SCENARIOS).issubset(oni_headless.SCENARIOS))


class FixtureEvidenceTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.out = Path(directory.name)
        self.folder = suite.fixture_folder(self.out, "linux")
        self.folder.mkdir(parents=True)
        self.step = next(s for s in suite.plan("quick") if s.name == "linux-b16-reload")
        self.receipt = {"sha256": hashlib.sha256(b"save").hexdigest(), "frame": 75}
        (self.out / "input-colony.sav").write_bytes(b"save")
        self.first_report = {"RestoredFrame": 75}
        self.result = {"status": "passed-colony-owner-load", "exit_code": 0, "timed_out": False,
                       "mod_failure_lines": [], "source_revision": "rev", "source_dirty": False,
                       "load_save_fixture": {"sha256": self.receipt["sha256"]}, "colony_report": {"RestoredFrame": 75}}
        self.first = {"Session": 1, "CompletedFrames": 92, "State": 1, "Faulted": False, "Error": "",
                      "SkippedRelaxations": 0, "RejectionCriteria": {"Available": True,
                          **{key: 0 for key in suite.PRESSURE_FAILURE_COUNTERS}},
                      "Scenarios": [{"Name": "share-persistence", "Finished": True, "Passed": True, "Session": 1,
                                     "Checks": [{"Name": name, "Passed": True} for name in (
                                         "Hydrogen settings", "Water settings", "Brine settings", "Hydrogen signal",
                                         "Water signal", "Brine signal", "restored sensor session",
                                         "water after loading", "hydrogen after loading", "brine after loading")]}]}
        self.final = deepcopy(self.first)
        self.final["Session"] = self.final["Scenarios"][0]["Session"] = 2
        self.final["OwnerMenuReload"] = {"FirstSession": 1, "CurrentSession": 2,
            "FirstRestoredImageSha256": "a" * 64, "CurrentRestoredImageSha256": "a" * 64, "Requested": True,
            "Verified": True, "ShutdownObserved": True, "MainMenuObserved": True}

    def checks(self):
        for path, obj in [(self.folder / "first-load-colony-owner.json", self.first),
                          (self.folder / "first-load-colony-validation.json", self.first_report),
                          (self.folder / "colony-owner.json", self.final), (self.out / "result.json", self.result)]:
            path.write_text(json.dumps(obj))
        return suite.fixture_checks(self.step, self.out, self.receipt, "rev", {})[0]

    def test_valid_pair_and_tampered_save(self):
        checks = self.checks()
        self.assertTrue(all(checks.values()), checks)
        (self.out / "input-colony.sav").write_bytes(b"another save")
        self.assertFalse(self.checks()["same_save"])

    def test_missing_and_stale_assertions_cannot_pass(self):
        for stage in (self.first, self.final):
            original = stage["Scenarios"]
            for change in ([], [dict(original[0], Checks=[])], [dict(original[0], Finished=False)],
                           [dict(original[0], Name="base")], [dict(original[0], Session=9)],
                           [dict(original[0], Checks=original[0]["Checks"][:-1])], original * 2):
                with self.subTest(session=stage["Session"], change=change):
                    stage["Scenarios"] = change
                    self.assertFalse(all(self.checks().values()))
            stage["Scenarios"] = original
            original[0]["Checks"][0]["Passed"] = False
            self.assertFalse(all(self.checks().values()))
            original[0]["Checks"][0]["Passed"] = True

    def test_every_restoration_and_repair_check_is_required_in_both_sessions(self):
        for source, names in [("linux-b16", [c["Name"] for c in self.first["Scenarios"][0]["Checks"]]),
                              ("linux-x53", ["disconnected mixture reloads", "pipe reloads disconnected",
                               "removed pipe was rehomed outside the conduit", "repaired pipe rejoins with its mixture",
                               "pipe accounts close after reload and repair"])]:
            self.step = next(s for s in suite.plan("release") if s.name == source + "-reload")
            for owner in (self.first, self.final):
                owner["Scenarios"][0].update(Name=self.step.options["scenario"],
                                             Checks=[{"Name": n, "Passed": True} for n in names])
            checks = self.checks()
            self.assertTrue(all(checks.values()), checks)
            for owner in (self.first, self.final):
                rows = owner["Scenarios"][0]["Checks"]
                for row in rows:
                    with self.subTest(source=source, session=owner["Session"], missing=row["Name"]):
                        name, row["Name"] = row["Name"], "unrelated green check"
                        self.assertFalse(all(self.checks().values()))
                        row["Name"] = name
                rows.append(rows[0])
                self.assertFalse(all(self.checks().values()))
                rows.pop()

    def test_reject_incomplete_or_unhealthy_reloads(self):
        for obj, key, bad in ((self.first, "CompletedFrames", 75), (self.final, "Faulted", True),
                              (self.first["RejectionCriteria"], "UnconvergedPressure", 1),
                              (self.final["OwnerMenuReload"], "CurrentRestoredImageSha256", "b" * 64),
                              (self.final["OwnerMenuReload"], "MainMenuObserved", False),
                              (self.first_report, "RestoredFrame", 76),
                              (self.result["colony_report"], "RestoredFrame", 76),
                              (self.result, "source_revision", "other"), (self.result, "timed_out", True)):
            with self.subTest(key=key):
                previous, obj[key] = obj[key], bad
                self.assertFalse(all(self.checks().values()))
                obj[key] = previous

    def test_saving_requires_actual_nonempty_bytes_and_frame(self):
        source = self.folder / "colony-owner.sav"
        result = self.out / "result.json"
        for frame, data in ((0, b"save"), (True, b"save"), (75, b"")):
            source.write_bytes(data)
            result.write_text(json.dumps({"colony_report": {"ColonySaveFrame": frame}}))
            with self.assertRaises(suite.Refused):
                suite.fixture_receipt(self.out, "linux")
        source.write_bytes(b"save")
        self.assertEqual(suite.fixture_receipt(self.out, "linux"), self.receipt)
        source.write_bytes(b"other")
        self.assertNotEqual(suite.fixture_receipt(self.out, "linux"), self.receipt)
