"""Game-slot cleanup checks with synthetic Steam and harness records."""
from contextlib import ExitStack
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

if not sys.platform.startswith("linux"):
    raise unittest.SkipTest("The game slot uses Linux process groups and flock.")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import game_slot_ready as ready


START = b"[date] AppID 457140 adding PID 123 as a tracked process\r\n"
EXIT = b"[date] AppID 457140 no longer tracking PID 123, exit code -1\r\n"
REMOVE = b"[date] Remove 457140 from running list\r\n"
DONE = START + b"[date] SSGL: change [457140]\r\n" + EXIT + REMOVE


class ExitChecks(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.state = Path(temp.name).resolve()
        self.log = self.state / ready.STEAM_LOG
        self.log.parent.mkdir(parents=True)
        self.log.write_bytes(DONE)
        self.out = self.state / "new game"
        self.command = [sys.executable, ready.harness.__file__, "run", "--output", str(self.out)]
        self.session = {"steam": {"pid": 9, "start_ticks": "8"}}
        self.save_session()
        stack = ExitStack()
        self.addCleanup(stack.close)
        self.alive = stack.enter_context(mock.patch.object(ready.harness, "alive", return_value=True))
        self.group = stack.enter_context(mock.patch.object(ready.harness, "process_group_alive", return_value=False))
        self.sleep = stack.enter_context(mock.patch.object(ready.time, "sleep"))
        self.cursor = ready.begin(self.command, self.state)
        self.log.write_bytes(DONE + DONE)
        self.session.update(latest_run=str(self.out), game={"log": str(self.out / "console.log")})
        self.save_session()
        self.out.mkdir()
        self.result = dict(status="passed-colony-owner", mode="colony-owner", platform="native Linux",
                           observed_player_exit_code=0, exit_code=0, retained_game=False,
                           timed_out=False, steam_blocked=False, output=str(self.out))

    def save_session(self):
        (self.state / "session.json").write_text(json.dumps(self.session))

    def check(self, **changes):
        (self.out / "result.json").write_text(json.dumps({**self.result, **changes}))
        return ready.verified_exit(self.cursor, self.state)

    def test_new_launch_and_matching_shutdown_stay_quiet(self):
        self.assertTrue(self.check())
        self.assertEqual(self.sleep.call_count, ready.QUIET_SECONDS)
        self.assertEqual(self.group.call_count, ready.QUIET_SECONDS + 1)

    def test_old_truncated_rotated_partial_or_ambiguous_log_is_not_evidence(self):
        for delta in (b"", REMOVE, EXIT + REMOVE, START, START + EXIT, DONE[:-2], DONE + START, DONE + DONE,
                      START + EXIT.replace(b"123", b"234") + REMOVE, DONE.replace(b"457140", b"999"),
                      DONE + b" " * ready.MAX_LOG_DELTA + b"\n"):
            self.log.write_bytes(DONE + delta)
            self.assertFalse(self.check(), delta[:50])
        self.log.write_bytes(b"." * len(DONE) + DONE)
        self.assertFalse(self.check())
        self.log.rename(self.log.with_suffix(".old"))
        self.log.write_bytes(DONE + DONE)
        self.assertFalse(self.check())

    def test_exit_must_be_clean_for_this_game(self):
        for field, value in (("exit_code", 1), ("observed_player_exit_code", None), ("observed_player_exit_code", 1),
                             ("retained_game", True), ("timed_out", True), ("steam_blocked", True),
                             ("output", "previous"), ("status", "failed-game-exit"), ("mode", "menu")):
            self.assertFalse(self.check(**{field: value}), field)
        self.assertIsNone(ready.begin(self.command, self.state))
        self.session["latest_run"] = "previous"
        self.save_session()
        self.assertFalse(self.check())

    def test_live_player_lost_client_or_new_start_during_wait(self):
        self.group.side_effect = [False, True]
        self.assertFalse(self.check())
        self.group.side_effect = None
        self.alive.return_value = False
        self.assertFalse(self.check())
        self.alive.return_value = True
        self.sleep.side_effect = lambda _: self.log.write_bytes(DONE + DONE + START)
        self.assertFalse(self.check())

    def test_missing_evidence_falls_back(self):
        with mock.patch.object(ready.harness, "DEFAULT_STATE", self.state), mock.patch("sys.stderr"):
            self.assertNotEqual(ready.main(["check", json.dumps(self.cursor)]), 0)
            self.log.unlink()
            self.assertNotEqual(ready.main(["begin", *self.command[:-1], str(self.state / "new")]), 0)


@unittest.skipUnless(sys.platform.startswith("linux") and shutil.which("flock"), "Linux game slot")
class SlotWrapper(unittest.TestCase):
    def test_fallback_and_original_exit_status_under_game_lock(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            slot = root / "game_slot.sh"
            shutil.copy2(Path(ready.__file__).with_name(slot.name), slot)
            for name, script in {
                "pgrep": "exit 1",
                "sleep": 'flock -n "$MA_LOCK_DIR/game.lock" true && exit 77; echo "sleep $1" >> "$TRACE"',
                "run_locked.sh": 'flock -n "$MA_LOCK_DIR/game.lock" true && exit 77; printf "%s\\n" "$@" >> "$TRACE"; exit "$GAME_RC"',
                "python3": 'flock -n "$MA_LOCK_DIR/game.lock" true && exit 77; if [[ "$2" == begin ]]; then echo cursor; else exit "$CHECK_RC"; fi',
            }.items():
                file = root / name
                file.write_text("#!/bin/bash\n" + script + "\n")
                file.chmod(0o755)
            trace = root / "trace"
            for part, verify, rc, check, wait in (("low", True, 0, 0, False), ("low", True, 0, 1, True),
                                                  ("low", False, 0, 0, True), ("whole", True, 0, 0, True),
                                                  ("low", True, 17, 0, True)):
                trace.write_text("")
                env = dict(os.environ, MA_LOCK_DIR=folder, TRACE=str(trace), PATH=folder + ":" + os.environ["PATH"],
                           GAME_RC=str(rc), CHECK_RC=str(check))
                cmd = [str(slot), part] + (["--verified-exit"] if verify else []) + ["program", "two words"]
                result = subprocess.run(cmd, env=env, capture_output=True, timeout=5)
                self.assertEqual(result.returncode, rc, result.stderr)
                self.assertEqual(trace.read_text().splitlines(), [part, "program", "two words"] + ["sleep 90"] * wait)
                self.assertTrue((root / "game.lock").exists())
