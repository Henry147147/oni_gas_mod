"""Isolation and evidence regressions for the licensed Windows Unity runner."""
import copy
import importlib.util
import json
import os
import signal
import shutil
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

if not sys.platform.startswith("linux"):
    raise unittest.SkipTest("The Proton runner requires a Linux host")

SPEC = importlib.util.spec_from_file_location("oni_proton_headless", Path(__file__).parents[1] / "oni_proton_headless.py")
runner = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(runner)
common = runner.common


class ProtonIsolationTests(unittest.TestCase):
    def test_replay_capture_checks_consecutive_advanced_frames_and_complete_table(self):
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp)
            table = output / "diseases-1.bin"
            table.write_bytes(bytes(12))
            journal = output / "inputs-1.txt"
            header = "session 1 restored_frames 21\n"
            frames = "frame 22 flush 0 seconds 0.2\nframe 22 flush 1 seconds 0\nframe 23 flush 0 seconds 0.2\n"
            journal.write_text(header + frames)
            self.assertEqual(runner.check_replay_capture(output, 2), {"restored_frame": 21, "advanced_frames": 2,
                                                                      "ticks_with_exposed_vents": 0, "peak_exposed_vents": 0})
            with self.assertRaisesRegex(ValueError, "expected exposed surface"):
                runner.check_replay_capture(output, 2, require_exposed_vents=True)
            journal.write_text(header + "vents\n" + frames.replace("frame 23", "vents 7 9\nframe 23") + "vents\n")
            self.assertEqual(runner.check_replay_capture(output, 2, True)["ticks_with_exposed_vents"], 1)
            with self.assertRaisesRegex(ValueError, "expected exposed surface"):
                runner.check_replay_capture(output, 1, True)
            with self.assertRaisesRegex(ValueError, "requested"):
                runner.check_replay_capture(output, 3)
            journal.write_text(header + frames.replace("frame 23", "frame 24"))
            with self.assertRaisesRegex(ValueError, "Gap"):
                runner.check_replay_capture(output, 2)
            table.write_bytes(bytes(13))
            with self.assertRaisesRegex(ValueError, "Incomplete disease"):
                runner.check_replay_capture(output, 2)

    def test_measurement_variables_are_named_explicitly_and_limited(self):
        self.assertEqual(runner.measurement_environment(["MA_FRAME_LOG=1", "MA_COLONY_WORKERS=8"]),
                         {"MA_FRAME_LOG": "1", "MA_COLONY_WORKERS": "8"})
        for bad in ("MA_FRAME_LOG", "MA_COLONY_KERNEL3=1", "PATH=x"):
            with self.assertRaises(ValueError):
                runner.measurement_environment([bad])
        self.assertEqual(runner.measurement_environment(["MA_COLONY_SPACE_SPEED=1"]),
                         {"MA_COLONY_SPACE_SPEED": "1.0"})
        for speed in ("-1", "nan", "inf", "1m/s"):
            with self.assertRaises(ValueError):
                runner.measurement_environment(["MA_COLONY_SPACE_SPEED=" + speed])
        env = runner.owner_environment({"PATH": "fixture", "MA_FRAME_LOG": "1", "MA_COLONY_SPACE_SPEED": "1"},
                                       SimpleNamespace(mode="colony-owner"))
        self.assertEqual(env, {"PATH": "fixture"})

    def test_exact_storage_control_is_explicit_and_keeps_other_overrides_out(self):
        env={"PATH":"fixture","MA_OTHER_CONTROL":"1","MA_COLONY_CONTINUATION_SOURCE":"1"}
        args=SimpleNamespace(mode="colony-owner",exact_storage_control=False)
        self.assertEqual(runner.owner_environment(env,args),{"PATH":"fixture"})
        args.exact_storage_control=True
        source=runner.owner_environment(env,args)
        self.assertEqual(source,{"PATH":"fixture","MA_COLONY_NATIVE_SCHEDULE_CONTROL":"1",
            "MA_COLONY_CONTINUATION_FRAMES":"8","MA_COLONY_CONTINUATION_RUNTIME":"1",
            "MA_COLONY_CONTINUATION_DUMP":"1","MA_COLONY_CONTINUATION_SOURCE":"1"})
        args.mode="colony-owner-load"
        loaded=runner.owner_environment(env,args)
        self.assertNotIn("MA_COLONY_CONTINUATION_SOURCE",loaded)
        self.assertEqual(loaded,{k:v for k,v in source.items() if k!="MA_COLONY_CONTINUATION_SOURCE"})
        self.assertEqual(env["MA_OTHER_CONTROL"],"1")

    def test_native_clock_control_requires_explicit_exact_storage(self):
        from types import SimpleNamespace
        args=SimpleNamespace(mode="colony-owner",native_clock_control=True,exact_storage_control=False)
        with self.assertRaisesRegex(ValueError,"exact-storage-control"):
            runner.owner_environment({"PATH":"fixture"},args)
        args.exact_storage_control=True
        env=runner.owner_environment({"PATH":"fixture","MA_UNRELATED":"1"},args)
        self.assertEqual(env["MA_COLONY_NATIVE_CLOCK_CONTROL"],"1")
        self.assertNotIn("MA_UNRELATED",env)
        args.native_clock_control=False
        self.assertNotIn("MA_COLONY_NATIVE_CLOCK_CONTROL",runner.owner_environment(env,args))

    def test_storage_heat_control_is_explicit_traced_and_does_not_hold_continuation(self):
        original={"PATH":"fixture","MA_UNRELATED":"1","MA_ONI_PAIRED_HEAT_CORRECT":"1"}
        args=SimpleNamespace(mode="colony-owner",storage_heat_control=False)
        clean=runner.owner_environment(original,args);result={"owner_environment_overrides":False}
        self.assertNotIn("MA_ONI_PAIRED_HEAT_CORRECT",clean)
        self.assertIs(runner.storage_heat_environment(clean,args,Path('/fixture/run with spaces'),result),clean)
        self.assertFalse(result["owner_environment_overrides"])
        args.storage_heat_control=True
        active=runner.storage_heat_environment(clean,args,Path('/fixture/run with spaces'),result)
        self.assertEqual(active["MA_COLONY_NATIVE_SCHEDULE_CONTROL"],"1")
        self.assertEqual(active["MA_ONI_PAIRED_HEAT_CORRECT"],"1")
        self.assertFalse(any(name.startswith("MA_COLONY_CONTINUATION_") for name in active))
        self.assertNotIn("MA_UNRELATED",active)
        self.assertTrue(result["owner_environment_overrides"])
        for name,filename in result["storage_heat_control"]["traces"].items():
            self.assertEqual(active[name],runner.windows_path(Path('/fixture/run with spaces')/filename))
        self.assertNotIn("MA_COLONY_NATIVE_SCHEDULE_CONTROL",original)

    def test_storage_heat_control_refuses_nonowner_routes_before_mutation(self):
        for mode in ("menu","native-domain","colony-owner-inactive"):
            env={"PATH":"fixture"};result={}
            with self.subTest(mode=mode),self.assertRaises(ValueError):
                runner.storage_heat_environment(env,SimpleNamespace(mode=mode,storage_heat_control=True),Path('/fixture/run'),result)
            self.assertEqual(env,{"PATH":"fixture"});self.assertEqual(result,{})

    def test_exact_storage_control_refuses_nonowner_and_inactive_routes(self):
        for mode in ("menu","native-domain","colony-owner-inactive"):
            with self.subTest(mode=mode),self.assertRaises(ValueError):
                runner.owner_environment({"PATH":"fixture"},SimpleNamespace(mode=mode,exact_storage_control=True))

    def test_owner_fault_capture_is_explicit_private_and_not_ordinary_evidence(self):
        env={"PATH":"fixture"};result={"owner_environment_overrides":False}
        args=SimpleNamespace(mode="colony-owner",capture_owner_fault=False)
        self.assertIs(runner.owner_fault_environment(env,args,Path('/fixture/run'),result),env)
        args.capture_owner_fault=True
        captured=runner.owner_fault_environment(env,args,Path('/fixture/run'),result)
        self.assertNotIn("MA_COLONY_FAULT_DUMP",env)
        self.assertEqual(captured["MA_COLONY_FAULT_DUMP"],runner.windows_path(Path('/fixture/run/owner-fault.bin')))
        self.assertTrue(result["owner_environment_overrides"])
        self.assertEqual(result["owner_fault_capture"]["path"],'/fixture/run/owner-fault.bin')
        args.mode="menu"
        with self.assertRaises(ValueError):runner.owner_fault_environment(env,args,Path('/fixture/run'),{})

    def test_cluster_control_is_explicit_and_does_not_inherit_other_overrides(self):
        env={"PATH":"fixture", "MA_COLONY_SPACED_OUT_CONTROL":"1", "MA_OTHER_CONTROL":"1"}
        args=SimpleNamespace(mode="colony-owner",dlc_mask=1,spaced_out_control=False)
        self.assertEqual(runner.owner_environment(env,args),{"PATH":"fixture"})
        args.spaced_out_control=True
        self.assertEqual(runner.owner_environment(env,args),{"PATH":"fixture","MA_COLONY_SPACED_OUT_CONTROL":"1"})
        for mode,mask in (("menu",1),("colony-owner-inactive",1),("colony-owner",0),("colony-owner",None)):
            with self.subTest(mode=mode,mask=mask),self.assertRaises(ValueError):
                runner.owner_environment(env,SimpleNamespace(mode=mode,dlc_mask=mask,spaced_out_control=True))
        self.assertEqual(env["MA_OTHER_CONTROL"],"1")

    def test_base_game_profile_uses_the_normal_persisted_dlc_preferences(self):
        with tempfile.TemporaryDirectory() as directory:
            profile = Path(directory)
            runner.base_game_preferences(profile)
            text = (profile / "kplayerprefs.yaml").read_text()
            self.assertIn("EXPANSION1_ID.ENABLED: 0", text)
            self.assertNotIn("MA_", text)

    def test_owner_timing_excludes_missing_frames_and_session_changes(self):
        samples = [dict(session=1, frame=1, wall=1, owner_ms=10),
                   dict(session=1, frame=2, wall=1.2, owner_ms=20),
                   dict(session=1, frame=5, wall=2, owner_ms=30),
                   dict(session=2, frame=6, wall=10, owner_ms=40)]
        timing = runner.owner_timing(samples)
        self.assertEqual(timing["nonadjacent_intervals"], 2)
        self.assertEqual(timing["owner_milliseconds"]["mean"], 25)
        self.assertEqual(timing["observed_milliseconds"]["samples"], 1)
        self.assertAlmostEqual(timing["observed_milliseconds"]["mean"], 200)
        self.assertIsNone(runner.owner_timing([])["observed_milliseconds"])

    def test_owner_evidence_requires_physical_progress_conservation_and_scenario_success(self):
        owner = dict(State=1, Faulted=False, Error="", CompletedFrames=32, OwnedCells=100,
                     Publications=32, MaximumRelativeMassError=1e-15, MaximumRelativeEnergyError=1e-15,
                     Scenarios=[dict(Passed=True)])
        self.assertTrue(runner.colony_owner_passed(owner))
        self.assertFalse(runner.colony_owner_passed(None))
        # The ledger figures are a colony's lifetime maxima: 1e-8 is the bound (user decision 2026-11-25). The
        # user's Cycle 130 colony stands at 2.76e-12 and 7.8e-14.
        self.assertEqual(runner.LEDGER_BOUND, 1e-8)
        self.assertTrue(runner.colony_owner_passed(dict(owner, MaximumRelativeMassError=2.755070011213394e-12, MaximumRelativeEnergyError=7.78e-14)))
        self.assertTrue(runner.colony_owner_passed(dict(owner, MaximumRelativeMassError=1e-8)))
        for key, value in (("State", 2), ("Faulted", True), ("CompletedFrames", 0), ("OwnedCells", 0),
                           ("MaximumRelativeMassError", float("nan")), ("MaximumRelativeEnergyError", 1.1e-8),
                           ("MaximumRelativeMassError", 2e-8), ("MaximumRelativeMassError", -1e-15),
                           ("Error", "fault"), ("Scenarios", [dict(Passed=False)]), ("RendererError", "failed")):
            with self.subTest(key=key):
                self.assertFalse(runner.colony_owner_passed(dict(owner, **{key: value})))

    def test_owner_modes_admit_batches_and_fresh_process_loads(self):
        args = SimpleNamespace(mode="colony-owner", frames=32, load_save=None, save_colony=True,
                               scenario="base,mixed-pipe", cluster="SandstoneDefault",
                               resave_before_resume=False, reload_in_process=False, verify_save_io_recovery=False)
        runner.validate_arguments(args)
        with tempfile.NamedTemporaryFile(suffix=".sav") as save:
            args.mode = "colony-owner-load"
            args.load_save = Path(save.name)
            args.scenario = args.cluster = None
            runner.validate_arguments(args)
            args.reload_in_process = True
            runner.validate_arguments(args)
            args.load_save = None
            with self.assertRaises(ValueError):
                runner.validate_arguments(args)

    def test_new_colony_defaults_require_activity_owner_and_audited_pipes(self):
        owner = {"OwnerConfigFlags": 29, "PipeSave": {"Active": True, "AuditClosed": True}}
        self.assertTrue(runner.new_colony_defaults_passed(owner))
        for flags in (13, 0, 16, 31, None, "29", 29.0, True):
            with self.subTest(flags=flags):
                self.assertFalse(runner.new_colony_defaults_passed(dict(owner, OwnerConfigFlags=flags)))
        for pipes in (None, {}, [], {"Active": False, "AuditClosed": True},
                      {"Active": True, "AuditClosed": False}, {"Active": 1, "AuditClosed": True}):
            with self.subTest(pipes=pipes):
                self.assertFalse(runner.new_colony_defaults_passed(dict(owner, PipeSave=pipes)))
        self.assertFalse(runner.new_colony_defaults_passed(None))

    def test_owner_load_allows_paused_resave_with_cold_and_menu_reload(self):
        with tempfile.NamedTemporaryFile(suffix=".sav") as save:
            args = SimpleNamespace(mode="colony-owner-load", frames=32, load_save=Path(save.name),
                                   save_colony=False, scenario=None, cluster=None,
                                   resave_before_resume=True, reload_in_process=False,
                                   verify_save_io_recovery=False)
            runner.validate_arguments(args)
            args.reload_in_process = True
            runner.validate_arguments(args)
            args.mode = "colony-owner"
            args.load_save = None
            with self.assertRaisesRegex(ValueError, "requires native-load-domain or colony-owner-load"):
                runner.validate_arguments(args)

    def test_inspection_rejects_unbounded_or_menu_holds_before_game_start(self):
        for seconds in (-1, 301, 1.5, True):
            with self.subTest(seconds=seconds), self.assertRaisesRegex(ValueError, "Completed inspection"):
                runner.validate_arguments(SimpleNamespace(inspection_seconds=seconds, mode="native-domain"))
        with self.assertRaisesRegex(ValueError, "Completed inspection"):
            runner.validate_arguments(SimpleNamespace(inspection_seconds=1, mode="menu"))

    def test_preset_control_accepts_new_and_restored_colonies_with_an_existing_file(self):
        args=SimpleNamespace(mode="colony-owner",frames=32,load_save=None,save_colony=True,
            scenario="base",cluster=None,resave_before_resume=False,reload_in_process=False,
            verify_save_io_recovery=False,settings_preset=self.root/"preset.json")
        with self.assertRaisesRegex(ValueError,"--settings-preset"):
            runner.validate_arguments(args)
        args.settings_preset.write_text('{}')
        runner.validate_arguments(args)
        args.scenario=None
        args.mode="colony-owner-load"
        args.load_save=self.root/"colony.sav"
        args.load_save.write_bytes(b"saved colony fixture")
        runner.validate_arguments(args)
        args.mode="menu";args.load_save=None;args.save_colony=False
        with self.assertRaisesRegex(ValueError,"--settings-preset"):
            runner.validate_arguments(args)

    def test_explicit_settings_ui_control_admits_only_a_bounded_menu_hold(self):
        args=SimpleNamespace(mode="menu",inspection_seconds=30,settings_open="mods",frames=32,
            load_save=None,save_colony=False,resave_before_resume=False,reload_in_process=False,
            verify_save_io_recovery=False)
        runner.validate_arguments(args)
        args.inspection_seconds=301
        with self.assertRaisesRegex(ValueError,"Completed inspection"):
            runner.validate_arguments(args)

    def test_unsupported_graphics_selection_rejects_before_lifecycle_arguments_are_used(self):
        for graphics in ('vulkan', '', None, 1):
            with self.subTest(graphics=graphics), self.assertRaisesRegex(ValueError,'Graphics API'):
                runner.validate_arguments(SimpleNamespace(graphics_api=graphics))

    def test_explicit_renderer_selection_is_applied_and_reported_with_default_preserved(self):
        for requested,expected in ((None,'1'),('0','0'),('1','1')):
            with mock.patch.dict(os.environ,{},clear=True):
                if requested is not None:os.environ['PROTON_USE_WINED3D']=requested
                env=runner.game_env(Path('/srv/state'),Path('/srv/run'),Path('/srv/game'),':123')
            self.assertEqual(env['PROTON_USE_WINED3D'],expected)
            self.assertEqual(runner.compatibility_settings(env)['PROTON_USE_WINED3D'],expected)

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)

    def test_windows_save_mapping_requires_own_real_file_and_rejects_escape(self):
        output = self.root / "run"
        save = output / "compatdata/pfx/drive_c/users/steamuser/Documents/colony.sav"
        save.parent.mkdir(parents=True)
        save.write_bytes(b"private fixture")
        self.assertEqual(runner.host_save_path(r"C:\users\steamuser\Documents\colony.sav", output), save)
        self.assertEqual(runner.host_save_path(runner.windows_path(save), output), save)
        outside = self.root / "outside.sav"
        outside.write_bytes(b"must not be read")
        for value in (r"C:\users\..\outside.sav", r"colony.sav", r"D:\colony.sav",
                      r"\\server\share\colony.sav", runner.windows_path(outside)):
            with self.subTest(value=value), self.assertRaises(ValueError):
                runner.host_save_path(value, output)
        link = save.parent / "escape.sav"
        link.symlink_to(outside)
        with self.assertRaises(ValueError):
            runner.host_save_path(r"C:\users\steamuser\Documents\escape.sav", output)

    def test_output_cannot_overlap_persistent_or_source_paths_in_either_direction(self):
        protected = self.root / "steam"
        for output in (protected, protected / "run", self.root):
            with self.assertRaises(ValueError):
                runner.private_output(output, (protected,))
        runner.private_output(self.root / "fresh", (protected,))

    def test_sandbox_keeps_game_steam_and_root_read_only_and_masks_user_home(self):
        home, state, output, game, proton = [self.root / name for name in ("home", "steam", "run", "game", "proton")]
        with mock.patch.object(runner.common, "idle_automounts", return_value=[]):
            command = runner.sandbox_command(home, state, output, game, proton, ["run", "wineboot", "-u"])
        mounts = {command[index + 1]: (value, command[index + 2]) for index, value in enumerate(command)
                  if value in ("--bind", "--ro-bind", "--dev-bind")}
        for source in (state, game):
            self.assertEqual(mounts[str(source)], ("--ro-bind", str(source)))
        self.assertEqual(mounts["/"], ("--ro-bind", "/"))
        self.assertEqual(mounts[str(home)], ("--bind", str(Path.home())))
        self.assertEqual(mounts[str(output)], ("--bind", str(output)))
        self.assertIn("--die-with-parent", command)

    @unittest.skipUnless(shutil.which("bwrap"), "bubblewrap is needed for mount behavior")
    def test_steam_installed_proton_lock_is_writable_with_readonly_parent_mounts(self):
        # /tmp is deliberately writable in the runner, so put this fixture
        # outside it to exercise the actual nested read-only Steam mount.
        scratch = Path(__file__).resolve().parents[2] / "artifacts"
        scratch.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="proton-mount-test-", dir=scratch) as directory:
            root = Path(directory)
            state, home, output = (root / name for name in ("steam", "home", "output"))
            game = state / "steamapps/common/Game"
            proton = state / "steamapps/common/Proton"
            for folder in (game, proton, home, output):
                folder.mkdir(parents=True, exist_ok=True)
            sentinel = state / "protected"
            sentinel.write_text("unchanged")
            tool = proton / "proton"
            tool.write_text("""#!/usr/bin/python3
from pathlib import Path
import errno
proton = Path(__file__).parent
(proton / 'dist.lock').write_text('writable')
for path in (proton.parents[2] / 'protected', proton.parent / 'Game/protected'):
    try:
        path.write_text('changed')
    except OSError as error:
        assert error.errno == errno.EROFS, (path, error)
    else:
        raise AssertionError('Steam or game became writable')
""")
            tool.chmod(0o755)
            command = runner.sandbox_command(home, state, output, game, proton, [])
            result = subprocess.run(command, capture_output=True, text=True, timeout=15)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual((proton / "dist.lock").read_text(), "writable")
            self.assertEqual(sentinel.read_text(), "unchanged")
            self.assertFalse((game / "protected").exists())

    def test_proton_does_not_inherit_desktop_or_native_test_wine_paths(self):
        with mock.patch.dict(os.environ, {"LD_LIBRARY_PATH": "/private/desktop", "WINEPREFIX": "/other/prefix",
                                         "WINESERVER": "/other/server", "WAYLAND_DISPLAY": "wayland-0"}):
            env = runner.game_env(self.root / "steam", self.root / "run", self.root / "game", ":123")
        for key in ("LD_LIBRARY_PATH", "WINEPREFIX", "WINESERVER", "WAYLAND_DISPLAY"):
            self.assertNotIn(key, env)
        self.assertEqual(env["STEAM_COMPAT_DATA_PATH"], str(self.root / "run/compatdata"))
        self.assertEqual(env["DISPLAY"], ":123")

    def test_compatibility_receipt_records_controlled_overrides_without_inherited_secrets(self):
        env = dict(MONOMOD_RunningOnWine='false', MONOMOD_DMDType='methodbuilder', PROTON_USE_WINED3D='1',
                   WINEDEBUG='-all', STEAM_SESSION_TOKEN='must-not-export', XAUTHORITY='/private/cookie-file')
        self.assertEqual(runner.compatibility_settings(env),
            dict(MONOMOD_RunningOnWine='false',MONOMOD_DMDType='methodbuilder',PROTON_USE_WINED3D='1',WINEDEBUG='-all'))
        self.assertEqual(runner.compatibility_settings({}), {})

    def test_explicit_gpu_display_reuses_the_display_without_taking_ownership(self):
        desktop={"DISPLAY":":99"}
        with mock.patch.object(common,"desktop_env",return_value=desktop) as environment, mock.patch.object(
                common,"start_private_display") as private, mock.patch.object(runner.subprocess,"run") as probe:
            self.assertEqual(runner.start_display(self.root,self.root/"run",":99"),(None,":99",desktop))
        private.assert_not_called()
        self.assertTrue(environment.call_args.kwargs["gpu"])
        self.assertEqual(probe.call_args.args[0],["xdpyinfo"])
        with mock.patch.dict(os.environ,dict(LIBGL_ALWAYS_SOFTWARE="1",LP_NUM_THREADS="4",XAUTHORITY="/other/cookie")):
            gpu=runner.game_env(self.root,self.root/"run",self.root/"game",":99",gpu=True)
        self.assertEqual(gpu["DISPLAY"],":99")
        for key in ("LIBGL_ALWAYS_SOFTWARE","LP_NUM_THREADS","XAUTHORITY"):self.assertNotIn(key,gpu)

    def test_failed_wine_cleanup_still_stops_only_owned_game_and_display(self):
        game, display = {"pid": 111}, {"pid": 222}
        (self.root / "run/compatdata/pfx").mkdir(parents=True)
        with mock.patch.object(common, "stop_process") as stop, mock.patch.object(
                runner.subprocess, "run", side_effect=subprocess.TimeoutExpired("wineserver", 30)) as run:
            with self.assertRaisesRegex(RuntimeError, "private Wine prefix"):
                runner.cleanup_run(game, display, True, self.root / "proton", self.root / "run")
        self.assertEqual(stop.call_args_list, [mock.call(game), mock.call(display)])
        self.assertEqual(run.call_args.kwargs["env"]["WINEPREFIX"], str(self.root / "run/compatdata/pfx"))
        self.assertEqual(run.call_args.args[0], [str(self.root / "proton/files/bin/wineserver"), "-k"])

    def test_prefix_parent_exists_before_proton_takes_its_lock(self):
        output = self.root / "run"
        output.mkdir()
        def launch(command, log, env):
            self.assertTrue((output / "compatdata").is_dir())
            raise OSError("injected launch failure")
        with mock.patch.object(common, "spawn", side_effect=launch), self.assertRaisesRegex(OSError, "injected"):
            runner.initialize_prefix(["proton", "run", "wineboot", "-u"], output, {})

    def test_no_wine_server_cleanup_for_a_prefix_that_never_existed(self):
        with mock.patch.object(common, "stop_process") as stop, mock.patch.object(runner.subprocess, "run") as run:
            runner.cleanup_run(None, {"pid": 222}, True, self.root / "proton", self.root / "run")
        run.assert_not_called()
        self.assertEqual(stop.call_args_list, [mock.call(None), mock.call({"pid": 222})])

    def test_already_exited_server_requires_a_successful_bounded_wait(self):
        (self.root / "run/compatdata/pfx").mkdir(parents=True)
        server=str(self.root / "proton/files/bin/wineserver")
        for wait_error in (False,True):
            responses=[subprocess.CompletedProcess([server,"-k"],1,stderr=b""),
                       subprocess.TimeoutExpired(server,30) if wait_error else subprocess.CompletedProcess([server,"-w"],0)]
            with mock.patch.object(common,"stop_process") as stop, mock.patch.object(runner.subprocess,"run",side_effect=responses) as run:
                if wait_error:
                    with self.assertRaisesRegex(RuntimeError,"private Wine prefix"):
                        runner.cleanup_run(None,{"pid":222},True,self.root/"proton",self.root/"run")
                else:runner.cleanup_run(None,{"pid":222},True,self.root/"proton",self.root/"run")
                self.assertEqual([call.args[0] for call in run.call_args_list],[[server,"-k"],[server,"-w"]])
                self.assertEqual(run.call_args.kwargs["timeout"],30)
                self.assertEqual(stop.call_args_list[-1],mock.call({"pid":222}))

    def test_proton_and_native_linux_use_the_same_whole_run_lock(self):
        with common.locked(self.root / common.LOCK_NAME), mock.patch.object(
                sys, "argv", ["oni_proton_headless", "--state", str(self.root), "--proton", "/tool", "--package", "/package"]), \
                mock.patch.object(runner, "playtest") as play:
            with self.assertRaisesRegex(RuntimeError, "Another runner operation"):
                runner.main()
            play.assert_not_called()

    def test_termination_unwinds_run_cleanup_releases_lock_and_restores_the_callers_handler(self):
        previous=signal.getsignal(signal.SIGTERM);cleaned=[]
        def stop_during_run(*args):
            try:signal.getsignal(signal.SIGTERM)(signal.SIGTERM,None)
            finally:cleaned.append(True)
        with mock.patch.object(sys,"argv",["oni_proton_headless","--state",str(self.root),"--proton","/tool","--package","/package"]), \
                mock.patch.object(runner,"playtest",side_effect=stop_during_run):
            with self.assertRaises(SystemExit) as stopped:runner.main()
        self.assertEqual(stopped.exception.code,128+signal.SIGTERM)
        self.assertEqual(cleaned,[True]);self.assertEqual(signal.getsignal(signal.SIGTERM),previous)
        with common.locked(self.root/common.LOCK_NAME):pass


class WindowsEvidenceTests(unittest.TestCase):
    def test_windows_probe_requires_explicit_target_and_keeps_failure_precedence(self):
        probe = {"Platform": "WindowsPlayer", **{flag: True for flag in common.PROBE_FLAGS}}
        log = common.MAIN_MENU_MARKER + "\n" + common.EXPORT_DONE_MARKER
        report = {"Status": "passed", "GameStarted": True}
        self.assertEqual(common.classify("native-domain", log, probe, report, False)[0], "failed-integration-probe")
        self.assertEqual(common.classify("native-domain", log, probe, report, False, expected_platform=runner.PLATFORM),
                         ("passed-native-domain", 0))
        self.assertEqual(common.classify("native-domain", log + "\n[Mixed Atmospheres] fatal error", probe, report,
                                        False, expected_platform=runner.PLATFORM)[0], "failed-mod-log-errors")

    def test_platform_specific_package_cannot_satisfy_the_other_native_target(self):
        with tempfile.TemporaryDirectory() as directory:
            package = Path(directory)
            names = ["MixedAtmospheres.Core.dll", "MixedAtmospheres.Oni.dll", "native/win-x64/mixed_atmospheres.dll"]
            for name in names:
                file = package / name
                file.parent.mkdir(parents=True, exist_ok=True)
                file.write_bytes(b"fixture")
            manifest = {"kind": "integration-probe", "release_ready": False, "source_dirty": False,
                        "source_revision": "a" * 40, "files": {name: common.digest(package / name) for name in names}}
            common.write_json(package / "package-manifest.json", manifest)
            self.assertEqual(common.verify_package(package, "win-x64"), manifest)
            with self.assertRaisesRegex(ValueError, "Linux native"):
                common.verify_package(package)
            (package / names[-1]).write_bytes(b"tampered")
            with self.assertRaisesRegex(ValueError, "hash or path mismatch"):
                common.verify_package(package, "win-x64")

    def test_load_controls_cannot_be_accepted_on_an_initial_scene(self):
        args = SimpleNamespace(mode="native-domain", frames=120, load_save=None, save_colony=False,
                               resave_before_resume=False, reload_in_process=False, verify_save_io_recovery=False)
        runner.validate_arguments(args)
        for key in ("resave_before_resume", "reload_in_process", "verify_save_io_recovery"):
            invalid = copy.copy(args)
            setattr(invalid, key, True)
            with self.subTest(key=key), self.assertRaises(ValueError):
                runner.validate_arguments(invalid)
        options = runner.domain_options(args)
        self.assertEqual(options["expected_platform"], "WindowsPlayer")
        self.assertFalse(options["restored"])
        self.assertFalse(options["configured"])
        for mode,liquid in (("native-configured-domain",False),("native-configured-water-domain",True)):
            configured=copy.copy(args);configured.mode=mode;configured.save_colony=True
            runner.validate_arguments(configured);options=runner.domain_options(configured)
            self.assertIn(mode,runner.MODES)
            self.assertTrue(options["configured"] and options["saved"]);self.assertIs(options["liquid"],liquid)
        args.mode="menu"
        runner.validate_arguments(args)
        args.save_colony=True
        with self.assertRaisesRegex(ValueError,"initial domain"):
            runner.validate_arguments(args)

class ProtonExitAbortTests(unittest.TestCase):
    """The one Wine gap accepted at the player's exit (Unity 6000.3.17)."""
    ABORT = "wine: Call from 00006FFFFFFA4E48 to unimplemented function UIAutomationCore.DLL.UiaDisconnectAllProviders, aborting"
    LOG = "Game.OnApplicationQuit()\n[Physics::Module] Cleanup current backend.\nInput System module state changed to: Shutdown.\n\n"

    WARNING = "[00:01:01.376] [6] [WARNING] 00:01:01 KleiAccount: Max Retries (3) reached. Disabling KleiAccount..."

    def accepted(self, proton_log, player_log, player_exit=1):
        with tempfile.TemporaryDirectory() as tmp:
            if proton_log is not None:
                (Path(tmp) / "steam-457140.log").write_text(proton_log)
            return runner.proton_exit_abort(Path(tmp), player_log, player_exit)

    def test_known_abort_after_complete_shutdown_is_recognised(self):
        self.assertTrue(self.accepted("ALSA lib noise\n" + self.ABORT + "\n", self.LOG))

    def test_single_offline_warning_after_shutdown(self):
        log = self.LOG.rstrip() + "\n" + self.WARNING + "\n"
        self.assertTrue(self.accepted(self.ABORT, log))
        self.assertTrue(self.accepted(self.ABORT, log.replace("\n", "\r\n")))
        self.assertFalse(self.accepted(self.ABORT, log, 139))
        self.assertFalse(self.accepted(None, log))
        self.assertFalse(self.accepted(self.ABORT + "\n" + self.ABORT.replace("DLL.", "DLL.Other"), log))
        self.assertFalse(self.accepted(self.ABORT.replace("UIAutomationCore", "OtherUIAutomationCore"), log))
        self.assertFalse(self.accepted(self.ABORT, "Game.OnApplicationQuit()\n" + self.WARNING))

    def test_other_trailing_output_still_fails(self):
        for tail in (self.WARNING + "\n" + self.WARNING, "NullReferenceException\n" + self.WARNING,
                     self.WARNING + "\nNullReferenceException", self.WARNING + " more",
                     self.WARNING.replace("WARNING", "ERROR"), self.WARNING.replace("(3)", "(4)"),
                     self.WARNING.replace("KleiAccount: Max Retries (3) reached. Disabling KleiAccount...",
                                          "KleiAccount: Exception (retrying in 64 seconds): One or more errors occurred."),
                     self.WARNING.replace("00:01:01.", "00:01:02."), self.WARNING.split("] ")[-1]):
            with self.subTest(tail=tail):
                self.assertFalse(self.accepted(self.ABORT, self.LOG + tail + "\n"))

    def test_anything_else_keeps_the_failed_exit(self):
        self.assertFalse(self.accepted(None, self.LOG), "no Proton log")
        self.assertFalse(self.accepted("ALSA lib noise\n", self.LOG), "no abort line")
        self.assertFalse(self.accepted(self.ABORT.replace("UiaDisconnectAllProviders", "UiaRaiseAutomationEvent") + "\n", self.LOG), "another function")
        self.assertFalse(self.accepted(self.ABORT + "\n" + self.ABORT.replace("UIAutomationCore.DLL.UiaDisconnectAllProviders", "KERNEL32.dll.Other") + "\n", self.LOG),
                         "a second unimplemented function")
        self.assertFalse(self.accepted(self.ABORT + "\n", "Game.OnApplicationQuit()\n[Physics::Module] Cleanup current backend.\n"), "shutdown not finished")
        self.assertFalse(self.accepted(self.ABORT + "\n", self.LOG + "NullReferenceException\n"), "something logged after the shutdown")


if __name__ == "__main__":
    unittest.main()
