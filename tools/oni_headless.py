#!/usr/bin/env python3
"""Run licensed Linux ONI on a private, rendered virtual desktop.

Steam authentication stays in Steam. Every game run gets a new disposable
profile; reports never equate a scoped probe with a completed overhaul.
"""
from __future__ import annotations
import sys as _sys
_sys.path.insert(0, str(__import__("pathlib").Path(__file__).resolve().parent))
import mod_identity  # noqa: E402

import argparse
from contextlib import contextmanager
from datetime import datetime, timezone
import fcntl
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import secrets
import shutil
import signal
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from oni_native_domain_evidence import native_domain_passed
from oni_tile_hover import tile_hover_passed
import oni_dlc

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_STATE = Path.home() / ".local/share/oni-headless"
DEFAULT_GAME = Path("/mnt/data/share/oni/OxygenNotIncluded-linux")
STEAM_URL = "https://cdn.akamai.steamstatic.com/client/installer/steam.deb"
PROBE_FLAGS = (
    "ManagedFrameIntercepted", "ManagedSnapshotIntercepted", "DirectNativeMessageIntercepted",
    "ManagedSaveIntercepted", "NativeMixtureRoundtripPassed", "SettingsSerializationRoundtripPassed",
)
CHILDREN: dict[int, subprocess.Popen] = {}
# Every command that reads and rewrites session.json or signals recorded
# processes holds this one lock for its whole duration.
LOCK_NAME = "runner.lock"
LOCKED_COMMANDS = ("setup", "start", "stop", "stop-game", "run")
STEAM_BLOCK_MARKERS = ("Steam not initialized in time", "SteamAPI_Init() failed", "SteamAPI_Init failed")
MAIN_MENU_MARKER = "-- MAIN MENU --"
# Logged by MainMenuContractExportPatch (NativeContractCapture.cs) after the
# main-menu marker; success follows RuntimeCoverageCapture's export.
EXPORT_DONE_MARKER = "[Mixed Atmospheres] Native contract captured without native initialization:"
# The second form is the newer warning-level wording; both fail a run.
EXPORT_FAILED_MARKERS = ("[Mixed Atmospheres] Native contract export failed:",
                         "[Mixed Atmospheres] Native contract diagnostics capture failed")
MENU_EXPORT_WAIT_SECONDS = 120
# What the mod logs when it keeps a colony save from loading, before the game leaves the menu
# (ColonyLoadPrecheckPatch.Refuse; with the mod off, RefusedBuildLoadGuard).
RESUME_REFUSED_MARKER = "[Mixed Atmospheres] Colony save refused before loading:"
MENU_SETTLE_SECONDS = 5
MOD_IDENTIFIERS = ("Mixed Atmospheres", "MixedAtmospheres")
FAILURE_WORDS = re.compile(r"(?<![\w./\\-])(?:fail(?:ed|ure|ures|ing)?|errors?|[\w.]*exception)\b", re.IGNORECASE)
# Mono "  at Type.Method (...)", "(wrapper ...)" and Unity "Type:Method (...)" frames.
STACK_FRAME = re.compile(r"^\s+at |^\s*\(wrapper |^[\w.`+<>]+:[\w.`+<>|]+ ?\(")
# Mod code, Harmony-generated replacements (DMD<...>) or Harmony itself.
MOD_FRAME = re.compile(r"MixedAtmospheres\.|DMD<|HarmonyLib\.")
HARMONY_FAILURE = re.compile(r"HarmonyException|Patching exception", re.IGNORECASE)
SHUTDOWN_ABORT = "Thread was being aborted"
MANIFEST_REVISION = re.compile(r"[0-9a-f]{40}(?:[0-9a-f]{24})?")
# A Workshop release folder (tools/package_release.py) runs as shipped: both
# platforms' native pairs and no development marker. Without an observation
# request its attached observer writes no report; Player.log records it.
RELEASE_FILES = ("MixedAtmospheres.Oni.dll", "MixedAtmospheres.Core.dll", "game-contract.json",
                 "native/linux-x64/libmixed_atmospheres.so", "native/linux-x64/libmixed_atmospheres_oni.so",
                 "native/win-x64/mixed_atmospheres.dll", "native/win-x64/mixed_atmospheres_oni.dll")
OBSERVER_ATTACHED_MARKER = "[Mixed Atmospheres] Native SimDLL forwarding observer attached."
# Mirrors ColonyValidationLimits (ColonyValidationConfiguration.cs). Ten ONI
# cycles are about 30,000 native 0.2 s frames; long runs are an explicit opt-in.
FRAME_LIMIT, LONG_RUN_FRAME_LIMIT, LONG_RUN_DEFAULT_FRAMES = 10000, 100000, 30000
TIMEOUT_LIMIT, LONG_RUN_TIMEOUT_LIMIT = 7200, 48 * 3600
RELEASE_RUN_FRAME_LIMIT, RELEASE_RUN_TIMEOUT_LIMIT = 3100000, 14 * 24 * 3600
RELEASE_RUN_MODES = ("colony-owner", "colony-owner-load", "colony-vanilla")
# Scenarios that also run under ONI's own simulation, as their reference.
VANILLA_SCENARIOS = ("spaced-out-reactor-meltdown", "natural-sublimation", "vent-duty", "message-edges", "germ-cleaner", "rephysicalized", "every-rocket-building", "every-living-1", "every-living-2", "every-living-3", "every-building", "every-building-1", "every-building-2", "every-building-3", "every-building-4")
TELEMETRY_INTERVAL_DEFAULT, TELEMETRY_INTERVAL_LIMITS = 300, (10, 10000)
SCENARIOS = ("activity-lifecycle", "spaced-out-worlds", "spaced-out-rocket", "spaced-out-rocket-ports", "spaced-out-input-flush", "spaced-out-rocket-retire", "spaced-out-warp-ports", "spaced-out-rocket-flight", "spaced-out-cargo-gas", "spaced-out-cargo-liquid", "spaced-out-rocket-abandon", "spaced-out-critters", "spaced-out-plants", "spaced-out-radiation", "spaced-out-hep", "spaced-out-reactor", "spaced-out-reactor-meltdown", "spaced-out-engine-exhaust", "spaced-out-sublimation-station", "spaced-out-centrifuge", "spaced-out-sludge-press", "spaced-out-landers", "spaced-out-poi-harvest", "spaced-out-rail-gun", "spaced-out-comets-geysers", "spaced-out-vacuum-pocket", "spaced-out-intakes", "spaced-out-dehydrator", "dlc-fluid-readers", "terrain", "heat", "phase", "freeze-melt", "deoxidizer", "playtest-ui", "playtest-diffusers", "playtest-pump-vent", "pipes", "door", "storage-options", "sublimation", "natural-sublimation", "falling", "terrain-order", "breathing", "breath-particle", "airflow", "flood-pocket", "flood-co2-corner",
             "liquid-settling", "pool-step", "sealed-drain", "side-opening", "face-forces", "shown-liquid", "electrolysis", "vent-overpressure", "space-heater", "bottle-emptier", "gas-generator", "building-emitter", "message-edges", "germ-cleaner", "rephysicalized", "every-rocket-building", "every-living-1", "every-living-2", "every-living-3", "every-building", "every-building-1", "every-building-2", "every-building-3", "every-building-4", "germs", "puft",
             "plant", "wheezewort", "wild-wheezewort", "wheezewort-removal", "frosty-alveo-vera", "prehistoric-megafrond", "life-support", "mask-station", "polymer-press", "oxyfern", "debris-heat", "building-melt", "byproduct-merge", "geyser", "rocket-exhaust", "meteor", "sensor", "share-persistence", "phase-sensors", "breathing-matrix", "ranch-cycle", "breath-recovery", "filter-retarget", "ranch", "share-sensors", "liquid-lock", "critter-air", "starting-air", "filter", "mixed-pipes", "mixed-pipe-filter", "mixed-pipe-boundary", "mixed-pipe-output", "mixed-pipe-teardown", "mixed-pipe-disconnected-save", "mixed-pipe-valves", "mixed-pipe-gas-vents", "mixed-pipe-biology", "mixed-pipe-all-germs", "mixed-pipe-save-guard", "mixed-pipe-pumps", "mixed-pipe-thermal", "mixed-pipe-cold", "sandbox-heat-mixture", "mixed-pipe-trace-contact", "windows-contact", "mixed-pipe-machines", "mixed-pipe-colony", "mixed-pipe-heat-machines", "mixed-conduction-panel", "mixed-pipe-retire", "mixed-pipe-readers", "mixed-pipe-owned-storage", "mixed-storage-transfer-heat", "mixed-storage-heat", "owned-storage-retirement", "owned-storage-active-outlet", "owned-storage-drained-save", "owned-storage-retired-save", "owned-storage-readers", "owned-storage-biology", "pipe-schedule", "pipe-body-rounding", "pipe-small-heat-save", "mixed-pipe-catalogue", "pacu", "liquid-pump", "pipe-throughput", "reservoir-mix", "vent-duty", "world-germs", "germ-oracle", "skimmer", "terrarium", "deodorizer", "rust-deoxidizer", "coal-generator", "oil-refinery", "electrolyzer-blocked", "hazards", "germ-exposure", "suit", "pitcher-pump", "storage-ledger", "fault-containment", "base", "full-colony-base", "full-colony-spacedout")


# Base-game starting cluster layouts (worldgen/clusters names; identities only).
BASE_CLUSTERS = ("SandstoneDefault", "Oceania", "SandstoneFrozen", "ForestDefault", "ForestLush", "ForestHot", "Volcanic", "Badlands", "Oasis")


LOAD_SCENARIOS = ("mixed-pipe-disconnected-save", "share-persistence")


def scenario_list(value: str) -> str:
    names = value.split(",")
    if not names or any(name not in SCENARIOS for name in names) or len(set(names)) != len(names):
        raise argparse.ArgumentTypeError("scenarios: comma-separated, distinct, from " + ", ".join(SCENARIOS))
    return value


LONG_RUN_MODES = ("snapshot-copy", "native-observer", "native-domain", "native-liquid-domain", "native-mixed-domain",
                  "native-configured-domain", "native-configured-water-domain", "native-configured-vacuum-domain", "colony-owner", "colony-owner-load",
                  "colony-vanilla")
FLOOR_ARENAS = ("f1", "f2", "f3", "f4", "f5")
TELEMETRY_FILE = "development-telemetry.jsonl"
TELEMETRY_KIND = "mixed-atmospheres-development-telemetry"
# The game writes a telemetry heartbeat at least every 60 s of wall time.
TELEMETRY_STALL_SECONDS = 900
TELEMETRY_PROGRESS_SECONDS = 300
TELEMETRY_FINAL_WAIT_SECONDS = 30
TELEMETRY_CLOCK_CHECK_SECONDS = 30
TELEMETRY_MAXIMUM_BYTES = 64 << 20
RUNNER_GRACE_SECONDS, LONG_RUN_GRACE_SECONDS = 60, 600


def read_json(path: Path) -> dict:
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write_json(path: Path, value: dict) -> None:
    temporary = path.with_suffix(path.suffix + ".tmp")
    temporary.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")
    temporary.replace(path)


def digest(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def identity(pid: int) -> dict:
    # Parse after the final ')' because Linux process names can contain spaces.
    fields = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()
    return {"pid": pid, "start_ticks": fields[19], "state": fields[0],
            "process_group": int(fields[2]), "session": int(fields[3])}


def alive(record: dict | None) -> bool:
    if not record:
        return False
    child = CHILDREN.get(record["pid"])
    if child is not None and child.poll() is not None:
        return False
    try:
        current = identity(record["pid"])
        return current["start_ticks"] == record["start_ticks"] and current["state"] != "Z"
    except (FileNotFoundError, ProcessLookupError):
        return False


def process_group_alive(record: dict | None) -> bool:
    """Find live members even when the recorded launcher has already exited."""
    if not record:
        return False
    pid = record["pid"]
    try:
        leader = identity(pid)
        if leader["start_ticks"] != record["start_ticks"]:
            return False  # The PID now names an unrelated process.
        if leader["process_group"] != pid or leader["session"] != pid:
            raise RuntimeError(f"Refusing to signal a process group not owned by the runner: {pid}")
    except (FileNotFoundError, ProcessLookupError):
        pass
    # Linux reserves a process-group ID while its members exist. A launcher
    # can disappear while its game survives in that same session and group.
    for path in Path("/proc").iterdir():
        if not path.name.isdecimal():
            continue
        try:
            member = identity(int(path.name))
        except (FileNotFoundError, ProcessLookupError, PermissionError):
            continue
        if (member["process_group"] == pid and member["session"] == pid and
                int(member["start_ticks"]) >= int(record["start_ticks"]) and member["state"] != "Z"):
            return True
    return False


def stop_process(record: dict | None) -> None:
    """Stop the whole owned group, including children of an exited launcher."""
    if not process_group_alive(record):
        return
    pid = record["pid"]
    try:
        os.killpg(pid, signal.SIGTERM)
        deadline = time.monotonic() + 5
        while process_group_alive(record) and time.monotonic() < deadline:
            time.sleep(.1)
        if process_group_alive(record):
            os.killpg(pid, signal.SIGKILL)
    except ProcessLookupError:
        pass  # Exited between the identity check and the signal.
    child = CHILDREN.get(pid)
    if child is not None:
        try:
            child.wait(timeout=5)
        except subprocess.TimeoutExpired:
            pass


def _stop_unrecorded_child(process: subprocess.Popen) -> None:
    """Clean up a fresh direct child before publishing its handle or identity."""
    try:
        process.terminate()
    except ProcessLookupError:
        pass
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        try:
            process.kill()
        except ProcessLookupError:
            pass
        process.wait(timeout=5)


def spawn(arguments: list[str], log: Path, env: dict) -> dict:
    process = None
    try:
        with log.open("ab") as stream:
            process = subprocess.Popen(arguments, stdout=stream, stderr=subprocess.STDOUT,
                                       stdin=subprocess.DEVNULL, env=env, start_new_session=True)
        record = identity(process.pid)
        record["log"] = str(log)
        CHILDREN[process.pid] = process
        return record
    except BaseException as error:
        if process is not None:
            if CHILDREN.get(process.pid) is process:
                del CHILDREN[process.pid]
            try:
                _stop_unrecorded_child(process)
            except BaseException as cleanup_error:
                raise RuntimeError(f"Spawn failed ({error}); unrecorded child {process.pid} "
                                   f"cleanup failed: {cleanup_error}") from error
        raise


def run_checked(arguments: list[str], **kwargs) -> None:
    subprocess.run(arguments, check=True, **kwargs)


@contextmanager
def cleanup_on_termination():
    """Let run-owned process/prefix cleanup execute on a normal SIGTERM."""
    def terminate(signum, frame):
        raise SystemExit(128+signum)
    previous=signal.signal(signal.SIGTERM,terminate)
    try:
        yield
    finally:
        signal.signal(signal.SIGTERM,previous)


@contextmanager
def locked(path: Path):
    with path.open("a") as stream:
        try:
            fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise RuntimeError("Another runner operation is active.") from None
        yield


def read_session(state: Path) -> dict:
    session_file = state / "session.json"
    return read_json(session_file) if session_file.exists() else {}


def desktop_env(state: Path, session: dict, gpu: bool = False) -> dict:
    desktop = state / "tools/desktop/usr"
    env = dict(os.environ, DISPLAY=session["display"], XAUTHORITY=str(session.get("xauthority") or state / "Xauthority"),
               LIBGL_ALWAYS_SOFTWARE="1",
               # Software rendering otherwise takes every core from the fluid
               # solver while the paced game keeps drawing.
               LP_NUM_THREADS=os.environ.get("LP_NUM_THREADS", "4"),
               LD_LIBRARY_PATH=f"{desktop}/lib/x86_64-linux-gnu:{desktop}/lib/i386-linux-gnu",
               IMLIB2_LOADER_PATH=f"{desktop}/lib/x86_64-linux-gnu/imlib2/loaders",
               XDG_DATA_DIRS=f"{desktop}/share:/usr/share")
    env.pop("WAYLAND_DISPLAY", None)
    if gpu:
        # A hardware X display (the NVIDIA driver's GLX): no software
        # rasteriser, and the display's own access control.
        for name in ("LIBGL_ALWAYS_SOFTWARE", "LP_NUM_THREADS", "XAUTHORITY"):
            env.pop(name, None)
    return env


def start_private_display(state: Path, output: Path, *, window_manager: bool = False) -> tuple[dict, str, dict]:
    display = next((f":{number}" for number in range(123, 200)
                    if not Path(f"/tmp/.X11-unix/X{number}").exists()
                    and not Path(f"/tmp/.X{number}-lock").exists()), None)
    if display is None:
        raise RuntimeError("No private X display is available")
    auth = output / "Xauthority"
    auth.touch(mode=0o600)
    subprocess.run(["xauth", "-f", str(auth), "add", display, "MIT-MAGIC-COOKIE-1", secrets.token_hex(16)],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    env = desktop_env(state, {"display": display})
    env["XAUTHORITY"] = str(auth)
    record = spawn([str(state / "tools/desktop/usr/bin/Xvfb"), display,
        "-screen", "0", "1280x720x24", "-nolisten", "tcp", "-auth", str(auth), "-noreset"],
        output / "Xvfb.log", env)
    try:
        for _ in range(100):
            if not alive(record):
                raise RuntimeError("Private Xvfb exited; inspect Xvfb.log")
            if Path("/tmp/.X11-unix/X" + display[1:]).exists():
                if window_manager:
                    wm_home = output / "window-manager-home"
                    wm_home.mkdir(mode=0o700)
                    wm_env = dict(env, HOME=str(wm_home), XDG_CONFIG_HOME=str(wm_home / ".config"),
                                  XDG_CACHE_HOME=str(wm_home / ".cache"))
                    record["window_manager"] = spawn([str(state / "tools/desktop/usr/bin/openbox")], output / "openbox.log", wm_env)
                    time.sleep(.2)
                    if not alive(record["window_manager"]):
                        raise RuntimeError("Private Openbox exited; inspect openbox.log")
                return record, display, env
            time.sleep(.1)
        raise TimeoutError("Private Xvfb did not become ready")
    except BaseException:
        stop_private_display(record)
        raise


def stop_private_display(record: dict | None) -> None:
    if record is None:
        return
    try:
        if record.get("window_manager") is not None:
            stop_process(record["window_manager"])
    finally:
        stop_process(record)


@contextmanager
def run_display(state: Path, session: dict, output: Path, private: bool = False, gpu_display: str | None = None):
    record = None
    screen = session
    env = desktop_env(state, session)
    try:
        if gpu_display:
            screen = dict(session, display=gpu_display, xauthority="", gpu=True)
            env = desktop_env(state, screen, gpu=True)
        elif private:
            record, display, env = start_private_display(state, output, window_manager=True)
            screen = dict(session, display=display, xauthority=str(output / "Xauthority"))
        yield screen, env, record
    finally:
        if record is not None:
            stop_private_display(record)


def steam_offline(state: Path, session: dict | None = None) -> None:
    """Keep the private Steam client invisible to the user's friends (user decision
    2026-11-06: tests were spamming them with "playing" and status notices).
    The persona goes offline through the running client and, for the next start,
    in its saved preferences (never while it runs: it rewrites them on exit).
    This sets friends presence, not Steam's account Offline Mode; that mode
    is selected through Steam > Go Offline (docs/steam-offline-playtesting.md).
    Nothing here signs in or touches credentials."""
    steam = state / "steam-home/.local/share/Steam"
    if session and alive(session.get("steam")):
        subprocess.run([str(steam / "steam.sh"), "steam://friends/status/offline"],
                       env=steam_env(state, session), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                       timeout=60, check=False)
        return
    for config in sorted((steam / "userdata").glob("*/config/localconfig.vdf")):
        text = config.read_text(errors="replace")
        patched = re.sub(r'(ePersonaState\\":)\d+', r'\g<1>0', text)
        if '"SignIntoFriends"' not in patched:
            patched = patched.replace('"friends"\n\t{', '"friends"\n\t{\n\t\t"SignIntoFriends"\t\t"0"', 1)
        if patched != text:
            config.write_text(patched)


def steam_env(state: Path, session: dict) -> dict:
    env = desktop_env(state, session)
    # HOME is redirected only in this child's environment for Steam's private
    # profile. The calling shell and user's real home are never changed.
    private_home = state / "steam-home"
    env.update(HOME=str(private_home), XDG_CONFIG_HOME=str(private_home / ".config"),
               XDG_DATA_HOME=str(private_home / ".local/share"),
               XDG_CACHE_HOME=str(private_home / ".cache"), XDG_RUNTIME_DIR=str(state / "runtime"),
               PRESSURE_VESSEL_BWRAP="/usr/bin/bwrap", STEAM_RUNTIME_BWRAP="/usr/bin/bwrap",
               LIBGL_DRIVERS_PATH=f"/usr/lib/x86_64-linux-gnu/dri:{state}/tools/desktop/usr/lib/i386-linux-gnu/dri")
    return env


def setup(state: Path) -> None:
    """Extract distro packages locally; never invoke privileged installation."""
    tools = state / "tools"
    debs = tools / "debs"
    debs.mkdir(parents=True, exist_ok=True)
    packages = ["xvfb", "xserver-common", "scrot", "xdotool", "openbox", "x11vnc", "novnc",
                "libgl1:i386", "libdrm2:i386", "libglx-mesa0:i386"]
    plan = subprocess.check_output(["apt-get", "-s", "--no-install-recommends", "install", *packages], text=True)
    required = [line.split()[1] + "=" + line.split("(", 1)[1].split()[0]
                for line in plan.splitlines() if line.startswith("Inst ")]
    # Include requested packages even if installed: their local binaries remain
    # reproducible and don't rely on a later host package removal.
    run_checked(["apt-get", "download", *packages, *required], cwd=debs)
    for package in sorted(debs.glob("*.deb")):
        run_checked(["dpkg-deb", "-x", str(package), str(tools / "desktop")])
    bootstrap = tools / "steam.deb"
    if not bootstrap.exists():
        run_checked(["curl", "-fL", "--max-time", "120", STEAM_URL, "-o", str(bootstrap)])
    run_checked(["dpkg-deb", "-x", str(bootstrap), str(tools / "steam-root")])
    steam = state / "steam-home/.local/share/Steam"
    steam.mkdir(parents=True, exist_ok=True)
    if not (steam / "steam.sh").exists():
        run_checked(["tar", "xf", str(tools / "steam-root/usr/lib/steam/bootstraplinux_ubuntu12_32.tar.xz"),
                     "-C", str(steam)])
    steam_links = state / "steam-home/.steam"
    steam_links.mkdir(exist_ok=True)
    for name, target in (("steam", steam), ("root", steam), ("sdk32", steam / "linux32"), ("sdk64", steam / "linux64")):
        link = steam_links / name
        if not link.exists() and not link.is_symlink():
            link.symlink_to(target)
    venv = tools / "web-venv"
    if not (venv / "bin/python").exists():
        run_checked([sys.executable, "-m", "venv", str(venv)])
    if not (venv / "bin/websockify").exists():
        run_checked([str(venv / "bin/pip"), "install", "websockify"])
    write_json(tools / "setup-evidence.json", {
        "steam_bootstrap_url": STEAM_URL, "steam_bootstrap_sha256": digest(bootstrap),
        "packages": {p.name: digest(p) for p in sorted(debs.glob("*.deb"))},
        "privileged_install": False,
    })
    print(f"Local tools ready: {tools}")


def start(state: Path) -> None:
    session_file = state / "session.json"
    session = read_json(session_file) if session_file.exists() else {}
    for relative in ("runtime", "steam-home/.config", "steam-home/.cache"):
        (state / relative).mkdir(parents=True, exist_ok=True)
    os.chmod(state / "runtime", 0o700)
    desktop = state / "tools/desktop/usr"
    if not (desktop / "bin/Xvfb").exists():
        raise RuntimeError("Run 'setup' first.")
    try:
        if not alive(session.get("xvfb")):
            display = next(n for n in range(121, 200) if not Path(f"/tmp/.X11-unix/X{n}").exists()
                           and not Path(f"/tmp/.X{n}-lock").exists())
            session["display"] = f":{display}"
            run_checked(["xauth", "-f", str(state / "Xauthority"), "add", session["display"],
                         "MIT-MAGIC-COOKIE-1", secrets.token_hex(16)], stdout=subprocess.DEVNULL)
            env = desktop_env(state, session)
            session["xvfb"] = spawn([str(desktop / "bin/Xvfb"), session["display"], "-screen", "0",
                                     "1280x720x24", "-nolisten", "tcp", "-auth", str(state / "Xauthority"),
                                     "-noreset"], state / "Xvfb.log", env)
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                if not alive(session["xvfb"]):
                    raise RuntimeError("Xvfb exited; inspect Xvfb.log.")
                if subprocess.run(["xdpyinfo"], env=env, stdout=subprocess.DEVNULL,
                                  stderr=subprocess.DEVNULL).returncode == 0:
                    break
                time.sleep(.1)
            else:
                raise RuntimeError("Virtual display did not become ready.")
        env = desktop_env(state, session)
        steam_offline(state, session)
        commands = {
            "wm": [str(desktop / "bin/openbox"), "--sm-disable"],
            "steam": ["dbus-run-session", "--", str(state / "steam-home/.local/share/Steam/steam.sh"),
                      "-console", "-cef-disable-gpu"],
            "vnc": [str(desktop / "bin/x11vnc"), "-display", session["display"], "-auth", str(state / "Xauthority"),
                    "-localhost", "-rfbport", "5907", "-nopw", "-forever", "-shared", "-noxdamage"],
            "web": [str(state / "tools/web-venv/bin/websockify"), "--web", str(desktop / "share/novnc"),
                    "127.0.0.1:6080", "127.0.0.1:5907"],
        }
        for name, arguments in commands.items():
            if not alive(session.get(name)):
                session[name] = spawn(arguments, state / f"{name}.log", steam_env(state, session) if name == "steam" else env)
                time.sleep(.2)
                if not alive(session[name]):
                    raise RuntimeError(f"{name} exited during startup; inspect {name}.log.")
    finally:
        write_json(session_file, session)
    print("Desktop: http://127.0.0.1:6080/vnc.html?autoconnect=true&resize=scale")
    print("Sign in to Steam with the account that owns ONI. 'status' reports process health, not authentication.")


def verify_package(package: Path, platform: str = "linux-x64") -> dict:
    libraries={"linux-x64":"native/linux-x64/libmixed_atmospheres.so",
               "win-x64":"native/win-x64/mixed_atmospheres.dll"}
    if platform not in libraries:
        raise ValueError("Expected a supported Linux or Windows x64 probe platform")
    package = package.resolve()
    manifest = read_json(package / "package-manifest.json")
    distribution = is_distribution_package(manifest)
    if not distribution and (manifest.get("kind") != "integration-probe" or manifest.get("release_ready") is not False):
        raise ValueError("Supply a private integration probe, release test, or release folder.")
    revision = manifest.get("source_revision")
    if (not isinstance(revision, str) or not MANIFEST_REVISION.fullmatch(revision)
            or not isinstance(manifest.get("source_dirty"), bool)):
        raise ValueError("The package manifest does not record source_revision/source_dirty; "
                         "repackage it with tools/package_probe.py.")
    for relative, expected in manifest["files"].items():
        file = (package / relative).resolve()
        if not file.is_relative_to(package) or not file.is_file() or digest(file) != expected:
            raise ValueError(f"Package hash or path mismatch: {relative}")
    required = {"MixedAtmospheres.Oni.dll", "MixedAtmospheres.Core.dll", libraries[platform]}
    if not required.issubset(manifest["files"]):
        raise ValueError("The package must include pinned " + ("Linux" if platform=="linux-x64" else "Windows") + " native and managed libraries.")
    if distribution and (not set(RELEASE_FILES).issubset(manifest["files"]) or manifest.get("native_observer_enabled") is not True
                    or any(PurePosixPath(name).name == "development.json" for name in manifest["files"])):
        raise ValueError("A release folder must pin both platforms' native pairs, the managed DLLs and their game "
                         "contract, and no development marker.")
    actual = {p.relative_to(package).as_posix() for p in package.rglob("*") if p.is_file()
              and p != package / "package-manifest.json"}
    if actual != set(manifest["files"]) or any(p.is_symlink() for p in package.rglob("*")):
        raise ValueError("The package contains unpinned files or symlinks; create a fresh package.")
    if any(p.name in ("colony-validation.json", "integration-probe.json", "game-contract-local")
           for p in package.iterdir()):
        raise ValueError("Use a clean package, without previous configuration or runtime reports.")
    return manifest


def is_release(manifest: dict) -> bool:
    return manifest.get("kind") == "release" and manifest.get("release_ready") is True


def is_distribution_package(manifest: dict) -> bool:
    """A clean two-platform folder, including a private release test candidate."""
    return is_release(manifest) or (manifest.get("kind") == "release-test" and
                                    manifest.get("release_ready") is False)


def stage_extra_mod(source: Path, dev: Path, taken: set[str]) -> dict:
    """Copies another mod's built folder into the run's Dev mods and returns its mods.json entry."""
    if not source.is_dir() or not (source / "mod.yaml").is_file() or not (source / "mod_info.yaml").is_file():
        raise ValueError(f"--extra-mod {source} is not a built mod folder (mod.yaml and mod_info.yaml)")
    fields = {}
    for line in (source / "mod.yaml").read_text(encoding="utf-8").splitlines():
        key, separator, value = line.partition(":")
        if separator:
            fields[key.strip()] = value.strip().strip('"')
    identity = fields.get("staticID") or source.name
    if not re.fullmatch(r"[A-Za-z0-9_.-]{1,128}", identity) or identity in (".", "..") or identity in taken:
        raise ValueError(f"--extra-mod {source} needs a safe staticID that no other installed mod uses")
    shutil.copytree(source, dev / identity)
    return {"label": {"distribution_platform": "Dev", "id": identity, "title": fields.get("title") or identity,
                      "version": mono_label_version(identity)},
            "status": 1, "enabled": True, "enabledForDlc": ["", *oni_dlc.DLC_IDS], "crash_count": 0, "reinstall_path": None,
            "staticID": identity}


def add_extra_mods(mods: list[dict], dev: Path, after, first, *, breathing_plants: bool = False) -> None:
    """Other mods around the package, each a built mod folder (mod.yaml, mod_info.yaml and its DLLs).

    `after`: loaded after the package, e.g. a mod that uses docs/face-forces.md. `first`: loaded
    before it, as a player's mod list may order them (docs/game-update-resilience.md#other-mods).
    """
    for extra in after if isinstance(after, (list, tuple)) else []:
        mods.append(stage_extra_mod(Path(extra).resolve(), dev, {entry["label"]["id"] for entry in mods}))
    for position, extra in enumerate(first if isinstance(first, (list, tuple)) else []):
        mods.insert(position, stage_extra_mod(Path(extra).resolve(), dev, {entry["label"]["id"] for entry in mods}))

    if breathing_plants:
        # Newer Rephysicalized builds default to no crop gas consumer. Only
        # opt-in tests need the PLib setting in their disposable game profile.
        if not (dev / "Rephysicalized/Rephysicalized.dll").is_file():
            raise ValueError("--rephysicalized-breathing-plants requires a staged Rephysicalized mod")
        config = dev.parent / "config/Rephysicalized/config.json"
        config.parent.mkdir(parents=True, exist_ok=True)
        with config.open("x", encoding="utf-8") as stream:
            json.dump({"BreathingPlants": True}, stream)


def release_mode_error(manifest: dict, mode: str, resume: bool = False, first: bool = False) -> str | None:
    """A release writes reports only beside a validation request, which menu mode does not stage.

    A resumed save (--resume-save) and a mod loaded first (--extra-mod-first) are judged by the game's
    log alone, so a release folder may run them.
    """
    if is_distribution_package(manifest) and mode == "menu" and not resume and not first:
        return "A release folder runs in colony modes: only their validation request makes it report beside the mod."
    return None


def stage_package(package: Path, mod: Path, manifest: dict, platform: str = "linux-x64") -> None:
    """Authenticate the launch copy against the already verified source manifest."""
    shutil.copytree(package, mod, symlinks=True)
    copied_manifest = verify_package(mod,platform)
    if copied_manifest != manifest:
        raise ValueError("Copied package manifest differs from the verified source manifest.")


def validation_folder(mod: Path, manifest: dict, game_build: int, newer_game: bool = False) -> Path:
    """Write test requests where ONI will load this build's mod content.

    `newer_game` (a tolerated-newer-build control run,
    docs/game-update-resilience.md#tolerated-newer-builds): a game newer than
    the package's newest build is let through; ONI loads the root content,
    whose own check then accepts or refuses it."""
    builds = manifest.get("supported_builds")
    if builds is None:  # pre-1.11 packages have only root content
        return mod
    if newer_game and game_build > max(builds):
        return mod
    if game_build not in builds:
        raise ValueError(f"The package does not support the test game build {game_build}"
                         + (" (--newer-game-control lets a newer game through)" if game_build > max(builds) else ""))
    return mod if game_build == max(builds) else mod / "archived_versions" / str(game_build)


def mono_label_version(value: str) -> int:
    # KMod's local labels use this pinned Mono string hash.
    first = second = 5381
    for index, char in enumerate(value):
        if index % 2:
            second = ((second * 33) ^ ord(char)) & 0xffffffff
        else:
            first = ((first * 33) ^ ord(char)) & 0xffffffff
    result = (first + second * 1566083941) & 0xffffffff
    return result - 2**32 if result >= 2**31 else result


def steam_blocked(log: str) -> bool:
    return any(marker in log for marker in STEAM_BLOCK_MARKERS)


def probe_passed(probe: dict | None, expected_platform: str = "LinuxPlayer") -> bool:
    return bool(probe) and probe.get("Platform") == expected_platform and all(probe.get(flag) is True for flag in PROBE_FLAGS)


def contract_export(log: str) -> str | None:
    """Return 'completed', 'failed' or None for the mod's export after the main-menu marker."""
    menu = log.find(MAIN_MENU_MARKER)
    if menu < 0:
        return None
    after = log[menu:]
    if any(marker in after for marker in EXPORT_FAILED_MARKERS):
        return "failed"
    return "completed" if EXPORT_DONE_MARKER in after else None


def mod_failure_lines(log: str, identifiers: tuple[str, ...] = (), expected: tuple[str, ...] = ()) -> list[str]:
    """Return Player.log lines showing a mod-originated error, exception or Harmony failure.

    A line fails when it names the mod and says fail/error/exception, or is a
    Harmony patching exception. An exception header fails when its stack has a
    mod, Harmony or Harmony-patched (DMD<...>) frame, or ONI attributes
    the exception stack to one of this mod's patches. ONI also reports a
    failed Game.Update as UNEXPECTED! with an immediate patch attribution. Game-only lines are
    ignored, as is a worker exception whose own header says "Thread was being
    aborted". A nearby abort never suppresses a mod or Harmony failure.

    `expected` names refusals a control run asks for (--expected-refusal): a
    line holding one of these texts, and the stack of an exception whose
    header holds one, is not a failure. Nothing else is excused.
    """
    names = MOD_IDENTIFIERS + tuple(name for name in identifiers if name)
    lines = log.splitlines()
    found: dict[int, str] = {}
    owner: dict[int, int] = {}
    header = None
    attributed: set[int] = set()
    for index, line in enumerate(lines):
        stack_frame = STACK_FRAME.match(line)
        # The Windows player sometimes prints the original method name in
        # every frame, then reports the patch owner on the next log line.
        game_attribution = ("in the stack trace, adding to referenced mods list" in line
                            and any(name + "'s patched_method " in line for name in names))
        if (game_attribution and index > 0 and lines[index - 1].rstrip().endswith("[ERROR] UNEXPECTED!")
                and any(name + "'s patched_method Game.Update matched in the stack trace" in line for name in names)):
            found[index - 1] = lines[index - 1]
            found[index] = line
            owner[index] = index - 1
        if stack_frame or game_attribution:
            if (header is not None and header not in attributed and (game_attribution or MOD_FRAME.search(line))
                    and "exception" in lines[header].lower() and SHUTDOWN_ABORT not in lines[header]):
                attributed.add(header)
                found[header] = lines[header]
                found[index] = line
                owner[index] = header
            if stack_frame:
                continue
        header = index
        if HARMONY_FAILURE.search(line) or (any(name in line for name in names) and FAILURE_WORDS.search(line)):
            found[index] = line
    asked = [text for text in expected if text]
    return [found[index].strip()[:500] for index in sorted(found)
            if not any(text in lines[owner.get(index, index)] for text in asked)]


def resume_preferences(save: Path) -> str:
    """A KPlayerPrefs file whose only entry makes the main menu resume `save` by itself.

    MainMenu.OnSpawn calls ResumeGame when the AutoResumeSaveFile key exists (the game sets it
    before a restart that changes content); ResumeGame is one of the two load entries the mod guards.
    """
    return "strings:\n  AutoResumeSaveFile: " + json.dumps(str(save)) + "\nints: {}\nfloats: {}\n"


VERIFIED_MARKER = "[Mixed Atmospheres] Game build "
STARTED_MARKER = "[Mixed Atmospheres] Integration probe completed."
NOT_ACTIVE_MARKER = "[Mixed Atmospheres] Not active on game build "
OTHER_MOD_PATCHES = re.compile(r"(?:\d+ game methods the mod uses carry other mods'|One game method the mod uses carries another mod's) Harmony patch")


def other_mod_patches(log: str) -> list[str]:
    """The game methods the mod runs beside other mods' patches on, as its verified line lists them in Player.log."""
    lines = log.splitlines()
    for index, line in enumerate(lines):
        if VERIFIED_MARKER in line and OTHER_MOD_PATCHES.search(line):
            listed = []
            for following in lines[index + 1:]:
                if not following.startswith("  ") or " <- " not in following:
                    break
                listed.append(following.strip())
            return listed
    return []


def classify_release_menu(log: str, timed_out: bool = False, identifiers: tuple[str, ...] = ()) -> tuple[str, int]:
    """A release folder at the main menu with another mod loaded first (--extra-mod-first): judged by the log.

    It passes when the mod started (its probe completed) and nothing it logged is a failure.
    """
    if steam_blocked(log):
        return "blocked-steam-authentication", 3
    if MAIN_MENU_MARKER not in log:
        return "timeout" if timed_out else "failed-before-main-menu", 2
    if NOT_ACTIVE_MARKER in log:
        return "failed-menu-not-active", 2
    if mod_failure_lines(log, identifiers):
        return "failed-mod-log-errors", 2
    if STARTED_MARKER not in log:
        return "failed-menu-not-active", 2
    return "passed-menu-active", 0


def classify_resume(log: str, timed_out: bool = False) -> tuple[str, int]:
    """--resume-save: the run passes when the mod refused the resumed save before the game loaded it."""
    if RESUME_REFUSED_MARKER in log:
        return "passed-resume-refused", 0
    if steam_blocked(log):
        return "blocked-steam-authentication", 3
    if MAIN_MENU_MARKER not in log:
        return "timeout" if timed_out else "failed-before-main-menu", 2
    return "failed-resume-not-refused", 2


def expected_refusals(args) -> tuple[str, ...]:
    asked = getattr(args, "expected_refusal", None)
    return tuple(asked) if isinstance(asked, (list, tuple)) else ()


def classify(mode: str, log: str, probe: dict | None, report: dict | None, timed_out: bool,
             player_exit: int | None = None, identifiers: tuple[str, ...] = (),
             expected_platform: str = "LinuxPlayer", diagnostic_stopped: bool = False,
             expected_refusals: tuple[str, ...] = ()) -> tuple[str, int]:
    # Positive evidence of a mod failure outranks the Steam block so it is never
    # hidden; result.json records steam_blocked separately.
    if "[Mixed Atmospheres] Integration probe failed:" in log or "[Mixed Atmospheres] Colony validation failed:" in log:
        return "failed-runtime-validation", 2
    if mod_failure_lines(log, identifiers, expected_refusals):
        return "failed-mod-log-errors", 2
    if probe is not None and not probe_passed(probe, expected_platform):
        return "failed-integration-probe", 2
    if steam_blocked(log):
        return "blocked-steam-authentication", 3
    if timed_out:
        return "timeout", 2
    if player_exit not in (None, 0) and not diagnostic_stopped:
        return "failed-game-exit", 2
    if not probe_passed(probe, expected_platform):
        return "failed-integration-probe", 2
    if MAIN_MENU_MARKER not in log:
        return "failed-before-main-menu", 2
    if contract_export(log) != "completed":
        return "failed-main-menu-contract-export", 2
    if mode == "menu":
        return "passed-scoped-main-menu", 0
    if diagnostic_stopped:
        if not report or report.get("Status") == "failed" or report.get("GameStarted") is not True:
            return "failed-diagnostic-colony-state", 2
        return "stopped-diagnostic-owner-frame-limit", 0
    if not report or report.get("Status") not in ("passed", "failed"):
        return "missing-completed-colony-report", 2
    if report["Status"] == "failed":
        return "failed-colony-validation", 2
    # A vanilla-load check passes when ONI's own loader refused the save.
    if mode == "colony-owner-load" and report.get("Stage") == "vanilla-load-refused":
        return "passed-vanilla-load-refused", 0 if report.get("VanillaLoadResult") == -1 else 2
    if mode == "colony-owner-load" and report.get("Stage") == "load-refused":
        expected = (report.get("LoadRefusalExpected") is True and
                    report.get("LoadRefusedWithoutOwner") is True and
                    isinstance(report.get("CustomStateImportError"), str) and
                    bool(report["CustomStateImportError"].strip()))
        return ("passed-owner-load-refused", 0) if expected else ("failed-owner-load-refusal", 2)
    if report.get("GameStarted") is not True:
        return "failed-colony-not-started", 2
    return "passed-" + mode, 0


def vanilla_choice_passed(choice: str, report: dict | None, owner: dict | None) -> bool:
    """An import must start a fresh owner. Keeping ONI must leave it absent."""
    if not report or report.get("VanillaChoice") != choice or report.get("Stage") != "completed":
        return False
    if choice == "keep":
        return owner is None
    return (choice == "enable" and isinstance(owner, dict) and owner.get("StartingAir") is None
            and owner.get("RestoredOwner") is None and isinstance(owner.get("PipeSave"), dict)
            and owner["PipeSave"].get("Active") is True and owner["PipeSave"].get("AuditClosed") is True)


def unsupported_mode(mode: str, platform: str | None = None) -> str | None:
    if mode == "native-carbon-particle-domain":
        return ("native-carbon-particle-domain uses a retired sealed nitrogen fixture; "
                "use --mode colony-owner --scenario breath-particle for the current whole-colony route.")
    if mode == "load-rejection" and (platform or sys.platform).startswith("linux"):
        return ("load-rejection cannot run on Linux: the mod's owned load boundary requires the Windows "
                "Assembly-CSharp and Assembly-CSharp-firstpass SHA-256 hashes (OwnedReservoirLoadBoundary.cs, "
                "OwnedReservoirLoadValidationCounters.cs), which the Linux assemblies do not match.")
    return None


def parse_resolution(text: str) -> tuple[int, int]:
    try:
        width, height = (int(part) for part in text.lower().split("x"))
    except ValueError:
        raise argparse.ArgumentTypeError("expected WxH, e.g. 1280x720") from None
    if not (320 <= width <= 7680 and 240 <= height <= 4320):
        raise argparse.ArgumentTypeError("resolution must be within 320x240..7680x4320")
    return width, height


def idle_automounts(mountinfo: str) -> list[Path]:
    """Mount points whose topmost mount is an automount trigger with nothing
    mounted on it yet."""
    top: dict[str, str] = {}
    for line in mountinfo.splitlines():
        fields = line.split()
        if " - " in line and len(fields) > 6:
            # Mount points are octal-escaped (a space is \040).
            point = re.sub(r"\\([0-7]{3})", lambda m: chr(int(m.group(1), 8)), fields[4])
            top[point] = line.split(" - ", 1)[1].split()[0]
    return sorted(Path(point) for point, kind in top.items() if kind == "autofs")


def root_binds(mountinfo: str | None = None, root: Path = Path("/")) -> list[str]:
    """The bwrap arguments for a read-only view of the whole root.

    That is --ro-bind / /, unless an automount point has nothing mounted: bwrap
    remounts every mount below a bind, which triggers the automount, and when
    its server does not answer (the Windows share /mnt/z while that PC is off)
    bwrap fails before the game starts. Such a point is left out as an empty
    directory and what lies beside it is bound entry by entry."""
    idle = idle_automounts(Path("/proc/self/mountinfo").read_text(errors="replace") if mountinfo is None else mountinfo)
    # The kernel's own trees keep their triggers (binfmt_misc under /proc answers at once).
    kernel = [root / name for name in ("proc", "dev", "sys")]
    idle = [point for point in idle if point != root and point.is_relative_to(root)
            and not any(point.is_relative_to(own) for own in kernel)]
    if not idle:
        return ["--ro-bind", str(root), str(root)]

    def bind(folder: Path) -> list[str]:
        if folder in idle:
            return ["--dir", str(folder)]
        if not any(point.is_relative_to(folder) for point in idle):
            return ["--ro-bind", str(folder), str(folder)]
        arguments = [] if folder == root else ["--dir", str(folder)]
        for entry in sorted(folder.iterdir()):
            if entry.is_symlink():
                arguments += ["--symlink", os.readlink(entry), str(entry)]
            elif entry.is_dir():
                arguments += bind(entry)
            elif entry.is_file() and os.access(entry, os.R_OK):
                arguments += ["--ro-bind", str(entry), str(entry)]
        return arguments
    return bind(root)


MOONO_TWEAK_SETS = ("none", "all", "exact")
# --moono-tweaks default: no --game-tweak at all, so Moono's own defaults (what players run) apply.
MOONO_DEFAULT_TWEAKS = "default"
MOONO_RENDERERS = ("auto", "vulkan", "opengl")
# Moono's own variables a test run pins (local/moono docs: DEVELOPMENT.md, INSTALL-MODES.md): no
# update check (it would ask GitHub), no crash window and no message box or desktop dialog to wait on.
MOONO_ENVIRONMENT = {"ONI_UPDATE_RELEASES_URL": "none", "ONI_MOONO_CRASH_DIALOG": "off", "ONI_HOST_NO_DIALOG": "1"}
MOONO_STARTING = re.compile(r"^\[engine\] Moono starting: commit=(\S+)", re.M)
MOONO_RENDERER = re.compile(r"^\[engine\] renderer: ([^(;]+?) \(", re.M)
# Program.cs logs the effective options: "option game tweaks on (default): a, b" and "... off (...)" without
# --game-tweak, one line per state and source; "option game tweaks from the command line (--game-tweak X): a, b|none" with it.
MOONO_TWEAKS_STATE = re.compile(r"^\[engine\] option game tweaks (on|off) \(([^)]*)\): (.*)$", re.M)
MOONO_TWEAKS_COMMAND_LINE = re.compile(r"^\[engine\] option game tweaks from the command line \([^)]*\): (.*)$", re.M)


def moono_tweak_arguments(tweaks: str) -> list[str]:
    """--moono-tweaks none|all|exact|default|NAME,...: Moono's --game-tweak, repeated (any of them sets the whole
    set); `default` passes none, so Moono's own defaults (and its settings file, which the harness writes without
    tweaks) decide."""
    if tweaks == MOONO_DEFAULT_TWEAKS:
        return []
    names = [name.strip() for name in tweaks.split(",") if name.strip()]
    if not names or (len(names) > 1 and any(name in (*MOONO_TWEAK_SETS, MOONO_DEFAULT_TWEAKS) for name in names)) or \
            any(not re.fullmatch(r"-?[A-Za-z0-9][A-Za-z0-9_.-]*", name) for name in names):
        raise ValueError("--moono-tweaks takes none, all, exact, default or a comma-separated list of tweak names")
    return [argument for name in names for argument in ("--game-tweak", name)]


def moono_options(tweaks: str = "none", renderer: str | None = None, tweaks_menu: bool = False, headless: bool = False) -> list[str]:
    """The player options a test pins: its scripts' test default (no tweaks, no splash, full log paths),
    no crash window, and no Moono Tweaks button on the main menu unless asked, so the menu is the original's.

    `headless`: Moono's --headless (Player.cs): no window and no graphics device; Screen reports the
    project's default resolution; frames are paced at Application.targetFrameRate or 60 Hz; the
    player still runs until the game quits (no --frames limit); nothing is drawn, so in-game
    captures and the desktop screenshots show nothing of the game.
    """
    options = [*moono_tweak_arguments(tweaks), "--splash", "none", "--log-paths", "full", "--crash-dialog", "off"]
    if not tweaks_menu:
        options.append("--no-tweaks-menu")
    if headless:
        if renderer is not None:
            raise ValueError("--moono-headless opens no renderer; leave out --moono-renderer")
        options.append("--headless")
    if renderer is not None:
        if renderer not in MOONO_RENDERERS:
            raise ValueError("--moono-renderer takes " + ", ".join(MOONO_RENDERERS))
        options += ["--renderer", renderer]
    return options


# Moono's settings file (PlayerSettings.PathIn: <persistentDataPath>/oni-moono/settings.json). The update
# check has no launch option; its setting turns it off before it starts (ONI_UPDATE_RELEASES_URL=none also
# returns before any request, UpdateCheck.Start).
MOONO_SETTINGS = {"updateCheck": False}


def write_moono_settings(profile: Path) -> Path:
    path = profile / "oni-moono/settings.json"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(MOONO_SETTINGS) + "\n", encoding="utf-8")
    return path


def connected_outputs(display: str, env: dict) -> list[str] | None:
    """The RandR outputs of an X display that are connected, or None when xrandr cannot tell."""
    try:
        query = subprocess.run(["xrandr", "--display", display, "--query"], env=env, capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.TimeoutExpired):
        return None
    if query.returncode != 0:
        return None
    return [line.split()[0] for line in query.stdout.splitlines() if re.match(r"^\S+ connected\b", line)]


def moono_display_error(display: str, outputs: list[str] | None) -> str | None:
    """Moono (GLFW) needs a monitor: a display whose RandR has no connected output makes it crash before
    the game starts (GlfwPlatform asks for the primary monitor's video mode)."""
    if outputs:
        return None
    why = "xrandr could not query it" if outputs is None else "RandR reports no connected output"
    return (f"Moono needs a monitor on its X display, and {display} has none ({why}). The harness's Xvfb desktop "
            "(no --gpu-display) or --moono-headless works.")


def moono_release(player: Path) -> str | None:
    """The release a Moono player folder is (OniMoono.dll's MoonoRelease assembly metadata), or None."""
    try:
        data = (player / "OniMoono.dll").read_bytes()
    except OSError:
        return None
    match = re.search(rb"\x0cMoonoRelease([\x01-\x7f])", data)
    if not match:
        return None
    value = data[match.end():match.end() + match.group(1)[0]]
    return value.decode("ascii", "replace") if re.fullmatch(rb"[ -~]+", value) else None


def verify_moono_player(player: Path) -> Path:
    player = player.resolve()
    if not (player / "OniMoono").is_file() or not (player / "OniMoono.dll").is_file():
        raise ValueError(f"{player} is no Moono player folder (OniMoono and OniMoono.dll)")
    if not os.access(player / "OniMoono", os.X_OK):
        raise ValueError(f"{player / 'OniMoono'} is not executable")
    return player


def moono_effective_tweaks(log: str) -> dict | None:
    """The game tweaks a Moono run had on and off, from its log's option lines; None when the log has none.

    With --game-tweak the log names only those on (`off` is then None: every other tweak)."""
    def names(text: str) -> list[str]:
        return [] if text.strip() == "none" else [name.strip() for name in text.split(",") if name.strip()]
    command_line = MOONO_TWEAKS_COMMAND_LINE.search(log)
    if command_line:
        return {"source": "command line", "on": sorted(names(command_line.group(1))), "off": None}
    states = MOONO_TWEAKS_STATE.findall(log)
    if not states:
        return None
    effective = {"on": set(), "off": set()}
    sources = set()
    for state, source, listed in states:
        effective[state].update(names(listed))
        sources.add(source)
    return {"source": ", ".join(sorted(sources)), "on": sorted(effective["on"]), "off": sorted(effective["off"])}


def moono_log_facts(log: str) -> dict:
    """What a Moono run's Player.log says of the player: its commit (first line), the renderer it chose and
    the game tweaks it had on and off."""
    started, renderer = MOONO_STARTING.search(log), MOONO_RENDERER.search(log)
    return {"commit": started.group(1) if started else None, "renderer": renderer.group(1).strip() if renderer else None,
            "tweaks_effective": moono_effective_tweaks(log)}


# --altered-game-file: the trailing bytes appended to the run's own copy of one game file.
ALTERED_GAME_FILE_TAIL = b"MixedAtmospheres altered game file\0"


def alter_game_file(game: Path, thin: Path, relative: str) -> dict:
    """In the run's thin game folder (top-level links to the licensed installation), replaces the link
    path to `relative` by real folders of links and the file itself by a copy with ALTERED_GAME_FILE_TAIL
    appended. The installation is never written. A PE image ignores bytes after its last section, so the
    game still loads it; its SHA-256 is no longer the build's (the mod's file check on Moono)."""
    parts = Path(relative).parts
    if not parts or Path(relative).is_absolute() or any(part in ("..", ".") for part in parts):
        raise ValueError("--altered-game-file takes a path inside the game folder")
    source = game / relative
    if not source.is_file() or source.is_symlink():
        raise ValueError(f"--altered-game-file: {source} is not a file of the game")
    here, original = thin, game
    for part in parts[:-1]:
        here, original = here / part, original / part
        if here.is_symlink():
            here.unlink()
            here.mkdir()
            for entry in original.iterdir():
                (here / entry.name).symlink_to(entry)
        elif not here.is_dir():
            raise ValueError(f"--altered-game-file: {original} is not a folder of the game")
    target = here / parts[-1]
    target.unlink()
    data = source.read_bytes() + ALTERED_GAME_FILE_TAIL
    target.write_bytes(data)
    return {"path": relative, "original_sha256": digest(source), "altered_sha256": hashlib.sha256(data).hexdigest(),
            "appended_bytes": len(ALTERED_GAME_FILE_TAIL)}


def sandbox_command(home: Path, state: Path, output: Path, game: Path, thin: Path, keep_open: bool,
                    resolution: tuple[int, int] = (1280, 720), moono: Path | None = None,
                    moono_arguments: tuple[str, ...] | list[str] = ()) -> list[str]:
    """Return the bwrap command for one game run.

    The root and the private tool/Steam tree are read-only; a fresh home, XDG
    roots and the evidence directory are writable. PID namespace and /proc stay
    the host's: Steamworks reads ~/.steam/steam.pid and checks that process,
    and steamclient.so reads its /proc entries. /dev (Steam's /dev/shm IPC
    objects) and /tmp are shared. Steam's own initialization and ownership
    checks are unchanged.

    `moono`: a Moono player folder (bound read-only) that runs the game
    instead of Unity's player, in Steam's form `OniMoono OPTIONS -- GAME
    ARGUMENTS`: the game folder is the thin copy's, the arguments after it
    are the game's. Its writes (settings, caches, crash records) go to the
    run's home and output: XDG roots and -logFile are the same.
    """
    arguments = ["bwrap", *root_binds(), "--bind", str(home), str(Path.home()),
                 "--ro-bind", str(state), str(state), "--bind", str(output), str(output),
                 "--bind", "/tmp", "/tmp", "--bind", "/proc", "/proc", "--dev-bind", "/dev", "/dev",
                 "--ro-bind", str(game), str(game),
                 "--chdir", str(thin),
                 "--setenv", "HOME", str(Path.home()),
                 "--setenv", "XDG_CONFIG_HOME", str(home / ".config"),
                 "--setenv", "XDG_DATA_HOME", str(home / ".local/share"),
                 "--setenv", "XDG_CACHE_HOME", str(home / ".cache"),
                 "--setenv", "XDG_RUNTIME_DIR", str(output / "runtime"),
                 "--unsetenv", "DBUS_SESSION_BUS_ADDRESS"]
    if moono is not None:
        arguments[arguments.index("--chdir"):arguments.index("--chdir")] = ["--ro-bind", str(moono), str(moono)]
        for key, value in MOONO_ENVIRONMENT.items():
            arguments += ["--setenv", key, value]
        if "--headless" in moono_arguments:
            # No window: the game gets no X display at all.
            arguments += ["--unsetenv", "DISPLAY", "--unsetenv", "XAUTHORITY", "--unsetenv", "WAYLAND_DISPLAY"]
        arguments += [str(moono / "OniMoono"), *moono_arguments, "--log", str(output / "Player.log"), "--"]
    arguments += [str(thin / "OxygenNotIncluded"),
                  # Unity's renderer choice. Moono reads -force-glcore as --renderer opengl (UnityArguments.cs),
                  # so a Moono run leaves it out and --moono-renderer alone decides.
                  *(["-force-glcore"] if moono is None else []), "-screen-fullscreen", "0",
                 "-screen-width", str(resolution[0]), "-screen-height", str(resolution[1]), "-logFile", str(output / "Player.log")]
    if not keep_open:
        arguments[1:1] = ["--die-with-parent"]
    return arguments


def git_output(*arguments: str) -> str | None:
    try:
        checkout=subprocess.check_output(["git","rev-parse","--show-toplevel"],cwd=ROOT,text=True,stderr=subprocess.DEVNULL)
        # A frozen archive may live under a changing checkout. That enclosing
        # repository cannot identify the archived runner's source revision.
        if Path(checkout.strip()).resolve()!=ROOT.resolve():
            return None
        return subprocess.check_output(["git", *arguments], cwd=ROOT, text=True, stderr=subprocess.DEVNULL)
    except (OSError, subprocess.CalledProcessError):
        return None


def revision_fields(manifest: dict) -> dict:
    """The package's recorded source tree, kept separate from the runner's checkout."""
    head = git_output("rev-parse", "HEAD")
    return {"source_revision": manifest["source_revision"], "source_dirty": manifest["source_dirty"],
            "source_status": manifest.get("source_status"),
            "runner_git_revision": head.strip() if head else None,
            "runner_git_status": git_output("status", "--short")}


def player_renderer(output: Path) -> str | None:
    """The renderer Unity reported in Player.log ("llvmpipe ..." or the GPU)."""
    try:
        match = re.search(r"^Renderer: (.+)$", (output / "Player.log").read_text(errors="replace"), re.M)
    except OSError:
        return None
    return match.group(1).strip() if match else None


def screenshot(state: Path, session: dict, path: Path) -> None:
    run_checked([str(state / "tools/desktop/usr/bin/scrot"), "-o", str(path)], env=desktop_env(state, session, session.get("gpu") is True))


def native_observer_passed(manifest: dict, report: dict | None, log: str = "") -> bool:
    if not manifest.get("native_observer_enabled", False):
        return True
    if is_distribution_package(manifest):
        # A release carries no observation request: the attached observer
        # writes no report, and Player.log records the attachment.
        return report is None and OBSERVER_ATTACHED_MARKER in log
    if not isinstance(report, dict):
        return False
    reading = report.get("Observation", {})
    return (report.get("Status") == "observing" and report.get("OriginalNativePhysicsActive") is True
            and report.get("AuthoritativeFluidOwner") is False and reading.get("ForwardingOnly") is True
            and reading.get("Attached") is True and reading.get("RecoveryRequired") is False
            and reading.get("AuthoritativeFluidOwner") is False and reading.get("OniBuild") in mod_identity.SUPPORTED_NATIVE_BUILDS)


def run_limits_error(args) -> str | None:
    """Return the parser error for frame/timeout/long-run limits, or None."""
    long_run = getattr(args, "long_run", False) is True
    release_run = getattr(args, "release_run", False) is True
    if release_run and not long_run:
        return "--release-run requires the explicit --long-run opt-in"
    if release_run and (args.mode not in RELEASE_RUN_MODES or getattr(args, "scenario", None) or
                        getattr(args, "keep_open", False) is True or type(getattr(args, "dlc_mask", None)) is not int or
                        args.dlc_mask not in (0, 1)):
        return "--release-run requires a supported colony/floor mode, explicit --dlc-mask 0 or 1, no scenarios and automatic cleanup"
    interval = getattr(args, "telemetry_interval_frames", None)
    frames, timeout = (LONG_RUN_FRAME_LIMIT, LONG_RUN_TIMEOUT_LIMIT) if long_run else (FRAME_LIMIT, TIMEOUT_LIMIT)
    if release_run:
        frames, timeout = RELEASE_RUN_FRAME_LIMIT, RELEASE_RUN_TIMEOUT_LIMIT
    if type(args.frames) is not int or not 1 <= args.frames <= frames:
        return f"--frames requires 1..{frames}" + ("" if long_run else f"; up to {LONG_RUN_FRAME_LIMIT} requires --long-run")
    if type(args.timeout) is not int or not 30 <= args.timeout <= timeout:
        return f"--timeout requires 30..{timeout} seconds" + ("" if long_run else f"; up to {LONG_RUN_TIMEOUT_LIMIT} requires --long-run")
    if interval is not None and not long_run:
        return "--telemetry-interval-frames requires --long-run"
    if interval is not None and (type(interval) is not int or not TELEMETRY_INTERVAL_LIMITS[0] <= interval <= TELEMETRY_INTERVAL_LIMITS[1]):
        return "--telemetry-interval-frames requires {}..{} native frames".format(*TELEMETRY_INTERVAL_LIMITS)
    if long_run and args.mode not in LONG_RUN_MODES:
        return "--long-run admits only " + ", ".join(LONG_RUN_MODES)
    fixtures = ("save_colony", "resave_before_resume", "verify_save_io_recovery", "verify_natural_autosave", "verify_persistent_actors",
                "verify_live_breathing", "verify_transient_particles", "subnormal_carbon_particle", "reload_in_process")
    # A colony-owner long run may start from a prepared save (the ten-cycle run).
    if long_run and (any(getattr(args, name, False) is True for name in fixtures) or
                     (getattr(args, "load_save", None) and args.mode != "colony-owner-load")):
        return "--long-run excludes fixed-window save, reload, actor, breathing and particle controls"
    return None


def world_code(value: str) -> str:
    """One world-coordinate field: ONI's base-36 digits only."""
    if not value or len(value) > 16 or any(c not in "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ" for c in value):
        raise argparse.ArgumentTypeError("a world-coordinate code is 1..16 characters of 0-9 and A-Z")
    return value


def colony_configuration(args, name: str, load_fixture: Path | None, inspection_seconds: int) -> dict:
    """The private colony-validation.json request; short runs keep their original keys."""
    configuration = {
        "Mode": args.mode, "AutoStartNewColony": True, "ReuseGeneratedWorld": False,
        "CompletedFrames": args.frames, "TimeoutSeconds": args.timeout,
        "QuitWhenComplete": not args.keep_open and not inspection_seconds, "Seed": "147147", "ColonyName": name,
        "PrivateOwnedLoadRejection": args.mode == "load-rejection",
        "LoadSavePath": str(load_fixture) if load_fixture else "",
        "SaveOnComplete": bool(getattr(args, "save_colony", False)),
        "SaveBeforeResume": bool(getattr(args, "resave_before_resume", False)),
        **({"VerifyNaturalAutosave": True} if getattr(args,"verify_natural_autosave",False) is True else {}),
        **({"VerifyPersistentActors": True} if getattr(args,"verify_persistent_actors",False) is True else {}),
        **({"VerifyLiveBreathing": True} if getattr(args,"verify_live_breathing",False) is True else {}),
        **({"VerifyTransientParticles": True} if getattr(args,"verify_transient_particles",False) is True else {}),
        **({"SubnormalCarbonParticle": True} if getattr(args,"subnormal_carbon_particle",False) is True else {}),
        **({"VerifySaveIoRecovery": True} if getattr(args, "verify_save_io_recovery", False) else {}),
        **({"ReloadInProcess": True} if getattr(args, "reload_in_process", False) else {}),
        **({"Scenario": args.scenario} if getattr(args, "scenario", None) else {}),
        **({"Cluster": oni_dlc.cluster_layout(args.cluster, getattr(args, "dlc_mask", None))}
           if isinstance(getattr(args, "cluster", None), str) else {}),
        **({"StoryTraits": args.story_traits} if isinstance(getattr(args, "story_traits", None), str) else {}),
        **({"Mixing": args.mixing} if isinstance(getattr(args, "mixing", None), str) else {}),
        **({"OverwriteSave": True} if getattr(args, "overwrite_save", False) is True else {}),
        **({"VanillaLoad": True} if getattr(args, "vanilla_load", False) is True else {}),
        **({"VanillaChoice": args.vanilla_choice} if isinstance(getattr(args, "vanilla_choice", None), str) else {}),
        **({"Speed": args.speed} if isinstance(getattr(args, "speed", None), int) else {}),
        **({"Floor": args.floor} if isinstance(getattr(args, "floor", None), str) else {}),
        **({"DlcMask": args.dlc_mask} if getattr(args, "dlc_mask", None) is not None else {}),
    }
    if getattr(args, "long_run", False) is True:
        interval = getattr(args, "telemetry_interval_frames", None)
        configuration.update(LongRun=True, TelemetryIntervalFrames=TELEMETRY_INTERVAL_DEFAULT if interval is None else interval)
        if getattr(args, "release_run", False) is True:
            configuration["ReleaseRun"] = True
    return configuration


class TelemetryWatch:
    """Host-clock watchdog for a long run's append-only development telemetry.

    The run stalls when the file stops growing, or when a started game's clock
    stops advancing: a modal pause still emits zero-time native frames and
    therefore telemetry lines.
    """

    def __init__(self, path: Path, started: float, stall_seconds: int = TELEMETRY_STALL_SECONDS):
        self.path, self.stall_seconds = path, stall_seconds
        self.size, self.changed = -1, started
        self.clock, self.clock_changed = None, started
        self.reason: str | None = None

    def poll(self, now: float, line: dict | None = None) -> bool:
        """Record growth and, given the latest line, game-clock progress; True once stalled."""
        try:
            size = self.path.stat().st_size
        except OSError:
            size = -1
        if size != self.size:
            self.size, self.changed = size, now
        if line is not None:
            game = line.get("Game") or {}
            clock = game.get("TimeSeconds")
            if game.get("Started") is not True or type(clock) not in (int, float):
                self.clock, self.clock_changed = None, now
            elif clock != self.clock:
                self.clock, self.clock_changed = clock, now
        self.reason = ("telemetry file stopped growing" if now - self.changed >= self.stall_seconds else
                       "game clock stopped advancing" if self.clock is not None and now - self.clock_changed >= self.stall_seconds else None)
        return self.reason is not None


def last_telemetry_line(path: Path, limit: int = 1 << 16) -> dict | None:
    """The last complete telemetry object, reading only the file's tail."""
    try:
        with path.open("rb") as stream:
            stream.seek(0, os.SEEK_END)
            size = stream.tell()
            stream.seek(max(0, size - limit))
            tail = stream.read()
    except OSError:
        return None
    for line in reversed(tail.split(b"\n")):
        try:
            value = json.loads(line)
        except (ValueError, UnicodeDecodeError):
            continue
        if isinstance(value, dict) and value.get("Kind") == TELEMETRY_KIND:
            return value
    return None


def telemetry_final(path: Path) -> bool:
    line = last_telemetry_line(path)
    return line is not None and line.get("Reason") == "final"


def telemetry_progress(line: dict) -> str:
    """One compact host-side progress line for a running long run."""
    game, domain, latency, memory = (line.get(key) or {} for key in ("Game", "NativeDomain", "Latency", "Memory"))
    wait = (latency.get("NativeFrameWaitMs") or {}).get("P95")
    return (f"long-run telemetry #{line.get('Sequence')} {line.get('Reason')}: frames={line.get('NativeFramesProcessed')} "
            f"cycle={game.get('Cycle')} paused={game.get('Paused')} duplicants={game.get('Duplicants')} "
            f"domain_frames={domain.get('ValidationFrames')} state={domain.get('State')} "
            f"wait_p95_ms={wait} rss={memory.get('ResidentBytes')} heap={memory.get('ManagedHeapBytes')}")


def telemetry_summary(path: Path) -> dict:
    """Bounded review of the development telemetry file; never a performance verdict."""
    summary = {"path": str(path), "present": path.is_file(), "lines": 0, "sessions": [], "reasons": {}, "invalid_lines": 0,
               "final_line": False, "first": None, "last": None, "maxima": {}, "development_only": True, "error": None}
    if not summary["present"]:
        return summary
    if path.stat().st_size > TELEMETRY_MAXIMUM_BYTES:
        summary["error"] = f"telemetry exceeds {TELEMETRY_MAXIMUM_BYTES} bytes"
        return summary
    maxima: dict[str, float] = {}

    def keep(key: str, value) -> None:
        if type(value) in (int, float) and (key not in maxima or value > maxima[key]):
            maxima[key] = value

    with path.open("rb") as stream:
        for raw in stream:
            try:
                line = json.loads(raw)
            except (ValueError, UnicodeDecodeError):
                summary["invalid_lines"] += 1
                continue
            if not isinstance(line, dict) or line.get("Kind") != TELEMETRY_KIND or line.get("DevelopmentOnly") is not True:
                summary["invalid_lines"] += 1
                continue
            summary["lines"] += 1
            summary["first"] = summary["first"] or line
            summary["last"] = line
            if line.get("Session") not in summary["sessions"]:
                summary["sessions"].append(line.get("Session"))
            reason = str(line.get("Reason"))
            summary["reasons"][reason] = summary["reasons"].get(reason, 0) + 1
            summary["final_line"] = summary["final_line"] or reason == "final"
            for name, value in (line.get("Latency") or {}).items():
                if isinstance(value, dict):
                    keep(name + ".Max", value.get("Max"))
                    keep(name + ".P95", value.get("P95"))
            memory, domain = line.get("Memory") or {}, line.get("NativeDomain") or {}
            for key in ("ResidentBytes", "PeakResidentBytes", "ManagedHeapBytes"):
                keep("Memory." + key, memory.get(key))
            for key in ("MaximumRelativeMassError", "MaximumRelativeEnergyError", "RejectedAttempts", "IntervalRejectedAttempts"):
                keep("NativeDomain." + key, domain.get(key))
    summary["maxima"] = maxima
    return summary


def long_run_telemetry_passed(summary: dict, report: dict | None) -> bool:
    """A long run must leave one complete, error-free telemetry session ending in a final line."""
    last = summary.get("last") or {}
    return (summary.get("present") is True and summary.get("error") is None and summary.get("invalid_lines") == 0
            and summary.get("lines", 0) >= 2 and len(summary.get("sessions", [])) == 1 and summary.get("final_line") is True
            and last.get("Reason") == "final" and isinstance(report, dict) and report.get("LongRun") is True
            and report.get("DevelopmentTelemetryError") == "" and report.get("DevelopmentTelemetryTruncated") is False
            and report.get("DevelopmentTelemetryLines") == summary.get("lines"))


def completed_inspection(report: dict, seconds: int, started: float | None, now: float) -> tuple[float | None, bool]:
    """Hold only a completed scene, measured by the host's monotonic clock."""
    if report.get("Status") == "failed":
        return started, True
    if report.get("Status") != "passed":
        return None, False
    started = now if started is None else started
    return started, now - started >= seconds



def playtest(args, state: Path, session: dict) -> int:
    dlc_mask = getattr(args, "dlc_mask", None)
    if dlc_mask is not None:
        oni_dlc.ids_for_mask(dlc_mask)
        if args.mode == "menu":
            raise ValueError("--dlc-mask requires a colony mode with runtime content verification")
    resume_save = getattr(args, "resume_save", None)
    resume_save = resume_save if isinstance(resume_save, (str, Path)) else None
    if resume_save is not None and (args.mode != "menu" or not Path(resume_save).is_file()):
        raise ValueError("--resume-save takes an existing colony save and requires menu mode.")
    private_display = getattr(args, "private_display", False) is True
    inspection_seconds = getattr(args, "inspection_seconds", 0)
    if type(inspection_seconds) is not int or not 0 <= inspection_seconds <= 300 or (inspection_seconds and (args.keep_open or args.mode == "menu")):
        raise ValueError("Completed inspection requires 1..300 seconds, a colony mode and automatic cleanup.")
    if private_display and args.keep_open:
        raise ValueError("A private test display requires automatic game cleanup; omit --keep-open.")
    owner_limit = getattr(args, "diagnostic_owner_frame_limit", None)
    if owner_limit is not None and (type(owner_limit) is not int or not 1 <= owner_limit <= 100000 or
            args.mode not in ("colony-owner", "colony-owner-load") or args.keep_open or inspection_seconds):
        raise ValueError("Diagnostic owner frame limit requires 1..100000, a colony-owner mode and automatic cleanup without inspection.")
    gpu_display = getattr(args, "gpu_display", None)
    if gpu_display and private_display:
        raise ValueError("--gpu-display and --private-display are alternatives.")
    if getattr(args, "moono_headless", False) is True and (gpu_display or private_display):
        raise ValueError("--moono-headless uses no display; leave out --gpu-display and --private-display.")
    moono = getattr(args, "moono", None)
    moono = verify_moono_player(Path(moono)) if isinstance(moono, (str, Path)) else None
    moono_tweaks = getattr(args, "moono_tweaks", None) if isinstance(getattr(args, "moono_tweaks", None), str) else "none"
    moono_renderer = getattr(args, "moono_renderer", None) if isinstance(getattr(args, "moono_renderer", None), str) else None
    moono_headless = moono is not None and getattr(args, "moono_headless", False) is True
    if getattr(args, "moono_headless", False) is True and moono is None:
        raise ValueError("--moono-headless needs --moono")
    moono_arguments = moono_options(moono_tweaks, moono_renderer, getattr(args, "moono_tweaks_menu", False) is True, moono_headless) if moono else []
    package = args.package.resolve()
    manifest = verify_package(package)
    first_mods = getattr(args, "extra_mod_first", None)
    first_mods = first_mods if isinstance(first_mods, (list, tuple)) and first_mods else None
    release_menu = is_distribution_package(manifest) and args.mode == "menu" and resume_save is None and first_mods is not None
    if release_mode_error(manifest, args.mode, resume_save is not None, first_mods is not None):
        raise ValueError(release_mode_error(manifest, args.mode))
    if args.mode in ("native-observer", "colony-owner", "colony-owner-load", "colony-owner-inactive", "colony-vanilla", "native-configured-domain", "native-configured-water-domain", "native-configured-vacuum-domain", "native-domain", "native-solid-heat-domain", "native-mixed-domain", "native-mixed-heat-domain", "native-viscous-domain", "native-import-domain", "native-liquid-import-domain", "native-liquid-domain", "native-liquid-transfer-domain", "native-heat-domain", "native-liquid-heat-domain", "native-transfer-domain", "native-radius-domain", "native-rectangular-domain", "native-actor-domain", "native-liquid-actor-domain", "native-carbon-domain", "native-carbon-particle-domain", "native-breathing-read-domain", "native-pressure-read-domain", "native-liquid-pressure-read-domain", "native-conduction-domain", "native-gravity-domain", "native-liquid-gravity-domain", "native-checkpoint-domain", "native-paired-checkpoint-domain", "native-save-domain", "native-load-domain") and not manifest.get("native_observer_enabled", False):
        raise ValueError("Native integration modes require a package built with --native-observer")
    game = args.game_dir.resolve()
    if (game / "OxygenNotIncluded").read_bytes()[:4] != b"\x7fELF":
        raise ValueError("Supply the native Linux ONI installation.")
    if not alive(session.get("steam")) or not alive(session.get("xvfb")):
        raise RuntimeError("Run 'start' and sign in to Steam first.")
    steam_offline(state, session)
    if process_group_alive(session.get("game")):
        raise RuntimeError("A previous retained game is running; use 'stop-game' first.")
    if alive(session.get("game_display")):
        stop_private_display(session["game_display"])
    run_id = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ") + "-" + secrets.token_hex(3)
    output = (args.output or state / "runs" / run_id).resolve()
    if output.exists():
        raise ValueError("Use a fresh output directory.")
    if output.is_relative_to(game):
        raise ValueError("Keep evidence outside the licensed game installation.")
    output.mkdir(parents=True, mode=0o700)
    home = output / "home"
    home.mkdir()
    # ~/.steam/{steam.pid,root,steam,sdk64} resolve to the private Steam install
    # through the read-only state bind; libsteam_api finds the client here.
    (home / ".steam").symlink_to(state / "steam-home/.steam")
    profile = home / ".config/unity3d/Klei/Oxygen Not Included"
    name = "MA-Linux-" + run_id
    mod_id = getattr(args, "mod_id", None) or "MixedAtmospheres.IntegrationProbe"
    if not isinstance(mod_id, str) or not re.fullmatch(r"[A-Za-z0-9_.-]{1,128}", mod_id) or mod_id in (".", ".."):
        raise ValueError("Test mod ID must be one safe local directory name")
    mod = profile / "mods/Dev" / mod_id
    stage_package(package, mod, manifest)
    if manifest.get("supported_builds"):
        mod = validation_folder(mod, manifest, mod_identity.installed_build(game, "linux-x64"), getattr(args, "newer_game_control", False))
    if dlc_mask is not None:
        oni_dlc.write_preferences(profile, dlc_mask)
    mods = [{
        "label": {"distribution_platform": "Dev", "id": mod_id, "title": "Mixed Atmospheres - Integration Probe",
                  "version": mono_label_version(mod_id)}, "status": 1, "enabled": True,
        "enabledForDlc": ["", *oni_dlc.DLC_IDS], "crash_count": 0, "reinstall_path": None,
        "staticID": "MixedAtmospheres.IntegrationProbe"}]
    breathing_plants = getattr(args, "rephysicalized_breathing_plants", False) is True
    add_extra_mods(mods, profile / "mods/Dev", getattr(args, "extra_mod", None), getattr(args, "extra_mod_first", None),
                   breathing_plants=breathing_plants)
    write_json(profile / "mods/mods.json", {"version": 1, "mods": mods})
    load_fixture = None
    load_save = getattr(args, "load_save", None)
    if load_save:
        original_hash = digest(load_save)
        load_fixture = output / "input-colony.sav"
        shutil.copy2(load_save, load_fixture)
        if digest(load_fixture) != original_hash or digest(load_save) != original_hash:
            raise ValueError("Source colony save changed while staging the private input")
    if args.mode != "menu":
        write_json(mod / "colony-validation.json", colony_configuration(args, name, load_fixture, inspection_seconds))
    resume_fixture = None
    altered_file = None
    if resume_save is not None:
        resume_fixture = output / "resume-colony.sav"
        shutil.copy2(resume_save, resume_fixture)
        profile.mkdir(parents=True, exist_ok=True)
        with (profile / "kplayerprefs.yaml").open("x", encoding="utf-8", newline="\n") as stream:
            stream.write(resume_preferences(resume_fixture))
    thin = output / "game"
    thin.mkdir()
    for file in game.iterdir():
        if file.name == "OxygenNotIncluded":
            shutil.copy2(file, thin / file.name)
            (thin / file.name).chmod(0o755)
        else:
            (thin / file.name).symlink_to(file)
    altered = getattr(args, "altered_game_file", None)
    altered_file = alter_game_file(game, thin, altered) if isinstance(altered, str) else None
    # Standard Steamworks development launch identifier. Steam still checks
    # the running client's account/license; this is not an authentication bypass.
    (thin / "steam_appid.txt").write_text("457140\n")
    with run_display(state, session, output, private_display, gpu_display) as (screen, env, display_record):
        env.update(SteamAppId="457140", SteamGameId="457140")
        # ONI's Linux root is Unity persistentDataPath. Bind a fresh home and set
        # all XDG roots; the actual user's saves and mods are never writable.
        resolution = getattr(args, "resolution", None)
        if moono is not None and not moono_headless:
            refused = moono_display_error(screen["display"], connected_outputs(screen["display"], env))
            if refused:
                raise ValueError(refused)
        if moono is not None:
            write_moono_settings(profile)
        arguments = sandbox_command(home, state, output, game, thin, args.keep_open,
                                    resolution if isinstance(resolution, tuple) else (1280, 720), moono, moono_arguments)
        (output / "runtime").mkdir(mode=0o700)
        record = spawn(arguments, output / "console.log", env)
        retain = False
        stopped_for_limit = False
        limit_report = None
        try:
            session.update(game=record, game_display=display_record, latest_run=str(output))
            write_json(state / "session.json", session)
            print(f"Playtest PID {record['pid']}; evidence: {output}", flush=True)
            long_run = getattr(args, "long_run", False) is True
            deadline = time.monotonic() + args.timeout + (LONG_RUN_GRACE_SECONDS if long_run else RUNNER_GRACE_SECONDS) + inspection_seconds
            probe_file = mod / "integration-probe.json"
            colony_file = mod / "game-contract-local/colony-validation/colony-validation.json"
            telemetry_file = colony_file.parent / TELEMETRY_FILE
            watch = TelemetryWatch(telemetry_file, time.monotonic()) if long_run else None
            next_progress = time.monotonic() + TELEMETRY_PROGRESS_SECONDS
            next_clock_check = time.monotonic()
            timed_out = telemetry_stalled = False
            menu_seen = completed_seen = None
            inspection_started = None
            while alive(record):
                if owner_limit is not None:
                    candidate = None
                    try: candidate = read_json(colony_file.parent / "colony-owner.json")
                    except (OSError, ValueError): pass
                    frame = candidate.get("CompletedFrames") if isinstance(candidate, dict) else None
                    if type(frame) is int and frame >= owner_limit:
                        limit_report = candidate
                        # Stop before screenshot/classification can leave more
                        # physical frames running. The finalizer stays safe
                        # if process cleanup itself raises.
                        stop_process(record)
                        if process_group_alive(record):
                            raise RuntimeError("Diagnostic frame stop left game processes alive")
                        stopped_for_limit = True
                        break

                # Only the menu gate reads Player.log while running; a long
                # colony log is read once after the game exits.
                log = (output / "Player.log").read_text(errors="replace") if args.mode == "menu" and (output / "Player.log").exists() else ""
                if args.mode == "menu" and MAIN_MENU_MARKER in log:
                    # The mod's contract export runs after the marker. Wait for its
                    # own completion/failure line (bounded), then let trailing
                    # exception and stack lines reach Player.log. A resumed save is
                    # given the whole wait unless the mod refuses it sooner.
                    menu_seen = time.monotonic() if menu_seen is None else menu_seen
                    # A release folder exports nothing; the menu is the end of its run.
                    if (RESUME_REFUSED_MARKER in log if resume_fixture else release_menu or contract_export(log)) or time.monotonic() - menu_seen >= MENU_EXPORT_WAIT_SECONDS:
                        time.sleep(MENU_SETTLE_SECONDS)
                        break
                if watch is not None:
                    line = None
                    if time.monotonic() >= next_clock_check:
                        next_clock_check = time.monotonic() + TELEMETRY_CLOCK_CHECK_SECONDS
                        line = last_telemetry_line(telemetry_file)
                    if watch.poll(time.monotonic(), line):
                        timed_out = telemetry_stalled = True
                        break
                    if time.monotonic() >= next_progress:
                        next_progress = time.monotonic() + TELEMETRY_PROGRESS_SECONDS
                        if (line := line or last_telemetry_line(telemetry_file)) is not None:
                            print(telemetry_progress(line), flush=True)
                if (args.keep_open or inspection_seconds) and colony_file.exists():
                    try:
                        current_report = read_json(colony_file)
                        if args.keep_open and current_report.get("Status") in ("passed", "failed"):
                            # A retained long run first records its final
                            # telemetry line on the next Unity frame (bounded).
                            completed_seen = time.monotonic() if completed_seen is None else completed_seen
                            if not long_run or telemetry_final(telemetry_file) or time.monotonic() - completed_seen >= TELEMETRY_FINAL_WAIT_SECONDS:
                                time.sleep(2 if long_run else 0)
                                break
                        if inspection_seconds:
                            inspection_started, inspected = completed_inspection(current_report, inspection_seconds, inspection_started, time.monotonic())
                            if inspected:
                                break
                    except (OSError, json.JSONDecodeError):
                        pass  # Unity may be replacing the report; on Wine its name is briefly absent.
                if time.monotonic() >= deadline:
                    timed_out = True
                    break
                time.sleep(.05 if owner_limit is not None else 1)
            if not moono_headless:  # a headless player draws nothing
                screenshot(state, screen, output / "desktop-final.png")
            probe = read_json(probe_file) if probe_file.exists() else None
            report = read_json(colony_file) if colony_file.exists() else None
            log = (output / "Player.log").read_text(errors="replace") if (output / "Player.log").exists() else ""
            player_exit = CHILDREN[record["pid"]].poll()
            status, code = classify(args.mode, log, probe, report, timed_out, player_exit, (mod_id,), diagnostic_stopped=stopped_for_limit,
                                    expected_refusals=expected_refusals(args))
            if resume_fixture:
                status, code = classify_resume(log, timed_out)
            elif release_menu:
                status, code = classify_release_menu(log, timed_out, (mod_id,))
            final_owner_report = limit_report
            if stopped_for_limit or args.mode in ("colony-owner", "colony-owner-load"):
                try: final_owner_report = read_json(colony_file.parent / "colony-owner.json")
                except (OSError, ValueError): pass
            choice = getattr(args, "vanilla_choice", None)
            if code == 0 and isinstance(choice, str) and not vanilla_choice_passed(choice, report, final_owner_report):
                status, code = "failed-vanilla-choice", 2
            if stopped_for_limit:
                if final_owner_report.get("Error") or final_owner_report.get("State", 1) != 1:
                    status, code = "failed-diagnostic-owner-state", 2
            observer_file = mod / "native-backend-observation-report.json"
            try:
                observer_report = read_json(observer_file) if observer_file.exists() else None
            except (OSError, json.JSONDecodeError):
                observer_report = None
            observer_ok = native_observer_passed(manifest, observer_report, log)
            domain_report = None
            domain_ok = False
            hover_report = None
            hover_ok = False
            if args.mode == "tile-hover":
                try:
                    hover_report = read_json(colony_file.parent / "tile-hover-contents.json")
                except (OSError, json.JSONDecodeError):
                    pass
                hover_ok = tile_hover_passed(hover_report, colony_file.parent)
                if code == 0 and not hover_ok:
                    status, code = "failed-tile-hover-evidence", 2
            if args.mode in ("native-configured-domain", "native-configured-water-domain", "native-configured-vacuum-domain", "native-domain", "native-solid-heat-domain", "native-mixed-domain", "native-mixed-heat-domain", "native-viscous-domain", "native-import-domain", "native-liquid-import-domain", "native-liquid-domain", "native-liquid-transfer-domain", "native-heat-domain", "native-liquid-heat-domain", "native-transfer-domain", "native-radius-domain", "native-rectangular-domain", "native-actor-domain", "native-liquid-actor-domain", "native-carbon-domain", "native-carbon-particle-domain", "native-breathing-read-domain", "native-pressure-read-domain", "native-liquid-pressure-read-domain", "native-conduction-domain", "native-gravity-domain", "native-liquid-gravity-domain", "native-checkpoint-domain", "native-paired-checkpoint-domain", "native-save-domain", "native-load-domain"):
                try:
                    domain_report = read_json(colony_file.parent / "native-domain.json")
                except (OSError, json.JSONDecodeError):
                    pass
                domain_ok = native_domain_passed(domain_report, observer_report, args.frames,
                    mixed_phase=args.mode in ("native-mixed-domain", "native-mixed-heat-domain", "native-viscous-domain"),
                    configured=args.mode in ("native-configured-domain", "native-configured-water-domain", "native-configured-vacuum-domain"), vacuum=args.mode == "native-configured-vacuum-domain",
                    initial_inventory=args.mode in ("native-import-domain", "native-liquid-import-domain"), liquid=args.mode in ("native-configured-water-domain", "native-liquid-pressure-read-domain", "native-liquid-import-domain", "native-liquid-domain", "native-liquid-transfer-domain", "native-liquid-actor-domain", "native-liquid-heat-domain"), liquid_transfers=args.mode == "native-liquid-transfer-domain", solid_heat=args.mode=="native-solid-heat-domain", heat=args.mode in ("native-heat-domain", "native-mixed-heat-domain"), liquid_heat=args.mode == "native-liquid-heat-domain",
                    transfers=args.mode in ("native-transfer-domain", "native-radius-domain", "native-rectangular-domain"), radial_consumption=args.mode == "native-radius-domain", rectangular_consumption=args.mode == "native-rectangular-domain", actors=args.mode in ("native-actor-domain", "native-liquid-actor-domain"), liquid_actors=args.mode == "native-liquid-actor-domain",
                    pressure_read=args.mode in ("native-pressure-read-domain", "native-liquid-pressure-read-domain"), breathing_read=args.mode == "native-breathing-read-domain", carbon_particle=args.mode == "native-carbon-particle-domain", carbon=args.mode == "native-carbon-domain", conduction=args.mode in ("native-conduction-domain", "native-mixed-heat-domain"), gravity=args.mode == "native-gravity-domain", liquid_gravity=args.mode == "native-liquid-gravity-domain", checkpoint=args.mode in ("native-checkpoint-domain", "native-paired-checkpoint-domain"), paired=args.mode == "native-paired-checkpoint-domain",
                    persistent_actors=getattr(args,"verify_persistent_actors",False) is True,
                    live_breathing=getattr(args,"verify_live_breathing",False) is True,
                    transient_particles=getattr(args,"verify_transient_particles",False) is True,
                    subnormal_carbon_particle=getattr(args,"subnormal_carbon_particle",False) is True,
                    natural_autosave=getattr(args,"verify_natural_autosave",False) is True, saved=args.mode == "native-save-domain" or args.save_colony or getattr(args,"verify_natural_autosave",False) is True, restored=args.mode == "native-load-domain",
                    save_io_recovery=bool(getattr(args,"verify_save_io_recovery",False)),
                    reload_in_process=bool(getattr(args,"reload_in_process",False)))
                if code == 0 and not domain_ok:
                    status, code = "failed-native-domain", 2
            elif code == 0 and not observer_ok and not stopped_for_limit and not resume_fixture:
                status, code = "failed-native-observer", 2
            telemetry = telemetry_summary(telemetry_file) if long_run else None
            telemetry_ok = long_run and long_run_telemetry_passed(telemetry, report)
            if code == 0 and long_run and not telemetry_ok and not stopped_for_limit:
                status, code = "failed-long-run-telemetry", 2
            dlc_verified = False
            if dlc_mask is not None:
                try:
                    oni_dlc.verify_report(dlc_mask, report, saved=bool(report and report.get("GameStarted")))
                    oni_dlc.verify_planet(getattr(args, "cluster", None), dlc_mask, log)
                    dlc_verified = True
                except ValueError:
                    if code == 0:
                        status, code = "failed-dlc-selection", 2
            retain_on_success = args.keep_open and code == 0
            result = {
                "status": status, "exit_code": code, "mode": args.mode, "output": str(output), "mod_id": mod_id,
                "requested_dlc": oni_dlc.selection(dlc_mask) if dlc_mask is not None else None,
                "dlc_selection_verified": dlc_verified,
                "requested_breathing_plants": breathing_plants,
                "observed_player_exit_code": player_exit, "timed_out": timed_out,
                "diagnostic_owner_frame_limit": owner_limit,
                "diagnostic_owner_frame_limit_hit": stopped_for_limit,
                "diagnostic_game_cleanup_verified": True if stopped_for_limit else None,
                "diagnostic_first_observed_owner_frame": limit_report.get("CompletedFrames") if limit_report else None,
                "diagnostic_final_owner_frame": final_owner_report.get("CompletedFrames") if final_owner_report else None,
                "diagnostic_owner_frame_overshoot": max(0, final_owner_report.get("CompletedFrames", 0) - owner_limit) if stopped_for_limit else None,
                "platform": "native Linux", "host_platform": "linux", "display": screen["display"], "steam_display": session["display"],
                "private_display": private_display, "private_display_process": display_record, "software_rendering": not gpu_display,
                "renderer": player_renderer(output),
                # Which player ran the game: Unity's (the original) or Moono's (tools/ONI_HEADLESS.md#moono).
                "player": "moono" if moono is not None else "unity",
                "moono": moono is not None,
                "moono_player": ({"path": str(moono), "release": moono_release(moono), **moono_log_facts(log),
                                  "tweaks": moono_tweaks, "renderer_requested": moono_renderer or "auto",
                                  "tweaks_menu": getattr(args, "moono_tweaks_menu", False) is True, "headless": moono_headless,
                                  "settings": MOONO_SETTINGS, "options": moono_arguments}
                                 if moono else None),
                "inspection_seconds_requested": inspection_seconds,
                "inspection_seconds_held": time.monotonic() - inspection_started if inspection_started is not None else 0,
                "steam_blocked": steam_blocked(log),
                "integration_probe_failed": not probe_passed(probe),
                "mod_failure_lines": mod_failure_lines(log, (mod_id,), expected_refusals(args))[:50],
                "expected_refusals": list(expected_refusals(args)),
                "main_menu_reached": MAIN_MENU_MARKER in log,
                "main_menu_contract_export": contract_export(log),
                "colony_started": bool(report and report.get("GameStarted")),
                "authoritative_colony_simulation_ready": False, "full_mod_completion_verified": False,
                "integration_probe": probe, "colony_report": report, "package_manifest": manifest,
                # Verified game methods that carry other mods' patches, which the mod runs beside (--extra-mod-first).
                "other_mod_patches": probe.get("GameContractOtherModPatches") if isinstance(probe, dict) else other_mod_patches(log),
                "colony_owner": final_owner_report,
                "native_backend_observation": observer_report,
                "native_backend_observer_passed": observer_ok,
                "native_domain": domain_report, "bounded_native_domain_passed": domain_ok,
                "tile_hover": hover_report, "tile_hover_passed": hover_ok,
                "long_run": long_run, "release_run": getattr(args, "release_run", False) is True,
                "telemetry_stalled": telemetry_stalled,
                "telemetry_stall_reason": watch.reason if watch is not None else None,
                "development_telemetry": telemetry, "development_telemetry_passed": telemetry_ok,
                "load_save_fixture": {"path": str(load_fixture), "sha256": digest(load_fixture)} if load_fixture else None,
                "resume_save_fixture": {"path": str(resume_fixture), "sha256": digest(resume_fixture)} if resume_fixture else None,
                "altered_game_file": altered_file,
                "resume_refused": RESUME_REFUSED_MARKER in log if resume_fixture else None,
                "game_hashes": {p: digest(game / p) for p in (
                    "OxygenNotIncluded_Data/Managed/Assembly-CSharp.dll",
                    # Plugins/ up to build 744825, Plugins/x86_64/ since 763796.
                    next(p for p in ("OxygenNotIncluded_Data/Plugins/x86_64/libSimDLL.so", "OxygenNotIncluded_Data/Plugins/libSimDLL.so")
                         if (game / p).is_file() or p.endswith("Plugins/libSimDLL.so")))},
                **revision_fields(manifest),
                "command": arguments, "retained_game": retain_on_success,
            }
            write_json(output / "result.json", result)
            retain = retain_on_success
            print(f"{status}: {output / 'result.json'}")
            return_code = code
        finally:
            if not retain and not stopped_for_limit:
                stop_process(record)

    if private_display:
        result["private_display_cleanup_verified"] = not alive(display_record) and not alive(display_record.get("window_manager"))
        write_json(output / "result.json", result)
    return return_code


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--state", type=Path, default=DEFAULT_STATE)
    commands = parser.add_subparsers(dest="command", required=True)
    for action in ("setup", "start", "status", "stop", "stop-game"):
        commands.add_parser(action)
    capture = commands.add_parser("screenshot")
    capture.add_argument("--output", type=Path)
    inputs = commands.add_parser("input")
    inputs.add_argument("arguments", nargs=argparse.REMAINDER, help="xdotool arguments, e.g. key Escape")
    play = commands.add_parser("run")
    play.add_argument("--game-dir", type=Path, default=os.environ.get("ONI_GAME_DIR", str(DEFAULT_GAME)))
    play.add_argument("--package", type=Path, required=True)
    play.add_argument("--newer-game-control", action="store_true",
                      help="Control run: allow a game build newer than the package's newest supported build "
                           "(the package's own tolerated-newer-build check decides)")
    play.add_argument("--dlc-mask", type=int, choices=range(32), metavar="0..31",
                      help="Exact content selection: bits Spaced Out!, Frosty, Bionic, Prehistoric, Aquatic; 0 is base game")
    play.add_argument("--mode", choices=("menu", "presentation", "tile-hover", "snapshot-copy", "native-observer", "colony-owner", "colony-owner-load", "colony-owner-inactive", "native-configured-domain", "native-configured-water-domain", "native-configured-vacuum-domain", "native-domain", "native-solid-heat-domain", "native-mixed-domain", "native-mixed-heat-domain", "native-viscous-domain", "native-import-domain", "native-liquid-import-domain", "native-liquid-domain", "native-liquid-transfer-domain", "native-heat-domain", "native-liquid-heat-domain", "native-transfer-domain", "native-radius-domain", "native-rectangular-domain", "native-actor-domain", "native-liquid-actor-domain", "native-carbon-domain", "native-carbon-particle-domain", "native-breathing-read-domain", "native-pressure-read-domain", "native-liquid-pressure-read-domain", "native-conduction-domain", "native-gravity-domain", "native-liquid-gravity-domain", "native-checkpoint-domain", "native-paired-checkpoint-domain", "native-save-domain", "native-load-domain", "load-rejection", "colony-vanilla"), default="menu")
    play.add_argument("--frames", type=int, metavar="1..10000 (1..100000 with --long-run)",
                      help="Native frames to complete (default 30, or 30000 = ten ONI cycles with --long-run)")
    play.add_argument("--diagnostic-owner-frame-limit", type=int, metavar="1..100000",
                      help="Stop the owned game at the first observed absolute owner counter at/above this value; records a diagnostic stop, not scenario acceptance")
    play.add_argument("--timeout", type=int, metavar="30..7200 (30..172800 with --long-run)",
                      help="Game-side validation limit in seconds (default 600, or 172800 = 48 h with --long-run)")
    play.add_argument("--long-run", action="store_true",
                      help="Explicit development long run (about 30,000 frames is ten ONI cycles) in "
                           + ", ".join(LONG_RUN_MODES) + "; writes bounded development telemetry")
    play.add_argument("--release-run", action="store_true",
                      help="With --long-run and DLC mask 0/1, permit up to 3100000 frames/1209600 seconds for full release/floor windows; other acceptance gates still apply")
    play.add_argument("--telemetry-interval-frames", type=int, metavar="10..10000",
                      help=f"Native frames per development telemetry line (default {TELEMETRY_INTERVAL_DEFAULT}); requires --long-run")
    play.add_argument("--output", type=Path)
    play.add_argument("--keep-open", action="store_true")
    play.add_argument("--resolution", type=parse_resolution, default=(1280, 720), metavar="WxH",
                      help="Game window size (default 1280x720); e.g. 3840x2160 for captures on a 4K --gpu-display")
    play.add_argument("--inspection-seconds", type=int, choices=range(0,301), default=0, metavar="0..300",
                      help="Keep a completed colony visible for bounded mouse/visual inspection, then clean up normally")
    play.add_argument("--private-display", action="store_true", help="Keep the game on a separate disposable display, leaving Steam available for login")
    play.add_argument("--gpu-display", metavar="DISPLAY", default=os.environ.get("ONI_GPU_DISPLAY") or None,
                      help="Render the game on this hardware X display (e.g. :99, an NVIDIA headless server) instead of the "
                           "software-rendered desktop; defaults to $ONI_GPU_DISPLAY")
    play.add_argument("--resave-before-resume", action="store_true", help="Verify ordinary saving of an initially paused restored colony")
    play.add_argument("--save-colony", action="store_true", help="Also exercise ordinary colony save admission after a native scene")
    play.add_argument("--verify-natural-autosave",action="store_true",help="Wait for a real day-rollover autosave; requires native-domain and 3100..5000 frames")
    play.add_argument("--verify-persistent-actors",action="store_true",help="Save three live point actors; requires a gas/water source, source save or natural autosave, and at least eighty frames")
    play.add_argument("--subnormal-carbon-particle",action="store_true",help="Use the smallest positive binary32 parcel in the original CO2 particle scene")
    play.add_argument("--verify-transient-particles",action="store_true",help="Save an in-flight original CO2 particle and verify exact restore and one native deposition")
    play.add_argument("--verify-live-breathing",action="store_true",help="Place a real organic duplicant in the owned gas room, or observe its saved reload; source requires 20–25 frames")
    play.add_argument("--verify-save-io-recovery", action="store_true", help="Exercise a declined real disk write before the source colony save")
    play.add_argument("--mod-id", help="Stable private Dev mod identity; defaults to MixedAtmospheres.IntegrationProbe")
    play.add_argument("--extra-mod", type=Path, action="append", metavar="FOLDER",
                      help="Also install and enable this built mod folder (mod.yaml, mod_info.yaml, DLLs) after the package; repeatable")
    play.add_argument("--rephysicalized-breathing-plants", action="store_true",
                      help="Enable Rephysicalized plant breathing in this test profile for the crop check")
    play.add_argument("--extra-mod-first", type=Path, action="append", metavar="FOLDER",
                      help="Like --extra-mod, but the game loads this mod before the package; repeatable")
    play.add_argument("--altered-game-file", metavar="RELATIVE_PATH",
                      help="Test of the mod's file check: the run's own game folder holds a copy of this game file "
                           "(e.g. OxygenNotIncluded_Data/Managed/Assembly-CSharp-firstpass.dll) with bytes appended; "
                           "the installation is never written")
    play.add_argument("--resume-save", type=Path, metavar="SAVE",
                      help="menu mode only: the main menu resumes this colony save by itself (the game's AutoResumeSaveFile "
                           "preference); the run passes when the mod refuses the save before the game loads it, e.g. while "
                           "a stand-in that removed its patches keeps it off (--extra-mod-first, MA_OTHER_MOD_REMOVES_PATCHES=1)")
    play.add_argument("--moono", type=Path, metavar="PLAYER_DIR",
                      help="Run the game through this Moono player folder (OniMoono) instead of Unity's player, in the same sandbox")
    play.add_argument("--moono-tweaks", default="none", metavar="none|all|exact|default|NAME,...",
                      help="With --moono: its game tweaks (default none, the test default of Moono's own scripts; "
                      "default: no --game-tweak, so Moono's own defaults apply, as players run it)")
    play.add_argument("--moono-renderer", choices=MOONO_RENDERERS,
                      help="With --moono: its renderer (default: Moono chooses, Vulkan first on a discrete GPU)")
    play.add_argument("--moono-headless", action="store_true",
                      help="With --moono: its --headless (no window, no graphics, no X display; nothing is drawn or captured)")
    play.add_argument("--moono-tweaks-menu", action="store_true",
                      help="With --moono: keep its Moono Tweaks button on the main menu (default off, as in the original)")
    play.add_argument("--expected-refusal", action="append", metavar="TEXT",
                      help="A control run only: a mod log line holding TEXT, and the stack of an exception whose header holds it, "
                           "is the refusal the scenario asks for and not a failure; repeatable")
    play.add_argument("--reload-in-process", action="store_true", help="Return through the main menu and load again in the same Unity process; requires initial autosave control")
    play.add_argument("--load-save", type=Path, help="Completed private colony save for native-load-domain")
    play.add_argument("--vanilla-load", action="store_true", help="colony-owner-load: hand the save to ONI's own loader, which must refuse it")
    play.add_argument("--vanilla-choice", choices=("enable", "keep"), help="Exercise the import dialog on an ordinary ONI save")
    play.add_argument("--overwrite-save", action="store_true", help="colony-owner --save-colony: save halfway and again at the end to the same file")
    play.add_argument("--story-traits", type=world_code, metavar="CODE",
                      help="colony-owner or colony-vanilla: pin the story-trait code (4th world-coordinate field, e.g. V9)")
    play.add_argument("--mixing", type=world_code, metavar="CODE",
                      help="colony-owner or colony-vanilla: pin the mixing code (5th world-coordinate field, e.g. 0)")
    play.add_argument("--cluster", choices=(*BASE_CLUSTERS, *oni_dlc.PLANET_PACKS),
                      help="colony-owner starting asteroid. Ceres, Prehistoric and Aquatic need the matching --dlc-mask")
    play.add_argument("--floor", choices=FLOOR_ARENAS,
                      help="one fixed comparison arena of docs/base-game-floor.md: colony-vanilla (ONI's own simulation) or colony-owner")
    play.add_argument("--speed", type=int, choices=(1, 2, 3),
                      help="the game speed the colony keeps: 1 normal, 2 fast, 3 ultra (default: the game's own)")
    play.add_argument("--scenario", type=scenario_list,
                      help="In-game system scenarios, comma-separated (docs/colony-owner.md#scenarios)")
    args = parser.parse_args()
    if args.command == "run":
        long_run = args.long_run is True
        args.frames = (LONG_RUN_DEFAULT_FRAMES if long_run else 30) if args.frames is None else args.frames
        args.timeout = (LONG_RUN_TIMEOUT_LIMIT if long_run else 600) if args.timeout is None else args.timeout
        if reason := run_limits_error(args):
            parser.error(reason)
    if args.command=="run" and args.subnormal_carbon_particle and args.mode!="native-carbon-particle-domain" and not (args.verify_transient_particles and args.mode in ("native-domain","native-load-domain") and not args.verify_live_breathing):
        parser.error("Subnormal carbon input requires the carbon-particle scene or transient-particle save/load without a live producer")
    if args.command=="run" and args.verify_transient_particles and (args.mode not in ("native-domain","native-load-domain") or args.mode=="native-domain" and not args.save_colony or args.mode=="native-load-domain" and not args.resave_before_resume):
        parser.error("Transient particle validation requires a gas source save or a reload with a frame-zero resave")
    if args.command=="run" and args.verify_live_breathing and (args.mode not in ("native-domain","native-load-domain") or
            args.verify_persistent_actors or args.mode=="native-domain" and not 20<=args.frames<=25):
        parser.error("Live breathing requires a 20–25-frame gas source or its saved load, without fixture actors")
    if args.command=="run" and args.verify_persistent_actors and (args.mode not in ("native-domain","native-liquid-domain") or not (args.save_colony or args.verify_natural_autosave) or args.frames<80):
        parser.error("Persistent actor validation requires a gas/water source, a source save or natural autosave, and at least eighty frames")
    if args.command == "run" and args.verify_natural_autosave and (args.mode != "native-domain" or not 3100 <= args.frames <= 5000 or args.save_colony):
        parser.error("Natural autosave requires native-domain, 3100..5000 frames and no --save-colony")
    if args.command == "run" and args.mode in ("native-carbon-particle-domain", "native-breathing-read-domain") and args.frames < 30:
        parser.error("The CO2 particle and breathing-reader controls require at least 30 frames")
    if args.command == "run" and args.mode in ("native-actor-domain", "native-liquid-actor-domain") and args.frames < 80:
        parser.error("The registered actor scene requires at least 80 native frames")
    if args.command == "run" and (reason := unsupported_mode(args.mode)):
        print(f"oni_headless: {reason}", file=sys.stderr)
        return 2
    state = args.state.resolve()
    if args.command == "run" and args.reload_in_process and args.mode != "colony-owner-load" and (args.mode != "native-load-domain" or not args.resave_before_resume):
        parser.error("--reload-in-process requires colony-owner-load or native-load-domain --resave-before-resume")
    if args.command == "run" and args.resave_before_resume and (args.mode not in ("native-load-domain", "colony-owner-load") or args.vanilla_load):
        parser.error("--resave-before-resume requires native-load-domain or a mod-owned colony-owner-load")
    if args.command == "run" and args.vanilla_choice and (args.mode != "colony-owner-load" or args.vanilla_load or
            args.reload_in_process or args.resave_before_resume or args.overwrite_save or args.scenario or args.long_run):
        parser.error("--vanilla-choice requires a standalone colony-owner-load of an ONI save")
    if args.command == "run" and args.verify_save_io_recovery and (args.mode != "native-save-domain" or args.frames<16):
        parser.error("--verify-save-io-recovery requires native-save-domain and at least sixteen frames")
    if args.command == "run" and args.save_colony and (not (args.mode.startswith("native-") or args.mode in ("colony-owner", "colony-owner-load", "colony-vanilla")) or args.mode in ("native-observer", "native-load-domain")):
        parser.error("--save-colony requires an owner colony, a vanilla colony or an initial native domain scene")
    if args.command == "run" and isinstance(getattr(args, "cluster", None), str) and args.mode != "colony-owner":
        parser.error("--cluster needs --mode colony-owner")
    if args.command == "run" and (isinstance(getattr(args, "story_traits", None), str) or isinstance(getattr(args, "mixing", None), str)) and args.mode not in ("colony-owner", "colony-vanilla"):
        parser.error("--story-traits and --mixing need --mode colony-owner or colony-vanilla")
    if args.command == "run" and getattr(args, "scenario", None) and args.mode not in ("colony-owner", "colony-vanilla"):
        if args.mode != "colony-owner-load" or args.scenario not in LOAD_SCENARIOS:
            parser.error("--scenario needs --mode colony-owner, a supported vanilla scenario, or a save reload fixture")
    if args.command == "run" and args.mode == "colony-vanilla" and getattr(args, "scenario", None) and args.scenario not in VANILLA_SCENARIOS:
        parser.error("--mode colony-vanilla runs only the scenarios " + ", ".join(VANILLA_SCENARIOS))
    if args.command == "run":
        has_floor, has_scenario = getattr(args, "floor", None) is not None, bool(getattr(args, "scenario", None))
        if (args.mode == "colony-vanilla" and has_floor == has_scenario) or (has_floor and has_scenario) or (has_floor and args.mode not in ("colony-vanilla", "colony-owner")):
            parser.error("--mode colony-vanilla needs --floor or a scenario; --floor needs colony-vanilla or colony-owner, without --scenario")
    if args.command == "run" and (bool(args.load_save) != (args.mode in ("native-load-domain", "colony-owner-load")) or (args.load_save and not args.load_save.is_file())):
        parser.error("native-load-domain requires --load-save pointing to a completed colony save; other modes cannot use it")
    state.mkdir(parents=True, exist_ok=True, mode=0o700)
    os.chmod(state, 0o700)
    if args.command in LOCKED_COMMANDS:
        with locked(state / LOCK_NAME):
            # Read session.json only while holding the shared lock.
            return locked_command(args, state, read_session(state))
    session = read_session(state)
    if args.command == "status":
        print(json.dumps({"state": str(state), "display": session.get("display"),
                          "processes": {name: (process_group_alive if name == "game" else alive)(session.get(name))
                                        for name in ("xvfb", "wm", "steam", "vnc", "web", "game")},
                          "latest_run": session.get("latest_run"), "steam_authentication": "check Steam UI"}, indent=2))
    elif args.command == "screenshot":
        path = args.output or Path(tempfile.gettempdir()) / f"oni-desktop-{secrets.token_hex(4)}.png"
        screenshot(state, session, path.resolve())
        print(path.resolve())
    elif args.command == "input":
        run_checked([str(state / "tools/desktop/usr/bin/xdotool"), *args.arguments], env=desktop_env(state, session))
    return 0


def locked_command(args, state: Path, session: dict) -> int:
    if args.command == "setup":
        setup(state)
    elif args.command == "start":
        start(state)
    elif args.command in ("stop", "stop-game"):
        for name in (("game", "game_display") if args.command == "stop-game" else ("game", "game_display", "steam", "web", "vnc", "wm", "xvfb")):
            if name == "game_display": stop_private_display(session.get(name))
            else: stop_process(session.get(name))
        print("Stopped owned processes; profiles and evidence retained.")
    elif args.command == "run":
        with cleanup_on_termination():
            return playtest(args, state, session)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f"oni_headless: {error}", file=sys.stderr)
        sys.exit(2)
