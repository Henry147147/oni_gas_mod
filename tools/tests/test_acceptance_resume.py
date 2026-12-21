"""A launcher upgrade must keep old results and reject any change to the game."""
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import acceptance_resume as resume
import acceptance_suite as suite


class ResumeTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.layout = suite.Layout(self.root, "release-test")
        self.layout.runs.mkdir(parents=True)
        self.layout.linux_package.mkdir(parents=True)
        self.original = "a" * 40
        self.runner = "b" * 40
        steps = suite.plan("release", ("linux",))[:3]
        self.assertEqual([s.kind for s in steps], ["build", "batch", "batch"])
        infra = suite.Infra(*([self.root] * 5), ":99")
        with mock.patch.object(suite, "git", side_effect=[self.runner, ""]):
            self.run_data = suite.Suite(self.original, "release", ("linux",), self.layout, infra, steps, True)
        self.run_data.summary["tier_steps"] = [s.name for s in steps]
        package = self.layout.linux_package
        (package / "sample").write_bytes(b"unchanged")
        manifest = package / "package-manifest.json"
        manifest.write_text(json.dumps(dict(source_revision=self.original, source_dirty=False,
                                            files={"sample": suite.sha256(package / "sample")})))
        build = dict(package=str(package), passed=True, manifest_sha256=suite.sha256(manifest))
        self.save = self.root / "frozen.sav"
        self.save.write_bytes(b"saved")
        self.run_data.summary["frozen_save"]["sha256"] = suite.sha256(self.save)
        self.game = self.layout.runs / steps[1].name
        self.game.mkdir()
        result = dict(status="passed-colony-owner", source_revision=self.original, source_dirty=False, exit_code=0)
        (self.game / "result.json").write_text(json.dumps(result))
        log = self.game.with_suffix(".log")
        log.write_text("passed")
        rows = [dict(name=s.name, platform=s.platform, kind=s.kind, status="passed", checks={"ok": True})
                for s in steps[:2]]
        rows[0]["build"] = build
        rows[1].update(output=str(self.game), log=str(log), returncode=0)
        self.previous = dict(self.run_data.summary, steps=rows, tool_revision=self.original, failed=[], skipped=[],
                             tier_passed=False, packages={"linux": build})

    def restore(self, changed="tools/game_slot.sh", digest=None):
        self.layout.summary.write_text(json.dumps(self.previous))
        with mock.patch.object(suite, "git", return_value=changed), mock.patch.object(suite, "FROZEN_SAVE", self.save):
            resume.restore(self.run_data, digest or suite.sha256(self.layout.summary), self.runner, suite)

    def test_no_completed_step_is_executed_or_rewritten(self):
        self.restore()
        run = self.run_data
        self.assertEqual(run.runner_revision, self.runner)
        self.assertEqual(run.revision, self.original)
        with mock.patch.object(run, "execute", return_value=({"ok": True}, {})) as execute:
            self.assertEqual(run.run(), 0)
        execute.assert_called_once_with(run.steps[2])
        result = suite.read_json(self.layout.summary)
        self.assertEqual(result["steps"][:2], self.previous["steps"])
        self.assertTrue(result["tier_passed"])
        history = result["continuations"][0]
        backup = self.layout.runs / history["previous_summary"]
        self.assertEqual(suite.sha256(backup), history["previous_sha256"])
        self.assertEqual(json.loads(backup.read_text()), self.previous)

    def test_pause_consumed_between_games_keeps_an_unfinished_summary(self):
        self.restore()
        marker = self.layout.runs / "pause-after-step"
        marker.touch()
        with mock.patch.object(self.run_data, "execute") as execute:
            self.assertEqual(self.run_data.run(), 75)
        execute.assert_not_called()
        self.assertFalse(marker.exists())
        result = suite.read_json(self.layout.summary)
        self.assertNotIn("finished", result)
        self.assertEqual(result["steps"], self.previous["steps"])

    def test_reject_wrong_digest_changed_game_or_checks(self):
        with self.assertRaisesRegex(ValueError, "digest"):
            self.restore(digest="bad")
        for changed in ("native/src/mac_kernel.cpp", "tools/oni_headless.py", "managed/changed.cs"):
            with self.assertRaisesRegex(ValueError, "outside"):
                self.restore(changed)
        with self.assertRaisesRegex(ValueError, "commands or checks"):
            with mock.patch.object(suite, "git", side_effect=["tools/acceptance_suite.py", "LIMIT = 5"]):
                self.layout.summary.write_text(json.dumps(self.previous))
                resume.restore(self.run_data, suite.sha256(self.layout.summary), self.runner, suite)

    def test_reject_wrong_plan_incomplete_receipts_and_preexisting_output(self):
        self.previous["steps"][1]["checks"]["ok"] = False
        with self.assertRaisesRegex(ValueError, "Invalid completed"):
            self.restore()
        self.previous["steps"][1]["checks"]["ok"] = True
        with mock.patch.dict(self.previous, {"gpu_display": ":1"}):
            with self.assertRaisesRegex(ValueError, "Changed run input"):
                self.restore()
        log = self.layout.runs / "linux-b2.log"
        log.touch()
        with self.assertRaisesRegex(ValueError, "already has output"):
            self.restore()
        log.unlink()
        (self.game / "result.json").unlink()
        with self.assertRaises((KeyError, ValueError)):
            self.restore()

    def test_reject_modified_save_and_package(self):
        self.save.write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "Frozen save"):
            self.restore()
        self.save.write_bytes(b"saved")
        (self.layout.linux_package / "sample").write_bytes(b"changed")
        with self.assertRaisesRegex(suite.Refused, "differs"):
            self.restore()
