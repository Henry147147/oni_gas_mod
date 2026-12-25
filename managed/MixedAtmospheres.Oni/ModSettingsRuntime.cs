using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using MixedAtmospheres.Core;
using UnityEngine;

namespace MixedAtmospheres.Oni
{
    // The settings the game uses (docs/settings.md). The player's choices live
    // in mods/config/MixedAtmospheres (config.json, presets/). A new colony
    // takes the chosen colony settings and records them; a loaded colony uses
    // what it recorded, and changes made in it (ChangeColony) apply to it and
    // its next save only. Validation scenes never read the player's files: they
    // use Default, or the preset MA_COLONY_SETTINGS_PRESET names (a built-in
    // id or a preset file path), so harness results never depend on a
    // player's configuration.
    internal static class ModSettingsRuntime
    {
        private const string Library = "mixed_atmospheres_oni";
        [DllImport(Library, EntryPoint = "ma_oni_colony_options_version", CallingConvention = CallingConvention.Cdecl)] private static extern uint OptionsVersion();
        [DllImport(Library, EntryPoint = "ma_oni_colony_set_options", CallingConvention = CallingConvention.Cdecl)] private static extern int SetOptions(ref NativeColonyOptions options);
        [DllImport(Library, EntryPoint = "ma_oni_colony_set_options", CallingConvention = CallingConvention.Cdecl)] private static extern int ResetOptions(IntPtr none);
        [DllImport(Library, EntryPoint = "ma_oni_colony_copy_options", CallingConvention = CallingConvention.Cdecl)] private static extern int CopyOptions(ref NativeColonyOptions options);
        [DllImport(Library, EntryPoint = "ma_oni_colony_change_options", CallingConvention = CallingConvention.Cdecl)] private static extern int ChangeOptions(ulong session, ref NativeColonyOptions options);
        [DllImport(Library, EntryPoint = "ma_oni_colony_set_source_energy", CallingConvention = CallingConvention.Cdecl)] private static extern int SetSourceEnergy(ulong session, uint mode);
        [DllImport(Library, EntryPoint = "ma_oni_colony_source_energy", CallingConvention = CallingConvention.Cdecl)] private static extern int CopySourceEnergy(out uint mode);
        [DllImport(Library, EntryPoint = "ma_oni_last_error", CallingConvention = CallingConvention.Cdecl)] private static extern IntPtr LastError();
        [DllImport(Library, EntryPoint = "ma_oni_colony_physical_core_count", CallingConvention = CallingConvention.Cdecl)] private static extern uint PhysicalCoreCount();
        [DllImport(Library, EntryPoint = "ma_oni_colony_set_worker_count", CallingConvention = CallingConvention.Cdecl)] private static extern int SetWorkerCount(uint workers);
        internal static uint PhysicalCores { get; private set; }
        private static uint? appliedWorkerCount;

        internal static ModSettingsStore? Store { get; private set; }
        // The player's values (colony settings for the next new colony, and preferences).
        internal static SettingValues Current { get; private set; } = SettingValues.Defaults();
        internal static string CurrentPresetId { get; private set; } = BuiltInPresets.DefaultId;
        internal static bool Validation => ColonyRuntimeValidation.Settings != null;
        internal static string ValidationPreset { get; private set; } = "";
        // Problems the player should see; the settings window lists them too.
        internal static readonly List<string> Notices = new List<string>();
        internal static event System.Action? PreferencesChanged;

        // The running colony's colony settings (as recorded, then as changed in
        // the colony); null without a colony.
        internal static SettingValues? Colony { get; private set; }
        // Which of them the running colony takes (None without a colony).
        internal static ColonyCapabilities Capabilities { get; private set; } = ColonyCapabilities.None;
        internal static string ColonyDescription { get; private set; } = "";
        private static SettingValues? loadedRecord;   // from a save, until its owner restores
        private static SettingValues? startedWith;    // the values handed to the next start
        private static string startedPreset = BuiltInPresets.DefaultId;

        internal static void Initialize()
        {
            MixtureAppearanceSettings.ContrastChanged = (contrast, persist) => SetPreference("display.patternContrast", contrast, persist, apply: false);
            var root = Path.Combine(Util.RootFolder(), "mods", "config", "MixedAtmospheres");
            Store = new ModSettingsStore(root);
            if (Validation)
            {
                ValidationPreset = Environment.GetEnvironmentVariable("MA_COLONY_SETTINGS_PRESET") ?? "";
                // Validation scenes keep the solver settings their checks were
                // fixed with, the Exact preset (every version's Default before
                // 1.13.2); MA_COLONY_SETTINGS_PRESET=default runs a scene with
                // what a player's new colony gets.
                var values = BuiltInPresets.Find(BuiltInPresets.ExactId)!.Values.With("display.readingPrecision", "exact");
                CurrentPresetId = BuiltInPresets.ExactId;
                if (ValidationPreset.Length != 0)
                {
                    var preset = BuiltInPresets.Find(ValidationPreset) ?? (File.Exists(ValidationPreset) ?
                        ModSettingsStore.ParsePreset(Path.GetFileNameWithoutExtension(ValidationPreset), File.ReadAllText(ValidationPreset), new List<string>()) : null);
                    if (preset == null) throw new InvalidOperationException("MA_COLONY_SETTINGS_PRESET names no built-in preset or preset file: " + ValidationPreset);
                    // A preset file with preferences (e.g. friendly readings for captures) overrides exact.
                    values = preset.ApplyTo(values);
                    CurrentPresetId = preset.Id;
                }
                Current = values;
                Debug.Log("[Mixed Atmospheres] Validation scene: settings files ignored; colony settings " + CurrentPresetId + ".");
            }
            else
            {
                // Settings never stop the mod from loading.
                try
                {
                    var loaded = Store.Load();
                    Current = loaded.Values; CurrentPresetId = loaded.PresetId;
                    if (loaded.Migrated) Persist();
                    foreach (var warning in loaded.Warnings) Debug.LogWarning("[Mixed Atmospheres] Settings: " + warning);
                    foreach (var notice in loaded.Notices) Notice(notice);
                }
                catch (Exception error)
                {
                    Current = SettingValues.Defaults(); CurrentPresetId = BuiltInPresets.DefaultId;
                    Notice("Your settings could not be read, so Default applies (" + error.Message + ").");
                }
            }
            appliedWorkerCount = null;
            ApplyPreferences();
        }

        internal static void Notice(string message)
        {
            Debug.LogWarning("[Mixed Atmospheres] Settings: " + message);
            if (!Notices.Contains(message)) Notices.Add(message);
        }

        // Changes made in the settings window at the main menu (and preferences
        // anywhere). Colony values here affect only the next new colony;
        // preferences apply at once.
        internal static void Set(SettingValues values, string presetId)
        {
            Current = values; CurrentPresetId = presetId;
            ApplyPreferences();
            Persist();
        }
        // In a colony the switch changes that colony (ChangeColony); at the
        // main menu it chooses the default for new colonies.
        internal static void SetCarbonDioxideLimits(bool enabled)
        {
            if (ColonyOwner.Active && Colony != null)
            {
                var (applied, message) = ChangeColony(Colony.With(SettingCatalog.Co2Limits, enabled));
                if (!applied) throw new InvalidOperationException(message);
                return;
            }
            Set(Current.With(SettingCatalog.Co2Limits, enabled), "custom");
        }

        // A change to the loaded colony's settings (docs/settings.md). Breathing
        // applies at once in managed code; solver tunables and evaporation go to
        // the owner's options and region simulation to its activity policy, both
        // between owner frames. The colony's next save records what applied.
        // The values chosen for new colonies (Current, config.json) stay as
        // they are, as the CO2 switch always behaved. A refusal (a locked
        // setting, a value native refuses) leaves the colony unchanged and
        // shows a notice. Returns whether it applied and what to tell the player.
        internal static (bool applied, string message) ChangeColony(SettingValues next)
        {
            var before = Colony;
            if (!ColonyOwner.Active || before == null) return (false, ColonyCapabilities.NotSimulated);
            var change = ColonyChange.Plan(before, next, Capabilities);
            if (change.Empty) return (true, "No change.");
            if (change.Refusal != null) return (false, Refuse(change.Refusal));
            var session = ColonyOwner.Status.Session;
            var optionsChanged = false;
            try
            {
                if (change.Options)
                {
                    NativeColonyOptions.CheckLayout();
                    var native = next.ToNative();
                    var result = ChangeOptions(session, ref native);
                    if (result != 0) throw new InvalidOperationException(Marshal.PtrToStringAnsi(LastError()) ?? ("error " + result));
                    optionsChanged = true;
                }
                if (change.SourceEnergy) CheckNative(SetSourceEnergy(session, ColonySettingsRecord.SourceEnergyMode(next)));
                if (change.Activity)
                    OniNativeColony.Check(OniNativeColony.SetActivityTiers(session, next.Choice(SettingCatalog.RegionActivity) == "tiers" ? 1u : 0u));
            }
            catch (Exception error) when (error is InvalidOperationException || error is FormatException || error is EntryPointNotFoundException || error is NotSupportedException)
            {
                if (optionsChanged)
                {
                    try { var previous = before.ToNative(); _ = ChangeOptions(session, ref previous); }
                    catch (Exception undo) when (!(undo is OutOfMemoryException)) { Debug.LogWarning("[Mixed Atmospheres] Settings: the earlier solver settings could not be restored: " + undo.Message); }
                }
                return (false, Refuse("The colony settings could not be changed (" + error.Message + ")."));
            }
            // What the owner now holds, read back from it, with the new breathing rules.
            var applied = WithRunningSolver(next);
            var differs = ColonyChange.Plan(next, applied, Capabilities);
            Colony = applied;
            if (change.Breathing)
            {
                var model = MixturePresentationRuntime.CurrentModel;
                if (model != null) MixturePresentationRuntime.Configure(model.WithBreathingSettings(Breathing));
                ColonyPresentation.InvalidateLifecycleReadings();
                // An open overlay's legend quotes the thresholds.
                try { MixtureOverlays.RefreshLegend(); }
                catch (Exception error) when (!(error is OutOfMemoryException)) { Debug.LogWarning("[Mixed Atmospheres] The overlay legend could not be refreshed: " + error.Message); }
            }
            ColonyDescription = "Changed in this colony.";
            var when = change.Options || change.Activity || change.SourceEnergy ? "from its next frame" : "at once";
            Debug.Log("[Mixed Atmospheres] Colony settings changed in this colony: " + change.Describe(before, applied) +
                ". It applies " + when + "; the next save records it.");
            if (!differs.Empty) Notice("The colony reports " + differs.Describe(next, applied) + " after the change.");
            return (true, "Applied to this colony " + when + "; the next save records it.");
        }
        // The window lists notices and shows the message on its feedback line.
        private static string Refuse(string message) { Notice(message); return message; }
        private static void CheckNative(int result)
        { if (result != 0) throw new InvalidOperationException(Marshal.PtrToStringAnsi(LastError()) ?? ("error " + result)); }

        internal static void Persist()
        {
            if (Validation || Store == null) return;
            try { Store.Save(Current, CurrentPresetId); }
            catch (Exception error) when (error is IOException || error is UnauthorizedAccessException)
            { Notice("Your settings could not be saved (" + error.Message + "). They apply until the game closes."); }
        }

        // Preferences that live elsewhere follow the current values.
        private static void ApplyPreferences()
        {
            DebrisSublimationPatch.Configure(Current);
            ContainerCapacityPatch.Configure(Current);
            ApplyWorkers();
            ColonyFrameLog.SetPreference(Current.Toggle("performance.logFrameTiming"));
            var precision = Current.Choice("display.readingPrecision");
            MixtureInspection.ExactReadings = precision == "exact";
            MixtureInspection.SignificantFigures = precision == "sig3" ? 3 : precision == "sig2" ? 2 : precision == "sig1" ? 1 : 4;
            MixtureInspection.ShowBreathingPassed = Current.Toggle("display.showBreathingPassed");
            UnityFrameTiming.SetPreference(Current.Toggle("performance.frameTimingFix"));
            MixtureInspection.SetGasDisplay(Current.Choice(SettingCatalog.GasLayout), (int)Current.Number(SettingCatalog.MaxGases));
            MixtureAppearanceSettings.Apply(Current.Number("display.patternContrast"), Current.Number(SettingCatalog.TraceMoleFraction),
                MixtureInspection.ExactReadings ? 0 : MixtureInspection.SignificantFigures);
            PreferencesChanged?.Invoke();
        }
        private static void ApplyWorkers()
        {
            var requested = (uint)Current.Number("performance.workerThreads");
            // Development control for worker-count sweeps (docs/settings.md).
            if (uint.TryParse(Environment.GetEnvironmentVariable("MA_COLONY_WORKERS"), out var forced) && forced <= 256) requested = forced;
            if (appliedWorkerCount == requested) return;
            try
            {
                PhysicalCores = PhysicalCoreCount();
                var result = SetWorkerCount(requested);
                if (result != 0) throw new InvalidOperationException(Marshal.PtrToStringAnsi(LastError()) ?? ("error " + result));
                appliedWorkerCount = requested;
            }
            catch (Exception error) when (!(error is OutOfMemoryException))
            { Notice("The solver worker setting could not be applied (" + error.Message + "). The previous worker count remains in use."); }
        }
        // The pattern contrast changed from the overlay legend.
        internal static void SetPreference(string key, object value, bool persist, bool apply = true)
        {
            Current = Current.With(key, value);
            if (apply) ApplyPreferences();
            if (persist) Persist();
        }

        // Right before a new colony's owner starts. Native refusal shows a
        // notice and starts the colony with Default.
        internal static SettingValues BeforeStart(uint flags)
        {
            var values = SettingValues.Defaults().WithScope(SettingScope.Colony, Current);
            startedPreset = CurrentPresetId;
            try
            {
                NativeColonyOptions.CheckLayout();
                if (OptionsVersion() != NativeColonyOptions.CurrentVersion) throw new NotSupportedException("the native library's settings version differs from this build");
                var native = values.ToNative();
                var result = SetOptions(ref native);
                if (result != 0) throw new InvalidOperationException(Marshal.PtrToStringAnsi(LastError()) ?? ("error " + result));
                CheckNative(SetSourceEnergy(0, ColonySettingsRecord.SourceEnergyMode(values)));
                if ((flags & OniNativeColony.GameActivity) != 0)
                {
                    if (OniNativeColony.ActivityVersion() != 1) throw new NotSupportedException("the native region activity version differs from this build");
                    OniNativeColony.Check(OniNativeColony.SetActivityTiers(0, values.Choice(SettingCatalog.RegionActivity) == "tiers" ? 1u : 0u));
                }
            }
            catch (Exception error) when (!(error is OutOfMemoryException))
            {
                try { _ = ResetOptions(IntPtr.Zero); _ = SetSourceEnergy(0, ColonySettingsRecord.SourceEnergyMode(SettingValues.Defaults())); } catch (Exception) { }
                values = SettingValues.Defaults(); startedPreset = BuiltInPresets.DefaultId;
                if ((flags & OniNativeColony.GameActivity) != 0) OniNativeColony.Check(OniNativeColony.SetActivityTiers(0, 1));
                var message = "Your colony settings could not be applied (" + error.Message + "). This colony uses Default.";
                Notice(message);
                ColonyNotices.Show("Mixed Atmospheres settings", message);
            }
            if ((flags & OniNativeColony.GameSurface) == 0)
                Debug.LogWarning("[Mixed Atmospheres] A development selector chose an older profile; colony solver settings do not apply to it.");
            startedWith = values;
            return values;
        }
        internal static void AfterStart()
        {
            Colony = WithRunningSolver(startedWith ?? SettingValues.Defaults(), true);
            ColonyDescription = "Started with " + PresetName(startedPreset) + ".";
            startedWith = null;
            Debug.Log("[Mixed Atmospheres] New colony settings: " + Describe(Colony) + ".");
        }

        // Every supported R&D save requires the current breathing record.
        internal static void LoadRecord(byte[]? bytes)
        {
            loadedRecord = bytes == null ? throw new NotSupportedException("This R&D save predates the current breathing settings. Start a new colony.") : ColonySettingsRecord.Decode(bytes, SettingValues.Defaults());
            loadedVersion = ColonySettingsRecord.VersionOf(bytes);
        }
        private static uint loadedVersion = ColonySettingsRecord.Version;
        // Once the restored owner runs: a colony saved by a version before
        // 1.13.2 whose solver settings are still that version's defaults takes
        // 1.13.2's (user decision 2026-11-23), as a settings change in the
        // colony, between owner frames; a colony whose settings were changed
        // keeps them, and so does every colony saved since (its record's
        // mark). Validation scenes keep a loaded colony's settings unless
        // MA_COLONY_SETTINGS_MIGRATE=1.
        internal static void AfterRestore()
        {
            var version = loadedVersion; loadedVersion = ColonySettingsRecord.Version;
            var colony = Colony;
            if (version >= ColonySettingsRecord.FasterDefaultsVersion || colony == null || !ColonySettingsRecord.HoldsEarlierDefaults(colony)) return;
            if (Validation && Environment.GetEnvironmentVariable("MA_COLONY_SETTINGS_MIGRATE") != "1") return;
            var (applied, message) = ChangeColony(ColonySettingsRecord.WithFasterDefaults(colony));
            if (!applied) { Notice("This colony keeps its earlier solver settings (" + message + ")."); return; }
            ColonyDescription = "Recorded in this colony's save, with the faster solver defaults of 1.13.2.";
            const string text = "This colony now uses the faster solver defaults of version 1.13.2 (pressure tolerance 1e-6, one flow part per step, trace removal from 1 mg). Settings → Advanced → Solver → Exact restores the earlier ones.";
            Debug.Log("[Mixed Atmospheres] " + text);
            ColonyNotices.Show("Mixed Atmospheres settings", text);
        }
        // Right before a loaded colony's owner restores: the owner does not
        // save the gas source energy, the colony's record does.
        internal static void BeforeRestore()
        {
            var mode = ColonySettingsRecord.SourceEnergyMode(loadedRecord ?? throw new InvalidOperationException("The colony breathing settings were not loaded."));
            try { CheckNative(SetSourceEnergy(0, mode)); }
            catch (Exception error) when (error is InvalidOperationException || error is EntryPointNotFoundException)
            { Notice("The colony's gas source energy could not be restored (" + error.Message + "); the colony reports the one it uses."); }
        }
        internal static void Restored()
        {
            Colony = WithRunningSolver(loadedRecord ?? throw new InvalidOperationException("The colony breathing settings were not loaded."), true);
            ColonyDescription = "Recorded in this colony's save.";
            loadedRecord = null;
            Debug.Log("[Mixed Atmospheres] Restored colony settings: " + Describe(Colony) + ".");
        }
        internal static byte[]? CaptureRecord() => Colony == null ? null : ColonySettingsRecord.Encode(Colony);
        internal static void Reset() { Colony = null; Capabilities = ColonyCapabilities.None; ColonyDescription = ""; loadedRecord = null; startedWith = null; }

        // The running owner's options and requested activity policy (a queued
        // change included) over `basis`. `assess` also records which settings
        // the colony takes, from its configuration flags.
        private static SettingValues WithRunningSolver(SettingValues basis, bool assess = false)
        {
            var native = new NativeColonyOptions { Size = NativeColonyOptions.Bytes, Version = NativeColonyOptions.CurrentVersion };
            var reported = false;
            try { if (CopyOptions(ref native) == 0) { basis = basis.WithNative(native); reported = true; } }
            catch (Exception error) when (error is EntryPointNotFoundException || error is FormatException)
            { Debug.LogWarning("[Mixed Atmospheres] The running colony's solver settings could not be read: " + error.Message); }
            try { if (CopySourceEnergy(out var mode) == 0) basis = ColonySettingsRecord.WithSourceEnergyMode(basis, mode); }
            catch (Exception error) when (error is EntryPointNotFoundException || error is FormatException)
            { Debug.LogWarning("[Mixed Atmospheres] The running colony's gas source energy could not be read: " + error.Message); }
            var activity = OniNativeColony.ActivityState.Empty;
            OniNativeColony.Check(OniNativeColony.CopyActivity(ref activity));
            if (assess)
            {
                var flags = ColonyOwner.Config.Flags;
                Capabilities = ColonyCapabilities.Of((flags & OniNativeColony.GameKernel) != 0, (flags & OniNativeColony.GameSurface) != 0,
                    (flags & OniNativeColony.GameActivity) != 0, reported);
            }
            return basis.With(SettingCatalog.RegionActivity, activity.Enabled != 0 ? "tiers" : "always");
        }

        // Breathing of the running colony (easy-mode defaults without one).
        internal static AtmosphereSettings Breathing
        {
            get
            {
                var v = Colony ?? SettingValues.Defaults();
                var maximum = v.Number("breathing.maximumOxygenFraction");
                return new AtmosphereSettings
                {
                    HardMode = maximum < 1, MaximumOxygenFraction = maximum,
                    EnforceCarbonDioxideLimits = v.Toggle(SettingCatalog.Co2Limits),
                    MinimumOxygenFraction = v.Number("breathing.minimumOxygenFraction"),
                    MinimumOxygenPartialPressurePa = v.Number("breathing.minimumOxygenPressurePa"),
                    MaximumCo2Fraction = v.Number("breathing.maximumCo2Fraction"),
                    MaximumCo2PartialPressurePa = v.Number("breathing.maximumCo2PressurePa"),
                    MaximumToxicGasFraction = v.Number(SettingCatalog.ToxicLimit)
                };
            }
        }

        // A preset's display name; `known` avoids reading the preset files again.
        internal static string PresetName(string id, IEnumerable<ModSettingsStore.PresetEntry>? known = null)
        {
            if (BuiltInPresets.Find(id) is SettingsPreset builtIn) return builtIn.Name;
            if (id == "custom") return "custom settings";
            if (Validation) return id;
            try { return (known ?? Store?.ListPresets())?.FirstOrDefault(e => e.Id == id)?.Preset?.Name ?? id; }
            catch (Exception) { return id; }
        }
        internal static string Describe(SettingValues values) =>
            string.Join(", ", SettingCatalog.All.Where(d => d.Scope == SettingScope.Colony).Select(d => d.Key + "=" + SettingValues.Describe(values[d.Key])));
        // For reports: the recorded colony settings as a flat map.
        internal static object? Report() => Colony == null ? null : new
        {
            Preset = CurrentPresetId, ColonyDescription, Record = CaptureRecord() != null,
            Values = SettingCatalog.All.Where(d => d.Scope == SettingScope.Colony).ToDictionary(d => d.Key, d => Colony[d.Key])
        };

        internal static void OpenFolder()
        {
            if (Store == null) return;
            try
            {
                Directory.CreateDirectory(Store.Root);
                Application.OpenURL(new Uri(Path.GetFullPath(Store.Root) + Path.DirectorySeparatorChar).AbsoluteUri);
            }
            catch (Exception error) { Notice("The settings folder could not be opened (" + error.Message + "): " + Store.Root); }
        }
    }
}
