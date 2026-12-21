#!/usr/bin/env python3
"""Build and verify standalone components; optionally compile the ONI probe.

Uses only the Python standard library. No game DLLs are copied into artifacts.
On Windows run inside an x64 Visual Studio developer command environment.
"""
from __future__ import annotations

import argparse
from concurrent.futures import Future, ThreadPoolExecutor, as_completed
import os
from pathlib import Path
import platform
import subprocess
import sys
import threading

ROOT = Path(__file__).resolve().parents[1]
OUTPUT = threading.Lock()


def run(arguments: list[str], env: dict[str, str] | None = None) -> None:
    with OUTPUT:
        print("+ " + " ".join(arguments), flush=True)
    if threading.current_thread() is threading.main_thread():
        subprocess.run(arguments, cwd=ROOT, env=env, check=True)
        return
    # Keep each concurrent command's diagnostics together, including failures.
    result = subprocess.run(arguments, cwd=ROOT, env=env, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True, errors="replace")
    with OUTPUT:
        print(f"[exit {result.returncode}] " + " ".join(arguments), flush=True)
        print(result.stdout, end="", flush=True)
    result.check_returncode()


def dotnet(project: str, *extra: str) -> list[str]:
    return ["dotnet", "run", "--project", project, "-c", "Release", *extra]


def independent_checks(directory: Path, observer: bool, game: Path | None):
    # These projects have private bin/obj trees and no ProjectReferences.
    # The two check.py scripts each run a sequence of dependent controls.
    yield [sys.executable, "tools/ColonyReceiptPumpTests/check.py"]
    if game:
        yield [sys.executable, "tools/ColonyPacingCreditHarmonyTests/check.py", "--game-dir", str(game),
               "--build-dir", str(directory / "pacing-credit-harmony")]
    yield dotnet("tools/ColonyStorageProjectionTests", "-p:ProjectionPython=" + sys.executable)
    if observer:
        backend = directory / ("mixed_atmospheres_oni.dll" if os.name == "nt" else "libmixed_atmospheres_oni.so")
        for project in ("ColonyReceiptPumpInteropTests", "FaceForcesInteropTests"):
            yield dotnet("tools/" + project, "--", str(backend))
    for project in ("ColonyWorldLayoutTests", "SettingsTests", "ColonyPerformanceTests", "ColonyPacingTests",
                    "ColonyPacingCreditTests", "ColonyActivityTests", "ColonyBreathingProductionTests",
                    "DistributionTests", "OwnedReservoirSavedInspectionTests", "OwnedReservoirInflationTests",
                    "OwnedReservoirLayoutTests"):
        yield dotnet("tools/" + project)
    yield dotnet("tools/OwnedReservoirFilePromotionTests", "--", str(directory / "file-promotion-checks"))


def shared_checks(directory: Path, env: dict[str, str], game: Path | None, python_tests: Future) -> None:
    # dotnet run can restore and rebuild every project it references. Keep
    # all writers of the shared Core and Oni projects in this one sequence.
    for project in ("managed/MixedAtmospheres.Tests", "managed/MixedAtmospheres.Presentation.Tests",
                    "tools/ColonyConduitTests", "tools/ReadingEquivalenceTests", "tools/OwnedReservoirCheckpointTests"):
        run(dotnet(project), env)
    if not game:
        return
    game_property = "-p:OniGameDir=" + str(game)
    run(["dotnet", "build", "managed/MixedAtmospheres.Oni", "-c", "Release", "--nologo", game_property])
    # test_newer_build_tolerance uses the same GameContract bin/obj paths.
    # Its separate build of the mod uses a private --artifacts-path.
    python_tests.result()
    game_platform = "windows-x64" if (game / "OxygenNotIncluded_Data/Plugins/x86_64/SimDLL.dll").is_file() else "linux-x64"
    managed = ROOT / "managed/MixedAtmospheres.Oni/bin/Release/netstandard2.1"
    contract = directory / "game-contract.json"
    inputs = ["--mod", str(managed), "--game", f"{game_platform}={game}"]
    run(dotnet("tools/GameContract", "--", "generate", *inputs, "--output", str(contract)))
    run(dotnet("tools/GameContract", "--no-build", "--", "controls", *inputs, "--contract", str(contract)))
    run(dotnet("tools/ColonyConduitHookTests", game_property, "--", str(game)))
    # Keep the default and opt-out controls on the same build.
    compact_env = env.copy()
    compact_env.pop("MA_COLONY_COMPACT_TEXTURES", None)
    run(dotnet("tools/CompactTextureTests", game_property, "--", str(game)), compact_env)
    run(dotnet("tools/CompactTextureTests", "--no-build", game_property, "--", str(game)),
        dict(compact_env, MA_COLONY_COMPACT_TEXTURES="0"))
    for project in ("OwnedSnapshotTests", "ReportJsonTests"):
        run(dotnet("tools/" + project, game_property, "--", str(game)), env)
    for project in ("OwnedReservoirTests", "OwnedReservoirMarkerTests", "MixtureInspectionTests", "NativeDescriptionTests"):
        run(dotnet("tools/" + project, game_property, "--", str(game)))


def verify(directory: Path, observer: bool, sanitizers: bool, managed: bool, game: Path | None) -> None:
    test_env = os.environ.copy()
    if observer and platform.system() == "Linux" and not sanitizers:
        test_env["MA_TEST_ONI_BACKEND_LIBRARY"] = str(directory / "libmixed_atmospheres_oni.so")
    if managed:
        env = os.environ.copy()
        variable = "PATH" if os.name == "nt" else "LD_LIBRARY_PATH"
        env[variable] = str(directory) + os.pathsep + env.get(variable, "")
        env["MA_TEST_NATIVE_LIBRARY"] = str(directory / ("mixed_atmospheres.dll" if os.name == "nt" else "libmixed_atmospheres.so"))
        env["MA_TEST_CALORIC_FIXTURES"] = str(directory / "caloric-fixtures")
        writer = directory / ("ma_mac_kernel_checkpoint_tests.exe" if os.name == "nt" else "ma_mac_kernel_checkpoint_tests")
        run([str(writer), "--write-caloric", env["MA_TEST_CALORIC_FIXTURES"]], env)

    # Leave room for Python and managed checks alongside the native jobs.
    # Respect explicit CTest limits and retain the sanitizer memory budget.
    cpus = getattr(os, "process_cpu_count", os.cpu_count)() or 1
    workers = min(5 if managed else 2, max(1, cpus // 2))
    ctest = ["ctest", "--test-dir", str(directory), "--output-on-failure"]
    if not sanitizers and "CTEST_PARALLEL_LEVEL" not in os.environ:
        ctest += ["--parallel", str(min(8, cpus - workers + 1))]
    with ThreadPoolExecutor(max_workers=workers) as pool:
        python_tests = pool.submit(run, [sys.executable, "-m", "unittest", "discover", "-s", "tools/tests", "-v"], test_env)
        jobs = [python_tests, pool.submit(run, ctest)]
        if managed:
            jobs.append(pool.submit(shared_checks, directory, env, game, python_tests))
            jobs.extend(pool.submit(run, command, env) for command in independent_checks(directory, observer, game))
        try:
            for job in as_completed(jobs):
                job.result()
        except BaseException:
            for job in jobs:
                job.cancel()
            raise


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path)
    parser.add_argument("--game-dir", type=Path, default=os.environ.get("ONI_GAME_DIR"))
    parser.add_argument("--sanitizers", action="store_true")
    parser.add_argument("--native-only", action="store_true")
    parser.add_argument("--oni-native-observer", action="store_true", help="Build forwarding SimDLL hooks and relocation/ABI tests; no licensed game required")
    args = parser.parse_args()
    directory = (args.build_dir or ROOT / ("build-windows" if os.name == "nt" else "build")).resolve()
    if platform.system() not in ("Windows", "Linux"):
        parser.error("Only Windows and Linux are targeted at this milestone")
    run([sys.executable, "tools/coverage_inventory.py", "validate"])
    run(["cmake", "-S", str(ROOT), "-B", str(directory), "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
         "-DMA_SANITIZERS=" + ("ON" if args.sanitizers else "OFF"), "-DMA_BUILD_STAGGERED_EXPERIMENTS=OFF",
         "-DMA_BUILD_ONI_NATIVE_BACKEND=" + ("ON" if args.oni_native_observer else "OFF")])
    managed = not args.native_only and not args.sanitizers
    # Ninja can build the excluded fixture writer with the default targets.
    targets = ["--target", "all", "ma_mac_kernel_checkpoint_tests"] if managed else []
    run(["cmake", "--build", str(directory), "--parallel", "8", *targets])
    verify(directory, args.oni_native_observer, args.sanitizers, managed, args.game_dir.resolve() if args.game_dir else None)
    if args.sanitizers and not args.native_only:
        parser.error("Use --native-only with --sanitizers; managed host ASan preloading is a separate test configuration")


if __name__ == "__main__":
    main()
