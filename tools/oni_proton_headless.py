#!/usr/bin/env python3
"""Test the licensed Windows ONI player under Proton on a Linux virtual display.

Uses the existing private authenticated Steam client, a fresh Wine prefix and
profile, and the same evidence gates as native Linux/Windows runs. Proton
evidence is WindowsPlayer evidence on Linux, not a test on the Windows OS.
"""
from __future__ import annotations

import argparse
from datetime import datetime, timezone
import json
import math
import os
from pathlib import Path, PureWindowsPath
import re
import secrets
import shutil
import struct
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import oni_headless as common
from oni_native_domain_evidence import native_domain_passed
from oni_native_matrix import SCENES

PLATFORM = "WindowsPlayer"
MOD_ID = "MixedAtmospheres.IntegrationProbe"
CONFIGURED_MODES = ("native-configured-domain", "native-configured-water-domain", "native-configured-vacuum-domain")
OWNER_MODES = ("colony-owner", "colony-owner-load")
FORWARD_MODES = ("menu", "colony-owner-inactive")
MODES = tuple(SCENES.values()) + CONFIGURED_MODES + OWNER_MODES + FORWARD_MODES + ("native-load-domain",)
BASE_GAME_DISABLED_DLC = common.oni_dlc.DLC_IDS
# The one Wine gap accepted at the player's exit (see proton_exit_abort).
WINE_EXIT_ABORT = "UIAutomationCore.DLL.UiaDisconnectAllProviders"
UNITY_SHUTDOWN_COMPLETE = "Input System module state changed to: Shutdown."
# A single asynchronous offline-account warning can land just after shutdown.
# Match the whole Unity log line, never an exception or its stack trace.
OFFLINE_RETRY_LIMIT = re.compile(
    r"\[(?P<clock>(?:[01][0-9]|2[0-3]):[0-5][0-9]:[0-5][0-9])\.[0-9]{3}\] "
    r"\[[0-9]+\] \[WARNING\] (?P=clock) KleiAccount: Max Retries \(3\) reached\. Disabling KleiAccount\.\.\."
)


def proton_exit_abort(output: Path, log: str, player_exit: int = 1) -> bool:
    """Recognise Wine's known abort only after Unity completed shutdown."""
    aborts = [line for file in sorted(output.glob("steam-*.log"))
              for line in file.read_text(errors="replace").splitlines() if "to unimplemented function" in line]
    if not aborts or not all(line.rstrip().endswith("to unimplemented function " + WINE_EXIT_ABORT + ", aborting")
                             for line in aborts):
        return False
    before, _, tail = log.rstrip("\r\n").rpartition("\n")
    if tail.strip() == UNITY_SHUTDOWN_COMPLETE:
        return True
    return (player_exit == 1 and OFFLINE_RETRY_LIMIT.fullmatch(tail) is not None
            and before.rstrip("\r\n").rsplit("\n", 1)[-1] == UNITY_SHUTDOWN_COMPLETE)


def base_game_preferences(profile: Path) -> None:
    # The normal main-menu DLC toggle persists <id>.ENABLED in KPlayerPrefs.
    # This is a fresh disposable profile; no entitlement or game code changes.
    common.oni_dlc.write_preferences(profile, 0)


def windows_path(path: Path) -> str:
    return "Z:\\" + str(path.resolve()).lstrip("/").replace("/", "\\")


def host_save_path(value: str, output: Path) -> Path:
    """Resolve only saves inside this invocation, never another prefix/profile."""
    path = PureWindowsPath(value)
    if not path.is_absolute() or ".." in path.parts:
        raise ValueError("Expected an absolute private Windows save path")
    if path.drive.upper() == "C:":
        candidate = output / "compatdata/pfx/drive_c" / Path(*path.parts[1:])
    elif path.drive.upper() == "Z:":
        candidate = Path("/") / Path(*path.parts[1:])
    else:
        raise ValueError("Expected a private C: or Z: save path")
    candidate = candidate.resolve()
    if not candidate.is_relative_to(output.resolve()) or not candidate.is_file():
        raise ValueError("Windows save escaped this invocation or does not exist")
    return candidate


def private_output(output: Path, protected: tuple[Path, ...]) -> None:
    if output.exists():
        raise ValueError("Use a fresh output directory")
    if any(output.is_relative_to(path) or path.is_relative_to(output) for path in protected):
        raise ValueError("Keep the private run outside the game, Steam state, package and Proton tool")


def sandbox_command(home: Path, state: Path, output: Path, game: Path,
                    proton: Path, tail: list[str]) -> list[str]:
    # Steam IPC stays in the host PID namespace, /tmp and /dev/shm. Only the
    # disposable profile/evidence and Proton's dist.lock/fixups are writable.
    return ["bwrap", "--die-with-parent", *common.root_binds(),
            "--bind", str(home), str(Path.home()), "--bind", str(output), str(output),
            "--ro-bind", str(state), str(state), "--ro-bind", str(game), str(game),
            # A Steam-installed Proton lies inside state. Mount its writable
            # tool directory after its read-only parents so dist.lock works.
            "--bind", str(proton), str(proton), "--bind", "/tmp", "/tmp",
            "--bind", "/proc", "/proc", "--dev-bind", "/dev", "/dev",
            "--chdir", str(game), "--setenv", "HOME", str(Path.home()),
            "--setenv", "XDG_CONFIG_HOME", str(home / ".config"),
            "--setenv", "XDG_DATA_HOME", str(home / ".local/share"),
            "--setenv", "XDG_CACHE_HOME", str(home / ".cache"),
            "--setenv", "XDG_RUNTIME_DIR", str(output / "runtime"),
            "--unsetenv", "DBUS_SESSION_BUS_ADDRESS", str(proton / "proton"), *tail]


def game_env(state: Path, output: Path, game: Path, display: str, *, gpu: bool = False) -> dict:
    env = dict(os.environ)
    # Desktop extraction libraries are for Xvfb/scrot, not Proton's Wine.
    for key in ("WAYLAND_DISPLAY", "LD_LIBRARY_PATH", "WINEPREFIX", "WINESERVER"):
        env.pop(key, None)
    env.update(DISPLAY=display, XAUTHORITY=str(output / "Xauthority"), LIBGL_ALWAYS_SOFTWARE="1",
        STEAM_COMPAT_CLIENT_INSTALL_PATH=str(state / "steam-home/.local/share/Steam"),
        STEAM_COMPAT_DATA_PATH=str(output / "compatdata"), STEAM_COMPAT_INSTALL_PATH=str(game),
        STEAM_COMPAT_APP_ID="457140", SteamAppId="457140", SteamGameId="457140",
        PROTON_USE_WINED3D=env.get("PROTON_USE_WINED3D", "1"), WINEDEBUG="-all", PROTON_LOG="1", PROTON_LOG_DIR=str(output))
    if gpu:
        for key in ("LIBGL_ALWAYS_SOFTWARE","LP_NUM_THREADS","XAUTHORITY"):env.pop(key,None)
    return env


def compatibility_settings(env: dict) -> dict:
    # Record only the nonsecret runtime switches used by these controlled
    # comparisons. Never serialize the inherited process environment.
    keys = ("MONOMOD_RunningOnWine", "MONOMOD_DMDType", "PROTON_USE_WINED3D", "WINEDEBUG")
    return {key: env[key] for key in keys if key in env}


def start_display(state: Path, output: Path, gpu_display: str | None = None) -> tuple[dict | None, str, dict]:
    if gpu_display:
        desktop=common.desktop_env(state,{"display":gpu_display},gpu=True)
        subprocess.run(["xdpyinfo"],env=desktop,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE,check=True,timeout=15)
        return None,gpu_display,desktop
    return common.start_private_display(state, output)


def initialize_prefix(command: list[str], output: Path, env: dict) -> None:
    # Proton takes pfx.lock before creating the prefix itself. Its parent is
    # normally supplied by Steam; a direct private invocation must create it.
    (output / "compatdata").mkdir(mode=0o700)
    record = common.spawn(command, output / "prefix-initialization.log", env)
    try:
        deadline = time.monotonic() + 180
        while common.alive(record):
            if time.monotonic() > deadline:
                raise TimeoutError("Private Proton prefix initialization timed out")
            time.sleep(.2)
        if common.CHILDREN[record["pid"]].wait(timeout=5) != 0:
            raise RuntimeError("Private Proton prefix initialization failed; inspect its log")
    finally:
        common.stop_process(record)


def new_colony_defaults_passed(owner: dict | None) -> bool:
    if not isinstance(owner, dict):
        return False
    pipes = owner.get("PipeSave")
    return (type(owner.get("OwnerConfigFlags")) is int and owner["OwnerConfigFlags"] == 29 and isinstance(pipes, dict)
            and pipes.get("Active") is True and pipes.get("AuditClosed") is True)


def domain_options(args) -> dict:
    mode = args.mode
    return dict(expected_platform=PLATFORM,mixed_phase=mode in ("native-mixed-domain", "native-mixed-heat-domain", "native-viscous-domain"),
        configured=mode in CONFIGURED_MODES, vacuum=mode=="native-configured-vacuum-domain",
        initial_inventory=mode in ("native-import-domain", "native-liquid-import-domain"), liquid=mode in ("native-liquid-pressure-read-domain", "native-liquid-domain", "native-liquid-import-domain", "native-configured-water-domain"), liquid_transfers=mode == "native-liquid-transfer-domain",
        solid_heat=mode=="native-solid-heat-domain", heat=mode in ("native-heat-domain", "native-mixed-heat-domain"), liquid_heat=mode == "native-liquid-heat-domain",
        transfers=mode in ("native-transfer-domain", "native-radius-domain", "native-rectangular-domain"), radial_consumption=mode == "native-radius-domain", rectangular_consumption=mode == "native-rectangular-domain", actors=mode in ("native-actor-domain", "native-liquid-actor-domain"),
        liquid_actors=mode == "native-liquid-actor-domain", pressure_read=mode in ("native-pressure-read-domain", "native-liquid-pressure-read-domain"), breathing_read=mode == "native-breathing-read-domain", carbon_particle=mode == "native-carbon-particle-domain", carbon=mode == "native-carbon-domain",
        conduction=mode in ("native-conduction-domain", "native-mixed-heat-domain"), gravity=mode == "native-gravity-domain",
        liquid_gravity=mode == "native-liquid-gravity-domain",
        checkpoint=mode in ("native-checkpoint-domain", "native-paired-checkpoint-domain"),
        persistent_actors=getattr(args,"verify_persistent_actors",False) is True,
        live_breathing=getattr(args,"verify_live_breathing",False) is True,
        transient_particles=getattr(args,"verify_transient_particles",False) is True,
        subnormal_carbon_particle=getattr(args,"subnormal_carbon_particle",False) is True,
        paired=mode == "native-paired-checkpoint-domain", natural_autosave=getattr(args,"verify_natural_autosave",False) is True, saved=mode == "native-save-domain" or args.save_colony or getattr(args,"verify_natural_autosave",False) is True,
        restored=mode == "native-load-domain", save_io_recovery=args.verify_save_io_recovery,
        reload_in_process=args.reload_in_process)


def optional_json(path: Path) -> dict | None:
    try:
        return common.read_json(path)
    except (OSError, json.JSONDecodeError):
        return None


LEDGER_BOUND = 1e-8


def colony_owner_passed(owner: dict | None) -> bool:
    """Require actual owned frames, closed ledgers, and completed scenario checks."""
    if not isinstance(owner, dict) or owner.get("State") != 1 or owner.get("Faulted") is not False or owner.get("Error") != "":
        return False
    if not all(type(owner.get(key)) is int and owner[key] > 0 for key in ("CompletedFrames", "OwnedCells", "Publications")):
        return False
    # 1e-8 (user decision 2026-11-25, docs/completion-plan.md): the figures are the largest relative ledger
    # difference of the colony's whole life, saved with it, and the owner itself stops a colony at 1e-8
    # mass. Until then this runner asked 1e-12, which a player's colony of 70 cycles no longer met
    # although it loaded, ran and saved without an error (docs/playtest-1.13.8.md).
    for key in ("MaximumRelativeMassError", "MaximumRelativeEnergyError"):
        value = owner.get(key)
        if type(value) not in (float, int) or not math.isfinite(value) or not 0 <= value <= LEDGER_BOUND:
            return False
    if owner.get("PresentationError") or owner.get("RendererError"):
        return False
    return all(item.get("Passed") is True for item in owner.get("Scenarios", []))


def owner_timing(samples: list[dict]) -> dict:
    def statistics(values):
        values = sorted(values)
        return None if not values else dict(samples=len(values), mean=sum(values)/len(values),
            p95=values[math.ceil(.95*len(values))-1], maximum=values[-1])
    adjacent = [(a, b) for a, b in zip(samples, samples[1:])
                if a["session"] == b["session"] and b["frame"] == a["frame"] + 1]
    return dict(owner_milliseconds=statistics([s["owner_ms"] for s in samples]),
        observed_milliseconds=statistics([(b["wall"]-a["wall"])*1000 for a,b in adjacent]),
        sampled_frames=len(samples), nonadjacent_intervals=max(0,len(samples)-1-len(adjacent)))


def validate_arguments(args) -> None:
    inspection = getattr(args, "inspection_seconds", 0)
    if type(inspection) is not int or not 0 <= inspection <= 300 or (inspection and getattr(args, "mode", None) == "menu" and not getattr(args,"settings_open",None)):
        raise ValueError("Completed inspection requires 1..300 seconds and a colony mode")
    if getattr(args,"subnormal_carbon_particle",False) is True and args.mode!="native-carbon-particle-domain" and not (getattr(args,"verify_transient_particles",False) is True and args.mode in ("native-domain","native-load-domain") and not getattr(args,"verify_live_breathing",False)):
        raise ValueError("Subnormal carbon input requires the carbon-particle scene or transient-particle save/load without a live producer")
    if getattr(args,"verify_transient_particles",False) is True and (args.mode not in ("native-domain","native-load-domain") or args.mode=="native-domain" and not args.save_colony or args.mode=="native-load-domain" and not args.resave_before_resume):
        raise ValueError("Transient particle validation requires a gas source save or a reload with a frame-zero resave")
    if getattr(args,"verify_live_breathing",False) is True and (args.mode not in ("native-domain","native-load-domain") or
            getattr(args,"verify_persistent_actors",False) is True or args.mode=="native-domain" and not 20<=args.frames<=25):
        raise ValueError("Live breathing requires a 20–25-frame gas source or its saved load, without fixture actors")
    if getattr(args,"graphics_api","glcore") not in ("glcore","d3d11"):
        raise ValueError("Graphics API must be glcore or d3d11")
    if getattr(args,"verify_persistent_actors",False) is True and (args.mode not in ("native-domain","native-liquid-domain") or
            not (args.save_colony or getattr(args,"verify_natural_autosave",False) is True) or args.frames<80):
        raise ValueError("Persistent actor validation requires a gas/water source, a source save or natural autosave, and at least eighty frames")
    if getattr(args,"verify_natural_autosave",False) is True and (args.mode != "native-domain" or not 3100 <= args.frames <= 5000 or args.save_colony):
        raise ValueError("Natural autosave requires native-domain, 3100..5000 frames and no manual source save")
    if args.mode in ("native-carbon-particle-domain", "native-breathing-read-domain") and args.frames < 30:
        raise ValueError("The CO2 particle and breathing-reader controls require at least 30 frames")
    if args.mode in ("native-actor-domain", "native-liquid-actor-domain") and args.frames < 80:
        raise ValueError("Registered actor scenes require at least 80 frames")
    if bool(args.load_save) != (args.mode in ("native-load-domain", "colony-owner-load")):
        raise ValueError("A load mode requires --load-save; other scenes cannot use it")
    if args.load_save and not args.load_save.is_file():
        raise ValueError("--load-save must name an existing completed colony save")
    if isinstance(getattr(args, "vanilla_choice", None), str) and (args.mode != "colony-owner-load" or args.reload_in_process or
            args.resave_before_resume or getattr(args, "scenario", None)):
        raise ValueError("--vanilla-choice requires a standalone colony-owner-load of an ONI save")
    if args.resave_before_resume and args.mode not in ("native-load-domain", "colony-owner-load"):
        raise ValueError("--resave-before-resume requires native-load-domain or colony-owner-load")
    if args.reload_in_process and args.mode != "colony-owner-load" and (args.mode != "native-load-domain" or not args.resave_before_resume):
        raise ValueError("--reload-in-process requires colony-owner-load or native-load-domain --resave-before-resume")
    if args.verify_save_io_recovery and (args.mode != "native-save-domain" or args.frames < 16):
        raise ValueError("Save I/O recovery requires native-save-domain and at least sixteen frames")
    if args.save_colony and args.mode in ("native-load-domain", *FORWARD_MODES):
        raise ValueError("--save-colony requires an initial domain scene")
    if getattr(args, "cluster", None) and args.mode != "colony-owner":
        raise ValueError("--cluster requires colony-owner")
    if getattr(args, "scenario", None) and args.mode != "colony-owner":
        if args.mode != "colony-owner-load" or args.scenario not in common.LOAD_SCENARIOS:
            raise ValueError("--scenario requires colony-owner or a save reload fixture")
    if getattr(args,"quit_from_menu",False) and (args.mode not in OWNER_MODES or inspection):
        raise ValueError("--quit-from-menu requires an owner mode without inspection")
    settings_preset=getattr(args,"settings_preset",None)
    if settings_preset and (args.mode not in OWNER_MODES or not settings_preset.is_file()):
        raise ValueError("--settings-preset requires an owner mode and an existing preset file")


def cleanup_run(record, xvfb, prefix_started: bool, proton: Path, output: Path) -> None:
    errors = []
    try:
        common.stop_process(record)
    except BaseException as error:
        errors.append("game: " + repr(error))
    try:
        if prefix_started and (output / "compatdata/pfx").is_dir():
            env = dict(os.environ, WINEPREFIX=str(output / "compatdata/pfx"), WINEDEBUG="-all")
            env.pop("LD_LIBRARY_PATH", None)
            server=str(proton / "files/bin/wineserver")
            killed=subprocess.run([server,"-k"],env=env,check=False,timeout=30,
                                  stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
            # Wine returns 1 when no server exists. Confirm retirement with a
            # bounded wait; neither a real kill error nor a lingering prefix
            # server can be treated as successful cleanup.
            if killed.returncode not in (0,1) or (killed.returncode==1 and killed.stderr):
                raise subprocess.CalledProcessError(killed.returncode,[server,"-k"],stderr=killed.stderr)
            subprocess.run([server,"-w"],env=env,check=True,timeout=30,
                           stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
    except BaseException as error:
        errors.append("private Wine prefix: " + repr(error))
    try:
            common.stop_private_display(xvfb)
    except BaseException as error:
        errors.append("private Xvfb: " + repr(error))
    if errors:
        raise RuntimeError("Run cleanup failed: " + "; ".join(errors))


def check_replay_capture(output: Path, required_frames: int, require_exposed_vents: bool = False) -> dict:
    journals = list(output.glob("inputs-*.txt"))
    diseases = list(output.glob("diseases-*.bin"))
    if len(journals) != 1 or len(diseases) != 1:
        raise ValueError("Expected one owner journal and one disease table")
    table = diseases[0].read_bytes()
    if len(table) < 12:
        raise ValueError("Truncated disease table")
    count, growth, elements = struct.unpack_from("<III", table)
    if growth != count * elements or len(table) != 12 + 48 * count + 32 * growth:
        raise ValueError("Incomplete disease table")
    with journals[0].open("rb") as stream:
        header = stream.readline().split()
        if len(header) != 4 or header[0] != b"session" or header[2] != b"restored_frames":
            raise ValueError("Missing restored owner frame")
        restored = int(header[3])
        advanced = 0
        vent_cells = peak_vent_cells = 0
        exposed_ticks = 0
        for line in stream:
            if line.rstrip() == b"vents" or line.startswith(b"vents "):
                vent_cells = len(line.split()) - 1
                continue
            if not line.startswith(b"frame "):
                continue
            fields = line.split()
            if len(fields) < 6 or fields[2] != b"flush" or fields[3] not in (b"0", b"1"):
                raise ValueError("Malformed owner frame")
            if fields[3] == b"0":
                advanced += 1
                if advanced <= required_frames and vent_cells:
                    peak_vent_cells = max(peak_vent_cells, vent_cells)
                    exposed_ticks += 1
                if int(fields[1]) != restored + advanced:
                    raise ValueError("Gap in owner replay frames")
    if advanced < required_frames:
        raise ValueError(f"Captured {advanced} of {required_frames} requested frames")
    if require_exposed_vents and exposed_ticks == 0:
        raise ValueError("No advanced frame saw the expected exposed surface")
    return {"restored_frame": restored, "advanced_frames": advanced,
            "ticks_with_exposed_vents": exposed_ticks, "peak_exposed_vents": peak_vent_cells}


def playtest(args, state: Path, session: dict) -> int:
    dlc_mask = getattr(args, "dlc_mask", None)
    if dlc_mask is not None:
        common.oni_dlc.ids_for_mask(dlc_mask)
        if args.mode == "menu":
            raise ValueError("--dlc-mask requires a colony mode with runtime content verification")
    validate_arguments(args)
    inspection_seconds = getattr(args, "inspection_seconds", 0)
    package, game, proton = args.package.resolve(), args.game_dir.resolve(), args.proton.resolve()
    manifest = common.verify_package(package, "win-x64")
    if common.release_mode_error(manifest, args.mode):
        raise ValueError(common.release_mode_error(manifest, args.mode))
    if args.mode != "menu" and manifest.get("native_observer_enabled") is not True:
        raise ValueError("Native scenes require a Windows package built with --native-observer")
    if (game / "OxygenNotIncluded.exe").read_bytes()[:2] != b"MZ":
        raise ValueError("Supply the licensed Windows ONI installation")
    build = common.mod_identity.installed_build(game, "windows-x64")
    reference = common.mod_identity.GAME_BUILDS[build]
    native_image = "OxygenNotIncluded_Data/Plugins/x86_64/SimDLL.dll"
    game_hashes = {"OxygenNotIncluded_Data/Managed/Assembly-CSharp.dll": reference["WindowsManaged"],
                   native_image: common.digest(game / native_image)}
    if game_hashes[native_image] != reference["WindowsNative"]:
        raise ValueError(f"The installed Windows simulator does not match build {build}")
    for name in ("proton", "version", "files/bin/wineserver"):
        if not (proton / name).is_file():
            raise ValueError("Supply a complete installed Proton tool directory")
    if not common.alive(session.get("steam")):
        raise RuntimeError("Start the private Steam client and sign in first")
    common.steam_offline(state, session)
    if common.alive(session.get("game")):
        raise RuntimeError("Another retained game is running")
    run_id = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ") + "-" + secrets.token_hex(3)
    output = (args.output or common.ROOT / "artifacts/proton-runs" / run_id).resolve()
    private_output(output, (game, proton, package, state))
    output.mkdir(parents=True, mode=0o700)
    home = output / "home"
    home.mkdir(mode=0o700)
    (home / ".steam").symlink_to(state / "steam-home/.steam")
    (output / "runtime").mkdir(mode=0o700)
    result = {"kind": "actual-unity-colony-owner-proton-run" if args.mode in OWNER_MODES else "actual-unity-bounded-native-proton-run", "status": "initializing", "exit_code": 2,
        "mode": args.mode, "output": str(output), "host_platform": "linux", "target_platform": PLATFORM,
        "actual_windows_os": False, "real_unity_player": False, "software_rendering": not getattr(args,"gpu_display",None),
        "first_playable_colony_passed": False, "whole_colony_fluid_authority": False,
        "authoritative_colony_simulation_ready": False, "full_mod_completion_verified": False,
        "package_manifest": manifest, "game_hashes": game_hashes, "game_build": build,
        "proton_version": (proton / "version").read_text().strip(), **common.revision_fields(manifest)}
    common.write_json(output / "result.json", result)
    xvfb = record = None
    prefix_started = False
    try:
        xvfb, display, desktop = start_display(state, output,getattr(args,"gpu_display",None))
        env = game_env(state, output, game, display,gpu=bool(getattr(args,"gpu_display",None)))
        env = owner_environment(env, args)
        if args.mode in OWNER_MODES:
            # Defaults and saved settings must stand on their own in this route.
            result["owner_environment_overrides"] = bool(getattr(args,"spaced_out_control",False) or getattr(args,"exact_storage_control",False))
            result["experimental_spaced_out_control"] = bool(getattr(args,"spaced_out_control",False))
            result["exact_storage_control"] = bool(getattr(args,"exact_storage_control",False))
            result["native_clock_control"] = bool(getattr(args,"native_clock_control",False))
        env=owner_fault_environment(env,args,output,result)
        env=storage_heat_environment(env,args,output,result)
        measured=measurement_environment(getattr(args,"measurement_env",None) or [])
        capture_inputs = getattr(args, "capture_inputs", False) or getattr(args, "require_exposed_vents", False)
        if capture_inputs:
            if args.mode != "colony-owner-load":
                raise ValueError("--capture-inputs requires colony-owner-load")
            measured["MA_COLONY_INPUT_JOURNAL_DIR"] = windows_path(output)
        if measured:
            env.update(measured)
            result["measurement_environment"]=measured
            if args.mode in OWNER_MODES:result["owner_environment_overrides"]=True
        settings_preset=getattr(args,"settings_preset",None)
        if settings_preset:
            preset_hash=common.digest(settings_preset)
            preset_fixture=output/"input-settings.json"
            shutil.copy2(settings_preset,preset_fixture)
            if common.digest(preset_fixture)!=preset_hash or common.digest(settings_preset)!=preset_hash:
                raise ValueError("Source settings preset changed during staging")
            env["MA_COLONY_SETTINGS_PRESET"]=windows_path(preset_fixture)
            result["settings_preset_fixture"]={"source":str(settings_preset.resolve()),"sha256":preset_hash}
            result["owner_environment_overrides"]=True
        if getattr(args,"settings_open",None):
            env["MA_SETTINGS_OPEN"]=args.settings_open
            result["settings_window_control"]=args.settings_open
            if args.mode in OWNER_MODES:result["owner_environment_overrides"]=True
        if getattr(args,"trace_shutdown",False):
            env["MA_WINDOWS_SHUTDOWN_TRACE"]=windows_path(output/"windows-shutdown.log")
            result["shutdown_trace_control"]=True
            if args.mode in OWNER_MODES:result["owner_environment_overrides"]=True
        result["compatibility_environment"] = compatibility_settings(env)
        result["display"] = display
        prefix_started = True
        initialize_prefix(sandbox_command(home, state, output, game, proton, ["run", "wineboot", "-u"]), output, env)
        profile = output / "compatdata/pfx/drive_c/users/steamuser/Documents/Klei/OxygenNotIncluded"
        if not profile.resolve().is_relative_to(output):
            raise ValueError("Proton profile escaped this run")
        mod = profile / "mods/Dev" / MOD_ID
        common.stage_package(package, mod, manifest, "win-x64")
        mod = common.validation_folder(mod, manifest, build, args.newer_game_control)
        if dlc_mask is not None:
            common.oni_dlc.write_preferences(profile, dlc_mask)
            result["requested_dlc"] = common.oni_dlc.selection(dlc_mask)
        elif args.mode in OWNER_MODES:
            base_game_preferences(profile)
            result["disabled_dlc_preferences"] = list(BASE_GAME_DISABLED_DLC)
        mods = [{
            "label": {"distribution_platform": "Dev", "id": MOD_ID, "title": "Mixed Atmospheres - Integration Probe",
                      "version": common.mono_label_version(MOD_ID)}, "status": 1, "enabled": True,
            "enabledForDlc": ["", *common.oni_dlc.DLC_IDS], "crash_count": 0, "reinstall_path": None,
            "staticID": MOD_ID}]
        # Other mods around the package, as on the Linux runner (a player's own mod list and its order).
        breathing_plants = getattr(args, "rephysicalized_breathing_plants", False) is True
        common.add_extra_mods(mods, profile / "mods/Dev", getattr(args, "extra_mod", None), getattr(args, "extra_mod_first", None),
                              breathing_plants=breathing_plants)
        result["requested_breathing_plants"] = breathing_plants
        result["mods"] = [entry["label"]["id"] for entry in mods]
        common.write_json(profile / "mods/mods.json", {"version": 1, "mods": mods})
        load_fixture = None
        if args.load_save:
            source_hash = common.digest(args.load_save)
            load_fixture = output / "input-colony.sav"
            shutil.copy2(args.load_save, load_fixture)
            if common.digest(load_fixture) != source_hash or common.digest(args.load_save) != source_hash:
                raise ValueError("Source colony changed during staging")
            result["load_save_fixture"] = {"source": str(args.load_save.resolve()), "path": str(load_fixture), "sha256": source_hash}
        if args.mode != "menu":
            common.write_json(mod / "colony-validation.json", {
            "Mode": args.mode, "AutoStartNewColony": True, "ReuseGeneratedWorld": False,
            "CompletedFrames": args.frames, "TimeoutSeconds": args.timeout, "QuitWhenComplete": not inspection_seconds,
            "Seed": "147147", "ColonyName": "MA-Proton-" + run_id,
            "LoadSavePath": windows_path(load_fixture) if load_fixture else "",
            "SaveOnComplete": args.save_colony, "SaveBeforeResume": args.resave_before_resume,
            **({"VanillaChoice": args.vanilla_choice} if isinstance(getattr(args, "vanilla_choice", None), str) else {}),
                "VerifySaveIoRecovery": args.verify_save_io_recovery, "ReloadInProcess": args.reload_in_process,
                **({"VerifyNaturalAutosave": True} if getattr(args,"verify_natural_autosave",False) is True else {}),
                **({"VerifyPersistentActors": True} if getattr(args,"verify_persistent_actors",False) is True else {}),
                **({"VerifyLiveBreathing": True} if getattr(args,"verify_live_breathing",False) is True else {}),
                **({"VerifyTransientParticles": True} if getattr(args,"verify_transient_particles",False) is True else {}),
                **({"SubnormalCarbonParticle": True} if getattr(args,"subnormal_carbon_particle",False) is True else {}),
                **({"Scenario": args.scenario} if getattr(args, "scenario", None) else {}),
                **({"Cluster": common.oni_dlc.cluster_layout(args.cluster, dlc_mask)} if getattr(args, "cluster", None) else {}),
                **({"Speed": args.speed} if getattr(args, "speed", None) else {})})
            if dlc_mask is not None:
                configuration=common.read_json(mod / "colony-validation.json")
                configuration["DlcMask"]=dlc_mask
                common.write_json(mod / "colony-validation.json",configuration)
            if getattr(args,"quit_from_menu",False):
                configuration=common.read_json(mod / "colony-validation.json")
                configuration["QuitFromMainMenu"]=True
                common.write_json(mod / "colony-validation.json",configuration)
        graphics_api = getattr(args,"graphics_api","glcore")
        command = sandbox_command(home, state, output, game, proton,
            ["run", windows_path(game / "OxygenNotIncluded.exe"), "-force-" + graphics_api, "-screen-fullscreen", "0",
             "-screen-width", "1280", "-screen-height", "720", "-logFile", windows_path(output / "Player.log")])
        result.update(status="running", command=command, graphics_api=graphics_api)
        common.write_json(output / "result.json", result)
        record = common.spawn(command, output / "console.log", env)
        session.update(game=record, latest_run=str(output))
        common.write_json(state / "session.json", session)
        print(f"WindowsPlayer under Proton PID {record['pid']}; evidence: {output}", flush=True)
        deadline = time.monotonic() + args.timeout + 60 + inspection_seconds
        inspection_started = None
        colony_file = mod / "game-contract-local/colony-validation/colony-validation.json"
        owner_samples = []
        completion_seen = None
        timed_out = False
        stopped_for_mod_failure = False
        menu_seen = None
        while common.alive(record):
            if args.mode in OWNER_MODES:
                completed_report=optional_json(colony_file)
                if completion_seen is None and completed_report and completed_report.get("Status")=="passed":
                    completion_seen=time.monotonic()
                current_owner = optional_json(colony_file.parent / "colony-owner.json")
                if current_owner and current_owner.get("CompletedFrames", 0) > 0:
                    identity = (current_owner.get("Session"), current_owner["CompletedFrames"])
                    if not owner_samples or identity != (owner_samples[-1]["session"], owner_samples[-1]["frame"]):
                        owner_samples.append(dict(session=identity[0], frame=identity[1], wall=time.monotonic(),
                                                  owner_ms=current_owner["LastAdvanceMilliseconds"]))
            player_log=output/"Player.log"
            log=player_log.read_text(errors="replace") if player_log.exists() else ""
            if common.mod_failure_lines(log,(MOD_ID,)):
                stopped_for_mod_failure = True
                break
            if args.mode=="menu" and common.MAIN_MENU_MARKER in log:
                menu_seen=time.monotonic() if menu_seen is None else menu_seen
                if common.contract_export(log) or time.monotonic()-menu_seen>=common.MENU_EXPORT_WAIT_SECONDS:
                    if inspection_seconds and getattr(args,"settings_open",None):
                        inspection_started=time.monotonic() if inspection_started is None else inspection_started
                        if time.monotonic()-inspection_started>=inspection_seconds:break
                    else:
                        time.sleep(common.MENU_SETTLE_SECONDS)
                        break
            if inspection_seconds:
                current_report = optional_json(colony_file)
                if current_report:
                    inspection_started, inspected = common.completed_inspection(
                        current_report, inspection_seconds, inspection_started, time.monotonic())
                    if inspected:
                        break
            if time.monotonic() >= deadline:
                timed_out = True
                break
            time.sleep(.05 if args.mode in OWNER_MODES else 1)
        subprocess.run([str(state / "tools/desktop/usr/bin/scrot"), "-o", str(output / "desktop-final.png")],
                       env=desktop, check=True, timeout=20)
        probe = optional_json(mod / "integration-probe.json")
        colony_file = mod / "game-contract-local/colony-validation/colony-validation.json"
        report = optional_json(colony_file)
        domain = optional_json(colony_file.parent / "native-domain.json")
        owner = optional_json(colony_file.parent / "colony-owner.json")
        if args.mode in OWNER_MODES:
            common.write_json(output / "owner-frame-samples.json", owner_samples)
            result["owner_timing"] = owner_timing(owner_samples)
        observation = optional_json(mod / "native-backend-observation-report.json")
        log = (output / "Player.log").read_text(errors="replace") if (output / "Player.log").exists() else ""
        player_exit = common.CHILDREN[record["pid"]].poll()
        # Unity 6000.3.17 (ONI 763796) calls UiaDisconnectAllProviders as its last
        # act of quitting. Proton 10's Wine has no such function and aborts the
        # process there, so the player ends with a non-zero code after a complete
        # shutdown. Windows has the function. Recorded, never hidden.
        result["raw_player_exit_code"] = player_exit
        result["proton_exit_abort"] = None
        if player_exit not in (None, 0) and proton_exit_abort(output, log, player_exit):
            result["proton_exit_abort"] = WINE_EXIT_ABORT
            tail = log.rstrip("\r\n").rsplit("\n", 1)[-1]
            if OFFLINE_RETRY_LIMIT.fullmatch(tail):
                result["proton_exit_warning"] = tail
            player_exit = 0
        result["completion_to_player_exit_seconds"] = time.monotonic()-completion_seen if completion_seen is not None and player_exit is not None else None
        result["quit_from_menu_requested"] = getattr(args,"quit_from_menu",False)
        result["quit_from_menu_observed"] = "Quit control reached the main menu after its colony." in log
        status, code = common.classify(args.mode, log, probe, report, timed_out, player_exit, (MOD_ID,), PLATFORM)
        if code==0 and getattr(args,"quit_from_menu",False) and not result["quit_from_menu_observed"]:
            status,code="failed-menu-quit-control",2
        domain_ok = args.mode not in OWNER_MODES + FORWARD_MODES and native_domain_passed(domain, observation, args.frames, **domain_options(args))
        if code == 0 and args.mode not in OWNER_MODES + FORWARD_MODES and not domain_ok:
            status, code = "failed-native-domain", 2
        if code==0 and args.mode in OWNER_MODES + FORWARD_MODES and not common.native_observer_passed(manifest,observation,log):
            status,code="failed-native-observer",2
        owner_ok = args.mode in OWNER_MODES and colony_owner_passed(owner)
        choice = getattr(args, "vanilla_choice", None)
        if code == 0 and isinstance(choice, str) and not common.vanilla_choice_passed(choice, report, owner):
            status, code = "failed-vanilla-choice", 2
        if code == 0 and args.mode in OWNER_MODES and choice != "keep" and not owner_ok:
            status, code = "failed-colony-owner-evidence", 2
        if code == 0 and capture_inputs:
            try:
                result["replay_capture"] = check_replay_capture(output, args.frames, getattr(args, "require_exposed_vents", False))
            except (OSError, ValueError) as error:
                result["replay_capture_error"] = str(error)
                status, code = "failed-replay-capture", 2
        result["dlc_selection_verified"] = False
        if dlc_mask is not None:
            try:
                common.oni_dlc.verify_report(dlc_mask, report, saved=bool(report and report.get("GameStarted")))
                common.oni_dlc.verify_planet(getattr(args, "cluster", None), dlc_mask, log)
                result["dlc_selection_verified"] = True
            except ValueError:
                if code == 0:
                    status, code = "failed-dlc-selection", 2
        if args.mode == "colony-owner":
            defaults_ok = new_colony_defaults_passed(owner)
            result["new_colony_defaults_passed"] = defaults_ok
            if code == 0 and not defaults_ok:
                status, code = "failed-new-colony-defaults", 2
        checkpoint = (domain or {}).get("ColonyCheckpoint") or {}
        # Authenticate the file and export a host path without altering raw
        # Windows game reports. Linux loaders must never guess at C: paths.
        saved_file = (report or {}).get("ColonySavePath") if args.mode in OWNER_MODES else checkpoint.get("SavedFile") or checkpoint.get("InitialAutosaveFile")
        if code == 0 and saved_file:
            saved = host_save_path(saved_file, output)
            result["host_saved_file"] = str(saved)
            result["host_saved_file_sha256"] = common.digest(saved)
            if checkpoint.get("SavedFileSha256") and result["host_saved_file_sha256"] != checkpoint["SavedFileSha256"]:
                status, code = "failed-save-file-hash", 2
        if args.mode in OWNER_MODES:
            result["profile_saves"] = [dict(path=str(host_save_path(windows_path(path), output)),
                sha256=common.digest(path), bytes=path.stat().st_size,
                autosave="auto_save" in path.parts) for path in sorted(profile.rglob("*.sav"))]
        if load_fixture and (common.digest(args.load_save) != source_hash or common.digest(load_fixture) != source_hash):
            status, code = "failed-input-save-mutated", 2
        if common.verify_package(package, "win-x64") != manifest:
            raise ValueError("The immutable source package changed during the game run")
        result.update(status=status, exit_code=code, timed_out=timed_out, observed_player_exit_code=player_exit,
            inspection_seconds_requested=inspection_seconds,
            inspection_seconds_held=time.monotonic()-inspection_started if inspection_started is not None else 0,
            stopped_early_for_mod_failure=stopped_for_mod_failure,
            real_unity_player=bool(probe and probe.get("Platform")==PLATFORM),
            integration_probe=probe, colony_report=report, native_domain=domain,
            colony_owner=owner, colony_owner_passed=owner_ok,
            native_backend_observation=observation, bounded_native_domain_passed=domain_ok,
            steam_blocked=common.steam_blocked(log), main_menu_reached=common.MAIN_MENU_MARKER in log,
            main_menu_contract_export=common.contract_export(log), mod_failure_lines=common.mod_failure_lines(log, (MOD_ID,))[:50])
        common.write_json(output / "result.json", result)
        print(f"{status}: {output / 'result.json'}", flush=True)
        return code
    except BaseException as error:
        result.update(status="failed-runner", exit_code=2, error=repr(error))
        common.write_json(output / "result.json", result)
        raise
    finally:
        try:
            cleanup_run(record, xvfb, prefix_started, proton, output)
        except BaseException as error:
            result.update(status_before_cleanup=result["status"], status="failed-cleanup", exit_code=2,
                          cleanup_error=repr(error))
            common.write_json(output / "result.json", result)
            raise


# Development measurement controls (docs/colony-owner.md#main-thread-smoothness):
# the owner environment above strips every MA_ variable, so a frame-time run
# names these explicitly and the result records them.
MEASUREMENT_VARIABLES = ("MA_FRAME_LOG", "MA_COLONY_PRESENTATION_EAGER", "MA_COLONY_RECEIPT_BUDGET_MS",
                         "MA_COLONY_WORKERS", "MA_COLONY_SPACE_SPEED")


def measurement_environment(assignments):
    result = {}
    for item in assignments:
        name, separator, value = item.partition("=")
        if not separator or name not in MEASUREMENT_VARIABLES:
            raise ValueError("--measurement-env takes NAME=VALUE with NAME one of " + ", ".join(MEASUREMENT_VARIABLES))
        if name == "MA_COLONY_SPACE_SPEED":
            speed = float(value)
            if not math.isfinite(speed) or speed < 0:
                raise ValueError("MA_COLONY_SPACE_SPEED must be a finite nonnegative speed in m/s")
            value = str(speed)
        result[name] = value
    return result


def owner_environment(env, args):
    """Keep ordinary owner runs free of implicit development overrides."""
    experimental = getattr(args, "spaced_out_control", False)
    exact_storage = getattr(args,"exact_storage_control",False)
    native_clock = getattr(args,"native_clock_control",False)
    if native_clock and not exact_storage:
        raise ValueError("Native loop continuation control requires --exact-storage-control")
    if exact_storage and args.mode not in ("colony-owner","colony-owner-load"):
        raise ValueError("Exact-storage continuation control requires an owner source or load")
    if experimental and (args.mode not in ("colony-owner", "colony-owner-load") or
                         not ((getattr(args, "dlc_mask", None) or 0) & 1)):
        raise ValueError("The experimental cluster control requires a Spaced Out owner run")
    if args.mode not in OWNER_MODES:
        return env
    clean = {key: value for key, value in env.items() if not key.startswith("MA_")}
    if experimental:
        clean["MA_COLONY_SPACED_OUT_CONTROL"] = "1"
    if exact_storage:
        clean.update(MA_COLONY_NATIVE_SCHEDULE_CONTROL="1",MA_COLONY_CONTINUATION_FRAMES="8",
                     MA_COLONY_CONTINUATION_RUNTIME="1",MA_COLONY_CONTINUATION_DUMP="1")
        if args.mode=="colony-owner":clean["MA_COLONY_CONTINUATION_SOURCE"]="1"
    if native_clock:
        clean["MA_COLONY_NATIVE_CLOCK_CONTROL"]="1"
    return clean


def owner_fault_environment(env, args, output, result):
    """Explicit diagnostic only; never inherited into ordinary acceptance."""
    if not getattr(args,"capture_owner_fault",False):
        return env
    if args.mode not in OWNER_MODES:
        raise ValueError("Owner fault capture requires a colony-owner run")
    path=output/"owner-fault.bin"
    clean=dict(env)
    clean["MA_COLONY_FAULT_DUMP"]=windows_path(path)
    result["owner_environment_overrides"]=True
    result["owner_fault_capture"]={"requested":True,"path":str(path)}
    return clean


def storage_heat_environment(env, args, output, result):
    """Explicit paired-contact fixture; keep ordinary and continuation controls separate."""
    if not getattr(args,"storage_heat_control",False):
        return env
    if args.mode not in OWNER_MODES:
        raise ValueError("Storage heat control requires a colony-owner run")
    clean=dict(env)
    clean.update(MA_COLONY_NATIVE_SCHEDULE_CONTROL="1",MA_ONI_PAIRED_HEAT_CORRECT="1")
    traces={"MA_ONI_STORAGE_HEAT_TRACE":"storage.trace","MA_ONI_BODY_HEAT_TRACE":"body.trace",
            "MA_ONI_PAIRED_HEAT_TRACE":"chunk.tsv","MA_ONI_PAIRED_BUILDING_HEAT_TRACE":"building.tsv"}
    for name,filename in traces.items():
        clean[name]=windows_path(output/filename)
    result["owner_environment_overrides"]=True
    result["storage_heat_control"]={"requested":True,"traces":traces}
    return clean


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--state", type=Path, default=common.DEFAULT_STATE)
    parser.add_argument("--gpu-display",help="Use an existing hardware X display for graphics; defaults to a private software-rendered display")
    parser.add_argument("--game-dir", type=Path, default="/mnt/data/share/oni/OxygenNotIncluded")
    parser.add_argument("--proton", type=Path, required=True, help="Installed complete Proton tool root")
    parser.add_argument("--package", type=Path, required=True)
    parser.add_argument("--newer-game-control", action="store_true",
                        help="Control run: allow a game build newer than the package's newest supported build "
                             "(the package's own tolerated-newer-build check decides)")
    parser.add_argument("--capture-inputs", action="store_true",
                        help="Write private owner replay inputs and disease table into this load run directory")
    parser.add_argument("--require-exposed-vents", action="store_true",
                        help="Capture inputs and require a nonempty live exposure map on a tick of a known surface save")
    parser.add_argument("--measurement-env", action="append", metavar="NAME=VALUE",
                        help="Pass a development measurement variable to the game (repeatable): " + ", ".join(MEASUREMENT_VARIABLES))
    parser.add_argument("--spaced-out-control", action="store_true",
                        help="Experimental cluster-owner admission; records a development override, not ordinary DLC acceptance")
    parser.add_argument("--exact-storage-control",action="store_true",
                        help="Development-only exact-storage/scheduling and eight-frame continuation control; records an override")
    parser.add_argument("--storage-heat-control",action="store_true",
                        help="Development-only exact-storage and paired passive-contact heat fixture with traces; no continuation hold")
    parser.add_argument("--native-clock-control",action="store_true",
                        help="Development-only native loop continuation; requires --exact-storage-control")
    parser.add_argument("--capture-owner-fault",action="store_true",
                        help="Diagnostic owner dump on a failed flow; marks the run as a development override")
    parser.add_argument("--dlc-mask", type=int, choices=range(32), metavar="0..31",
                        help="Exact content selection: bits Spaced Out!, Frosty, Bionic, Prehistoric, Aquatic")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--mode", choices=MODES, default="native-domain")
    parser.add_argument("--graphics-api",choices=("glcore","d3d11"),default="glcore",
        help="Unity graphics API; OpenGL Core avoids the reproduced software Direct3D11 clock/startup failures")
    parser.add_argument("--frames", type=int, choices=range(1, 10001), default=120, metavar="1..10000")
    parser.add_argument("--scenario", type=common.scenario_list, help="colony-owner: comma-separated gameplay scenario batch")
    parser.add_argument("--cluster", choices=(*common.BASE_CLUSTERS, *common.oni_dlc.PLANET_PACKS),
                        help="colony-owner starting asteroid. Ceres, Prehistoric and Aquatic need the matching --dlc-mask")
    parser.add_argument("--speed", type=int, choices=(1, 2, 3), help="Normal, fast or ultra game speed")
    parser.add_argument("--timeout", type=int, choices=range(30, 7201), default=1800, metavar="30..7200")
    parser.add_argument("--inspection-seconds", type=int, choices=range(0, 301), default=0, metavar="0..300",
        help="Keep a completed colony visible for bounded input/visual inspection before normal cleanup")
    parser.add_argument("--save-colony", action="store_true")
    parser.add_argument("--quit-from-menu",action="store_true",help="After the owner control, return to the main menu and quit normally")
    parser.add_argument("--trace-shutdown",action="store_true",help="Write private Windows native shutdown boundaries to the run output")
    parser.add_argument("--settings-preset",type=Path,help="Explicit non-default colony settings control; staged preset JSON file")
    parser.add_argument("--settings-open",choices=("mods","0","1","2","3"),help="Open the actual settings UI through its existing validation hook")
    parser.add_argument("--load-save", type=Path)
    parser.add_argument("--vanilla-choice", choices=("enable", "keep"), help="Exercise the import dialog on an ordinary ONI save")
    parser.add_argument("--extra-mod", type=Path, action="append", metavar="FOLDER",
                        help="Also install and enable this built mod folder after the package; repeatable")
    parser.add_argument("--rephysicalized-breathing-plants", action="store_true",
                        help="Enable Rephysicalized plant breathing in this test profile for the crop check")
    parser.add_argument("--extra-mod-first", type=Path, action="append", metavar="FOLDER",
                        help="Like --extra-mod, but the game loads this mod before the package; repeatable")
    parser.add_argument("--resave-before-resume", action="store_true")
    parser.add_argument("--reload-in-process", action="store_true")
    parser.add_argument("--verify-natural-autosave",action="store_true",help="Wait for natural day rollover; native-domain and 3100..5000 frames")
    parser.add_argument("--verify-persistent-actors",action="store_true",help="Save three live point actors; gas/water source, source save or natural autosave, and at least eighty frames")
    parser.add_argument("--subnormal-carbon-particle",action="store_true",help="Use the smallest positive binary32 parcel in the original CO2 particle scene")
    parser.add_argument("--verify-transient-particles",action="store_true",help="Save an in-flight original CO2 particle and verify exact restore and one native deposition")
    parser.add_argument("--verify-live-breathing",action="store_true",help="Place a real organic duplicant in the owned gas room, or observe its saved reload; source requires 20–25 frames")
    parser.add_argument("--verify-save-io-recovery", action="store_true")
    args = parser.parse_args()
    state = args.state.resolve()
    # This is the native Linux runner's lock, held for the entire game lifecycle.
    with common.cleanup_on_termination(), common.locked(state / common.LOCK_NAME):
        return playtest(args, state, common.read_session(state))


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        print(f"oni_proton_headless: {error}", file=sys.stderr)
        sys.exit(2)
