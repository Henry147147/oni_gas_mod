#!/usr/bin/env python3
"""Private release acceptance for one pushed, clean revision.

Tiers (user decision 2026-10-26):

- ``quick``: the 15 Linux gameplay scenario batches, the nine base-game
  starting asteroids at 3,000 frames each, a 3,000-frame (one-cycle) run on the
  unchanged frozen prepared save, and the WindowsPlayer-under-Proton set.
- ``release``: everything in ``quick`` plus the 30,000-frame ten-cycle run on
  the same frozen save.

The ``moono`` platform (user request 2026-11-26, "double the testing to cover
with and without moono") repeats every Linux game step through Moono with its
default tweaks, as ``moono-<name>`` beside ``linux-<name>``; the steps it cannot
repeat are listed in MOONO_EXCLUDED with the reason.

The separate ``patch`` tier runs standalone tests, fixed colony replays and
timings, two Linux gameplay batches and a WindowsPlayer real-save reload.

The pushed revision must already be checked out, clean, in the runner checkout: the main checkout
or any worktree, at a HEAD that is on ``origin/main``.
The suite verifies it before builds and games and never checks out a revision,
creates another worktree or changes the shared ``local`` directory. Packages
are built from that checkout. Each game goes through
``tools/game_slot.sh low`` with ``--gpu-display``. Run outputs live under
``artifacts/acceptance/<short>/runs/<tag>/`` and are never reused; the frozen
save is copied and hash-checked before and after, never handed to a game.
The checks are those of the earlier private drivers; one summary JSON per tag
records every step.

    python3 tools/acceptance_suite.py plan --tier quick
    python3 tools/acceptance_suite.py run REVISION --tier quick --keep-going
"""
from __future__ import annotations
import sys as _sys
_sys.path.insert(0, str(__import__("pathlib").Path(__file__).resolve().parent))
import mod_identity  # noqa: E402

import argparse
from dataclasses import dataclass, field
from datetime import datetime, timezone
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]


def shared_root() -> Path:
    """The main checkout of this repository (a worktree's common root), else ROOT: the ignored
    `local/` folder and the shared builds live only there."""
    try:
        common = subprocess.check_output(["git", "rev-parse", "--path-format=absolute", "--git-common-dir"], cwd=ROOT,
                                         text=True, stderr=subprocess.DEVNULL).strip()
        return Path(common).parent
    except (OSError, subprocess.CalledProcessError):
        return ROOT


SHARED = shared_root()
TOOLS = ROOT / "tools"
GAME_SLOT = TOOLS / "game_slot.sh"
RUN_LOCKED = TOOLS / "run_locked.sh"

# Made from cc56605 (0.1.4) by the recipe in tools/ONI_HEADLESS.md: material model 4 (molecular
# masses), game profile 12. The earlier `base-defaults-p11-v1` holds model 3, which 0.1.4 refuses.
FROZEN_SAVE = Path("local/saves/base-defaults-p12-v1.sav")
FROZEN_SAVE_SHA256 = "2fb8701dcc2ecf1ba5eb4db16fff91b409c35f77a449c4a5dbe9ef285e94037b"
METEOR_SAVE = Path("local/saves/published-nov19.sav")
METEOR_SAVE_SHA256 = "b074667d9a02408ae02e1d4fcc5dc63c506ec9beb6abadf5218768f11930bb19"
VALIDATION = "mods/Dev/MixedAtmospheres.IntegrationProbe/game-contract-local/colony-validation"
LINUX_PROFILE = "home/.config/unity3d/Klei/Oxygen Not Included"
PROTON_PROFILE = "compatdata/pfx/drive_c/users/steamuser/Documents/Klei/OxygenNotIncluded"

LINUX_BATCHES = (
    "terrain,heat,phase,freeze-melt,door",
    "sublimation,natural-sublimation,falling,airflow,debris-heat,building-melt",
    "breathing,life-support,mask-station,suit,germ-exposure",
    "electrolysis,electrolyzer-blocked,deoxidizer,rust-deoxidizer,space-heater",
    "gas-generator,coal-generator,polymer-press,oil-refinery,deodorizer",
    "skimmer,terrarium,bottle-emptier,pipes,filter",
    "sensor,vent-overpressure,liquid-pump,meteor,geyser,ranch,share-sensors,liquid-lock",
    "germs,world-germs,puft,pacu,plant",
    "wheezewort,oxyfern,hazards,rocket-exhaust,mixed-pipes",
    "mixed-pipe-filter,mixed-pipe-boundary,mixed-pipe-output,mixed-pipe-teardown,mixed-pipe-valves",
    "mixed-pipe-gas-vents,mixed-pipe-biology,mixed-pipe-all-germs,mixed-pipe-pumps,mixed-pipe-thermal",
    "mixed-pipe-cold,mixed-pipe-machines,mixed-pipe-heat-machines,mixed-pipe-retire,mixed-pipe-readers",
    "mixed-pipe-colony,mixed-pipe-catalogue,pitcher-pump,storage-ledger,pipe-throughput,reservoir-mix,vent-duty",
    "fault-containment",
    "base",
    "share-persistence,phase-sensors,breathing-matrix,ranch-cycle,breath-recovery",
    "filter-retarget",
)
# The scenarios the batches above leave out: every Spaced Out! one, the playtest reproductions and
# the storage, save and pipe controls. No tier ran them until 1.13.5, and five had gone stale
# unnoticed (docs/playtest-1.13.5.md). The release tier runs them, each entry in one game:
# the scenarios in the order their chain needs, the DLC mask, further driver arguments and the
# game's environment. A Spaced Out! start asteroid has room for few arenas, so those stay short.
LINUX_EXTRA_BATCHES = (
    ("spaced-out-worlds,spaced-out-input-flush,spaced-out-warp-ports", 1, (), {}),
    ("spaced-out-rocket,spaced-out-rocket-ports,spaced-out-rocket-retire", 1, (), {}),
    ("spaced-out-rocket,spaced-out-rocket-ports,spaced-out-rocket-flight,spaced-out-rocket-abandon", 1, (), {}),
    ("spaced-out-rocket,spaced-out-cargo-gas,spaced-out-cargo-liquid", 1, (), {}),
    ("spaced-out-critters,spaced-out-plants,spaced-out-hep", 1, (), {}),
    ("spaced-out-radiation", 1, (), {}),
    ("spaced-out-reactor", 1, (), {}),
    ("spaced-out-reactor-meltdown", 1, (), {}),
    ("spaced-out-engine-exhaust", 1, (), {}),
    ("spaced-out-sublimation-station,spaced-out-centrifuge", 1, (), {}),
    ("spaced-out-sludge-press", 1, (), {}),
    ("spaced-out-landers,spaced-out-poi-harvest,spaced-out-rail-gun", 1, (), {}),
    ("spaced-out-comets-geysers", 1, (), {}),
    ("spaced-out-vacuum-pocket", 1, (), {}),
    ("spaced-out-intakes", 1, (), {}),
    ("spaced-out-dehydrator", 1, (), {}),
    ("full-colony-spacedout", 1, (), {}),
    ("activity-lifecycle", 0, ("--save-colony", "--frames", "450", "--speed", "3"), {}),
    ("dlc-fluid-readers", 0, (), {}),
    ("playtest-ui", 0, (), {}),
    ("playtest-diffusers,playtest-pump-vent", 0, (), {}),
    ("storage-options,terrain-order,breath-particle,flood-pocket,flood-co2-corner", 0, (), {}),
    ("liquid-settling,pool-step,sealed-drain,side-opening", 0, (), {}),
    # starting-air reads the pod's air as the game generated it: first in its game.
    ("starting-air,face-forces,shown-liquid,byproduct-merge", 0, (), {}),
    # The refusal this control asks for exists only while pipe saves are off (docs/mixed-pipes.md).
    # While the control holds the pipes the game's own first save is refused as well, and the game logs that exception.
    ("mixed-pipe-save-guard", 0, ("--expected-refusal", "The mixed-pipe control cannot save"), {"MA_COLONY_PIPE_SAVES": "0"}),
    ("mixed-pipe-owned-storage,mixed-storage-transfer-heat", 0, (), {}),
    ("owned-storage-retirement,owned-storage-readers,owned-storage-biology", 0, (), {}),
    # The exact storage writer is development-only (user decision 2026-11-04); its save controls
    # ask for its switch, which no player's package can set (test_owned_storage_development_only).
    ("owned-storage-active-outlet", 0, (), {"MA_COLONY_NATIVE_SCHEDULE_CONTROL": "1"}),
    ("owned-storage-drained-save", 0, (), {"MA_COLONY_NATIVE_SCHEDULE_CONTROL": "1"}),
    ("owned-storage-retired-save", 0, (), {"MA_COLONY_NATIVE_SCHEDULE_CONTROL": "1"}),
    # The body-rounding control reads the native body-heat observer's trace ("{output}" is the run's folder).
    ("pipe-schedule", 0, (), {}),
    ("pipe-body-rounding", 0, (), {"MA_ONI_BODY_HEAT_TRACE": "{output}/body-heat.tsv"}),
    ("pipe-small-heat-save", 0, (), {}),
    ("germ-oracle", 0, (), {"MA_COLONY_GERM_ORACLE": "1"}),
    ("full-colony-base", 0, (), {}),
    # A building that reads its own emission back from the game's data (docs/playtest-1.13.7.md).
    ("building-emitter", 0, (), {}),
    # Unusual forms of the game's messages, and a Sanishell's germ cleaning (docs/playtest-1.13.9.md).
    ("message-edges,germ-cleaner", 1, (), {}),
    # Every building, rocket module, rocket interior building, critter, plant and geyser of the content, one at
    # a time, against what each logs under ONI's own simulation (docs/colony-owner.md#every-building). The base
    # game's buildings differ from Spaced Out!'s (its rockets), so the building parts run with each.
    ("every-building-1", 1, ("--speed", "3"), {}),
    ("every-building-2", 1, ("--speed", "3"), {}),
    ("every-building-3", 1, ("--speed", "3"), {}),
    ("every-building-4", 1, ("--speed", "3"), {}),
    ("every-building-1", 0, ("--speed", "3"), {}),
    ("every-building-2", 0, ("--speed", "3"), {}),
    ("every-building-3", 0, ("--speed", "3"), {}),
    ("every-building-4", 0, ("--speed", "3"), {}),
    ("every-rocket-building", 1, ("--speed", "3"), {}),
    ("every-living-1", 1, ("--speed", "3"), {}),
    ("every-living-2", 1, ("--speed", "3"), {}),
    ("every-living-3", 1, ("--speed", "3"), {}),
    # Rephysicalized's own oxygen intake, crop and polymerizer intake on the owner's mixtures, with that mod
    # loaded first (docs/colony-owner.md#other-mods-rephysicalized; OTHER_MOD_SCENARIOS).
    ("rephysicalized", 0, (), {}),
    ("wild-wheezewort", 0, (), {}),
    ("mixed-conduction-panel", 0, (), {}),
    ("mixed-pipe-disconnected-save", 0, ("--save-colony",), {}),
    ("critter-air", 17, (), {}),  # Spaced Out! Beeta and Aquatic Parrotfish
)
# Third-party mods some scenarios load first. They never enter git: they lie in local/other-mods/src,
# where tools/workshop.py fetch-mod puts a Workshop item.
OTHER_MODS = SHARED / "local/other-mods/src"
OTHER_MOD_ITEMS = {"Rephysicalized": 3609531831}
OTHER_MOD_SCENARIOS = {"rephysicalized": "Rephysicalized", "wild-wheezewort": "Rephysicalized"}


def other_mod_folder(name: str) -> Path:
    """A third-party mod's folder, or Refused saying how to get it."""
    folder = OTHER_MODS / name
    if not (folder / "mod.yaml").is_file():
        raise Refused(f"{name} is not in {folder}: run python3 tools/workshop.py fetch-mod {OTHER_MOD_ITEMS[name]} "
                      f"(Workshop item {OTHER_MOD_ITEMS[name]}; third-party mods stay out of git)")
    return folder
# In-game scenarios that no Linux batch runs, and why.
UNTIERED_SCENARIOS = {
    "sandbox-heat-mixture": "isolated sandbox temperature brush check in mixed gases and liquids",
    "wheezewort-removal": "separate removal check while a plant's exhale is in flight",
    "mixed-pipe-trace-contact": "separate cold radiant pipe regression with a small mixed packet",
    "frosty-alveo-vera": "a separate Frosty Planet Pack check with --dlc-mask 2",
    "prehistoric-megafrond": "a separate Prehistoric Planet Pack check with --dlc-mask 8",
    "every-building": "the whole building list in one game; its four parts run it in the release tier",
    "windows-contact": "the WindowsPlayer contact step's own scenario",
    "mixed-storage-heat": "a strict diagnostic of development-only exact storage that exceeds its own bound by the "
                          "0.703 J the user accepted on 2026-10-26 (docs/mixed-pipes.md); it needs the paired heat "
                          "traces of the Proton runner's --storage-heat-control",
}
ASTEROIDS = ("SandstoneDefault", "Oceania", "SandstoneFrozen", "ForestDefault", "ForestLush",
             "ForestHot", "Volcanic", "Badlands", "Oasis")
ASTEROID_FRAMES = 3000
# The WindowsPlayer set repeats these original batches (1-based indices above).
WINDOWS_BATCHES = (2, 3, 4, 6, 7, 10, 11, 12, 16, 17)
CYCLE_FRAMES = {"one-cycle": 3000, "ten-cycle": 30000}
PREPARED_CYCLE_FRAMES = 3132
LINUX_TIMEOUT = 6800
PROTON_BATCH_TIMEOUT = 1800
LONG_RUN_TIMEOUT = 172800
TIERS = ("patch", "quick", "release")
PLATFORMS = ("linux", "windows", "moono")
# --platform: one of PLATFORMS, `both` (linux and windows, as before Moono) or `all`.
PLATFORM_CHOICES = {"linux": ("linux",), "windows": ("windows",), "moono": ("moono",),
                    "both": ("linux", "windows"), "all": PLATFORMS}
# Moono's player folder (tools/moono.py fetch puts a release there) and the tweaks its steps run with:
# Moono's own defaults, what players run (several default-on tweaks touch saving and serialization).
MOONO_PLAYER = Path("local/moono/release/linux/oni-moono/player")
MOONO_TWEAKS = "default"
# Linux game steps by kind that have no Moono twin, and why (docs/performance-acceptance.md#moono).
MOONO_EXCLUDED = {
    "resume-refused": "its refusal comes from the patch mark that the stand-in mod's removed Harmony patches leave "
                      "on game methods: Mono keeps NoInlining in its own method record, where reflection reads it. "
                      "Under Moono's CoreCLR the flag is not part of what reflection reports (inferred, not measured), "
                      "so the build would verify and nothing be refused; the step would test nothing",
}
# Scenarios a Moono twin leaves out of its batch, and why (docs/performance-acceptance.md#moono).
MOONO_EXCLUDED_SCENARIOS = {
    "mixed-pipe-all-germs": "it turns on the all-identity pipe biology, which needs the game's pipe step in the form "
                            "the mod verified; the signature is over that step's raw IL, which Moono does not keep, so "
                            "the mode refuses to start there and play keeps the shown germ with a warning "
                            "(docs/playtest-1.15.0.md#left-as-they-are)",
}
FORBIDDEN_DLL_IMPORTS = ("libstdc++", "libgcc", "libwinpthread")

# The explicit non-default colony preset of the WindowsPlayer settings control.
SETTINGS_PRESET = {
    "Format": "MixedAtmospheres.Preset", "Version": 1, "Name": "Windows Precise Strict", "Description": "",
    "Colony": {
        "solver.stepsPerFrame": 2, "solver.pressureTolerance": 1e-10, "solver.pressureIterationCap": 1600,
        "solver.heatIterationCap": 3200, "solver.flowParts": 2, "solver.gasHeatMixing": 8,
        "solver.liquidStiffness": 0.04, "solver.sharpenLiquidInterfaces": True, "solver.interfaceDetail": 0,
        "solver.phaseRelaxationSeconds": 1, "solver.traceThresholdKg": 1e-11,
        "breathing.minimumOxygenFraction": 0.18, "breathing.minimumOxygenPressurePa": 18000,
        "breathing.maximumCo2Fraction": 0.003, "breathing.maximumCo2PressurePa": 300,
        "breathing.maximumOxygenFraction": 1},
    "Preferences": {
        "display.readingPrecision": "friendly", "display.patternContrast": 0.04, "display.traceMoleFraction": 0.01,
        "panel.expanded": True, "panel.showBoundary": True, "keys.cycleOverlay": "F5", "keys.toggleDetails": "F8",
        "keys.findFluid": "F9", "keys.toggleBoundary": "F10", "keys.openSettings": "None"},
}
SETTINGS_KEYS = ("solver.stepsPerFrame", "solver.pressureTolerance", "solver.pressureIterationCap",
                 "solver.heatIterationCap", "breathing.minimumOxygenFraction", "breathing.minimumOxygenPressurePa",
                 "breathing.maximumCo2Fraction", "breathing.maximumCo2PressurePa")
SETTINGS_EXPECTED = [2, 1e-10, 1600, 3200, .18, 18000, .003, 300]
SETTINGS_SHOTS = ("solver-readonly", "breathing-readonly", "performance")
SETTINGS_INSPECTION_SECONDS = 120
UI_SHOTS = ("menu", "destination", "colony-owner-active", "saved")


class Refused(SystemExit):
    """A precondition that protects immutable inputs or outputs failed."""


@dataclass(frozen=True)
class Step:
    name: str
    platform: str
    kind: str
    deps: tuple[str, ...] = ()
    options: dict = field(default_factory=dict, compare=False, hash=False)


@dataclass
class Infra:
    linux_game: Path
    windows_game: Path
    proton: Path
    mingw_root: Path
    wine_root: Path
    gpu_display: str
    # The player of the Linux games: None for Unity's (the original), else a Moono player folder
    # (tools/oni_headless.py --moono). Each result.json records which one ran (its "moono" field).
    moono: Path | None = None


def linux_player(infra, platform: str = "linux", tweaks: str = MOONO_TWEAKS) -> list[str]:
    """The player of a Linux game step, for every command that starts tools/oni_headless.py run: Unity's
    (the original) for `linux` steps; for `moono` steps, Moono's with its default tweaks on the harness's own
    Xvfb desktop (no --gpu-display: Moono needs a connected monitor, and Vulkan still renders on the GPU there)."""
    if platform != "moono":
        return []
    if getattr(infra, "moono", None) is None:
        raise Refused("A moono step needs a Moono player folder (--moono, default " + str(SHARED / MOONO_PLAYER) + ")")
    return ["--moono", str(infra.moono), "--moono-tweaks", tweaks]


def display_arguments(infra, platform: str) -> list[str]:
    """The display a Linux game step draws on: the GPU display for Unity's player, the harness's Xvfb desktop for Moono's."""
    return [] if platform == "moono" else ["--gpu-display", infra.gpu_display]


@dataclass
class Layout:
    base: Path
    tag: str

    @property
    def source(self) -> Path: return ROOT
    @property
    def packages(self) -> Path: return self.base / "packages"
    @property
    def linux_package(self) -> Path: return self.packages / "linux"
    @property
    def windows_package(self) -> Path: return self.packages / "windows"
    @property
    def windows_zip(self) -> Path: return self.packages / "windows.zip"
    @property
    def runs(self) -> Path: return self.base / "runs" / self.tag
    @property
    def summary(self) -> Path: return self.runs / "summary.json"
    @property
    def wine_prefix(self) -> Path: return self.base / "wine-prefix"
    @property
    def wine(self) -> Path: return self.base / "wine-run.sh"


# ---------------------------------------------------------------- the plan

def moono_twins(steps: list[Step]) -> list[Step]:
    """The Moono twin of every Linux game step (MOONO_EXCLUDED aside): `moono-<name>`, the same kind and options,
    on the Linux package; a dependency on another Linux game step becomes its twin."""
    def twin(name: str) -> str:
        return "moono-" + name[len("linux-"):]

    def options(step: Step) -> dict:
        if step.kind != "batch":
            return step.options
        kept = [name for name in step.options["scenario"].split(",") if name not in MOONO_EXCLUDED_SCENARIOS]
        return {**step.options, "scenario": ",".join(kept)}
    twins = [Step(twin(step.name), "moono", step.kind,
                  tuple(dep if dep == "linux-build" else twin(dep) for dep in step.deps), options(step))
             for step in steps if step.platform == "linux" and step.kind not in ("build", "offline")
             and step.kind not in MOONO_EXCLUDED]
    return [step for step in twins if step.kind != "batch" or step.options["scenario"]]


# Release-tier steps that only Moono has (docs/performance-acceptance.md#moono).
MOONO_ALTERED_FILE = "OxygenNotIncluded_Data/Managed/Assembly-CSharp-firstpass.dll"
MOONO_SHORT_RUN = ("--frames", "600", "--speed", "3")


def moono_only() -> list[Step]:
    build, cycle = ("linux-build",), ("moono-one-cycle",)
    return [
        # The refused mod's load guard where CoreCLR sees the cause: the run's own copy of a game file changed.
        Step("moono-refused-guard", "moono", "refused-guard", cycle, {"altered": MOONO_ALTERED_FILE}),
        # A colony Moono saved (default tweaks: background saving, .NET's zlib) loads and runs on Unity's
        # player. The reverse, a save of Unity's player under Moono, is moono-one-cycle and moono-ten-cycle:
        # they load the frozen save Unity's player made.
        Step("moono-cross-save", "moono", "cross-save", cycle, {"frames": 300}),
        # The game's autosave, then two saves back to back and at once the menu's load check of each,
        # while Moono's background writes may still be on their way (ColonySaveControls save-pair-read).
        Step("moono-autosave-load", "moono", "run", build, {"dlc_mask": 1, "arguments": MOONO_SHORT_RUN,
             "env": {"MA_COLONY_SAVE_CONTROL": "autosave,save-pair-read"}, "save_controls": 2}),
        # The same short new colony without Moono's tweaks and with all of them.
        Step("moono-tweaks-none", "moono", "run", build, {"dlc_mask": 1, "arguments": MOONO_SHORT_RUN, "moono_tweaks": "none"}),
        Step("moono-tweaks-all", "moono", "run", build, {"dlc_mask": 1, "arguments": MOONO_SHORT_RUN, "moono_tweaks": "all"}),
        # Moono's own verify modes (ONI_TWEAK_VERIFY=1) beside the owner: its qa-tools.py verify judges the log.
        Step("moono-tweak-verify", "moono", "run", build, {"dlc_mask": 1, "arguments": MOONO_SHORT_RUN,
             "env": {"ONI_TWEAK_VERIFY": "1"}, "tweak_verify": True}),
    ]


FIXTURE_ASSERTIONS = {
    "share-persistence": {
        "Hydrogen settings", "Water settings", "Brine settings", "Hydrogen signal", "Water signal", "Brine signal",
        "restored sensor session", "hydrogen after loading", "water after loading", "brine after loading",
    },
    "mixed-pipe-disconnected-save": {
        "disconnected mixture reloads", "pipe reloads disconnected", "removed pipe was rehomed outside the conduit",
        "repaired pipe rejoins with its mixture", "pipe accounts close after reload and repair",
    },
}


def fixture_steps(batches: list[Step]) -> list[Step]:
    """Pair a save with its continuation, using the same player and tag."""
    steps = []
    for batch in batches:
        scenario = batch.options["scenario"].split(",")[0]
        if scenario not in FIXTURE_ASSERTIONS:
            steps.append(batch)
            continue
        options = dict(batch.options, save_fixture=True)
        if "--save-colony" not in options.get("arguments", ()):
            options["arguments"] = (*options.get("arguments", ()), "--save-colony")
        steps.append(Step(batch.name, batch.platform, batch.kind, batch.deps, options))
        steps.append(Step(batch.name + "-reload", batch.platform, "fixture-reload", (batch.name,),
                          {"scenario": scenario}))
    return steps


def plan(tier: str, platforms: tuple[str, ...] = ("linux", "windows"), scenarios: tuple[str, ...] = ()) -> list[Step]:
    if tier not in TIERS:
        raise ValueError("unknown acceptance tier: " + tier)
    if not platforms or any(p not in PLATFORMS for p in platforms):
        raise ValueError("platforms are linux, windows and/or moono")
    if "moono" in platforms:
        # Moono shares the Linux build and package; its steps follow the Linux ones' plan.
        own = tuple(p for p in platforms if p != "moono")
        linux = plan(tier, ("linux",), scenarios)
        steps = plan(tier, own, scenarios) if own else []
        if "linux" not in platforms:
            steps = [step for step in linux if step.name == "linux-build"] + steps
        return steps + moono_twins(linux) + (moono_only() if tier == "release" else [])
    if scenarios and tier != "patch":
        raise ValueError("--scenario extends the patch tier")
    if tier == "patch":
        steps = []
        if "linux" in platforms:
            steps.append(Step("linux-offline", "linux", "offline"))
        quick = plan("quick", platforms) + ([s for s in extra_batches()] if "linux" in platforms else [])
        wanted = ["linux-b1", "linux-b13"] if "linux" in platforms else []
        if "windows" in platforms:
            wanted.append("windows-build")
        for scenario in scenarios:
            matches = [s.name for s in quick if s.kind in ("batch", "proton-batch")
                       and scenario in s.options["scenario"].split(",")]
            if not matches:
                raise ValueError(f"No gameplay batch for {scenario!r} on the selected platform(s)")
            wanted.extend(matches)
            wanted.extend(s.name for s in quick if s.kind == "fixture-reload" and s.deps[0] in matches)
        steps.extend(select(quick, ",".join(wanted)))
        if "windows" in platforms:
            steps.append(Step("windows-meteor-reload", "windows", "meteor-reload", ("windows-build",)))
        return steps
    steps: list[Step] = []
    if "linux" in platforms:
        steps.append(Step("linux-build", "linux", "build"))
    if "windows" in platforms:
        steps.append(Step("windows-build", "windows", "build"))
    if "linux" in platforms:
        build = ("linux-build",)
        steps += fixture_steps([Step(f"linux-b{i}", "linux", "batch", build, {"scenario": batch})
                  for i, batch in enumerate(LINUX_BATCHES, 1)])
        steps += [Step(f"linux-{name}", "linux", "asteroid", build, {"cluster": name, "frames": ASTEROID_FRAMES})
                  for name in ASTEROIDS]
        steps.append(Step("linux-one-cycle", "linux", "cycle", build, {"frames": CYCLE_FRAMES["one-cycle"]}))
        if tier == "release":
            steps += extra_batches()
            # The guard of a mod that is off (docs/playtest-1.13.8.md): the autosave the one-cycle run
            # wrote on this game build must be refused before the game loads it.
            steps.append(Step("linux-resume-refused", "linux", "resume-refused", ("linux-one-cycle",)))
            # Another mod's patches on game methods the mod uses are no refusal (docs/game-update-resilience.md#other-mods):
            # with Rephysicalized loaded first the mod must start and name the methods it patched.
            steps.append(Step("linux-menu-rephysicalized", "linux", "menu-other-mod", build, {"mod": "Rephysicalized"}))
            steps.append(Step("linux-ten-cycle", "linux", "cycle", build, {"frames": CYCLE_FRAMES["ten-cycle"]}))
    if "windows" in platforms:
        build = ("windows-build",)
        steps += fixture_steps([Step(f"windows-b{i}", "windows", "proton-batch", build, {"scenario": LINUX_BATCHES[i - 1]})
                  for i in WINDOWS_BATCHES])
        steps += [
            Step("windows-contact", "windows", "proton-contact", build),
            Step("windows-base-source", "windows", "proton-base-source", build),
            Step("windows-prepared-cycle", "windows", "proton-prepared-cycle", ("windows-base-source",)),
            Step("windows-autosave-cold", "windows", "proton-autosave-cold", ("windows-prepared-cycle",)),
            Step("windows-settings-source", "windows", "proton-settings", build, {"stage": "source"}),
            Step("windows-settings-load", "windows", "proton-settings", ("windows-settings-source",), {"stage": "load"}),
            Step("windows-spacedout-source", "windows", "proton-spacedout", build, {"stage": "source"}),
            Step("windows-spacedout-cold", "windows", "proton-spacedout", ("windows-spacedout-source",), {"stage": "cold"}),
            Step("windows-spacedout-menu", "windows", "proton-spacedout", ("windows-spacedout-source",), {"stage": "menu"}),
            Step("windows-spacedout-ui", "windows", "proton-spacedout-ui", build),
            Step("windows-spacedout-ui-load", "windows", "proton-spacedout-ui-load", ("windows-spacedout-ui",)),
        ]
    return steps


def extra_batches() -> list[Step]:
    return fixture_steps([Step(f"linux-x{i}", "linux", "batch", ("linux-build",),
                 {"scenario": scenario, "dlc_mask": mask, "arguments": tuple(arguments), "env": dict(env)})
            for i, (scenario, mask, arguments, env) in enumerate(LINUX_EXTRA_BATCHES, 1)])


def select(steps: list[Step], only: str | None) -> list[Step]:
    if not only:
        return steps
    wanted = [name.strip() for name in only.split(",") if name.strip()]
    known = {step.name for step in steps}
    unknown = [name for name in wanted if name not in known]
    if unknown:
        raise ValueError("unknown steps: " + ", ".join(unknown))
    by_name = {step.name: step for step in steps}
    needed: set[str] = set()
    pending = list(wanted)
    while pending:
        name = pending.pop()
        if name not in needed:
            needed.add(name)
            pending.extend(by_name[name].deps)
    # Dependencies (the builds, source saves) run in the same tag; builds reuse a verified package.
    return [step for step in steps if step.name in needed]


# ---------------------------------------------------------------- helpers

def now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def read_json(path: Path) -> dict:
    try:
        value = json.loads(path.read_text())
    except (OSError, ValueError):
        return {}
    return value if isinstance(value, dict) else {}


def write_json(path: Path, value) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(path.name + ".tmp")
    temporary.write_text(json.dumps(value, indent=2) + "\n")
    os.replace(temporary, path)


def clean_env(extra: dict | None = None) -> dict:
    """Never inherit mod overrides: every MA_ variable is removed."""
    env = {key: value for key, value in os.environ.items() if not key.startswith("MA_")}
    env.update(extra or {})
    return env


def git(*arguments: str, cwd: Path | None = None) -> str:
    # ROOT is resolved per call so an isolated test checkout can stand in for it.
    return subprocess.check_output(["git", *arguments], cwd=ROOT if cwd is None else cwd, text=True).strip()


def common_root() -> Path:
    """The main checkout: shared build infrastructure lives in its ignored build folders."""
    return Path(git("rev-parse", "--path-format=absolute", "--git-common-dir")).parent


# Rejected-attempts bound split by criterion (completion-plan amendment, delegated decision
# 2026-11-03). Under game profiles 9-11 a "rejected attempt" is a pressure refinement; a net
# swept volume above 0.4 cell is ordinary adaptive time stepping and is recorded, not checked.
# The three failure criteria must each be zero.
PRESSURE_FAILURE_COUNTERS = ("PressureSolveFailures", "UnconvergedPressure", "NegativeOrNonFinitePressure")


def zero_failed_pressure_attempts(owner: dict) -> bool:
    criteria = owner.get("RejectionCriteria") or {}
    return criteria.get("Available") is True and all(criteria.get(name) == 0 for name in PRESSURE_FAILURE_COUNTERS)


def rejection_details(owner: dict) -> dict:
    criteria = owner.get("RejectionCriteria") or {}
    return {name: criteria.get(name) for name in (*PRESSURE_FAILURE_COUNTERS, "SweptVolumeRefinements")}



def finite(value, bound: float) -> bool:
    return type(value) in (int, float) and math.isfinite(value) and 0 <= value <= bound


def save_header(data: bytes) -> tuple[int, dict]:
    """ONI save prefix: build, header length, header version, compression; then JSON game info."""
    build, length, _, _ = struct.unpack_from("<IiIi", data)
    return build, json.loads(data[16:16 + length])


def require_base_game_save(header: dict) -> None:
    """The frozen save is a base-game colony; one that needs Spaced Out! cannot load on a base-game install."""
    content = [x for x in (header.get("dlcIds") or []) if x]
    if content or header.get("dlcId"):
        raise Refused(f"The frozen save needs DLC content {content or [header.get('dlcId')]}; make it with --dlc-mask 0")


def embedded_header(data: bytes) -> dict:
    start = data.find(b'{"')
    depth = 0
    for index in range(start, len(data)):
        if data[index] == ord("{"):
            depth += 1
        elif data[index] == ord("}"):
            depth -= 1
            if depth == 0:
                return json.loads(data[start:index + 1])
    raise ValueError("No save header")


def verify_package(package: Path, revision: str) -> dict:
    manifest = read_json(package / "package-manifest.json")
    if manifest.get("source_revision") != revision or manifest.get("source_dirty") is not False:
        raise Refused(f"Package {package} is not a clean build of {revision}")
    files = manifest.get("files")
    if not isinstance(files, dict) or not files:
        raise Refused(f"Package {package} has no file inventory")
    for name, digest in files.items():
        if not (package / name).is_file() or sha256(package / name) != digest:
            raise Refused(f"Package file {name} differs from its manifest")
    present = {path.relative_to(package).as_posix() for path in package.rglob("*") if path.is_file()}
    if present - set(files) - {"package-manifest.json"}:
        raise Refused(f"Package {package} has unlisted files")
    return manifest


def package_hashes(package: Path, manifest: dict) -> dict:
    return {name: sha256(package / name) for name in manifest["files"]}


def verify_source(layout: Layout, revision: str) -> None:
    """The runner checkout may be the main checkout or any worktree, if it is clean and exactly at the
    accepted revision, which must already be on origin/main (inspection only: nothing is checked out)."""
    if git("rev-parse", "HEAD", cwd=layout.source) != revision:
        raise Refused("The runner checkout is not at the accepted revision")
    try:
        git("merge-base", "--is-ancestor", "HEAD", "origin/main", cwd=layout.source)
    except subprocess.CalledProcessError:
        raise Refused("The runner checkout's HEAD is not on origin/main") from None
    if git("status", "--porcelain", cwd=layout.source):
        raise Refused("The runner checkout must stay clean")


# ---------------------------------------------------------------- source and builds

def resolve_revision(revision: str, fetch: bool = True) -> str:
    if fetch:
        subprocess.run(["git", "fetch", "-q", "origin"], cwd=ROOT, check=True)
    full = git("rev-parse", "--verify", revision + "^{commit}")
    if subprocess.run(["git", "merge-base", "--is-ancestor", full, "origin/main"], cwd=ROOT).returncode:
        raise Refused(f"{full} is not on origin/main; push it first")
    return full


def prepare_source(layout: Layout, revision: str) -> None:
    # Inspection only: the user owns checkout changes and local saves/locks.
    verify_source(layout, revision)


def build_command(command: list[str]) -> list[str]:
    """Heavy builds take the high CPU half and run niced (TEAM.md)."""
    return [str(RUN_LOCKED), "high", "nice", "-n", "10", *command]


def locked_check(name: str, command: list[str]) -> list[str]:
    # Time the same way as the recorded high-lock colony reference.
    return [str(RUN_LOCKED), "high", *command] if name == "colonies" else build_command(command)


def run_build(commands: list[tuple[str, list[str]]], cwd: Path, env: dict, log: Path, record: dict) -> bool:
    record.setdefault("commands", [])
    with log.open("a") as stream:
        for name, command in commands:
            stream.write(f"\n[{now()}] {name}: {' '.join(command)}\n")
            stream.flush()
            start = stream.tell()
            started = time.monotonic()
            returncode = subprocess.run(locked_check(name, command), cwd=cwd, env=env, stdout=stream,
                                        stderr=subprocess.STDOUT).returncode
            stream.flush()
            with log.open(errors="replace") as reader:
                reader.seek(start)
                output = reader.read()
            entry = {"name": name, "returncode": returncode, "wall_s": round(time.monotonic() - started, 3)}
            if name == "ctest":
                match = re.search(r"(\d+)% tests passed, (\d+) tests failed out of (\d+)", output)
                entry["summary"] = match.group(0) if match else None
                entry["passed"] = returncode == 0 and bool(match) and match.group(2) == "0"
            if name == "hook-tests":
                entry["pass_lines"] = len(re.findall(r"^PASS ", output, re.M))
                entry["fail_lines"] = len(re.findall(r"^FAIL", output, re.M))
                entry["passed"] = returncode == 0 and entry["pass_lines"] > 0 and entry["fail_lines"] == 0
            record["commands"].append(entry)
            if returncode or entry.get("passed") is False:
                return False
    return True


def finish_package(package: Path, revision: str, record: dict, layout: Layout) -> None:
    manifest = verify_package(package, revision)
    verify_source(layout, revision)
    record.update(package=str(package), manifest_sha256=sha256(package / "package-manifest.json"),
                  file_count=len(manifest["files"]), files=manifest["files"],
                  native_observer_enabled=manifest.get("native_observer_enabled"))


def build_linux(layout: Layout, revision: str, infra: Infra) -> tuple[dict, dict]:
    record_path = layout.packages / "linux-build.json"
    package = layout.linux_package
    if package.exists():
        record = read_json(record_path)
        verify_package(package, revision)
        if record.get("passed") is not True:
            raise Refused("An earlier Linux build at this revision did not pass; remove it deliberately")
        return {"package_verified": True, "build_passed": True}, {**record, "reused_verified_package": True}
    layout.packages.mkdir(parents=True, exist_ok=True)
    record = {"revision": revision, "started": now(), "platform": "linux"}
    game = str(infra.linux_game)
    env = clean_env({"MSBUILDDISABLENODEREUSE": "1", "UseSharedCompilation": "false", "DOTNET_CLI_TELEMETRY_OPTOUT": "1"})
    managed = layout.source / "build-managed-linux"
    commands = [
        ("configure", ["cmake", "-S", ".", "-B", "build-linux", "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
                       "-DMA_BUILD_ONI_NATIVE_BACKEND=ON"]),
        ("build", ["cmake", "--build", "build-linux", "-j", "8"]),
        ("ctest", ["ctest", "--test-dir", "build-linux", "--output-on-failure", "-j", "8"]),
        ("managed", ["dotnet", "build", "managed/MixedAtmospheres.Oni", "-c", "Release", "--nologo",
                     "-p:UseSharedCompilation=false", "-p:OniGameDir=" + game, "--artifacts-path", str(managed)]),
        ("hook-tests", ["dotnet", "run", "--project", "tools/ColonyConduitHookTests", "-c", "Release",
                        "-p:UseSharedCompilation=false", "-p:OniGameDir=" + game, "--artifacts-path", str(managed),
                        "--", game]),
        ("package", [sys.executable, "tools/package_probe.py", "--native", "build-linux/libmixed_atmospheres.so",
                     "--native-observer", "build-linux/libmixed_atmospheres_oni.so",
                     "--single-build", "--game-dir", game,
                     "--managed-dir", str(managed / "bin/MixedAtmospheres.Oni/release"), "--output", str(package)]),
    ]
    passed = run_build(commands, layout.source, env, layout.packages / "linux-build.log", record)
    if passed:
        finish_package(package, revision, record, layout)
    record.update(passed=passed, finished=now())
    write_json(record_path, record)
    return {"package_verified": passed, "build_passed": passed}, {**record, "reused_verified_package": False}


def write_wine_wrapper(layout: Layout, infra: Infra) -> None:
    wine = infra.wine_root / "usr/lib/x86_64-linux-gnu/wine"
    text = ("#!/bin/sh\nset -eu\n"
            f"export WINEPREFIX='{layout.wine_prefix}'\nexport WINEDEBUG=-all\n"
            f"export WINEDLLPATH='{wine}'\nexport WINESERVER='{wine}/wineserver'\n"
            f"exec '{wine}/wine' \"$@\"\n")
    if layout.wine.exists():
        if layout.wine.read_text() != text:
            raise Refused("The Wine wrapper of this revision changed")
        return
    layout.wine.write_text(text)
    layout.wine.chmod(0o755)


def prepare_wine_prefix(layout: Layout, infra: Infra, env: dict, log: Path, record: dict) -> bool:
    """A fresh private prefix: unpacked Wine lacks the prefix copy of its own zlib1.dll."""
    wine_lib = infra.wine_root / "usr/lib/x86_64-linux-gnu/wine"
    boot = {**env, "WINEDLLOVERRIDES": "mscoree,mshtml="}  # no optional Mono/Gecko GUI installs
    server = [str(wine_lib / "wineserver"), "-w"]
    with log.open("a") as stream:
        stream.write(f"\n[{now()}] wine-prefix: {layout.wine_prefix}\n")
        stream.flush()
        first = subprocess.run(build_command([str(layout.wine), "wineboot", "-u"]), env=boot, stdout=stream,
                               stderr=subprocess.STDOUT).returncode
        subprocess.run(server, env=boot, stdout=stream, stderr=subprocess.STDOUT)
        system32 = layout.wine_prefix / "drive_c/windows/system32"
        if not system32.is_dir():
            record.setdefault("commands", []).append({"name": "wine-prefix", "returncode": first})
            return False
        if not (system32 / "zlib1.dll").exists():
            shutil.copy2(wine_lib / "x86_64-windows/zlib1.dll", system32 / "zlib1.dll")
        second = subprocess.run(build_command([str(layout.wine), "wineboot", "-u"]), env=boot, stdout=stream,
                                stderr=subprocess.STDOUT).returncode
        subprocess.run(server, env=boot, stdout=stream, stderr=subprocess.STDOUT)
    record.setdefault("commands", []).append({"name": "wine-prefix", "returncode": second, "first_boot_returncode": first})
    return second == 0


def build_windows(layout: Layout, revision: str, infra: Infra) -> tuple[dict, dict]:
    record_path = layout.packages / "windows-build.json"
    package, archive = layout.windows_package, layout.windows_zip
    if package.exists() or archive.exists():
        record = read_json(record_path)
        verify_package(package, revision)
        if record.get("passed") is not True or not archive.is_file() or sha256(archive) != record.get("zip_sha256"):
            raise Refused("An earlier Windows build at this revision did not pass or its ZIP changed")
        return {"package_verified": True, "build_passed": True,
                "imports_system_only": record.get("imports_system_only") is True}, {**record, "reused_verified_package": True}
    layout.packages.mkdir(parents=True, exist_ok=True)
    write_wine_wrapper(layout, infra)
    wine_lib = infra.wine_root / "usr/lib/x86_64-linux-gnu/wine"
    env = clean_env({"WINEPREFIX": str(layout.wine_prefix), "WINESERVER": str(wine_lib / "wineserver"),
                     "WINEDATADIR": str(infra.wine_root / "usr/share/wine"), "WINEDEBUG": "-all",
                     "MSBUILDDISABLENODEREUSE": "1", "UseSharedCompilation": "false", "DOTNET_CLI_TELEMETRY_OPTOUT": "1"})
    env.pop("DISPLAY", None)
    record = {"revision": revision, "started": now(), "platform": "windows"}
    game = str(infra.windows_game)
    managed = layout.source / "build-managed-windows"
    build = layout.source / "build-windows"
    wine = str(layout.wine)
    commands = [
        ("configure", ["cmake", "-S", ".", "-B", "build-windows", "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
                       "-DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/mingw-w64-x86_64.cmake",
                       "-DMA_BUILD_ONI_NATIVE_BACKEND=ON", "-DMA_MINGW_ROOT=" + str(infra.mingw_root),
                       "-DMA_WINE=" + wine]),
        ("build", ["cmake", "--build", "build-windows", "-j", "8"]),
    ]
    tests = [
        ("wine-cmd", [wine, "cmd", "/c", "exit", "0"]),
        ("airflow-boundary", [wine, str(build / "ma_oni_colony_tests.exe"), "--airflow-boundary-only"]),
        ("ctest", ["ctest", "--test-dir", "build-windows", "--output-on-failure", "-j", "8"]),
        ("managed", ["dotnet", "build", "managed/MixedAtmospheres.Oni", "-c", "Release", "--nologo",
                     "-p:UseSharedCompilation=false", "-p:OniGameDir=" + game, "--artifacts-path", str(managed)]),
        ("hook-tests", ["dotnet", "run", "--project", "tools/ColonyConduitHookTests", "-c", "Release",
                        "-p:UseSharedCompilation=false", "-p:OniGameDir=" + game, "--artifacts-path", str(managed),
                        "--", game]),
    ]
    try:
        log = layout.packages / "windows-build.log"
        passed = (run_build(commands, layout.source, env, log, record) and prepare_wine_prefix(layout, infra, env, log, record)
                  and run_build(tests, layout.source, env, log, record))
        if passed:
            objdump = str(infra.mingw_root / "bin/x86_64-w64-mingw32-objdump")
            imports = {}
            for name in ("mixed_atmospheres.dll", "mixed_atmospheres_oni.dll"):
                dump = subprocess.check_output([objdump, "-p", str(build / name)], text=True)
                imports[name] = sorted(set(re.findall(r"DLL Name: (\S+)", dump)))
            record["imports"] = imports
            record["imports_system_only"] = not any(token in value.lower() for values in imports.values()
                                                    for value in values for token in FORBIDDEN_DLL_IMPORTS)
            commands = [
                ("package", [sys.executable, "tools/package_probe.py", "--native", "build-windows/mixed_atmospheres.dll",
                             "--native-observer", "build-windows/mixed_atmospheres_oni.dll",
                             "--single-build", "--game-dir", game,
                             "--managed-dir", str(managed / "bin/MixedAtmospheres.Oni/release"), "--output", str(package)]),
                ("zip", [sys.executable, "tools/package_windows.py", "--package", str(package), "--output", str(archive)]),
            ]
            passed = run_build(commands, layout.source, env, layout.packages / "windows-build.log", record)
        if passed:
            finish_package(package, revision, record, layout)
            record["zip_sha256"] = sha256(archive)
    finally:
        subprocess.run([str(wine_lib / "wineserver"), "-k"], env=env, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, check=False)
    imports_ok = record.get("imports_system_only") is True
    record.update(passed=passed and imports_ok, finished=now())
    write_json(record_path, record)
    return {"package_verified": passed, "build_passed": passed,
            "imports_system_only": imports_ok}, {**record, "reused_verified_package": False}


# ---------------------------------------------------------------- game commands

def fixture_arguments(step: Step, load: Path | None) -> list[str]:
    return ["--mode", "colony-owner-load", "--dlc-mask", "0", "--load-save", str(load),
            "--scenario", step.options["scenario"], "--reload-in-process", "--timeout", str(PROTON_BATCH_TIMEOUT)]


def linux_command(step: Step, package: Path, output: Path, infra: Infra, load: Path | None = None) -> list[str]:
    # A cross-save step loads Moono's save on Unity's player.
    player = "linux" if step.kind == "cross-save" else step.platform
    command = [sys.executable, "tools/oni_headless.py", "run", "--game-dir", str(infra.linux_game), "--package", str(package),
               *linux_player(infra, player, step.options.get("moono_tweaks", MOONO_TWEAKS))]
    display = display_arguments(infra, player)
    if step.kind == "fixture-reload":
        return command + fixture_arguments(step, load) + [*display, "--output", str(output)]
    if step.kind == "cross-save":
        return command + ["--dlc-mask", "0", "--mode", "colony-owner-load", "--load-save", str(load), "--frames", str(step.options["frames"]),
                          "--timeout", str(LINUX_TIMEOUT), *display, "--output", str(output)]
    if step.kind == "refused-guard":
        return command + ["--mode", "menu", "--resume-save", str(load), "--altered-game-file", step.options["altered"],
                          *display, "--timeout", "600", "--output", str(output)]
    if step.kind == "cycle":
        # The frozen save is a base-game colony: pin the content so the run does not depend on which
        # game install the harness defaults to (a Spaced Out!-enabled install would otherwise be the
        # one the save was made on or refuse it).
        return command + ["--dlc-mask", "0", "--mode", "colony-owner-load", "--load-save", str(load), "--long-run",
                          "--frames", str(step.options["frames"]), "--timeout", str(LONG_RUN_TIMEOUT),
                          *display, "--output", str(output)]
    # The scenario batches and the worldgen clusters are base-game runs unless a batch names its
    # content. The Linux copy of the game includes Spaced Out! since build 763796 and the Linux
    # runner leaves the game's own selection alone unless told, so pin the base game here as the
    # Proton runner does by default.
    command += ["--dlc-mask", str(step.options.get("dlc_mask", 0)), "--mode", "colony-owner", *display,
                "--timeout", str(LINUX_TIMEOUT), "--output", str(output)]
    if step.kind == "run":
        return command + list(step.options["arguments"])
    if step.kind == "batch":
        first = OTHER_MOD_SCENARIOS.get(step.options["scenario"])
        return command + ["--scenario", step.options["scenario"], *step.options.get("arguments", ()),
                          *(("--extra-mod-first", str(OTHER_MODS / first)) if first else ())]
    return command + ["--cluster", step.options["cluster"], "--frames", str(step.options["frames"])]


def proton_command(package: Path, output: Path, infra: Infra, *arguments: str) -> list[str]:
    return [sys.executable, "tools/oni_proton_headless.py", "--game-dir", str(infra.windows_game), "--proton", str(infra.proton), "--package", str(package),
            "--gpu-display", infra.gpu_display, *arguments, "--output", str(output)]


def proton_arguments(step: Step, load: Path | None = None) -> list[str]:
    kind = step.kind
    if kind == "meteor-reload":
        return ["--mode", "colony-owner-load", "--dlc-mask", "1", "--load-save", str(load),
                "--frames", "300", "--speed", "3", "--save-colony", "--reload-in-process", "--timeout", "1800"]
    if kind == "fixture-reload":
        return fixture_arguments(step, load)
    if kind == "proton-batch":
        return ["--mode", "colony-owner", "--scenario", step.options["scenario"],
                *step.options.get("arguments", ()), "--timeout", str(PROTON_BATCH_TIMEOUT)]
    if kind == "proton-contact":
        return ["--mode", "colony-owner", "--scenario", "windows-contact", "--quit-from-menu", "--timeout", "1200"]
    if kind == "proton-base-source":
        return ["--mode", "colony-owner", "--scenario", "base", "--frames", "32", "--save-colony", "--quit-from-menu",
                "--timeout", "1200"]
    if kind == "proton-prepared-cycle":
        return ["--mode", "colony-owner-load", "--load-save", str(load), "--frames", str(PREPARED_CYCLE_FRAMES),
                "--quit-from-menu", "--timeout", "3600"]
    if kind == "proton-autosave-cold":
        return ["--mode", "colony-owner-load", "--load-save", str(load), "--frames", "120", "--reload-in-process",
                "--quit-from-menu", "--timeout", "1800"]
    if kind == "proton-settings":
        common = ["--settings-open", "2", "--inspection-seconds", str(SETTINGS_INSPECTION_SECONDS), "--timeout", "900"]
        if step.options["stage"] == "source":
            return common + ["--mode", "colony-owner", "--frames", "40", "--save-colony", "--settings-preset", str(load)]
        return common + ["--mode", "colony-owner-load", "--frames", "32", "--load-save", str(load)]
    if kind == "proton-spacedout":
        base = ["--dlc-mask", "1", "--frames", "8", "--timeout", "1800"]
        if step.options["stage"] == "source":
            return ["--mode", "colony-owner", *base, "--scenario", "spaced-out-worlds", "--save-colony", "--quit-from-menu"]
        menu = ["--reload-in-process"] if step.options["stage"] == "menu" else []
        return ["--mode", "colony-owner-load", *base, "--load-save", str(load), "--quit-from-menu", *menu]
    if kind == "proton-spacedout-ui":
        return ["--mode", "menu", "--settings-open", "2", "--inspection-seconds", "300", "--timeout", "900"]
    if kind == "proton-spacedout-ui-load":
        return ["--mode", "colony-owner-load", "--dlc-mask", "1", "--load-save", str(load), "--frames", "8",
                "--quit-from-menu", "--timeout", "1800"]
    raise ValueError("Unknown WindowsPlayer step " + kind)


def windows_command(step: Step, package: Path, output: Path, infra: Infra, source: Path,
                    load: Path | None = None) -> list[str]:
    """The WindowsPlayer command; the prepared cycle and UI controls go through this tool's wrappers."""
    runner = proton_command(package, output, infra, *proton_arguments(step, load))[2:]
    this = [sys.executable, str(Path(__file__).resolve())]
    if step.kind == "proton-prepared-cycle":
        return [*this, "_proton-longrun", "--source", str(source), "--", *runner]
    if step.kind in ("proton-settings", "proton-spacedout-ui"):
        stage = "settings" if step.kind == "proton-settings" else "ordinary-ui"
        return [*this, "_ui-stage", stage, "--source", str(source), "--output", str(output),
                "--gpu-display", infra.gpu_display, "--", *runner]
    return [sys.executable, "tools/oni_proton_headless.py", *runner]


def slot(command: list[str]) -> list[str]:
    # Only fresh colony scenarios get the shorter post-exit wait. All load,
    # menu, timed and Proton runs keep the original game slot behavior.
    verify = (command[1:3] == ["tools/oni_headless.py", "run"] and "--mode" in command
              and command[command.index("--mode") + 1] == "colony-owner" and "--long-run" not in command)
    return [str(GAME_SLOT), "low", *(["--verified-exit"] if verify else []), *command]


# ---------------------------------------------------------------- checks

def batch_checks(scenarios: list[dict], requested: str) -> dict:
    return {
        "requested_scenarios_ran": [s.get("Name") for s in scenarios] == requested.split(","),
        "all_scenarios_passed": bool(scenarios) and all(
            s.get("Finished") is True and s.get("Passed") is True for s in scenarios),
        "all_scenario_assertions_passed": bool(scenarios) and all(
            s.get("Checks") and all(check.get("Passed") is True for check in s["Checks"]) for s in scenarios),
    }


def fixture_folder(output: Path, platform: str) -> Path:
    return output / (PROTON_PROFILE if platform == "windows" else LINUX_PROFILE) / VALIDATION


def fixture_receipt(output: Path, platform: str) -> dict:
    """Pin the actual scenario save at source completion, before the next game starts."""
    save = fixture_folder(output, platform) / "colony-owner.sav"
    result = read_json(output / "result.json")
    frame = (result.get("colony_report") or {}).get("ColonySaveFrame")
    if not save.is_file() or save.is_symlink() or not save.stat().st_size or type(frame) is not int or frame <= 0:
        raise Refused("Missing completed scenario save")
    return {"sha256": sha256(save), "frame": frame}


def fixture_checks(step: Step, output: Path, receipt: dict, revision: str, files: dict) -> tuple[dict, dict]:
    """Check the actual saved state twice, including post-load changes to game objects."""
    folder = fixture_folder(output, step.platform)
    result = read_json(output / "result.json")
    first = read_json(folder / "first-load-colony-owner.json")
    first_report = read_json(folder / "first-load-colony-validation.json")
    final = read_json(folder / "colony-owner.json")
    reload = final.get("OwnerMenuReload") or {}
    saved = output / "input-colony.sav"
    scenario = step.options["scenario"]
    checks = {
        "load_completed": result.get("status") == "passed-colony-owner-load" and result.get("exit_code") == 0
            and result.get("timed_out") is False and result.get("mod_failure_lines") == [],
        "clean_source": result.get("source_revision") == revision and result.get("source_dirty") is False,
        "same_save": (result.get("load_save_fixture") or {}).get("sha256") == receipt["sha256"]
            and saved.is_file() and sha256(saved) == receipt["sha256"],
        "same_frame": first_report.get("RestoredFrame") == receipt["frame"]
            and (result.get("colony_report") or {}).get("RestoredFrame") == receipt["frame"],
        "verified_menu_reload": all(reload.get(k) is True for k in
                                     ("Requested", "Verified", "ShutdownObserved", "MainMenuObserved")),
        "distinct_sessions": all(type(o.get("Session")) is int and o["Session"] > 0 for o in (first, final))
            and first.get("Session") == reload.get("FirstSession")
            and final.get("Session") == reload.get("CurrentSession") and first.get("Session") != final.get("Session"),
        "same_image": bool(re.fullmatch(r"[0-9a-fA-F]{64}", reload.get("FirstRestoredImageSha256") or ""))
            and reload["FirstRestoredImageSha256"] == reload.get("CurrentRestoredImageSha256"),
    }
    if step.platform == "windows":
        checks.update(proton_owner(result, "passed-colony-owner-load", revision, files))
    for stage, owner in (("cold", first), ("menu", final)):
        scenarios = owner.get("Scenarios") or []
        checks.update({stage + "_" + k: v for k, v in batch_checks(scenarios, scenario).items()})
        checks[stage + "_advanced"] = owner.get("CompletedFrames", 0) > receipt["frame"]
        checks[stage + "_healthy"] = (owner.get("State") == 1 and owner.get("Faulted") is False
                                      and owner.get("Error") == "" and owner.get("SkippedRelaxations") == 0
                                      and zero_failed_pressure_attempts(owner))
        # A fresh owner report alone does not prove the fixture ran again.
        checks[stage + "_live_assertions"] = bool(scenarios) and scenarios[0].get("Session") == owner.get("Session")
        names = [c.get("Name") for c in scenarios[0].get("Checks") or []] if scenarios else []
        checks[stage + "_post_load_behavior"] = (len(names) == len(set(names))
                                                and FIXTURE_ASSERTIONS[scenario].issubset(names))
    return checks, {"fixture": receipt, "reload": reload, **owner_details(result)}


def linux_checks(rc: int, output: Path, requested: str | None = None) -> tuple[dict, dict]:
    """Check the harness exit and reconcile gameplay batches with their scenario reports."""
    result = read_json(output / "result.json")
    owner = read_json(output / LINUX_PROFILE / VALIDATION / "colony-owner.json")
    scenarios = owner.get("Scenarios") or []
    details = {"classification": result.get("status", result.get("classification")),
               "timed_out": result.get("timed_out"), "mod_failure_lines": result.get("mod_failure_lines"),
               "owner": {key: owner.get(key) for key in (
                   "State", "Faulted", "CompletedFrames", "RejectedAttempts", "SkippedRelaxations",
                   "MaximumRelativeMassError", "MaximumRelativeEnergyError", "TraceSinkKg", "TraceSinkJoules",
                   "Error", "OwnerConfigFlags", "Saves", "Loads")},
               "rejection_criteria": rejection_details(owner),
               "scenarios": [{"Name": s.get("Name"), "Finished": s.get("Finished"), "Passed": s.get("Passed"),
                              "failed_checks": [{"Name": c.get("Name"), "Detail": c.get("Detail")}
                                                for c in s.get("Checks") or [] if c.get("Passed") is not True]}
                             for s in scenarios]}
    checks = {"harness_pass": rc == 0}
    if requested is not None:
        checks["batch_report_passed"] = (result.get("status") == "passed-colony-owner"
                                         and result.get("exit_code") == 0 and result.get("timed_out") is False)
        checks.update(batch_checks(scenarios, requested))
    return checks, details


def cycle_checks(rc: int, output: Path, frames: int, hashes: dict, package: Path, manifest: dict,
                 manifest_sha: str, source: Path, copy: Path, expected: str = FROZEN_SAVE_SHA256) -> tuple[dict, dict]:
    """The prepared-save driver's acceptance, unchanged; ``frames`` is 3,000 or 30,000."""
    root = output / LINUX_PROFILE / VALIDATION
    owner, colony = read_json(root / "colony-owner.json"), read_json(root / "colony-validation.json")
    player = output / "Player.log"
    text = player.read_text(errors="replace") if player.exists() else ""
    autosaves = re.findall(r"Saved to \[([^\n]*[\\/]auto_save[\\/][^\n]*\.sav)\]", text)
    existing = [{"path": str(p), "bytes": p.stat().st_size, "sha256": sha256(p)}
                for p in sorted({Path(x) for x in autosaves}) if p.is_file() and p.stat().st_size > 0]
    after = package_hashes(package, manifest)
    profile = owner.get("RestoredOwner") or {}
    family = {31: 11, 32: 12}.get(profile.get("PhysicalVersion"))  # game profiles 11/12 = core31/32
    checks = {
        "harness_pass": rc == 0,
        "all_three_alive": colony.get("Duplicants") == 3,
        "owner_healthy": owner.get("State") == 1 and owner.get("Faulted") is False and owner.get("Error") == "",
        "zero_failed_pressure_attempts": zero_failed_pressure_attempts(owner),
        "zero_skipped_relaxations": owner.get("SkippedRelaxations") == 0,
        "ledgers_close_at_existing_native_bounds": finite(owner.get("MaximumRelativeMassError"), 1e-8)
            and finite(owner.get("MaximumRelativeEnergyError"), 1e-6),
        "new_frames": owner.get("CompletedFrames", 0) - colony.get("RestoredFrame", 0) >= frames,
        "natural_autosave_log_present": bool(autosaves),
        "natural_autosave_files_present": bool(existing),
        "default_config_flags": owner.get("OwnerConfigFlags") == 29,
        "saved_default_profile_twelve": family == 12 and profile.get("LiquidLaw") == 1
            and profile.get("PressureIterationCap") == 400 and profile.get("HeatIterationCap") == 800
            and profile.get("GasHeatMixing") == 8,
        "frozen_package_unchanged": after == hashes and sha256(package / "package-manifest.json") == manifest_sha,
        "original_save_unchanged": sha256(source) == expected,
        "copied_save_unchanged": sha256(copy) == expected,
    }
    telemetry = root / "development-telemetry.jsonl"
    lines = []
    if telemetry.exists():
        for line in telemetry.read_text().splitlines():
            try:
                lines.append(json.loads(line))
            except ValueError:
                lines.append({})
    games = [x.get("Game", {}) for x in lines if x.get("Game", {}).get("Started")]
    cycles = [games[0].get("Cycle"), games[-1].get("Cycle")] if games else []
    delta = cycles[1] - cycles[0] if games and all(type(x) is int for x in cycles) else None
    checks["no_invincibility"] = bool(games) and all(x.get("DebugInvincible") is False for x in games)
    checks["all_samples_three_alive"] = bool(games) and all(x.get("Duplicants") == 3 for x in games)
    checks["actual_game_cycles"] = delta is not None and delta >= frames // 3000
    checks["telemetry_sequences_complete"] = len(lines) >= 2 and [x.get("Sequence") for x in lines] == list(range(1, len(lines) + 1))
    # The log line reads "perf frames A-B session N partial P:"; a partial window is the shorter last one.
    windows = [tuple(map(int, x)) for x in re.findall(r"perf frames (\d+)-(\d+) session \d+ partial (\d):", text)]
    perf = [(a, b) for a, b, _ in windows]
    gaps = [{"previous": list(a), "next": list(b)} for a, b in zip(perf, perf[1:]) if b[0] != a[1] + 1]
    checks["performance_windows_complete"] = bool(perf) and not gaps and all(b - a + 1 == 150 for a, b, partial in windows if not partial)
    details = {"natural_autosaves": autosaves, "existing_natural_autosaves": existing, "game_cycles": cycles,
               "game_cycle_delta": delta,
               "game_time_in_cycles": [games[0].get("TimeInCycles"), games[-1].get("TimeInCycles")] if games else [],
               "saved_profile_family": family,
               "owner": {key: owner.get(key) for key in ("State", "Faulted", "CompletedFrames", "RejectedAttempts",
                                                         "SkippedRelaxations", "MaximumRelativeMassError",
                                                         "MaximumRelativeEnergyError", "TraceSinkKg", "TraceSinkJoules",
                                                         "OwnerConfigFlags", "Error")},
               "rejection_criteria": rejection_details(owner),
               "restored_frame": colony.get("RestoredFrame"), "duplicants": colony.get("Duplicants"),
               "performance_windows": {"count": len(perf), "first": list(perf[0]) if perf else None,
                                       "last": list(perf[-1]) if perf else None, "gaps": gaps}}
    return checks, details


def proton_common(result: dict, revision: str, files: dict) -> dict:
    return {
        "exit_code_zero": result.get("exit_code") == 0,
        "observed_player_exit_zero": result.get("observed_player_exit_code") == 0,
        "clean_exact_source": result.get("source_revision") == revision and result.get("source_dirty") is False,
        "clean_exact_runner": result.get("runner_git_revision") == revision and result.get("runner_git_status") == "",
        "no_mod_failure_lines": result.get("mod_failure_lines") == [],
        "not_timed_out": result.get("timed_out") is False,
        "labelled_proton_not_windows_os": result.get("actual_windows_os") is False and result.get("target_platform") == "WindowsPlayer",
        "package_is_bundle": (result.get("package_manifest") or {}).get("files") == files,
    }


def proton_owner(result: dict, status: str, revision: str, files: dict) -> dict:
    owner = result.get("colony_owner") or {}
    return {**proton_common(result, revision, files),
            "status": result.get("status") == status,
            "no_ma_environment_overrides": result.get("owner_environment_overrides") is False,
            "owner_healthy": owner.get("State") == 1 and owner.get("Faulted") is False and owner.get("Error") == "",
            "zero_failed_pressure_attempts": zero_failed_pressure_attempts(owner),
            "zero_skipped_relaxations": owner.get("SkippedRelaxations") == 0,
            "ledgers_close_at_existing_native_bounds": finite(owner.get("MaximumRelativeMassError"), 1e-8)
                and finite(owner.get("MaximumRelativeEnergyError"), 1e-6),
            "default_config_flags": owner.get("OwnerConfigFlags") == 29,
            "all_scenarios_passed": all(s.get("Finished") is True and s.get("Passed") is True
                                        for s in owner.get("Scenarios", []))}


def owner_details(result: dict) -> dict:
    owner = result.get("colony_owner") or {}
    return {"runner_status": result.get("status"),
            "owner": {key: owner.get(key) for key in ("CompletedFrames", "RejectedAttempts", "SkippedRelaxations",
                                                      "MaximumRelativeMassError", "MaximumRelativeEnergyError",
                                                      "OwnerConfigFlags", "Error")},
            "rejection_criteria": rejection_details(owner),
            "scenarios": [{"Name": s.get("Name"), "Finished": s.get("Finished"), "Passed": s.get("Passed"),
                           "failed_checks": [{"Name": c.get("Name"), "Detail": c.get("Detail")}
                                             for c in s.get("Checks") or [] if c.get("Passed") is not True]}
                          for s in owner.get("Scenarios", [])],
            "mod_failure_lines": result.get("mod_failure_lines")}


def proton_checks(step: Step, output: Path, revision: str, files: dict) -> tuple[dict, dict]:
    result = read_json(output / "result.json")
    if not result:
        return {"result_present": False}, {}
    report = result.get("colony_report") or {}
    owner = result.get("colony_owner") or {}
    kind = step.kind
    quit_menu = {"menu_then_desktop_quit": result.get("quit_from_menu_observed") is True}
    if kind == "proton-batch":
        checks = {**proton_owner(result, "passed-colony-owner", revision, files),
                  **batch_checks(owner.get("Scenarios") or [], step.options.get("scenario", ""))}
    elif kind == "meteor-reload":
        reload = owner.get("OwnerMenuReload") or {}
        restored = report.get("RestoredFrame")
        checks = {**proton_owner(result, "passed-colony-owner-load", revision, files),
                  "meteor_save_loaded": (result.get("load_save_fixture") or {}).get("sha256") == METEOR_SAVE_SHA256,
                  "spaced_out_active": result.get("dlc_selection_verified") is True
                      and report.get("RequiredLoadDlcIds") == ["EXPANSION1_ID"],
                  "advanced_after_restore": restored == 101524 and owner.get("CompletedFrames", 0) >= restored + 300,
                  "saved_again": owner.get("Saves", 0) >= 1,
                  "menu_reload_verified": all(reload.get(k) is True for k in
                                              ("Requested", "Verified", "ShutdownObserved", "MainMenuObserved"))}
    elif kind == "proton-contact":
        checks = {**proton_owner(result, "passed-colony-owner", revision, files), **quit_menu,
                  "windows_contact_scenario": [s.get("Name") for s in owner.get("Scenarios", [])] == ["windows-contact"]}
    elif kind == "proton-base-source":
        saved = Path(result.get("host_saved_file") or "/nonexistent")
        checks = {**proton_owner(result, "passed-colony-owner", revision, files), **quit_menu,
                  "three_alive": report.get("Duplicants") == 3,
                  "saved_file_recorded": saved.is_file() and sha256(saved) == result.get("host_saved_file_sha256")}
    elif kind == "proton-prepared-cycle":
        checks = {**proton_owner(result, "passed-colony-owner-load", revision, files), **quit_menu,
                  "long_run": report.get("LongRun") is True, "three_alive": report.get("Duplicants") == 3,
                  "full_cycle_frames": owner.get("CompletedFrames", 0) - report.get("RestoredFrame", 0) >= PREPARED_CYCLE_FRAMES}
    elif kind == "proton-autosave-cold":
        checks = {**proton_owner(result, "passed-colony-owner-load", revision, files), **quit_menu,
                  "three_alive": report.get("Duplicants") == 3}
    elif kind == "proton-settings":
        source = step.options["stage"] == "source"
        values = (owner.get("ColonySettings") or {}).get("Values", {})
        held = result.get("inspection_seconds_held")
        checks = {"passed": result.get("status") == ("passed-colony-owner" if source else "passed-colony-owner-load"),
                  "source": result.get("source_revision") == revision and result.get("source_dirty") is False,
                  "healthy": owner.get("State") == 1 and owner.get("Faulted") is False and owner.get("Error") == "",
                  "settings_restored": [values.get(key) for key in SETTINGS_KEYS] == SETTINGS_EXPECTED,
                  "inspection_requested": result.get("inspection_seconds_requested") == SETTINGS_INSPECTION_SECONDS,
                  "controlled_runner_exit": result.get("exit_code") == 0,
                  "not_timed_out": result.get("timed_out") is False,
                  "no_early_mod_failure": result.get("stopped_early_for_mod_failure") is False,
                  "normal_desktop_exit": result.get("observed_player_exit_code") == 0,
                  "no_mod_errors": result.get("mod_failure_lines") == [],
                  "screenshots": all((output / (name + ".png")).is_file() for name in SETTINGS_SHOTS)}
        return checks, {"runner_status": result.get("status"), "settings": values,
                        "inspection_seconds_held": held,
                        "observed_player_exit_code": result.get("observed_player_exit_code")}
    elif kind in ("proton-spacedout", "proton-spacedout-ui-load"):
        sys.path.insert(0, str(TOOLS))
        import oni_dlc_matrix
        loading = kind == "proton-spacedout-ui-load" or step.options.get("stage") in ("cold", "menu")
        menu = step.options.get("stage") == "menu"
        try:
            oni_dlc_matrix.verify_case(result, "proton", 1, loading, menu)
            verified, reason = True, None
        except (ValueError, KeyError, TypeError) as error:
            verified, reason = False, str(error)
        checks = {**proton_common(result, revision, files), **quit_menu,
                  "ordinary_spaced_out_case": verified,
                  "no_ma_environment_overrides": result.get("owner_environment_overrides") is False,
                  "owner_world_germs": (owner.get("WorldGerms") or {}).get("Supported") is True}
        details = owner_details(result)
        details["verify_case_error"] = reason
        return checks, details
    elif kind == "proton-spacedout-ui":
        evidence = read_json(output / "ordinary-ui-evidence.json")
        header = evidence.get("header") or {}
        save = Path(evidence.get("save") or "/nonexistent")
        wrapper = result.get("ordinary_spacedout_ui") or {}
        checks = {**proton_common(result, revision, files),
                  "status": result.get("status") == "passed-scoped-main-menu",
                  "no_validation_config": wrapper.get("colony_validation_absent") is True
                      and not any(output.rglob("colony-validation.json")),
                  "no_physics_overrides": wrapper.get("physics_environment_overrides") is False,
                  "owner_started": bool(evidence.get("owner_start")),
                  "embark_and_manual_save": evidence.get("saves", 0) >= 2,
                  "desktop_quit_after_save": evidence.get("quit_after_last_save") is True,
                  "ordinary_spaced_out_save": header.get("dlcIds") == ["EXPANSION1_ID"] and header.get("isAutoSave") is False
                      and header.get("sandboxEnabled") is False and header.get("numberOfDuplicants") == 3
                      and save.is_file() and sha256(save) == evidence.get("save_sha256"),
                  "screenshots": all((output / ("ordinary-" + name + ".png")).is_file() for name in UI_SHOTS)}
        return checks, {"runner_status": result.get("status"), "evidence": evidence}
    else:
        raise ValueError("Unknown WindowsPlayer step " + kind)
    return checks, owner_details(result)


# ---------------------------------------------------------------- inputs of dependent steps

def stage_frozen_save(source: Path, copy: Path, expected: str = FROZEN_SAVE_SHA256) -> Path:
    """Copy the unchanged frozen save; the game only ever sees (and the runner re-copies) the copy."""
    if not source.is_file() or sha256(source) != expected:
        raise Refused("The prepared save differs from the fixed handoff source hash")
    if copy.exists():
        raise Refused(f"Refusing to reuse {copy}")
    shutil.copy2(source, copy)
    if sha256(copy) != expected or sha256(source) != expected:
        raise Refused("The copied prepared save differs")
    return copy


def base_source_save(output: Path, revision: str) -> Path:
    """Admit only the completed, unchanged base fixture save (prepared-cycle driver)."""
    result = read_json(output / "result.json")
    owner = result.get("colony_owner") or {}
    if (result.get("status") != "passed-colony-owner" or result.get("exit_code") != 0
            or result.get("source_revision") != revision or result.get("source_dirty") is not False
            or result.get("owner_environment_overrides") is not False):
        raise Refused("Base source did not pass the clean default route")
    if ((result.get("colony_report") or {}).get("Duplicants") != 3 or owner.get("OwnerConfigFlags") != 29
            or not (owner.get("PipeSave") or {}).get("AuditClosed")
            or not all(s.get("Passed") is True for s in owner.get("Scenarios", []))):
        raise Refused("Base source did not prove three alive, defaults and its checks")
    save = Path(result["host_saved_file"])
    data = save.read_bytes()
    _, header = save_header(data)
    if (hashlib.sha256(data).hexdigest() != result.get("host_saved_file_sha256")
            or header.get("numberOfDuplicants") != 3 or header.get("sandboxEnabled") is not False):
        raise Refused("Base save hash, living duplicants or sandbox header differs")
    return save


def prepared_autosave(output: Path, revision: str) -> Path:
    """Admit exactly one actual natural autosave of the completed prepared cycle."""
    result = read_json(output / "result.json")
    report = result.get("colony_report") or {}
    if report.get("LongRun") is not True or report.get("Duplicants") != 3:
        raise Refused("Prepared long run did not keep three duplicants alive")
    if (result.get("status") != "passed-colony-owner-load" or result.get("exit_code") != 0
            or result.get("source_revision") != revision or result.get("source_dirty") is not False
            or result.get("owner_environment_overrides") is not False):
        raise Refused("Prepared cycle did not pass the clean default route")
    autos = []
    for file in output.rglob("*.sav"):
        try:
            _, info = save_header(file.read_bytes())
        except (OSError, ValueError, struct.error):
            continue
        if info.get("isAutoSave") is True:
            autos.append(file)
    if len(autos) != 1:
        raise Refused(f"Expected exactly one natural autosave; found {len(autos)}")
    save = autos[0].resolve()
    build, header = save_header(save.read_bytes())
    if (not save.is_relative_to(output.resolve()) or build not in mod_identity.GAME_BUILDS or build != result.get("game_build") or header.get("isAutoSave") is not True
            or header.get("numberOfCycles", 0) < 1 or header.get("numberOfDuplicants") != 3):
        raise Refused("The autosave header does not prove a day rollover with three duplicants")
    return save


def linux_cycle_autosave(output: Path, revision: str) -> Path:
    """The natural autosave a passed Linux cycle run wrote: a colony save of the running game build."""
    result = read_json(output / "result.json")
    if (result.get("status") != "passed-colony-owner-load" or result.get("exit_code") != 0
            or result.get("source_revision") != revision):
        raise Refused("The cycle run did not pass on this revision")
    autos = []
    for file in sorted((output / "auto_save").glob("*.sav")):
        try:
            build, info = save_header(file.read_bytes())
        except (OSError, ValueError, struct.error):
            continue
        if info.get("isAutoSave") is True and build in mod_identity.GAME_BUILDS:
            autos.append(file)
    if not autos:
        raise Refused("The cycle run left no natural autosave")
    return autos[-1].resolve()


# What the refused save is told: the mod is not active because the game's code differs (ModAdmission.GameFiles).
RESUME_REFUSAL_CAUSE = "[Mixed Atmospheres] Colony save refused before loading: This colony uses Mixed Atmospheres, which is not active because the game's code differs from the supported build"


def resume_refused_command(package: Path, output: Path, infra: Infra, save: Path, other_mod: Path, platform: str = "linux") -> list[str]:
    """The main menu resumes `save` while a mod loaded first keeps Mixed Atmospheres off (tools/GameContractOtherMod).

    The stand-in runs with MA_OTHER_MOD_REMOVES_PATCHES=1: it patches two game methods the mod uses and removes
    the patches again. Harmony's patch mark stays on them and no mod's patch accounts for it, so the game's code
    reads as changed (another mod's patch alone is accepted, docs/game-update-resilience.md#other-mods), while
    the two load entries stay verified and the mod's guard is installed on them.
    """
    return [sys.executable, "tools/oni_headless.py", "run", "--game-dir", str(infra.linux_game), "--package", str(package),
            *linux_player(infra, platform), "--mode", "menu", "--resume-save", str(save), "--extra-mod-first", str(other_mod),
            *display_arguments(infra, platform), "--timeout", "600", "--output", str(output)]


def menu_other_mod_command(package: Path, output: Path, infra: Infra, mod: Path, platform: str = "linux") -> list[str]:
    """The main menu with another mod loaded first; the release folder is judged by the game's log."""
    return [sys.executable, "tools/oni_headless.py", "run", "--game-dir", str(infra.linux_game), "--package", str(package),
            *linux_player(infra, platform), "--mode", "menu", "--extra-mod-first", str(mod), *display_arguments(infra, platform),
            "--timeout", "600", "--output", str(output)]


# What every moono step also requires (MOONO_EXCLUDED aside): the game ran through Moono, its release is recorded,
# and the mod verified the game there ("Game build N verified on Moono vX", GameBuildCheck.VerifyManaged).
def moono_checks(output: Path, tweaks: str = MOONO_TWEAKS, refused: bool = False) -> tuple[dict, dict]:
    result = read_json(output / "result.json") if (output / "result.json").is_file() else {}
    player = result.get("moono_player") or {}
    release = player.get("release")
    log = (output / "Player.log").read_text(errors="replace") if (output / "Player.log").is_file() else ""
    verified = re.search(r"\[Mixed Atmospheres\] (?:Game build \d+ verified|Not active on game build \d+) on Moono (\S+?)[: ]", log)
    source = (player.get("tweaks_effective") or {}).get("source")
    checks = {"ran_on_moono": result.get("player") == "moono",
              "moono_release_recorded": bool(release),
              # Moono's own defaults come from its option lines without --game-tweak; any other set from the command line.
              "moono_tweaks_as_asked": player.get("tweaks") == tweaks and source is not None
                  and (source != "command line" if tweaks == MOONO_TWEAKS else source == "command line"),
              ("mod_refused_on_moono" if refused else "mod_verified_on_moono"): bool(verified) and verified.group(1) == release
                  and verified.group(0).startswith("[Mixed Atmospheres] Not active" if refused else "[Mixed Atmospheres] Game build")}
    return checks, {"moono": {"release": release, "commit": player.get("commit"), "renderer": player.get("renderer"),
                              "tweaks": player.get("tweaks"), "tweaks_effective": player.get("tweaks_effective"),
                              "mod_line": verified.group(0) if verified else None}}


def moono_tweak_verify_checks(output: Path, qa_tools: Path) -> tuple[dict, dict]:
    """Moono's own judgement of its verify modes (ONI_TWEAK_VERIFY=1): `scripts/qa-tools.py verify LOG` of the
    Moono source clone prints each check's last summary as "ok NAME: ..." or "FAIL ..." and exits 1 on any
    mismatch or incident. Silence is no pass: at least one check must have reported."""
    if not qa_tools.is_file():
        raise Refused(f"Moono's qa-tools.py is not at {qa_tools}: the Moono source clone (local/moono/src) judges its verify modes")
    judged = subprocess.run([sys.executable, "-I", str(qa_tools), "verify", str(output / "Player.log")], capture_output=True, text=True, timeout=600)
    lines = judged.stdout.splitlines()
    reported = [line for line in lines if line.startswith("ok ")]
    return ({"moono_verify_no_difference": judged.returncode == 0 and not any(line.startswith("FAIL") for line in lines),
             "moono_verify_reported": bool(reported)},
            {"moono_verify": {"returncode": judged.returncode, "lines": lines[:60], "stderr": judged.stderr[-2000:]}})


def refused_guard_checks(rc: int, output: Path, save: Path, save_sha: str, altered: Path, altered_sha: str, build: int) -> tuple[dict, dict]:
    """The refused mod's load guard on Moono: the run's own copy of a game file differs (oni_headless --altered-game-file)."""
    result = read_json(output / "result.json")
    log = (output / "Player.log").read_text(errors="replace") if (output / "Player.log").is_file() else ""
    record = result.get("altered_game_file") or {}
    release = (result.get("moono_player") or {}).get("release") or ""
    checks = {"harness_pass": rc == 0, "refused_before_loading": result.get("status") == "passed-resume-refused",
              "run_game_file_altered": record.get("path") == MOONO_ALTERED_FILE and record.get("original_sha256") == altered_sha
                  and record.get("altered_sha256") not in (None, altered_sha),
              "licensed_file_unchanged": sha256(altered) == altered_sha,
              "mod_off_game_file_changed": f"(the game's code differs from the supported build); nothing is patched." in log
                  and "changed game file " + Path(MOONO_ALTERED_FILE).name in log,
              "guard_installed": "Only the verified save-load guard is installed." in log,
              "refusal_names_cause_on_moono": f"which is not active because the game's code differs from the supported build {build} on Moono {release}, so it was not loaded" in log,
              "input_save_unchanged": sha256(save) == save_sha}
    return checks, {"classification": result.get("status"), "altered_game_file": record, "input_save": {"path": str(save), "sha256": save_sha}}


def cross_save_checks(rc: int, output: Path, source_run: Path, save: Path, save_sha: str) -> tuple[dict, dict]:
    """Unity's player loads and runs a colony that Moono saved with its default tweaks."""
    result, source = read_json(output / "result.json"), read_json(source_run / "result.json")
    owner = read_json(output / LINUX_PROFILE / VALIDATION / "colony-owner.json")
    checks = {"harness_pass": rc == 0, "loaded_and_ran": result.get("status") == "passed-colony-owner-load",
              "ran_on_unity": result.get("player") == "unity",
              "save_written_by_moono": source.get("player") == "moono" and (source.get("moono_player") or {}).get("tweaks") == MOONO_TWEAKS,
              "owner_healthy": owner.get("State") == 1 and owner.get("Faulted") is False and owner.get("Error") == "",
              "input_save_unchanged": sha256(save) == save_sha}
    return checks, {"classification": result.get("status"), "input_save": {"path": str(save), "sha256": save_sha,
                    "written_by": {"release": (source.get("moono_player") or {}).get("release"), "run": str(source_run)}}}


# The harness's two passing menu verdicts: a release folder shows the mod active in the log; a development
# package, which the suite's own Linux steps use, also passes its integration probe at the menu.
MENU_ACTIVE = ("passed-menu-active", "passed-scoped-main-menu")


def menu_other_mod_checks(rc: int, output: Path) -> tuple[dict, dict]:
    result = read_json(output / "result.json")
    patches = result.get("other_mod_patches") or []
    checks = {"harness_pass": rc == 0, "mod_active": result.get("status") in MENU_ACTIVE,
              "other_mod_patches_named": bool(patches)}
    return checks, {"classification": result.get("status"), "other_mod_patches": patches,
                    "mod_failure_lines": result.get("mod_failure_lines")}


def resume_refused_checks(rc: int, output: Path, save: Path, save_sha: str) -> tuple[dict, dict]:
    result = read_json(output / "result.json")
    log = (output / "Player.log").read_text(errors="replace") if (output / "Player.log").is_file() else ""
    build, header = save_header(save.read_bytes())
    checks = {"harness_pass": rc == 0, "refused_before_loading": result.get("status") == "passed-resume-refused",
              # The mod is off because the game's code reads as changed, and its guard is what refused the save.
              "mod_off_game_code_changed": "(the game's code differs from the supported build); nothing is patched." in log,
              "guard_installed": "Only the verified save-load guard is installed." in log,
              "refusal_names_cause": RESUME_REFUSAL_CAUSE in log,
              "input_save_unchanged": sha256(save) == save_sha}
    return checks, {"classification": result.get("status"), "input_save": {"path": str(save), "sha256": save_sha, "game_build": build,
                    "save_version": f"{header.get('saveMajorVersion')}.{header.get('saveMinorVersion')}"}}


def settings_source_save(output: Path) -> Path:
    result = read_json(output / "result.json")
    save = Path(result.get("host_saved_file") or "/nonexistent")
    if not save.is_file() or sha256(save) != result.get("host_saved_file_sha256"):
        raise Refused("Settings source save changed")
    return save


def spacedout_source_save(output: Path) -> Path:
    result = read_json(output / "result.json")
    save = Path(result.get("host_saved_file") or "/nonexistent")
    if result.get("status") != "passed-colony-owner" or not save.is_file() or sha256(save) != result.get("host_saved_file_sha256"):
        raise Refused("The Spaced Out source run did not record its saved colony")
    return save


def ui_manual_save(output: Path) -> Path:
    evidence = read_json(output / "ordinary-ui-evidence.json")
    save = Path(evidence.get("save") or "/nonexistent")
    if evidence.get("saves", 0) < 2 or not save.is_file() or sha256(save) != evidence.get("save_sha256"):
        raise Refused("The ordinary UI run did not record its manual save")
    return save


def ui_evidence(output: Path) -> dict:
    """Read back the clicked New Game: owner start, saves, desktop quit and the last save's header."""
    log = (output / "Player.log").read_text(errors="replace") if (output / "Player.log").exists() else ""
    start = re.search(r"[^\n]*\[Mixed Atmospheres\] Colony owner started:[^\n]*", log)
    saves = re.findall(r"Saved to \[C:\\([^\]]*\.sav)\]", log)
    evidence = {"owner_start": start.group(0) if start else None, "saves": len(saves),
                "quit_after_last_save": bool(saves) and "Game.OnApplicationQuit" in log[log.rfind("Saved to"):]}
    if saves:
        save = output / "compatdata/pfx/drive_c" / Path(*saves[-1].split("\\"))
        if save.is_file():
            data = save.read_bytes()
            info = embedded_header(data)
            evidence.update(save=str(save), save_sha256=hashlib.sha256(data).hexdigest(),
                            header={key: info.get(key) for key in ("baseName", "numberOfCycles", "numberOfDuplicants",
                                                                 "isAutoSave", "dlcIds", "clusterId", "sandboxEnabled")
                                    if key in info})
    write_json(output / "ordinary-ui-evidence.json", evidence)
    return evidence


# ---------------------------------------------------------------- the run

class Suite:
    def __init__(self, revision: str, tier: str, platforms: tuple[str, ...], layout: Layout, infra: Infra,
                 steps: list[Step], keep_going: bool):
        self.revision, self.tier, self.platforms = revision, tier, platforms
        self.runner_revision = revision
        self.layout, self.infra, self.steps, self.keep_going = layout, infra, steps, keep_going
        self.records: dict[str, dict] = {}
        self.packages: dict[str, dict] = {}
        self.summary = {"kind": "private-release-acceptance", "revision": revision, "tier": tier,
                        "platforms": list(platforms), "tag": layout.tag, "tool": str(Path(__file__).resolve()),
                        "tool_revision": git("rev-parse", "HEAD"),
                        "tool_changes": git("status", "--porcelain", "--", "tools/acceptance_suite.py").splitlines(),
                        "started": now(), "source": str(layout.source),
                        "gpu_display": infra.gpu_display,
                        "proton": str(infra.proton), "linux_game": str(infra.linux_game),
                        "windows_game": str(infra.windows_game),
                        "frozen_save": {"path": str(FROZEN_SAVE), "sha256": FROZEN_SAVE_SHA256},
                        "tier_steps": list(dict.fromkeys(step.name for step in [*plan(tier, PLATFORMS), *steps])),
                        "requested_steps": [step.name for step in steps], "steps": []}

    def save(self) -> None:
        records = [self.records[step.name] for step in self.steps if step.name in self.records]
        tier = self.summary["tier_steps"]
        passed = {r["name"] for r in records if r["status"] == "passed"}
        self.summary.update(steps=records, packages=self.packages, updated=now(),
                            failed=[r["name"] for r in records if r["status"] == "failed"],
                            skipped=[r["name"] for r in records if r["status"] == "skipped"],
                            not_run=[name for name in tier if name not in passed and name not in self.records],
                            tier_passed=all(name in passed for name in tier))
        write_json(self.layout.summary, self.summary)

    def record(self, step: Step, status: str, **values) -> dict:
        record = {"name": step.name, "platform": step.platform, "kind": step.kind, "status": status, **values}
        self.records[step.name] = record
        self.save()
        print(f"[acceptance] {now()} {step.name}: {status}" +
              (f" {sorted(k for k, v in record.get('checks', {}).items() if not v)}" if status == "failed" else ""),
              flush=True)
        return record

    def run(self) -> int:
        self.layout.runs.mkdir(parents=True, exist_ok=bool(self.records))
        self.save()
        stopped = False
        for step in self.steps:
            if step.name in self.records:
                continue  # Verified, contiguous prefix from an explicit continuation.
            if stopped:
                break
            pause = self.layout.runs / "pause-after-step"
            if self.tier == "release" and step.kind != "build" and self.records and pause.is_file():
                pause.unlink()
                print(f"[acceptance] Paused before {step.name}. Resume with --tag {self.layout.tag} "
                      f"--resume-summary-sha256 {sha256(self.layout.summary)}", flush=True)
                return 75
            missing = [dep for dep in step.deps if self.records.get(dep, {}).get("status") != "passed"]
            if missing:
                self.record(step, "skipped", reason="dependency did not pass in this tag: " + ", ".join(missing))
                continue
            print(f"[acceptance] {now()} start {step.name}", flush=True)
            started = now()
            try:
                checks, details = self.execute(step)
                status = "passed" if checks and all(checks.values()) else "failed"
                self.record(step, status, started=started, finished=now(), checks=checks, **details)
            except Refused as error:
                self.record(step, "failed", started=started, finished=now(), checks={"preconditions": False},
                            error=str(error.code if isinstance(error.code, str) else error))
            except Exception as error:  # a checker or helper defect must not hide later steps
                self.record(step, "failed", started=started, finished=now(), checks={"completed_without_error": False},
                            error=repr(error))
            if self.records[step.name]["status"] == "failed" and not self.keep_going:
                stopped = True
        self.summary["finished"] = now()
        self.save()
        print(f"[acceptance] summary {self.layout.summary}: tier_passed={self.summary['tier_passed']} "
              f"failed={self.summary['failed']} skipped={self.summary['skipped']}", flush=True)
        requested = all(self.records.get(s.name, {}).get("status") == "passed" for s in self.steps)
        return 0 if requested else 2

    # Each step returns (checks, details).
    def execute(self, step: Step) -> tuple[dict, dict]:
        if step.kind == "offline":
            verify_source(self.layout, self.revision)
            output = self.layout.runs / step.name
            output.mkdir()
            build = ROOT / "build-production"
            env = clean_env({"CTEST_PARALLEL_LEVEL": "8"})
            powershell = common_root() / "build-powershell"
            if (powershell / "pwsh").is_file():
                env["PATH"] = str(powershell) + os.pathsep + env["PATH"]
            record = {"output": str(output)}
            passed = run_build(offline_commands(build, output, self.infra.linux_game), ROOT, env,
                               output / "checks.log", record)
            verify_source(self.layout, self.revision)
            return {"standalone_and_colonies": passed}, record
        if step.kind == "build":
            build = build_linux if step.platform == "linux" else build_windows
            checks, record = build(self.layout, self.revision, self.infra)
            self.packages[step.platform] = {key: record.get(key) for key in (
                "package", "manifest_sha256", "file_count", "zip_sha256", "imports", "imports_system_only",
                "commands", "passed", "reused_verified_package")}
            return checks, {"build": self.packages[step.platform]}
        verify_source(self.layout, self.runner_revision)
        package = self.layout.windows_package if step.platform == "windows" else self.layout.linux_package
        manifest = verify_package(package, self.revision)
        output = self.layout.runs / step.name
        log = self.layout.runs / (step.name + ".log")
        if output.exists() or log.exists():
            raise Refused(f"Refusing to reuse run output {output}")
        if step.kind == "fixture-reload":
            source = self.layout.runs / step.deps[0]
            receipt = self.records[step.deps[0]]["fixture"]
            if fixture_receipt(source, step.platform) != receipt:
                raise Refused("Scenario save changed after the source game exited")
            save = fixture_folder(source, step.platform) / "colony-owner.sav"
            command = (windows_command(step, package, output, self.infra, self.layout.source, save)
                       if step.platform == "windows" else linux_command(step, package, output, self.infra, save))
            rc = self.game(command, log, clean_env())
            checks, details = fixture_checks(step, output, receipt, self.revision, manifest["files"])
            checks.update(harness_pass=rc == 0, source_intact=save.is_file() and sha256(save) == receipt["sha256"])
            details.update(output=str(output), log=str(log), returncode=rc)
        elif step.platform == "windows":
            checks, details = self.windows(step, package, manifest, output, log)
        else:
            checks, details = self.linux(step, package, manifest, output, log)
        if step.options.get("save_fixture") and all(checks.values()):
            details["fixture"] = fixture_receipt(output, step.platform)
        if step.platform == "moono" and step.kind != "cross-save":
            extra, facts = moono_checks(output, step.options.get("moono_tweaks", MOONO_TWEAKS), step.kind == "refused-guard")
            checks, details = {**checks, **extra}, {**details, **facts}
        if step.options.get("tweak_verify"):
            extra, facts = moono_tweak_verify_checks(output, SHARED / "local/moono/src/scripts/qa-tools.py")
            checks, details = {**checks, **extra}, {**details, **facts}
        if step.options.get("save_controls"):
            control = (read_json(output / LINUX_PROFILE / VALIDATION / "colony-owner.json").get("SaveControl") or {})
            checks["save_controls_completed"] = control.get("Completed") == step.options["save_controls"]
            details["save_control"] = control
        return checks, details

    def game(self, command: list[str], log: Path, env: dict) -> int:
        with log.open("x") as stream:
            stream.write(f"[acceptance] {now()} {' '.join(command)}\n")
            stream.flush()
            return subprocess.run(slot(command), cwd=self.layout.source, env=env, stdout=stream,
                                  stderr=subprocess.STDOUT).returncode

    def linux(self, step: Step, package: Path, manifest: dict, output: Path, log: Path) -> tuple[dict, dict]:
        env = clean_env({"MA_COLONY_FAULT_DUMP": str(output / "fault-dump.bin"),
                         **{key: value.replace("{output}", str(output)) for key, value in step.options.get("env", {}).items()}})
        common = {"output": str(output), "log": str(log), "package_source": manifest["source_revision"]}
        if step.kind == "resume-refused":
            save = linux_cycle_autosave(self.layout.runs / step.deps[0], self.revision)
            save_sha = sha256(save)
            other_mod = self.layout.runs / (step.name + "-other-mod")
            if other_mod.exists():
                raise Refused(f"Refusing to reuse {other_mod}")
            built = subprocess.run(["dotnet", "build", "tools/GameContractOtherMod", "-c", "Release", "-o", str(other_mod), "--nologo",
                                    "-v", "quiet", "-p:UseSharedCompilation=false", "-p:OniGameDir=" + str(self.infra.linux_game)],
                                   cwd=self.layout.source, env=clean_env(), capture_output=True, text=True)
            if built.returncode != 0:
                raise Refused("The stand-in mod did not build: " + (built.stdout + built.stderr)[-400:])
            # The stand-in removes its patches again and leaves the load entries alone (resume_refused_command).
            env["MA_OTHER_MOD_REMOVES_PATCHES"] = "1"
            rc = self.game(resume_refused_command(package, output, self.infra, save, other_mod, step.platform), log, env)
            checks, details = resume_refused_checks(rc, output, save, save_sha)
            return checks, {**common, "returncode": rc, **details}
        if step.kind == "refused-guard":
            save = linux_cycle_autosave(self.layout.runs / step.deps[0], self.revision)
            save_sha = sha256(save)
            altered = self.infra.linux_game / step.options["altered"]
            altered_sha = sha256(altered)
            rc = self.game(linux_command(step, package, output, self.infra, load=save), log, env)
            build = mod_identity.installed_build(self.infra.linux_game, "linux-x64")
            checks, details = refused_guard_checks(rc, output, save, save_sha, altered, altered_sha, build)
            return checks, {**common, "returncode": rc, **details}
        if step.kind == "cross-save":
            source_run = self.layout.runs / step.deps[0]
            save = linux_cycle_autosave(source_run, self.revision)
            save_sha = sha256(save)
            rc = self.game(linux_command(step, package, output, self.infra, load=save), log, env)
            checks, details = cross_save_checks(rc, output, source_run, save, save_sha)
            return checks, {**common, "returncode": rc, **details}
        if step.kind == "menu-other-mod":
            rc = self.game(menu_other_mod_command(package, output, self.infra, other_mod_folder(step.options["mod"]), step.platform), log, env)
            checks, details = menu_other_mod_checks(rc, output)
            return checks, {**common, "returncode": rc, **details}
        if step.kind == "batch" and step.options["scenario"] in OTHER_MOD_SCENARIOS:
            other_mod_folder(OTHER_MOD_SCENARIOS[step.options["scenario"]])
        if step.kind != "cycle":
            rc = self.game(linux_command(step, package, output, self.infra), log, env)
            checks, details = linux_checks(rc, output, step.options["scenario"] if step.kind == "batch" else None)
            return checks, {**common, "returncode": rc, **details}
        source = SHARED / FROZEN_SAVE
        require_base_game_save(save_header(source.read_bytes())[1])
        copy = stage_frozen_save(source, self.layout.runs / (step.name + "-input.sav"))
        manifest_sha = sha256(package / "package-manifest.json")
        hashes = package_hashes(package, manifest)
        if hashes != manifest["files"]:
            raise Refused("Frozen package file hashes do not match its manifest")
        env["MA_COLONY_DUPE_LOG"] = "1"
        rc = self.game(linux_command(step, package, output, self.infra, load=copy), log, env)
        checks, details = cycle_checks(rc, output, step.options["frames"], hashes, package, manifest, manifest_sha,
                                       source, copy)
        return checks, {**common, "returncode": rc, "copied_save": str(copy), **details}

    def windows(self, step: Step, package: Path, manifest: dict, output: Path, log: Path) -> tuple[dict, dict]:
        runs, kind = self.layout.runs, step.kind
        load = None
        if kind == "meteor-reload":
            load = stage_frozen_save(SHARED / METEOR_SAVE, runs / "meteor-input.sav", METEOR_SAVE_SHA256)
        elif kind == "proton-prepared-cycle":
            load = base_source_save(runs / "windows-base-source", self.revision)
        elif kind == "proton-autosave-cold":
            load = prepared_autosave(runs / "windows-prepared-cycle", self.revision)
        elif kind == "proton-settings":
            if step.options["stage"] == "source":
                load = runs / "windows-settings-preset.json"
                if load.exists():
                    raise Refused(f"Refusing to reuse {load}")
                write_json(load, SETTINGS_PRESET)
            else:
                load = settings_source_save(runs / "windows-settings-source")
        elif kind == "proton-spacedout" and step.options["stage"] != "source":
            load = spacedout_source_save(runs / "windows-spacedout-source")
        elif kind == "proton-spacedout-ui-load":
            load = ui_manual_save(runs / "windows-spacedout-ui")
        preset = kind == "proton-settings" and step.options["stage"] == "source"
        load_sha = sha256(load) if load is not None and not preset else None
        command = windows_command(step, package, output, self.infra, self.layout.source, load)
        rc = self.game(command, log, clean_env())
        if kind == "proton-spacedout-ui" and output.exists():
            ui_evidence(output)
        checks, details = proton_checks(step, output, self.revision, manifest["files"])
        if load_sha is not None:
            checks["input_save_unchanged"] = load.is_file() and sha256(load) == load_sha
            details["input_save"] = {"path": str(load), "sha256": load_sha}
        return checks, {"output": str(output), "log": str(log), "returncode": rc, **details}


# ---------------------------------------------------------------- in-slot helpers

def proton_runner(source: Path):
    sys.path.insert(0, str(source / "tools"))
    import oni_proton_headless
    return oni_proton_headless


def longrun_wrapper(source: Path, arguments: list[str]) -> int:
    """Only the staged validation request changes: LongRun and 150-frame telemetry (prepared-cycle control)."""
    runner = proton_runner(source)
    if "--mode" not in arguments or arguments[arguments.index("--mode") + 1] != "colony-owner-load":
        raise SystemExit("Prepared owner load only")
    if any(flag in arguments for flag in ("--save-colony", "--resave-before-resume", "--reload-in-process",
                                          "--scenario", "--settings-preset", "--trace-shutdown")):
        raise SystemExit("No fixed-window or settings fixtures in a long run")
    output = Path(arguments[arguments.index("--output") + 1]).resolve()
    original = runner.common.write_json
    requested = {}

    def request(path, value):
        if Path(path).name == "colony-validation.json" and isinstance(value, dict) and value.get("Mode") == "colony-owner-load":
            value = {**value, "LongRun": True, "TelemetryIntervalFrames": 150}
            requested["value"] = value
        return original(path, value)

    runner.common.write_json = request
    sys.argv = ["oni_proton_headless.py", *arguments]
    try:
        code = runner.main()
    finally:
        path = output / "result.json"
        if path.exists():
            shutil.copy2(path, output / "result.canonical.json")
            result = json.loads(path.read_text())
            result["private_long_run_validation_control"] = {
                "LongRun": True, "TelemetryIntervalFrames": 150, "wrapper": str(Path(__file__).resolve()),
                "canonical_result_preserved": "result.canonical.json",
                "scope": "Only staged validation configuration. Enables the existing compiled alive-peak guard and "
                         "development telemetry; no environment/settings/physics/rate/bound changes."}
            if requested:
                original(output / "long-run-request.json", requested["value"])
            original(path, result)
    return code


def pin_ui_resolution(runner) -> None:
    """Keep recorded UI clicks on the same 1920x1080 game and GPU desktop."""
    original_display = runner.start_display
    original_command = runner.sandbox_command

    def display(state, out, gpu_display=None):
        result = original_display(state, out, gpu_display)
        if gpu_display:
            subprocess.run(["xrandr", "--display", gpu_display, "--fb", "1920x1080"], check=True)
        return result

    def command(home, state, out, game, proton, tail):
        tail = list(tail)
        if "-screen-width" in tail or "-screen-height" in tail:
            if "-screen-width" not in tail or "-screen-height" not in tail:
                raise RuntimeError("The UI game command has incomplete resolution arguments")
            tail[tail.index("-screen-width") + 1] = "1920"
            tail[tail.index("-screen-height") + 1] = "1080"
        return original_command(home, state, out, game, proton, tail)

    runner.start_display = display
    runner.sandbox_command = command


def settings_ui_wrapper(source: Path, arguments: list[str]) -> int:
    """Pin the settings click control to the game resolution used by its recorded coordinates."""
    if "--mode" not in arguments or arguments[arguments.index("--mode") + 1] not in ("colony-owner", "colony-owner-load"):
        raise SystemExit("Settings UI owner only")
    if "--settings-open" not in arguments or "--inspection-seconds" not in arguments:
        raise SystemExit("Settings UI control arguments required")
    runner = proton_runner(source)
    pin_ui_resolution(runner)
    sys.argv = ["oni_proton_headless.py", *arguments]
    return runner.main()


def ordinary_ui_wrapper(source: Path, arguments: list[str]) -> int:
    """Normal New Game with Spaced Out! preferences, no colony validation and no MA_ variables."""
    runner = proton_runner(source)
    if arguments[arguments.index("--mode") + 1] != "menu":
        raise SystemExit("Ordinary menu only")
    if any(flag in arguments for flag in ("--scenario", "--load-save", "--save-colony", "--spaced-out-control",
                                          "--settings-preset", "--dlc-mask")):
        raise SystemExit("No colony fixtures")
    output = Path(arguments[arguments.index("--output") + 1]).resolve()
    original_init = runner.initialize_prefix

    def initialize(command, run_output, env):
        original_init(command, run_output, env)
        profile = run_output / PROTON_PROFILE
        if not profile.resolve().is_relative_to(run_output.resolve()):
            raise SystemExit("Profile escaped run")
        runner.common.oni_dlc.write_preferences(profile, 1)

    original_env = runner.game_env
    runner.initialize_prefix = initialize
    runner.game_env = lambda *a, **k: {key: value for key, value in original_env(*a, **k).items() if not key.startswith("MA_")}
    pin_ui_resolution(runner)
    sys.argv = ["oni_proton_headless.py", *arguments]
    code = runner.main()
    path = output / "result.json"
    data = json.loads(path.read_text())
    validation = output / PROTON_PROFILE / "mods/Dev" / runner.MOD_ID / "colony-validation.json"
    data["ordinary_spacedout_ui"] = {"wrapper": str(Path(__file__).resolve()), "colony_validation_absent": not validation.exists(),
                                     "physics_environment_overrides": False,
                                     "scope": "Normal New Game and save clicks; only isolated DLC preferences and the settings-window hold."}
    runner.common.write_json(path, data)
    return code


# The fill of the Begin button of ONI's new-colony message (1280x720 screenshots).
INTRO_BEGIN_FILL = bytes((0x87, 0x45, 0x66))


class Desktop:
    """xdotool/scrot on the GPU display, in the 1280x720 coordinates of the recorded clicks."""

    def __init__(self, source: Path, display: str, output: Path, pause: float):
        sys.path.insert(0, str(source / "tools"))
        import oni_headless
        self.env = oni_headless.desktop_env(oni_headless.DEFAULT_STATE, {"display": display}, gpu=True)
        self.bin = oni_headless.DEFAULT_STATE / "tools/desktop/usr/bin"
        self.output, self.pause = output, pause

    def run(self, *command: str) -> str:
        return subprocess.run(list(command), env=self.env, check=True, text=True, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE).stdout

    def click(self, x: int, y: int) -> None:
        width, height = map(int, self.run(str(self.bin / "xdotool"), "getdisplaygeometry").split())
        self.run(str(self.bin / "xdotool"), "mousemove", str(x * width // 1280), str(y * height // 720), "click", "1")
        time.sleep(self.pause)

    def key(self, key: str) -> None:
        self.run(str(self.bin / "xdotool"), "key", "--clearmodifiers", key)
        time.sleep(.3)

    def shot(self, name: str) -> None:
        full = self.output / (name + "-full.png")
        self.run(str(self.bin / "scrot"), "-o", str(full))
        self.run("ffmpeg", "-loglevel", "error", "-y", "-i", str(full), "-vf", "scale=1280:720", str(self.output / (name + ".png")))
        full.unlink(missing_ok=True)

    def park(self) -> None:
        """Rest the pointer on the settings window's title, where it highlights nothing.

        The pointer stays on the shared display where the last click of the
        previous game left it; over a tab it gives that tab its hover fill, and
        the tab check below then finds two different inactive tabs."""
        width, height = map(int, self.run(str(self.bin / "xdotool"), "getdisplaygeometry").split())
        self.run(str(self.bin / "xdotool"), "mousemove", str(600 * width // 1280), str(219 * height // 720))
        time.sleep(.4)

    def intro_showing(self, name: str) -> bool:
        """Whether ONI's new-colony message is on screen: its Begin button's fill at two places."""
        self.shot(name)
        pixels = subprocess.check_output([
            "ffmpeg", "-loglevel", "error", "-i", str(self.output / (name + ".png")),
            "-vf", "format=rgb24,crop=51:10:612:441", "-frames:v", "1", "-f", "rawvideo", "-",
        ])
        if len(pixels) != 51 * 10 * 3:
            raise RuntimeError(f"{name} could not be sampled")
        samples = [pixels[3 * (9 * 51):3 * (9 * 51) + 3], pixels[3 * 50:3 * 50 + 3]]
        return all(abs(sample[k] - INTRO_BEGIN_FILL[k]) <= 16 for sample in samples for k in range(3))

    def shot_settings_tab(self, name: str, selected: int) -> None:
        self.park()
        self.shot(name)
        # On the pinned desktop the three leftmost Advanced tabs have flat
        # fills. Sample inside their top edges, clear of text and the pointer.
        # Sample where the four-tab colony and five-tab development layouts overlap.
        # The selected tab must be the only one with a different background.
        pixels = subprocess.check_output([
            "ffmpeg", "-loglevel", "error", "-i", str(self.output / (name + ".png")),
            "-vf", "format=rgb24,crop=231:1:430:350", "-frames:v", "1", "-f", "rawvideo", "-",
        ])
        colors = [pixels[x * 3:x * 3 + 3] for x in (0, 125, 230)]
        inactive = [color for index, color in enumerate(colors) if index != selected]
        if len(pixels) != 231 * 3 or inactive[0] != inactive[1] or colors[selected] == inactive[0]:
            raise RuntimeError(f"{name} did not show the requested Settings tab (RGB samples {colors!r})")


def ui_stage(stage: str, source: Path, output: Path, display: str, arguments: list[str]) -> int:
    """Run one WindowsPlayer UI control and drive it with the recorded clicks, in one game-slot hold."""
    this = [sys.executable, str(Path(__file__).resolve())]
    wrapper = "_proton-settings-ui" if stage == "settings" else "_proton-ordinary-ui"
    runner = [*this, wrapper, "--source", str(source), "--", *arguments]
    console = output.parent / (output.name + ".runner.log")
    with console.open("x") as stream:
        process = subprocess.Popen(runner, cwd=source, stdout=stream, stderr=subprocess.STDOUT)

    def log() -> str:
        try:
            return (output / "Player.log").read_text(errors="replace")
        except OSError:
            return ""

    def wait(predicate, limit: float = 900, stop_on_exit: bool = True) -> None:
        deadline = time.monotonic() + limit
        while time.monotonic() < deadline:
            if predicate():
                return
            if stop_on_exit and process.poll() is not None:
                raise RuntimeError("The runner exited before the UI evidence")
            time.sleep(.25)
        raise TimeoutError("UI control timed out")

    desktop = None
    try:
        wait(lambda: output.is_dir())
        desktop = Desktop(source, display, output, .5 if stage == "settings" else .4)
        if stage == "settings":
            settings_clicks(desktop, output, log, wait)
        else:
            ordinary_clicks(desktop, log, wait)
    except BaseException:
        if desktop is not None:
            try:
                desktop.shot("control-error")
            except Exception:
                pass
        raise
    finally:
        rc = process.wait(timeout=1000)
    return rc


def settings_clicks(desktop: Desktop, output: Path, log, wait) -> None:
    wait(lambda: "Settings window opened (Advanced)" in log())
    resolutions = re.findall(r"Applying resolution (\d+x\d+)", log())
    if not resolutions or resolutions[-1] != "1920x1080":
        raise RuntimeError("Settings UI did not run at the recorded 1920x1080 game resolution")
    geometry = desktop.run(str(desktop.bin / "xdotool"), "getdisplaygeometry").strip()
    if geometry != "1920 1080":
        raise RuntimeError(f"Settings UI desktop geometry changed: {geometry}")
    ids = desktop.run(str(desktop.bin / "xdotool"), "search", "--onlyvisible", "--name", "Oxygen Not Included").split()
    desktop.run(str(desktop.bin / "xdotool"), "windowfocus", "--sync", ids[-1])
    desktop.run(str(desktop.bin / "xdotool"), "key", "Escape")
    # Colony settings are changeable in a loaded colony since 0.1.1; the
    # screenshot names keep their earlier "readonly" suffix.
    wait(lambda: "Settings window opened (Advanced, this colony's settings)" in log())
    report = output / PROTON_PROFILE / VALIDATION / "colony-validation.json"
    wait(lambda: read_json(report).get("Status") == "passed")
    time.sleep(1)
    desktop.shot("advanced-readonly")
    desktop.shot_settings_tab("solver-readonly", 0)
    desktop.click(550, 356); time.sleep(.5)
    desktop.shot_settings_tab("breathing-readonly", 1)
    desktop.click(660, 356); time.sleep(.5)
    desktop.shot_settings_tab("performance", 2)
    desktop.key("Escape"); time.sleep(.5)
    for attempt in range(2):
        desktop.click(1255, 40); time.sleep(1.5)
        desktop.click(641, 487); time.sleep(1.5)
        desktop.click(641, 406)
        try:
            wait(lambda: "Game.OnApplicationQuit()" in log(), 15, False)
            return
        except TimeoutError:
            desktop.shot(f"settings-quit-attempt-{attempt + 1}")
    raise TimeoutError("Settings Quit to Desktop did not reach Game.OnApplicationQuit()")


def ordinary_clicks(desktop: Desktop, log, wait) -> None:
    """The recorded ordinary Classic New Game with Spaced Out!, explicit Save, then Quit to desktop."""
    shot = lambda name: desktop.shot("ordinary-" + name)
    wait(lambda: "-- MAIN MENU --" in log())
    time.sleep(8); shot("menu-settings")
    desktop.key("Escape"); time.sleep(1.5)
    desktop.click(641, 662); time.sleep(1.5)
    desktop.click(1224, 78); time.sleep(2); shot("menu")
    desktop.click(119, 166); time.sleep(2)
    desktop.click(577, 360); time.sleep(2); shot("style")
    # Classic style: the automated cluster controls exercise Spaced Out style.
    desktop.click(512, 360); time.sleep(2.5); shot("destination")
    desktop.click(912, 232); time.sleep(1.5)
    desktop.click(874, 692); time.sleep(4); shot("worldgen")
    wait(lambda: "Colony owner started:" in log(), 400)
    time.sleep(3); shot("duplicants-owner-active")
    # The owner-start log precedes Embark. Require an actual initial save,
    # handling the intro and any settings window which opens before it.
    saved_before_begin = log().count("Saved to")
    readonly = "Settings window opened (Advanced, this colony's settings)"
    closed_openings = log().count(readonly)
    readonly_before_begin = closed_openings
    closed_settings = False
    desktop.click(903, 624); time.sleep(8)
    def begun():
        nonlocal closed_openings, closed_settings
        text = log()
        if text.count("Saved to") > saved_before_begin:
            return True
        if text.count(readonly) > closed_openings:
            desktop.key("Escape"); shot("settings-closed")
            closed_openings = text.count(readonly)
            closed_settings = True
        else:
            # ONI's intro message, then the mod's start dialog, whose OK
            # button sits lower with each line of what plays differently
            # (seven lines in 0.1.3: y 565; eight since 0.1.4: y 584).
            desktop.click(637, 449)
            desktop.click(641, 584)
        return False
    wait(begun, 120)
    # The initial save can be written while the intro is still on screen (the
    # Begin click above had not taken effect yet): every later click would then
    # land on the message and the explicit save below never happen
    # (windows-spacedout-ui in the release runs of 1.12.1 and 1.13.0). Look.
    dismissed = False
    for _ in range(10):
        if not desktop.intro_showing("ordinary-intro-check"):
            break
        desktop.click(637, 449); time.sleep(2)
        desktop.click(641, 584); time.sleep(2)
        dismissed = True
    else:
        raise RuntimeError("ONI's new-colony message stayed on screen")
    if dismissed:
        # The mod's start dialog follows the message; its OK may have come up late.
        time.sleep(3); desktop.click(641, 584); time.sleep(1.5)
    shot("colony-owner-active")
    # Settings can also open after the initial save. Close them before the
    # pause menu; an absent settings window requires no Escape toggle.
    if not closed_settings:
        try:
            wait(lambda: log().count(readonly) > readonly_before_begin, 30)
            desktop.key("Escape"); time.sleep(1.5); shot("settings-closed")
        except TimeoutError:
            pass
    desktop.click(1255, 40); time.sleep(1.5); shot("pause")
    desktop.click(641, 263); time.sleep(1.5); shot("save")
    saved = log().count("Saved to")
    desktop.click(641, 389)
    wait(lambda: log().count("Saved to") > saved, 40)
    time.sleep(1); shot("saved")
    desktop.click(1255, 40); time.sleep(1.5)
    desktop.click(641, 487); time.sleep(1.5); shot("quit")
    desktop.click(641, 406)


# ---------------------------------------------------------------- command line

def next_tag(base: Path, tier: str) -> str:
    number = 1
    while (base / "runs" / f"{tier}-v{number}").exists():
        number += 1
    return f"{tier}-v{number}"


def infra_from(args) -> Infra:
    try:
        common = common_root()
    except (OSError, subprocess.CalledProcessError):
        common = ROOT
    return Infra(
        linux_game=Path(args.linux_game or os.environ.get("ONI_GAME_DIR") or "/mnt/data/share/oni/OxygenNotIncluded-linux"),
        windows_game=Path(args.windows_game or os.environ.get("ONI_WINDOWS_GAME_DIR") or "/mnt/data/share/oni/OxygenNotIncluded"),
        proton=Path(args.proton or common / "build-proton-official10/proton-10.0-4b"),
        mingw_root=Path(args.mingw_root or common / "build-oni-cross-tools/root/usr"),
        wine_root=Path(args.wine_root or common / "build-wine/root"),
        gpu_display=args.gpu_display,
        moono=Path(getattr(args, "moono", None) or common / MOONO_PLAYER))


def offline_commands(build: Path, output: Path, game: Path) -> list[tuple[str, list[str]]]:
    return [
        ("standalone", [sys.executable, "tools/build.py", "--build-dir", str(build),
                        "--oni-native-observer", "--game-dir", str(game)]),
        ("benchmark-build", ["cmake", "--build", str(build), "--target", "ma_colony_benchmark", "-j", "8"]),
        ("colonies", [sys.executable, "tools/colony_speed.py", "--regression", "--build", str(build),
                      "--output", str(output / "colonies")]),
    ]


def describe(step: Step) -> dict:
    """A dry-run description of one step's game command (paths are placeholders)."""
    package = Path("<package>")
    output = Path("<runs>") / step.name
    infra = Infra(Path("<linux-game>"), Path("<windows-game>"), Path("<proton>"), Path("<mingw>"), Path("<wine>"), ":99", Path("<moono-player>"))
    if step.kind == "offline":
        return {"name": step.name, "platform": step.platform, "kind": step.kind, "deps": list(step.deps),
                "commands": [locked_check(name, cmd) for name, cmd in offline_commands(Path("build-production"), output, infra.linux_game)]}
    if step.kind == "build":
        command = ["<build, CTest, hook tests and package>"]
    elif step.kind == "menu-other-mod":
        command = menu_other_mod_command(package, output, infra, OTHER_MODS / step.options["mod"], step.platform)
    elif step.kind == "resume-refused":
        command = resume_refused_command(package, output, infra, Path("<runs>") / step.deps[0] / "auto_save/<autosave>",
                                         Path("<runs>") / (step.name + "-other-mod"), step.platform)
    elif step.kind in ("refused-guard", "cross-save"):
        command = linux_command(step, package, output, infra, load=Path("<runs>") / step.deps[0] / "auto_save/<autosave>")
    elif step.platform in ("linux", "moono"):
        command = linux_command(step, package, output, infra, load=Path("<runs>") / (step.name + "-input.sav"))
    else:
        command = windows_command(step, package, output, infra, Path("<source>"), Path("<input>"))
    return {"name": step.name, "platform": step.platform, "kind": step.kind, "deps": list(step.deps),
            "command": slot(command) if step.kind != "build" else command}


def parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("plan", "run"):
        command = sub.add_parser(name)
        if name == "run":
            command.add_argument("revision", help="A pushed commit on origin/main")
            command.add_argument("--tag", help="New run label (default: the next free <tier>-vN)")
            command.add_argument("--resume-summary-sha256", metavar="SHA256",
                                 help="Continue an interrupted release tag after checking its exact saved summary and inputs")
            command.add_argument("--keep-going", action="store_true", help="Run every step even after a failure")
            command.add_argument("--no-fetch", action="store_true", help="Check against the current origin/main")
        command.add_argument("--tier", choices=TIERS, default="quick")
        command.add_argument("--platform", choices=tuple(PLATFORM_CHOICES), default="both",
                             help="linux, windows, moono (Linux game steps again through Moono), both (linux and windows) or all")
        command.add_argument("--moono", type=Path, help="Moono player folder for the moono steps "
                             f"(default: {MOONO_PLAYER} in the main checkout; tools/moono.py fetch puts a release there)")
        command.add_argument("--only", help="Comma-separated step names (see plan)")
        command.add_argument("--scenario", action="append", default=[],
                             help="Also run each original gameplay batch containing this scenario (patch tier, repeatable)")
        command.add_argument("--gpu-display", default=os.environ.get("ONI_GPU_DISPLAY") or ":99")
        command.add_argument("--linux-game")
        command.add_argument("--windows-game")
        command.add_argument("--proton")
        command.add_argument("--mingw-root")
        command.add_argument("--wine-root")
    longrun = sub.add_parser("_proton-longrun")
    longrun.add_argument("--source", type=Path, required=True)
    ordinary = sub.add_parser("_proton-ordinary-ui")
    ordinary.add_argument("--source", type=Path, required=True)
    settings = sub.add_parser("_proton-settings-ui")
    settings.add_argument("--source", type=Path, required=True)
    ui = sub.add_parser("_ui-stage")
    ui.add_argument("stage", choices=("settings", "ordinary-ui"))
    ui.add_argument("--source", type=Path, required=True)
    ui.add_argument("--output", type=Path, required=True)
    ui.add_argument("--gpu-display", required=True)
    return parser


def split_runner(argv: list[str]) -> tuple[list[str], list[str]]:
    """Internal wrappers take the runner's own arguments after a literal --."""
    if "--" in argv:
        at = argv.index("--")
        return argv[:at], argv[at + 1:]
    return argv, []


def main(argv: list[str] | None = None) -> int:
    own, runner = split_runner(list(sys.argv[1:] if argv is None else argv))
    args = parser().parse_args(own)
    if args.command == "_proton-longrun":
        os.chdir(args.source)
        return longrun_wrapper(args.source.resolve(), runner)
    if args.command == "_proton-ordinary-ui":
        os.chdir(args.source)
        return ordinary_ui_wrapper(args.source.resolve(), runner)
    if args.command == "_proton-settings-ui":
        os.chdir(args.source)
        return settings_ui_wrapper(args.source.resolve(), runner)
    if args.command == "_ui-stage":
        return ui_stage(args.stage, args.source.resolve(), args.output.resolve(), args.gpu_display, runner)
    if runner:
        raise SystemExit("Unexpected arguments after --")
    platforms = PLATFORM_CHOICES[args.platform]
    if args.scenario and args.only:
        raise SystemExit("--scenario extends a patch run; use --only separately to select individual steps")
    steps = select(plan(args.tier, platforms, tuple(args.scenario)), args.only)
    if args.command == "plan":
        print(json.dumps({"tier": args.tier, "platforms": list(platforms), "steps": [describe(s) for s in steps]}, indent=2))
        return 0
    revision = resolve_revision(args.revision, fetch=not args.no_fetch)
    base = ROOT / "artifacts/acceptance" / revision[:7]
    infra = infra_from(args)
    games = {"linux": (infra.linux_game, "linux-x64"), "windows": (infra.windows_game, "windows-x64"),
             "moono": (infra.linux_game, "linux-x64")}
    builds = {mod_identity.installed_build(*games[platform]) for platform in platforms}
    if len(builds) != 1:
        raise Refused("Select the same ONI build on both platforms for a two-platform run")
    build = builds.pop()
    if build != mod_identity.INSPECTED_ONI_BUILD:
        base = base / str(build)
    tag = args.tag or next_tag(base, args.tier)
    if not re.fullmatch(r"[A-Za-z0-9_-]+", tag):
        raise SystemExit("unsafe tag")
    layout = Layout(base, tag)
    if args.resume_summary_sha256 is not None:
        if not args.tag or args.tier != "release" or args.only:
            raise Refused("Continuation requires --tier release, the original --tag and the full platform plan")
    elif layout.runs.exists():
        raise Refused(f"Refusing to reuse {layout.runs}")
    needed = [("linux game", infra.linux_game)] if "linux" in platforms or "moono" in platforms else []
    if "moono" in platforms:
        needed.append(("Moono player (tools/moono.py fetch)", infra.moono / "OniMoono"))
    if "windows" in platforms:
        needed += [("windows game", infra.windows_game), ("proton", infra.proton), ("mingw", infra.mingw_root),
                   ("wine", infra.wine_root)]
    for name, path in needed:
        if not path.exists():
            raise Refused(f"Missing {name}: {path}")
    runner = resolve_revision("HEAD", fetch=False) if args.resume_summary_sha256 is not None else revision
    prepare_source(layout, runner)
    suite = Suite(revision, args.tier, platforms, layout, infra, steps, args.keep_going)
    if args.resume_summary_sha256 is not None:
        import acceptance_resume
        try:
            acceptance_resume.restore(suite, args.resume_summary_sha256, runner, sys.modules[__name__])
        except (ValueError, OSError, KeyError, TypeError) as error:
            raise Refused(f"Cannot continue this run: {error}") from error
    print(f"[acceptance] {revision} tier {args.tier} tag {tag}: {len(steps)} steps; summary {layout.summary}", flush=True)
    return suite.run()


if __name__ == "__main__":
    sys.exit(main())
