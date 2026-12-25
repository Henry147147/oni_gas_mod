using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;

namespace MixedAtmospheres.Oni
{
    // Player settings (docs/settings.md). Engine-free: the standalone tests
    // compile this file with ModSettingsJson.cs and ModSettingsStore.cs.
    //
    // Colony settings are impactful: a new colony records them (the solver's
    // in its own physical image, breathing in MACOLP03 section 3) and a
    // loaded colony starts with its recorded values, which the player can
    // change in that colony (ColonyChange). Preferences are execution,
    // controls and display; they apply at once. The supported solver and
    // mixed pipes are always enabled; their saved settings can be adjusted.
    internal enum SettingScope { Colony, Preference }
    internal enum SettingKind { Number, Toggle, Choice }

    internal sealed class SettingDefinition
    {
        internal string Key { get; }
        internal SettingScope Scope { get; }
        internal SettingKind Kind { get; }
        internal string Group { get; }
        internal string Label { get; }
        internal string Description { get; }
        internal object Default { get; }
        internal double Minimum { get; }
        internal double Maximum { get; }
        internal bool Integer { get; }
        // Number steps the screen offers (any value within the range is valid in a file).
        internal double[] Steps { get; }
        // Choice ids (strings) and their labels.
        internal string[] Choices { get; }
        internal string[] ChoiceLabels { get; }
        internal string Unit { get; }
        // Values the profile was measured with; anything else is "experimental".
        private readonly Func<object, bool>? tested;

        private SettingDefinition(string key, SettingScope scope, SettingKind kind, string group, string label, string description, object value,
            double minimum, double maximum, bool integer, double[]? steps, string[]? choices, string[]? labels, string unit, Func<object, bool>? tested)
        {
            Key = key; Scope = scope; Kind = kind; Group = group; Label = label; Description = description; Default = value;
            Minimum = minimum; Maximum = maximum; Integer = integer; Steps = steps ?? Array.Empty<double>();
            Choices = choices ?? Array.Empty<string>(); ChoiceLabels = labels ?? Choices; Unit = unit; this.tested = tested;
        }
        internal static SettingDefinition Number(string key, SettingScope scope, string group, string label, string description, double value,
            double minimum, double maximum, double[] steps, string unit = "", bool integer = false, Func<double, bool>? tested = null) =>
            new SettingDefinition(key, scope, SettingKind.Number, group, label, description, value, minimum, maximum, integer, steps, null, null, unit,
                tested == null ? null : (Func<object, bool>)(v => tested((double)v)));
        internal static SettingDefinition Toggle(string key, SettingScope scope, string group, string label, string description, bool value,
            Func<bool, bool>? tested = null) =>
            new SettingDefinition(key, scope, SettingKind.Toggle, group, label, description, value, 0, 1, true, null, null, null, "",
                tested == null ? null : (Func<object, bool>)(v => tested((bool)v)));
        internal static SettingDefinition Choice(string key, SettingScope scope, string group, string label, string description, string value,
            string[] choices, string[] labels) =>
            new SettingDefinition(key, scope, SettingKind.Choice, group, label, description, value, 0, 0, false, null, choices, labels, "", null);

        internal bool Advanced => Group == SettingCatalog.Solver || Group == SettingCatalog.Performance ||
            Group == SettingCatalog.Breathing && Key != SettingCatalog.Co2Limits ||
            Key == "panel.showBoundary" || Key == "keys.toggleBoundary";
        internal bool IsExperimental(object value) => tested != null && !tested(value);
        // Controls of a bounded development region (sealed domains, display
        // fixtures, validation arenas). In a colony the owner simulates the
        // whole asteroid: the outline never shows and finding "the" fluid only
        // jumps the camera, so the window lists them only in development
        // sessions. Saved values stay valid either way.
        internal bool DevelopmentOnly => Key == "panel.showBoundary" || Key == "keys.findFluid" || Key == "keys.toggleBoundary";

        // A file value converted to this setting's type, or an error.
        internal object Accept(object? value)
        {
            switch (Kind)
            {
                case SettingKind.Toggle:
                    if (value is bool b) return b;
                    throw new FormatException(Label + " must be true or false.");
                case SettingKind.Choice:
                    if (value is string s && Array.IndexOf(Choices, s) >= 0) return s;
                    throw new FormatException(Label + " must be one of " + string.Join(", ", Choices) + ".");
                default:
                    if (!(value is double d) || double.IsNaN(d) || double.IsInfinity(d)) throw new FormatException(Label + " must be a number.");
                    if (Integer && d != Math.Floor(d)) throw new FormatException(Label + " must be a whole number.");
                    if (d < Minimum || d > Maximum)
                        throw new FormatException(Label + " " + ModSettingsText.Number(d) + " is outside " + ModSettingsText.Number(Minimum) + "–" + ModSettingsText.Number(Maximum) + ".");
                    return d;
            }
        }
    }

    internal static class ModSettingsText
    {
        internal static string Number(double value) => value.ToString(value != 0 && (Math.Abs(value) < 1e-3 || Math.Abs(value) >= 1e6) ? "0.###e0" : "0.####", CultureInfo.InvariantCulture);

        // The config has always stored a fraction. The UI edits a percentage.
        internal static bool TryGasThreshold(string text, out double fraction)
        {
            fraction = 0;
            text = text.Trim();
            if (text.EndsWith("%", StringComparison.Ordinal)) text = text.Substring(0, text.Length - 1);
            if (!double.TryParse(text.Replace(',', '.'), NumberStyles.Float, CultureInfo.InvariantCulture, out var percent)
                || !(percent >= 0 && percent <= 100)) return false;
            fraction = percent / 100;
            return percent == 0 || fraction > 0;
        }
        internal static string GasPercent(double fraction) => (fraction * 100).ToString("G15", CultureInfo.InvariantCulture);
    }

    // Every supported setting (docs/settings.md lists the same table).
    internal static class SettingCatalog
    {
        internal const string Solver = "Solver", Simulation = "Region simulation", Breathing = "Breathing", PhaseChange = "Boiling and condensation", GasSources = "Gas sources", Performance = "Performance", Display = "Display", Panel = "Status panel", Keys = "Keyboard shortcuts";
        internal const string GasDisplay = "Gas display", GasLayout = "display.gasLayout", MaxGases = "display.maxGases", TraceMoleFraction = "display.traceMoleFraction";
        internal const string RegionActivity = "simulation.regionActivity", SourceEnergy = "gases.sourceEnergy";
        // ma_oni_colony_set_source_energy's modes, by choice.
        internal const string FluidUpdateRate = "solver.fluidUpdateRate";
        internal static readonly string[] FluidUpdateChoices = { "normal", "quarter", "eighth", "sixteenth" };
        internal static readonly uint[] FluidUpdateStrides = { 0, 4, 8, 16 };
        internal static readonly string[] SourceEnergyChoices = { "internal", "enthalpy", "compensated" };
        internal const string Co2Limits = "breathing.co2Limits", EvaporationBelowBoiling = "liquids.evaporationBelowBoiling";
        internal const string ToxicLimit = "breathing.maximumToxicFraction";
        private static double[] Decades(int from, int to) { var r = new List<double>(); for (var e = from; e <= to; ++e) r.Add(double.Parse("1e" + e.ToString(CultureInfo.InvariantCulture), CultureInfo.InvariantCulture)); return r.ToArray(); }
        internal static readonly string[] KeyChoices = { "None", "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12" };

        internal const string Sublimation = "Debris sublimation", Containers = "Container capacity";
        internal const string KeepDebris = "storage.keepLooseDebris", KeepStored = "storage.keepStoredItems";
        internal const string CapacityPrefix = "storage.capacity.";
        private static readonly (string Id, string Name)[] ContainerTypes = {
            ("StorageLocker", "Storage bin"), ("StorageLockerSmart", "Smart storage bin"),
            ("StorageTile", "Storage tile"), ("ObjectDispenser", "Automatic dispenser"),
            ("RationBox", "Ration box"), ("Refrigerator", "Refrigerator"),
            ("GasReservoir", "Gas reservoir"), ("LiquidReservoir", "Liquid reservoir"),
            ("SolidConduitInbox", "Conveyor loader"), ("SolidConduitOutbox", "Conveyor receptacle"),
            ("CargoBay", "Solid cargo bay (base game)"), ("GasCargoBay", "Gas cargo bay (base game)"),
            ("LiquidCargoBay", "Liquid cargo bay (base game)"), ("CargoBayCluster", "Solid cargo bay"),
            ("GasCargoBayCluster", "Gas cargo canister"), ("LiquidCargoBayCluster", "Liquid cargo tank"),
            ("SolidCargoBaySmall", "Small solid cargo bay"), ("GasCargoBaySmall", "Small gas cargo canister"),
            ("LiquidCargoBaySmall", "Small liquid cargo tank")
        };

        internal static readonly IReadOnlyList<SettingDefinition> All = new[]
        {
            SettingDefinition.Toggle(KeepDebris, SettingScope.Preference, Sublimation, "Stop loose debris sublimation",
                "Loose items keep their mass. Oxylite on the ground still emits oxygen.", false),
            SettingDefinition.Toggle(KeepStored, SettingScope.Preference, Sublimation, "Stop sublimation in storage",
                "Stored items, including oxylite, keep their mass until removed.", false),
            // Profile-5 solver tunables, saved in the colony's physical image.
            SettingDefinition.Number("solver.stepsPerFrame", SettingScope.Colony, Solver, "Solver steps per game tick",
                "How many solver steps cover each 0.2 s game tick. 2 or 4 resolve fast flow more finely and cost about 2 or 4 times the solver time.",
                1, 1, 4, new double[] { 1, 2, 4 }, "", true, v => v == 1),
            SettingDefinition.Number("solver.pressureTolerance", SettingScope.Colony, Solver, "Pressure solve tolerance",
                "Relative accuracy of each pressure solve. Looser is faster but lets pressures settle less exactly; tighter needs more iterations. 1e-8 was the default before 1.13.2.",
                1e-6, 1e-12, 1e-4, Decades(-12, -4), "", false, v => v == 1e-6 || v == 1e-8),
            SettingDefinition.Number("solver.pressureIterationCap", SettingScope.Colony, Solver, "Pressure iteration cap",
                "Most iterations one pressure solve may take. A converged solve stops early, so a higher cap changes no result; reaching the cap stops the simulation. Lower caps are never faster and are not offered.",
                400, 400, 65536, new double[] { 400, 800, 1600, 3200, 6400, 12800 }, "", true),
            SettingDefinition.Number("solver.heatIterationCap", SettingScope.Colony, Solver, "Heat iteration cap",
                "Most iterations one heat solve may take; as for the pressure cap, higher only adds room.",
                800, 800, 65536, new double[] { 800, 1600, 3200, 6400, 12800, 25600 }, "", true),
            SettingDefinition.Choice(FluidUpdateRate, SettingScope.Colony, Simulation, "Fluid update rate",
                "Slows tile fluid movement, fluid-to-fluid heat transfer and phase change. Duplicants, pumps and machines keep their normal clocks.",
                "normal", FluidUpdateChoices, new[] { "Every tick", "1 in 4 ticks", "1 in 8 ticks", "1 in 16 ticks" }),
            SettingDefinition.Number("solver.flowParts", SettingScope.Colony, Solver, "Flow parts per step",
                "Transport sub-steps inside each solver step. More follow fast flow more closely and cost more. 2 was the default before 1.13.2.",
                1, 1, 8, new double[] { 1, 2, 3, 4, 6, 8 }, "", true, v => v == 1 || v == 2),
            SettingDefinition.Number("solver.gasHeatMixing", SettingScope.Colony, Solver, "Gas heat mixing",
                "How strongly moving gas mixes its temperature (energy is conserved). 8 is the measured choice; 0 mixes only by conduction.",
                8, 0, 32, new double[] { 0, 1, 2, 4, 8, 16, 32 }, "", false, v => v == 8),
            SettingDefinition.Number("solver.liquidStiffness", SettingScope.Colony, Solver, "Liquid stiffness",
                "Liquid pressure rise per volume squeezed, as a fraction of the catalogue bulk modulus. Higher makes sealed liquids stiffer.",
                .04, .01, 1, new double[] { .01, .02, .04, .1, .2, .5, 1 }, "× bulk modulus", false, v => v == .04),
            SettingDefinition.Toggle("solver.sharpenLiquidInterfaces", SettingScope.Colony, Solver, "Sharpen liquid surfaces",
                "Keeps liquid surfaces and liquid layers crisp instead of smearing over neighbouring cells.", true, v => v),
            SettingDefinition.Number("solver.interfaceDetail", SettingScope.Colony, Solver, "Thinnest sharpened film",
                "Liquid films thinner than this fraction of a cell are left unsharpened.",
                0, 0, .5, new double[] { 0, .01, .05, .1, .25, .5 }, "of a cell", false, v => v == 0),
            SettingDefinition.Number("solver.phaseRelaxationSeconds", SettingScope.Colony, Solver, "Boiling/condensation time",
                "Time constant with which a liquid and its vapour approach saturation: shorter boils and condenses faster.",
                1, .1, 10, new double[] { .1, .25, .5, 1, 2, 5, 10 }, "s", false, v => v == 1),
            SettingDefinition.Number("solver.traceThresholdKg", SettingScope.Colony, Solver, "Trace removal threshold",
                "A constituent below this mass in a cell leaves through the booked trace sink. 1 mg keeps thin films from boiling into near-vacuum tick after tick; 1e-11 kg, the smallest tested value, was the default before 1.13.2.",
                1e-6, 1e-11, 1e-6, Decades(-11, -6), "kg", false, v => v == 1e-6 || v == 1e-11),
            SettingDefinition.Choice(RegionActivity, SettingScope.Colony, Simulation, "Region simulation",
                "Activity tiers keep regions around actors active, update disturbed remote regions each second, and pause pristine regions. Always simulate updates every fluid region each game tick. Saved with each colony; a change in a colony applies from its next frame without catching up paused time.",
                "tiers", new[] { "tiers", "always" }, new[] { "Activity tiers", "Always simulate" }),
            // Gameplay, saved in the colony's physical image: boil-only phase
            // change by default (user decision 2026-10-28).
            SettingDefinition.Toggle(EvaporationBelowBoiling, SettingScope.Colony, PhaseChange, "Evaporation below boiling",
                "Off (default): liquids turn to vapour only by boiling, and vapour below its boiling point condenses back to liquid, as in ONI. The boiling point depends on the surrounding gas pressure: water boils at 100 °C at normal pressure, lower in thin air and even in vacuum. Air holds no humidity. " +
                "On: liquids also evaporate slowly into drier air below boiling, and air keeps realistic humidity. Turning it off in a running colony condenses the air's humidity at once and warms those rooms, about 10 °C for each 1% of steam. " +
                "Saved with each colony; a change in a colony applies from its next frame.", false),
            // Gameplay, saved in the colony settings record (MACOLP03 section 3).
            SettingDefinition.Choice(SourceEnergy, SettingScope.Colony, GasSources, "Gas source energy",
                "How gas from machines, vents, pumps and duplicants carries energy. Compensated (default): no cold spot where gas comes out and no warm spot where it is drawn in; " +
                "room temperatures change as in ONI. Real physics: gas also carries the work of pushing it in or drawing it out, so filling a sealed room heats it and emptying one cools it. " +
                "Internal energy: room temperatures change as in ONI, but strong sources leave cold spots and pumps warm spots. Saved with each colony; a change in a colony applies from its next frame.",
                "compensated", new[] { "compensated", "enthalpy", "internal" }, new[] { "Compensated", "Real physics", "Internal energy" }),
            // Gameplay: CO2 toxicity is optional; oxygen requirements always apply.
            SettingDefinition.Toggle(Co2Limits, SettingScope.Colony, Breathing, "CO₂ breathing limits",
                "Off (default): carbon dioxide does not block breathing while enough oxygen remains. On: apply the CO₂ thresholds in Advanced. CO₂ still mixes, moves and carries heat.", false),
            SettingDefinition.Number("breathing.minimumOxygenFraction", SettingScope.Colony, Breathing, "Minimum oxygen share",
                "A duplicant can breathe a cell whose gas is at least this share oxygen by moles (polluted oxygen counts).",
                .15, .05, .25, new double[] { .05, .08, .1, .12, .15, .18, .2, .25 }),
            SettingDefinition.Number("breathing.minimumOxygenPressurePa", SettingScope.Colony, Breathing, "Minimum oxygen partial pressure",
                "…and at least this oxygen partial pressure.",
                15000, 1000, 50000, new double[] { 1000, 5000, 8000, 10000, 12000, 15000, 18000, 21000, 30000, 50000 }, "Pa"),
            SettingDefinition.Number(ToxicLimit, SettingScope.Colony, Breathing, "Maximum toxic gas share",
                "Air in which chlorine, sour gas and nuclear fallout together reach this share by moles cannot be breathed (100%: no limit).",
                .05, 0, 1, new double[] { 0, .01, .02, .05, .1, .2, .5, 1 }),
            SettingDefinition.Number("breathing.maximumCo2Fraction", SettingScope.Colony, Breathing, "Maximum carbon dioxide share",
                "Applied only when Gameplay → CO₂ breathing limits is On: maximum share by moles (0: any carbon dioxide fails).",
                .04, 0, .1, new double[] { 0, .001, .003, .005, .01, .02, .04, .05, .1 }),
            SettingDefinition.Number("breathing.maximumCo2PressurePa", SettingScope.Colony, Breathing, "Maximum carbon dioxide partial pressure",
                "Applied only when Gameplay → CO₂ breathing limits is On: maximum carbon dioxide partial pressure.",
                5000, 0, 10000, new double[] { 0, 100, 300, 500, 1000, 2000, 2500, 5000, 10000 }, "Pa"),
            SettingDefinition.Number("breathing.maximumOxygenFraction", SettingScope.Colony, Breathing, "Maximum oxygen share",
                "Cells above this oxygen share cannot be breathed (100%: no upper limit). Generated oxygen is pure; lowering this can make starting air unbreathable.",
                1, .3, 1, new double[] { .3, .35, .5, .75, 1 }),
            // Preferences: apply at once, everywhere.
            SettingDefinition.Number("performance.workerThreads", SettingScope.Preference, Performance, "Solver workers",
                "Physical cores (default) uses one worker per physical CPU core. Choose a number to use fewer workers or include SMT threads. More workers can be slower. Changes apply to the current colony and are not saved in the colony.",
                0, 0, 256, Enumerable.Range(0, 257).Select(n => (double)n).ToArray(), "", true),
            SettingDefinition.Toggle("performance.logFrameTiming", SettingScope.Preference, Performance, "Log frame timing",
                "Write a frame-time summary to Player.log every 15 seconds: Unity frame percentiles, time spent in this mod, time blocked on the solver, garbage collections and allocation. Turn it on when investigating stutter; off by default.", false),
            SettingDefinition.Toggle("performance.frameTimingFix", SettingScope.Preference, Performance, "Frame timing fix",
                "Some displays (very high or variable refresh rates, such as G-SYNC, with V-Sync on) make the game engine report frames shorter than they really are, so the colony runs slower than its speed setting and motion stutters. When this is on and the mod measures that, it turns V-Sync off and caps the frame rate at the display's refresh rate. Turn it off to keep V-Sync as the game set it.", true),
            SettingDefinition.Choice("display.readingPrecision", SettingScope.Preference, Display, "Reading precision",
                "How the hover card and status panel print readings: 4 to 1 significant figures, or Exact (every digit and both units). The values are the same.",
                "friendly", new[] { "friendly", "sig3", "sig2", "sig1", "exact" },
                new[] { "4 significant figures", "3 significant figures", "2 significant figures", "1 significant figure", "Exact" }),
            SettingDefinition.Number("display.patternContrast", SettingScope.Preference, Display, "Mixture pattern contrast",
                "Contrast of the pattern that shows mixed gases on the map (0: off).",
                .04, 0, .15, new double[] { 0, .02, .04, .08, .12 }),
            SettingDefinition.Choice(GasLayout, SettingScope.Preference, GasDisplay, "Gas layout",
                "Choose how to read a mixed tile under the cursor or in the selected tile details.",
                "C", new[] { "A", "B", "C" }, new[] { "A  Bold names", "B  Aligned columns", "C  Color key" }),
            SettingDefinition.Number(MaxGases, SettingScope.Preference, GasDisplay, "Maximum gases to display",
                "List the most abundant gases first. Enter 0 for no limit.",
                0, 0, int.MaxValue, new double[] { 0, 1, 2, 3, 4, 5, 6, 8, 10, 12, 16 }, integer: true),
            SettingDefinition.Number(TraceMoleFraction, SettingScope.Preference, GasDisplay, "Trace threshold",
                "Gases below this mole percentage are marked as traces in tile details and hidden on hover and in the panel. Enter 0 to show all shares.",
                .001, 0, 1, new double[] { 0, .0001, .001, .005, .01, .02, .05, .1, .25, .5, 1 }),
            SettingDefinition.Toggle("display.showBreathingPassed", SettingScope.Preference, Display, "Show “Breathing checks passed”",
                "Add a “Breathing checks passed” line to the hover card when a cell passes every breathing check. Failed checks are always shown.", false),
            SettingDefinition.Toggle("panel.visible", SettingScope.Preference, Panel, "Show status panel",
                "Show the Mixed Atmospheres panel in a colony. Its × button hides it; the Atmospheres button beside Vitals at the top of the screen shows or hides it.", true),
            SettingDefinition.Toggle("panel.expanded", SettingScope.Preference, Panel, "Show panel details",
                "Show the status panel's readings below its title bar (its – / + button and the details shortcut toggle them).", true),
            SettingDefinition.Toggle("panel.showBoundary", SettingScope.Preference, Panel, "Outline development regions",
                "Outline a bounded development region on the map (the boundary shortcut toggles it).", true),
            SettingDefinition.Choice("keys.cycleOverlay", SettingScope.Preference, Keys, "Cycle mixture overlays", "Shift or Ctrl plus this key.", "F5", KeyChoices, KeyChoices),
            SettingDefinition.Choice("keys.toggleDetails", SettingScope.Preference, Keys, "Status panel details", "Shift or Ctrl plus this key.", "F8", KeyChoices, KeyChoices),
            SettingDefinition.Choice("keys.findFluid", SettingScope.Preference, Keys, "Find simulated fluid", "Shift or Ctrl plus this key.", "F9", KeyChoices, KeyChoices),
            SettingDefinition.Choice("keys.toggleBoundary", SettingScope.Preference, Keys, "Region outline", "Shift or Ctrl plus this key.", "F10", KeyChoices, KeyChoices),
            SettingDefinition.Choice("keys.openSettings", SettingScope.Preference, Keys, "Open settings", "Shift or Ctrl plus this key.", "None", KeyChoices, KeyChoices),
        }.Concat(ContainerTypes.Select(type => SettingDefinition.Number(CapacityPrefix + type.Id, SettingScope.Preference,
            Containers, type.Name, "", 1, 1, 100, new double[] { 1, 1.5, 2, 3, 5, 10, 20, 50, 100 }, "×"))).ToArray();
        private static readonly Dictionary<string, SettingDefinition> byKey = All.ToDictionary(d => d.Key, StringComparer.Ordinal);
        internal static SettingDefinition Get(string key) => byKey.TryGetValue(key, out var d) ? d : throw new KeyNotFoundException("Unknown setting " + key + ".");
        internal static bool TryGet(string key, out SettingDefinition definition) => byKey.TryGetValue(key, out definition!);
    }

    // One complete set of values. Missing keys read as their default.
    internal sealed class SettingValues : IEquatable<SettingValues>
    {
        private readonly SortedDictionary<string, object> values = new SortedDictionary<string, object>(StringComparer.Ordinal);
        internal static SettingValues Defaults()
        {
            var result = new SettingValues();
            foreach (var d in SettingCatalog.All) result.values[d.Key] = d.Default;
            return result;
        }
        internal SettingValues Copy() { var c = new SettingValues(); foreach (var p in values) c.values[p.Key] = p.Value; return c; }
        internal object this[string key] => values[SettingCatalog.Get(key).Key];
        internal double Number(string key) => (double)this[key];
        internal bool Toggle(string key) => (bool)this[key];
        internal string Choice(string key) => (string)this[key];
        internal SettingValues With(string key, object? value)
        {
            var c = Copy(); c.values[key] = SettingCatalog.Get(key).Accept(value); return c;
        }
        // This set with one scope replaced from another set.
        internal SettingValues WithScope(SettingScope scope, SettingValues from)
        {
            var c = Copy();
            foreach (var d in SettingCatalog.All) if (d.Scope == scope) c.values[d.Key] = from.values[d.Key];
            return c;
        }
        internal SettingValues WithGroup(string group, SettingValues from)
        {
            var c = Copy();
            foreach (var d in SettingCatalog.All) if (d.Group == group) c.values[d.Key] = from.values[d.Key];
            return c;
        }
        internal bool ScopeEquals(SettingScope scope, SettingValues other) =>
            SettingCatalog.All.Where(d => d.Scope == scope).All(d => Same(values[d.Key], other.values[d.Key]));
        internal bool IsDefault(SettingScope scope) => ScopeEquals(scope, Defaults());
        internal IEnumerable<SettingDefinition> Experimental(SettingScope scope) =>
            SettingCatalog.All.Where(d => d.Scope == scope && d.IsExperimental(values[d.Key]));
        private static bool Same(object a, object b) => a is double x && b is double y ? BitConverter.DoubleToInt64Bits(x) == BitConverter.DoubleToInt64Bits(y) : a.Equals(b);
        public bool Equals(SettingValues? other) => other != null && ScopeEquals(SettingScope.Colony, other) && ScopeEquals(SettingScope.Preference, other);
        public override bool Equals(object? other) => Equals(other as SettingValues);
        public override int GetHashCode() => values.Count;

        // The members of one scope for a file (only that scope's keys).
        internal IEnumerable<KeyValuePair<string, object?>> Members(SettingScope scope) =>
            SettingCatalog.All.Where(d => d.Scope == scope).Select(d => new KeyValuePair<string, object?>(d.Key, values[d.Key]));

        // Reads one scope's object. Unknown keys are reported (and ignored);
        // a known key with an invalid value rejects the whole object.
        internal static SettingValues Read(SettingValues basis, SettingScope scope, object? section, List<string> warnings)
        {
            if (section == null) return basis.Copy();
            if (!(section is Dictionary<string, object?> members)) throw new FormatException("\"" + scope + "\" must be an object.");
            var result = basis.Copy();
            foreach (var member in members)
            {
                if (!SettingCatalog.TryGet(member.Key, out var definition) || definition.Scope != scope)
                { warnings.Add("Ignored unknown setting \"" + member.Key + "\"."); continue; }
                result.values[member.Key] = definition.Accept(member.Value);
            }
            return result;
        }

        // Profile-6 options for the native owner (oni_colony.h MAOniColonyOptions).
        internal NativeColonyOptions ToNative() => new NativeColonyOptions
        {
            Size = NativeColonyOptions.Bytes, Version = NativeColonyOptions.CurrentVersion,
            PressureMaximumIterations = (uint)Number("solver.pressureIterationCap"), HeatMaximumIterations = (uint)Number("solver.heatIterationCap"),
            FluidTickStride = SettingCatalog.FluidUpdateStrides[Array.IndexOf(SettingCatalog.FluidUpdateChoices, Choice(SettingCatalog.FluidUpdateRate))],
            FlowParts = (uint)Number("solver.flowParts"), SharpenLiquidInterfaces = Toggle("solver.sharpenLiquidInterfaces") ? 1U : 0U,
            MaximumTimestepSeconds = Number("solver.stepsPerFrame") switch { 1 => .2f, 2 => .1f, 4 => .05f,
                _ => throw new FormatException("Solver steps per game tick must be 1, 2 or 4.") },
            TraceSinkThresholdKg = Number("solver.traceThresholdKg"), LiquidStiffnessRatio = Number("solver.liquidStiffness"),
            PressureRelativeTolerance = Number("solver.pressureTolerance"), GasHeatMixing = Number("solver.gasHeatMixing"),
            InterfaceDetailFraction = Number("solver.interfaceDetail"), PhaseRelaxationSeconds = Number("solver.phaseRelaxationSeconds"),
            EvaporationBelowBoiling = Toggle(SettingCatalog.EvaporationBelowBoiling) ? 1U : 0U
        };
        // The solver settings a running colony reports, with this set's other values.
        internal SettingValues WithNative(NativeColonyOptions o)
        {
            if (o.Size != NativeColonyOptions.Bytes || o.Version != NativeColonyOptions.CurrentVersion || o.EvaporationBelowBoiling > 1)
                throw new FormatException("Unknown native colony options.");
            var steps = o.MaximumTimestepSeconds == (double).2f ? 1 : o.MaximumTimestepSeconds == (double).1f ? 2 : o.MaximumTimestepSeconds == (double).05f ? 4 : 0;
            var c = Copy();
            var rate = Array.IndexOf(SettingCatalog.FluidUpdateStrides, o.FluidTickStride);
            if (rate < 0) throw new FormatException("Unknown native fluid update rate.");
            c.values[SettingCatalog.FluidUpdateRate] = SettingCatalog.FluidUpdateChoices[rate];
            // A loaded colony reports what it saved, even outside today's ranges.
            c.values["solver.stepsPerFrame"] = (double)steps; c.values["solver.pressureIterationCap"] = (double)o.PressureMaximumIterations;
            c.values["solver.heatIterationCap"] = (double)o.HeatMaximumIterations; c.values["solver.flowParts"] = (double)o.FlowParts;
            c.values["solver.sharpenLiquidInterfaces"] = o.SharpenLiquidInterfaces != 0; c.values["solver.traceThresholdKg"] = o.TraceSinkThresholdKg;
            c.values["solver.liquidStiffness"] = o.LiquidStiffnessRatio; c.values["solver.pressureTolerance"] = o.PressureRelativeTolerance;
            c.values["solver.gasHeatMixing"] = o.GasHeatMixing; c.values["solver.interfaceDetail"] = o.InterfaceDetailFraction;
            c.values["solver.phaseRelaxationSeconds"] = o.PhaseRelaxationSeconds;
            c.values[SettingCatalog.EvaporationBelowBoiling] = o.EvaporationBelowBoiling != 0;
            return c;
        }
        internal static string Describe(object value) => value switch
        {
            bool b => b ? "on" : "off", double d => ModSettingsText.Number(d), _ => value.ToString() ?? ""
        };
    }

    // MAOniColonyOptions (native/include/mixed_atmospheres/oni_colony.h), version 3, 88 bytes.
    [StructLayout(LayoutKind.Sequential)]
    internal struct NativeColonyOptions
    {
        internal const uint Bytes = 88, CurrentVersion = 3;
        public uint Size, Version, PressureMaximumIterations, HeatMaximumIterations, FlowParts, SharpenLiquidInterfaces;
        public double MaximumTimestepSeconds, TraceSinkThresholdKg, LiquidStiffnessRatio, PressureRelativeTolerance, GasHeatMixing,
            InterfaceDetailFraction, PhaseRelaxationSeconds;
        // 0: boil-only phase change (default); 1: evaporation below boiling.
        public uint EvaporationBelowBoiling, FluidTickStride;
        internal static void CheckLayout()
        {
            if (Marshal.SizeOf<NativeColonyOptions>() != Bytes || Marshal.OffsetOf<NativeColonyOptions>(nameof(MaximumTimestepSeconds)).ToInt32() != 24 ||
                Marshal.OffsetOf<NativeColonyOptions>(nameof(PhaseRelaxationSeconds)).ToInt32() != 72 ||
                Marshal.OffsetOf<NativeColonyOptions>(nameof(EvaporationBelowBoiling)).ToInt32() != 80 ||
                Marshal.OffsetOf<NativeColonyOptions>(nameof(FluidTickStride)).ToInt32() != 84)
                throw new InvalidOperationException("Colony options layout differs from the native library.");
        }
    }

    internal sealed class SettingsPreset
    {
        internal string Id { get; }
        internal string Name { get; }
        internal string Description { get; }
        internal bool BuiltIn { get; }
        internal SettingValues Values { get; }
        // A built-in preset sets colony settings only; a saved preset also
        // carries the preferences it was saved with.
        internal bool HasPreferences { get; }
        // Colony settings the preset leaves as the player set them.
        internal IReadOnlyCollection<string> Kept { get; }
        internal SettingsPreset(string id, string name, string description, bool builtIn, SettingValues values, bool hasPreferences,
            IReadOnlyCollection<string>? kept = null)
        { Id = id; Name = name; Description = description; BuiltIn = builtIn; Values = values; HasPreferences = hasPreferences; Kept = kept ?? Array.Empty<string>(); }
        internal bool Experimental => Values.Experimental(SettingScope.Colony).Any();
        internal SettingValues ApplyTo(SettingValues current)
        {
            var result = current.WithScope(SettingScope.Colony, Values);
            foreach (var key in Kept) result = result.With(key, current[key]);
            return HasPreferences ? result.WithScope(SettingScope.Preference, Values) : result;
        }
        // Whether these colony settings are this preset's (its kept settings any value).
        internal bool Matches(SettingValues values) => ApplyTo(values).ScopeEquals(SettingScope.Colony, values);
    }

    internal static class BuiltInPresets
    {
        internal const string DefaultId = "default", ExactId = "exact";
        // The three solver settings whose defaults 1.13.2 changed (user decision
        // 2026-11-23: the fast settings are the default), with the values every
        // earlier version started a colony with.
        internal static readonly (string key, double before, double now)[] FasterDefaults =
        {
            ("solver.pressureTolerance", 1e-8, 1e-6), ("solver.flowParts", 2, 1), ("solver.traceThresholdKg", 1e-11, 1e-6),
        };
        private static SettingsPreset Make(string id, string name, string description, params (string key, object value)[] changes) =>
            Keeping(id, name, description, Array.Empty<string>(), changes);
        private static SettingsPreset Keeping(string id, string name, string description, string[] kept, params (string key, object value)[] changes)
        {
            var values = SettingValues.Defaults();
            foreach (var (key, value) in changes) values = values.With(key, value);
            return new SettingsPreset(id, name, description, true, values, false, kept);
        }
        internal static readonly IReadOnlyList<SettingsPreset> All = new[]
        {
            Make(DefaultId, "Default (recommended)", "Exactly what a new colony gets without any settings: the measured solver at its faster settings (since 1.13.2), normal oxygen requirements, CO₂ breathing limits off and no evaporation below boiling."),
            Make("robust", "Robust", "Higher pressure and heat iteration caps. Identical results wherever Default completes; a difficult solve that would stop Default gets more room.",
                ("solver.pressureIterationCap", 1600.0), ("solver.heatIterationCap", 3200.0)),
            Make(ExactId, "Exact (the default before 1.13.2)", "Pressure tolerance 1e-8, two flow parts per step and trace removal from 1e-11 kg: pressures settle more exactly and thin traces are kept, for roughly half as much solver time again in a large colony.",
                ("solver.pressureTolerance", 1e-8), ("solver.flowParts", 2.0), ("solver.traceThresholdKg", 1e-11)),
            Make("precise", "Precise", "Two solver steps per game tick and a tighter pressure tolerance, with the Exact settings and the Robust caps. More than twice the solver time.",
                ("solver.stepsPerFrame", 2.0), ("solver.pressureTolerance", 1e-10), ("solver.flowParts", 2.0), ("solver.traceThresholdKg", 1e-11),
                ("solver.pressureIterationCap", 1600.0), ("solver.heatIterationCap", 3200.0)),
            // Relaxed only lowers the oxygen minimums: the CO2 switch stays as the player set it.
            Keeping("relaxed-breathing", "Relaxed breathing", "At least 10% and 10 kPa oxygen. CO₂ breathing limits stay as you set them.",
                new[] { SettingCatalog.Co2Limits },
                ("breathing.minimumOxygenFraction", .1), ("breathing.minimumOxygenPressurePa", 10000.0)),
            Make("strict-breathing", "Strict breathing", "At least 18% and 18 kPa oxygen. Enables CO₂ breathing limits: below 2% and 2.5 kPa carbon dioxide.",
                ("breathing.minimumOxygenFraction", .18), ("breathing.minimumOxygenPressurePa", 18000.0),
                (SettingCatalog.Co2Limits, true), ("breathing.maximumCo2Fraction", .02), ("breathing.maximumCo2PressurePa", 2500.0)),
        };
        internal static SettingsPreset Default => All[0];
        // "fast" was a preset until 1.13.2, whose Default took its place.
        internal static SettingsPreset? Find(string id) => string.Equals(id, "fast", StringComparison.OrdinalIgnoreCase) ? Default :
            All.FirstOrDefault(p => string.Equals(p.Id, id, StringComparison.OrdinalIgnoreCase));
        internal static bool IsBuiltInId(string id) => Find(id) != null;
    }

    // MACOLP03 section 3, version 6 (docs/settings.md): version 5 (version 4,
    // that is version 3 and the gas source energy, and the toxic gas limit)
    // and a mark that the colony was saved with 1.13.2's solver defaults in
    // force, so that a colony from an earlier version takes them once and a
    // colony whose player chose the earlier values keeps them. Always explicit for
    // new colonies: older builds must refuse the new behavior rather than
    // silently applying their former defaults. Version 3 and 4 records load
    // with the basis (the defaults) for what they lack; older records are
    // refused during R&D.
    internal static class ColonySettingsRecord
    {
        internal const uint Tag = 3, Version = 6, OldestVersion = 3, FasterDefaultsVersion = 6;
        // Numbers after the thresholds: the CO2 switch (v3), the gas source
        // energy (v4), the toxic gas limit (v5), the solver defaults' mark (v6, always 1).
        private static int Count(uint version) => version >= OldestVersion && version <= Version ? Keys.Length + (int)(version - OldestVersion) + 1 : -1;
        internal static readonly string[] Keys =
        {
            "breathing.minimumOxygenFraction", "breathing.minimumOxygenPressurePa", "breathing.maximumCo2Fraction",
            "breathing.maximumCo2PressurePa", "breathing.maximumOxygenFraction"
        };
        internal static byte[] Encode(SettingValues values)
        {
            var bytes = new byte[8 + 8 * Count(Version)];
            BinaryPrimitives.WriteUInt32LittleEndian(bytes, Version);
            BinaryPrimitives.WriteUInt32LittleEndian(bytes.AsSpan(4), (uint)Count(Version));
            for (var k = 0; k < Keys.Length; ++k)
                BinaryPrimitives.WriteInt64LittleEndian(bytes.AsSpan(8 + 8 * k), BitConverter.DoubleToInt64Bits(values.Number(Keys[k])));
            BinaryPrimitives.WriteInt64LittleEndian(bytes.AsSpan(8 + 8 * Keys.Length), BitConverter.DoubleToInt64Bits(values.Toggle(SettingCatalog.Co2Limits) ? 1.0 : 0.0));
            BinaryPrimitives.WriteInt64LittleEndian(bytes.AsSpan(16 + 8 * Keys.Length), BitConverter.DoubleToInt64Bits(SourceEnergyMode(values)));
            BinaryPrimitives.WriteInt64LittleEndian(bytes.AsSpan(24 + 8 * Keys.Length), BitConverter.DoubleToInt64Bits(values.Number(SettingCatalog.ToxicLimit)));
            BinaryPrimitives.WriteInt64LittleEndian(bytes.AsSpan(32 + 8 * Keys.Length), BitConverter.DoubleToInt64Bits(1.0));
            return bytes;
        }
        // ma_oni_colony_set_source_energy's mode of a setting set.
        internal static uint SourceEnergyMode(SettingValues values)
        {
            var mode = Array.IndexOf(SettingCatalog.SourceEnergyChoices, values.Choice(SettingCatalog.SourceEnergy));
            return mode >= 0 ? (uint)mode : throw new FormatException("Unknown gas source energy " + values.Choice(SettingCatalog.SourceEnergy) + ".");
        }
        internal static SettingValues WithSourceEnergyMode(SettingValues values, uint mode) =>
            mode < SettingCatalog.SourceEnergyChoices.Length ? values.With(SettingCatalog.SourceEnergy, SettingCatalog.SourceEnergyChoices[mode]) :
                throw new FormatException("Unknown native gas source energy " + mode + ".");
        // A record's version (Decode refuses what it does not support).
        internal static uint VersionOf(ReadOnlySpan<byte> bytes) =>
            bytes.Length < 8 ? throw new InvalidDataException("Truncated colony settings record.") : BinaryPrimitives.ReadUInt32LittleEndian(bytes);
        // Whether a colony's solver settings are still the ones every version
        // before 1.13.2 gave it (its Default, or its Fast preset, which only
        // loosened the pressure tolerance), and those settings with 1.13.2's
        // defaults in their place.
        internal static bool HoldsEarlierDefaults(SettingValues colony) =>
            (colony.Number("solver.pressureTolerance") == 1e-8 || colony.Number("solver.pressureTolerance") == 1e-6) &&
            colony.Number("solver.flowParts") == 2 && colony.Number("solver.traceThresholdKg") == 1e-11;
        internal static SettingValues WithFasterDefaults(SettingValues colony)
        {
            foreach (var (key, _, now) in BuiltInPresets.FasterDefaults) colony = colony.With(key, now);
            return colony;
        }
        internal static SettingValues Decode(ReadOnlySpan<byte> bytes, SettingValues basis)
        {
            if (bytes.Length < 8) throw new InvalidDataException("Truncated colony settings record.");
            var version = BinaryPrimitives.ReadUInt32LittleEndian(bytes);
            var count = Count(version);
            if (count < 0)
                throw new NotSupportedException("Colony settings record version " + version + " is not supported by this R&D build. Start a new colony.");
            if (BinaryPrimitives.ReadUInt32LittleEndian(bytes.Slice(4)) != count || bytes.Length != 8 + 8 * count)
                throw new InvalidDataException("Invalid colony settings record.");
            var result = basis;
            for (var k = 0; k < Keys.Length; ++k)
            {
                var value = BitConverter.Int64BitsToDouble(BinaryPrimitives.ReadInt64LittleEndian(bytes.Slice(8 + 8 * k)));
                try { result = result.With(Keys[k], value); }
                catch (FormatException error) { throw new InvalidDataException("Invalid colony settings record: " + error.Message); }
            }
            var flag = BitConverter.Int64BitsToDouble(BinaryPrimitives.ReadInt64LittleEndian(bytes.Slice(8 + 8 * Keys.Length)));
            if (flag != 1 && flag != 0) throw new InvalidDataException("Invalid colony settings switch.");
            result = result.With(SettingCatalog.Co2Limits, flag == 1);
            if (version >= 4)
            {
                var mode = BitConverter.Int64BitsToDouble(BinaryPrimitives.ReadInt64LittleEndian(bytes.Slice(16 + 8 * Keys.Length)));
                if (mode != 0 && mode != 1 && mode != 2) throw new InvalidDataException("Invalid colony gas source energy.");
                result = WithSourceEnergyMode(result, (uint)mode);
            }
            if (version >= 5)
            {
                var toxic = BitConverter.Int64BitsToDouble(BinaryPrimitives.ReadInt64LittleEndian(bytes.Slice(24 + 8 * Keys.Length)));
                try { result = result.With(SettingCatalog.ToxicLimit, toxic); }
                catch (FormatException error) { throw new InvalidDataException("Invalid colony settings record: " + error.Message); }
            }
            if (version >= FasterDefaultsVersion &&
                BitConverter.Int64BitsToDouble(BinaryPrimitives.ReadInt64LittleEndian(bytes.Slice(32 + 8 * Keys.Length))) != 1)
                throw new InvalidDataException("Invalid colony solver defaults mark.");
            return result;
        }
    }

    // What a loaded colony lets the player change (docs/settings.md):
    // breathing always (managed rules, MACOLP03 section 3); solver tunables
    // and evaporation on game profiles 6-12 (the owner's options,
    // ma_oni_colony_change_options); region simulation on profiles 9-12 (its
    // activity policy, ma_oni_colony_set_activity_tiers).
    internal sealed class ColonyCapabilities
    {
        internal const string NotSimulated = "This colony is not simulated by Mixed Atmospheres.";
        internal static readonly ColonyCapabilities None = new ColonyCapabilities(false, NotSimulated, false, NotSimulated, false);
        internal bool Options { get; }
        internal string OptionsReason { get; }
        internal bool Activity { get; }
        internal string ActivityReason { get; }
        internal bool Breathing { get; }
        private ColonyCapabilities(bool options, string optionsReason, bool activity, string activityReason, bool breathing)
        { Options = options; OptionsReason = optionsReason; Activity = activity; ActivityReason = activityReason; Breathing = breathing; }
        // From the running owner's configuration flags (oni_colony.h) and
        // whether it reported its options (ma_oni_colony_copy_options).
        internal static ColonyCapabilities Of(bool gameKernel, bool surface, bool activity, bool optionsReported) =>
            new ColonyCapabilities(gameKernel && surface && optionsReported,
                !gameKernel ? "A development selector chose a solver without adjustable settings for this colony." :
                    "This colony's game profile predates adjustable solver settings.",
                gameKernel && surface && activity, "This colony's game profile (6–8) always simulates every region.", true);
        // Why a colony setting cannot change in this colony, or null.
        internal string? Lock(string key)
        {
            var d = SettingCatalog.Get(key);
            if (d.Scope != SettingScope.Colony) return null;
            if (d.Group == SettingCatalog.Breathing) return Breathing ? null : NotSimulated;
            if (key == SettingCatalog.RegionActivity) return Activity ? null : ActivityReason;
            if (key == SettingCatalog.FluidUpdateRate && !Activity)
                return Breathing ? "This colony predates adjustable fluid update rates." : NotSimulated;
            if (key == SettingCatalog.SourceEnergy) return Breathing ? null : NotSimulated;
            return Options ? null : OptionsReason;
        }
    }

    // One change to a loaded colony's settings: the colony keys that differ,
    // which parts of the owner take them, and a refusal if one is locked.
    internal sealed class ColonyChange
    {
        internal IReadOnlyList<string> Keys { get; }
        internal bool Options { get; }
        internal bool Activity { get; }
        internal bool SourceEnergy { get; }
        internal bool Breathing { get; }
        internal string? Refusal { get; }
        private ColonyChange(List<string> keys, string? refusal)
        {
            Keys = keys; Refusal = refusal;
            Options = keys.Any(k => SettingCatalog.Get(k).Group == SettingCatalog.Solver || k == SettingCatalog.EvaporationBelowBoiling || k == SettingCatalog.FluidUpdateRate);
            Activity = keys.Contains(SettingCatalog.RegionActivity);
            SourceEnergy = keys.Contains(SettingCatalog.SourceEnergy);
            Breathing = keys.Any(k => SettingCatalog.Get(k).Group == SettingCatalog.Breathing);
        }
        internal bool Empty => Keys.Count == 0;
        internal static ColonyChange Plan(SettingValues current, SettingValues next, ColonyCapabilities capabilities)
        {
            var keys = SettingCatalog.All.Where(d => d.Scope == SettingScope.Colony && !SameValue(current[d.Key], next[d.Key])).Select(d => d.Key).ToList();
            string? refusal = null;
            foreach (var key in keys)
                if (capabilities.Lock(key) is string reason) { refusal = SettingCatalog.Get(key).Label + ": " + reason; break; }
            return new ColonyChange(keys, refusal);
        }
        // "key old → new" for each changed key, for Player.log.
        internal string Describe(SettingValues from, SettingValues to) =>
            string.Join(", ", Keys.Select(k => k + " " + SettingValues.Describe(from[k]) + " → " + SettingValues.Describe(to[k])));
        private static bool SameValue(object a, object b) => a is double x && b is double y ? BitConverter.DoubleToInt64Bits(x) == BitConverter.DoubleToInt64Bits(y) : a.Equals(b);
    }
}
