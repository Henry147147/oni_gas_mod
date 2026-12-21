"""Check the local runner's coverage and scheduling without building anything."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import redirect_stdout
import io
import os
from pathlib import Path
import subprocess
import sys
import threading
import unittest
from unittest.mock import patch
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import build


class LocalBuildTests(unittest.TestCase):
    directory = (build.ROOT / "build-test with spaces").resolve()
    game = (build.ROOT / "fake game").resolve()

    def commands(self, *args, callback=None, cpus=12, **environment):
        calls = []

        def record(command, env=None):
            calls.append((command, env))
            if callback:
                callback(command)

        argv = ["tools/build.py", "--build-dir", str(self.directory), *args]
        with patch.object(sys, "argv", argv), patch.dict(os.environ, environment, clear=True), \
                patch.object(os, "process_cpu_count", return_value=cpus, create=True), patch.object(build, "run", record):
            build.main()
        return calls

    def test_full_run_keeps_all_suites_and_environments(self):
        calls = self.commands("--oni-native-observer", "--game-dir", str(self.game), MA_COLONY_COMPACT_TEXTURES="other")
        self.assertEqual([cmd[1] for cmd, _ in calls[:4]],
                         ["tools/coverage_inventory.py", "-S", "--build", "--write-caloric"])
        self.assertEqual(calls[2][0][-3:], ["--target", "all", "ma_mac_kernel_checkpoint_tests"])
        expected = [
            "MixedAtmospheres.Tests", "MixedAtmospheres.Presentation.Tests", "ColonyConduitTests",
            "ColonyStorageProjectionTests", "ColonyWorldLayoutTests", "SettingsTests", "ColonyPerformanceTests",
            "ColonyPacingTests", "ColonyPacingCreditTests", "ColonyReceiptPumpInteropTests", "FaceForcesInteropTests",
            "ColonyActivityTests", "ColonyBreathingProductionTests", "ReadingEquivalenceTests", "DistributionTests",
            "OwnedReservoirCheckpointTests", "OwnedReservoirSavedInspectionTests", "OwnedReservoirInflationTests",
            "OwnedReservoirLayoutTests", "OwnedReservoirFilePromotionTests", "GameContract", "GameContract",
            "ColonyConduitHookTests", "CompactTextureTests", "CompactTextureTests", "OwnedSnapshotTests",
            "ReportJsonTests", "OwnedReservoirTests", "OwnedReservoirMarkerTests", "MixtureInspectionTests",
            "NativeDescriptionTests",
        ]
        managed = [(cmd, env) for cmd, env in calls if cmd[:3] == ["dotnet", "run", "--project"]]
        self.assertCountEqual([Path(cmd[3]).name for cmd, _ in managed], expected)
        self.assertCountEqual([cmd[1] for cmd, _ in calls if cmd[1].endswith("check.py")],
                              ["tools/ColonyReceiptPumpTests/check.py", "tools/ColonyPacingCreditHarmonyTests/check.py"])
        generated, controls = [cmd for cmd, _ in managed if cmd[3] == "tools/GameContract"]
        self.assertIn("generate", generated)
        self.assertNotIn("--no-build", generated)
        self.assertIn("controls", controls)
        self.assertIn("--no-build", controls)
        self.assertEqual(generated[-1], controls[-1])
        compact = [(cmd, env) for cmd, env in managed if cmd[3] == "tools/CompactTextureTests"]
        self.assertNotIn("MA_COLONY_COMPACT_TEXTURES", compact[0][1])
        self.assertEqual(compact[1][1]["MA_COLONY_COMPACT_TEXTURES"], "0")
        self.assertIn("--no-build", compact[1][0])
        self.assertIn("-p:ProjectionPython=" + sys.executable,
                      next(cmd for cmd, _ in managed if cmd[3] == "tools/ColonyStorageProjectionTests"))
        snapshot = next(env for cmd, env in managed if cmd[3] == "tools/OwnedSnapshotTests")
        self.assertEqual(snapshot["MA_TEST_CALORIC_FIXTURES"], calls[3][0][-1])
        self.assertEqual(Path(snapshot["MA_TEST_NATIVE_LIBRARY"]).parent, self.directory)
        self.assertEqual(snapshot["MA_COLONY_COMPACT_TEXTURES"], "other")
        python_env = next(env for cmd, env in calls if cmd[1:3] == ["-m", "unittest"])
        if sys.platform.startswith("linux"):
            self.assertEqual(Path(python_env["MA_TEST_ONI_BACKEND_LIBRARY"]).parent, self.directory)
        self.assertNotIn("MA_TEST_NATIVE_LIBRARY", python_env)
        self.assertEqual(next(cmd for cmd, _ in calls if cmd[0] == "ctest")[-2:], ["--parallel", "8"])

    def test_independent_projects_have_no_shared_build_outputs(self):
        for cmd in build.independent_checks(self.directory, True, self.game):
            project = build.ROOT / (cmd[3] if cmd[0] == "dotnet" else Path(cmd[1]).parent)
            with self.subTest(project=project):
                refs = ET.parse(project / (project.name + ".csproj")).findall(".//ProjectReference")
                self.assertEqual(refs, [], "A project with dependencies must join the serialized build sequence")

    def test_suites_overlap_but_game_contract_waits_for_python(self):
        simultaneous = threading.Barrier(4, timeout=5)
        mod_built = threading.Event()
        python_done = threading.Event()

        def check(cmd):
            if cmd[1:3] == ["-m", "unittest"]:
                simultaneous.wait()
                self.assertTrue(mod_built.wait(5))
                python_done.set()
            elif cmd[0] == "ctest" or cmd[1] == "tools/ColonyReceiptPumpTests/check.py" or \
                    cmd[3:4] == ["managed/MixedAtmospheres.Tests"]:
                simultaneous.wait()
            elif cmd[:3] == ["dotnet", "build", "managed/MixedAtmospheres.Oni"]:
                mod_built.set()
            elif cmd[3:4] == ["tools/GameContract"]:
                self.assertTrue(python_done.is_set())

        self.commands(callback=check, ONI_GAME_DIR=str(self.game))
        self.assertTrue(python_done.is_set())

    def test_native_only_and_sanitizers_keep_python_and_ctest(self):
        for options, environment in ((["--sanitizers"], {}), ([], {"CTEST_PARALLEL_LEVEL": "2"})):
            with self.subTest(options=options):
                calls = self.commands("--native-only", "--oni-native-observer", *options, **environment)
                self.assertEqual(len(calls), 5)
                self.assertNotIn("--target", calls[2][0])
                python_env = next(env for cmd, env in calls if cmd[1:3] == ["-m", "unittest"])
                if options:
                    self.assertNotIn("MA_TEST_ONI_BACKEND_LIBRARY", python_env)
                self.assertNotIn("--parallel", next(cmd for cmd, _ in calls if cmd[0] == "ctest"))

    def test_single_cpu_without_game_or_observer(self):
        calls = self.commands(cpus=1)
        self.assertEqual(next(cmd for cmd, _ in calls if cmd[0] == "ctest")[-2:], ["--parallel", "1"])
        projects = [cmd[3] for cmd, _ in calls if cmd[:3] == ["dotnet", "run", "--project"]]
        self.assertIn("tools/ColonyConduitTests", projects)
        self.assertNotIn("tools/GameContract", projects)
        self.assertNotIn("tools/FaceForcesInteropTests", projects)

    def test_failed_contract_cannot_run_controls_on_an_old_file(self):
        contracts = []

        def fail(cmd):
            if cmd[3:4] == ["tools/GameContract"]:
                contracts.append(cmd)
                raise subprocess.CalledProcessError(7, cmd)

        with self.assertRaises(subprocess.CalledProcessError) as failure:
            self.commands("--game-dir", str(self.game), callback=fail)
        self.assertEqual(failure.exception.returncode, 7)
        self.assertEqual(len(contracts), 1)
        self.assertIn("generate", contracts[0])

    def test_failed_worker_keeps_diagnostics(self):
        output = io.StringIO()
        command = ["ctest", "--output-on-failure"]
        result = subprocess.CompletedProcess(command, 8, "fixture did not match\n")
        with patch.object(subprocess, "run", return_value=result), redirect_stdout(output), ThreadPoolExecutor(1) as pool:
            with self.assertRaises(subprocess.CalledProcessError):
                pool.submit(build.run, command).result()
        self.assertIn("fixture did not match", output.getvalue())
        self.assertIn("[exit 8] ctest", output.getvalue())


if __name__ == "__main__":
    unittest.main()
