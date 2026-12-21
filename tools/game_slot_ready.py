"""Shorten a game slot only after a fresh, clean Linux or Moono colony exit.

Run under game.lock. Steam's log is additional evidence of shutdown, never a
substitute for the harness result or a signal to terminate a process.
"""
from __future__ import annotations

import json
import os
from pathlib import Path
import re
import sys
import time

import oni_headless as harness

STEAM_LOG = Path("steam-home/.local/share/Steam/logs/gameprocess_log.txt")
QUIET_SECONDS = 5
MAX_LOG_DELTA = 256 * 1024


def begin(command: list[str], state: Path) -> dict | None:
    if (len(command) < 4 or Path(command[1]).resolve() != Path(harness.__file__).resolve()
            or command[2] != "run" or command.count("--output") != 1
            or "--long-run" in command or "--keep-open" in command):
        return None
    output = Path(command[command.index("--output") + 1]).resolve()
    if output.exists():
        return None
    steam = harness.read_session(state)["steam"]
    if not harness.alive(steam):
        return None
    with (state / STEAM_LOG).open("rb") as stream:
        stat = os.fstat(stream.fileno())
        # Check continuity at the cursor even if the file is truncated in place.
        offset = max(0, stat.st_size - 64)
        stream.seek(offset)
        tail = stream.read(64)
        if not tail.endswith(b"\n"):
            return None
    return dict(output=str(output), steam=steam, dev=stat.st_dev, ino=stat.st_ino,
                offset=offset, tail=tail.hex())


def steam_released(cursor: dict, state: Path) -> bool:
    with (state / STEAM_LOG).open("rb") as stream:
        stat = os.fstat(stream.fileno())
        if (stat.st_dev, stat.st_ino) != (cursor["dev"], cursor["ino"]):
            return False
        stream.seek(cursor["offset"])
        tail = bytes.fromhex(cursor["tail"])
        if stream.read(len(tail)) != tail:
            return False
        delta = stream.read(MAX_LOG_DELTA + 1)
    if len(delta) > MAX_LOG_DELTA or not delta.endswith(b"\n"):
        return False
    events = [line.partition(b"] ")[2] for line in delta.splitlines()
              if b"AppID 457140 " in line or b"Remove 457140 " in line]
    if len(events) != 3 or events[2] != b"Remove 457140 from running list":
        return False
    added = re.fullmatch(rb"AppID 457140 adding PID ([1-9]\d*) as a tracked process", events[0])
    return bool(added and re.fullmatch(rb"AppID 457140 no longer tracking PID " + added[1]
                                      + rb", exit code -?\d+", events[1]))


def quiet(cursor: dict, state: Path) -> bool:
    session = harness.read_session(state)
    game = session["game"]
    return (session["latest_run"] == cursor["output"]
            and game["log"] == str(Path(cursor["output"]) / "console.log")
            and session["steam"] == cursor["steam"] and harness.alive(session["steam"])
            and not harness.process_group_alive(game) and steam_released(cursor, state))


def verified_exit(cursor: dict, state: Path) -> bool:
    result = json.loads((Path(cursor["output"]) / "result.json").read_text())
    if not (result["output"] == cursor["output"] and result["platform"] == "native Linux"
            and result["status"] == "passed-colony-owner" and result["mode"] == "colony-owner"
            and type(result["exit_code"]) is int and result["exit_code"] == 0
            and type(result["observed_player_exit_code"]) is int and result["observed_player_exit_code"] == 0
            and result["retained_game"] is False and result["timed_out"] is False
            and result["steam_blocked"] is False):
        return False
    for _ in range(QUIET_SECONDS):
        if not quiet(cursor, state):
            return False
        time.sleep(1)
    return quiet(cursor, state)


def main(args: list[str]) -> int:
    try:
        if args[0] == "begin":
            cursor = begin(args[1:], harness.DEFAULT_STATE)
            if not cursor:
                return 1
            print(json.dumps(cursor, separators=(",", ":")))
            return 0
        if args[0] == "check" and verified_exit(json.loads(args[1]), harness.DEFAULT_STATE):
            print(f"[game-slot] verified player and Steam exit, quiet for {QUIET_SECONDS} s", file=sys.stderr)
            return 0
    except (OSError, ValueError, KeyError, IndexError, TypeError, RuntimeError) as error:
        print(f"[game-slot] exit verification unavailable ({error})", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
