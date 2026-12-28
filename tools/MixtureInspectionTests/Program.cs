using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.CompilerServices;
using System.Runtime.Loader;
using HarmonyLib;
using MixedAtmospheres.Core;
using MixedAtmospheres.Core.Interop;
using MixedAtmospheres.Oni;

internal static class Program
{
    private static int Main(string[] args)
    {
        if (args.Length != 1) throw new ArgumentException("Pass the licensed ONI installation path.");
        var managed = Path.Combine(Path.GetFullPath(args[0]), "OxygenNotIncluded_Data", "Managed");
        AssemblyLoadContext.Default.Resolving += (_, name) =>
        {
            var path = Path.Combine(managed, name.Name + ".dll");
            return File.Exists(path) ? AssemblyLoadContext.Default.LoadFromAssemblyPath(path) : null;
        };
        return Run();
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static int Run()
    {
        var tests = new (string name, System.Action test)[]
        {
            ("terminal hover injection preserves every vanilla instruction and building block", HoverContract),
            ("details injection runs before single vanilla Commit", DetailsContract),
            ("unknown IL contracts reject explicitly", RejectUnknownContracts),
            ("complete inspection retains trace mass and partial pressure", FullTrace),
            ("default color key and aligned columns keep all measurements", GasLayouts),
            ("gas count limit preserves shares, warnings and liquids", GasLimit),
            ("tile hover and selection emphasize only element names", TileNames),
            ("hover lists every non-trace gas without a top-N limit", HoverAllNonTrace),
            ("hover excludes traces while retaining their warnings and full details", CompactContaminant),
            ("hover uses the shared trace threshold including its exact boundary", HoverTraceBoundary),
            ("trace gas and liquid remain distinct from pure contents across all layouts", TracePurity),
            ("1536 mixtures preserve phase shares across 26 orders of magnitude", FractionInvariance),
            ("liquid mass shares exclude gas and agree across views", LiquidShares),
            ("liquid inspection does not invent gas partial pressure", LiquidRows),
            ("compressed liquid shows actual fluid pressure without calling it vacuum", ActualLiquidPressure),
            ("wet mixture keeps fluid pressure separate from gas partial pressures", WetMixturePressure),
            ("wet cells name their liquid, the phase filling most of the cell first", WetCellNames),
            ("a submerged cell reads as submerged in friendly hover and panel text", SubmergedCell),
            ("friendly readings round to 4, 3, 2 or 1 significant figures", SignificantFigures),
            ("pipe shares retain positive traces and avoid rounding impure packets to 100 percent", PipeSharePrecision),
            ("coincident pipe ports deduplicate by flow and cell while separate inventories remain", PipePacketIdentity),
            ("compact packet rows wrap without discarding species or germs", CompactPacketRows),
            ("breathing warnings use actual mixture model", BreathingWarnings),
            ("state uses player units and explicit breathing status", PlayerUnitsAndStatus),
            ("breathing warnings precede independently laid out constituent rows", DetailRows),
            ("cached native detail labels are explicitly reordered on refresh", DetailSiblingOrderingContract),
            ("cached detail names are read once and retain stale rows and sibling order", DetailLabelIndex),
            ("owned container warnings precede unchanged native description across cached refreshes", OwnedContainerDetailPriority),
            ("owned unavailable details precede description while unowned fallback keeps native ordering", OwnedUnavailableAndNativeDetailPriority),
            ("selected header is one line while assessment remains visible", HeaderAndAssessment),
            ("unspawned and out-of-range native ports are safely unavailable", NativePortGuards),
            ("native port bounds races remain unavailable without swallowing other errors", NativePortReadFailures),
            ("detail text layout properties exist in actual game", DetailLayoutContract),
            ("native pipe packet accessor matches installed game", PipeSurface),
            ("reservoir and machine surfaces enumerate IStorage packets", StorageSurfaces),
            ("bottle surface reads actual fluid PrimaryElement properties", BottleSurface),
            ("equipped suit surface follows actual equipment and tank storage", SuitSurface),
            ("vent output port accessor matches installed game", VentSurface),
            ("inspection never constructs or infers a fluid inventory", ProjectionOnly),
            ("owner unregister removes runtime inventory adapter", UnregisterSurface),
            ("owned object binding resolves only its exact completed allocation", OwnedAllocationResolution),
            ("owned object registration creates no independent inventory provider", OwnedBindingSurface),
            ("registered adapter errors have an explicit unavailable path", AdapterFailureSurface),
            ("game teardown clears persistent prefab bindings and cached readings", SessionBindingReset),
            ("125-percent hover clipping moves the complete tooltip without resizing", HoverViewportClipping),
            ("hover fits every viewport edge in canvas coordinates", HoverViewportEdges),
            ("hover translations are stable and preserve already visible content", HoverViewportStable),
            ("oversized hover reports that translation cannot fit all content", HoverViewportOversized),
            ("invalid hover bounds and margins reject", HoverViewportInvalid),
            ("both native hover hooks and all four pool roots match installed declarations", HoverPoolContract)
        };
        var failed = 0;
        foreach (var (name, test) in tests)
        {
            try { test(); Console.WriteLine("PASS " + name); }
            catch (Exception error) { ++failed; Console.WriteLine("FAIL " + name + ": " + error); }
        }
        return failed == 0 ? 0 : 1;
    }

    private static MethodInfo Transpiler(string type) => typeof(MixtureInspection).Assembly.GetType("MixedAtmospheres.Oni." + type)!
        .GetMethod("Transpiler", BindingFlags.Static | BindingFlags.NonPublic)!;
    private static void Check(bool condition, string message) { if (!condition) throw new Exception(message); }
    private static void HoverViewportClipping()
    {
        var content = new HoverBounds(522, -44, 896, 250);
        var viewport = new HoverBounds(0, 0, 1024, 576);
        var fit = MixtureHoverViewport.Fit(content, viewport, 8);
        Check(fit.Fits && fit.X == 0 && fit.Y == 52, "The reproduced 125-percent tooltip remains clipped.");
        Check(content.Bottom + fit.Y == 8 && content.Top + fit.Y <= 568, "Warning bounds are outside the canvas.");
        Check((content.Top + fit.Y) - (content.Bottom + fit.Y) == 294, "The translation changed font/content height.");
    }
    private static void HoverViewportEdges()
    {
        var viewport = new HoverBounds(-640, -360, 640, 360);
        var rightTop = MixtureHoverViewport.Fit(new HoverBounds(600, 300, 900, 500), viewport, 8);
        Check(rightTop.Fits && rightTop.X == -268 && rightTop.Y == -148, "Right/top overflow remains.");
        var leftBottom = MixtureHoverViewport.Fit(new HoverBounds(-800, -500, -400, -200), viewport, 8);
        Check(leftBottom.Fits && leftBottom.X == 168 && leftBottom.Y == 148, "Left/bottom overflow remains.");
    }
    private static void HoverViewportStable()
    {
        var viewport = new HoverBounds(0, 0, 1280, 720);
        var visible = MixtureHoverViewport.Fit(new HoverBounds(8, 8, 1272, 712), viewport, 8);
        Check(visible.Fits && visible.X == 0 && visible.Y == 0, "Already visible text moved.");
        var once = MixtureHoverViewport.Fit(new HoverBounds(600, -100, 1000, 300), viewport, 8);
        var again = MixtureHoverViewport.Fit(new HoverBounds(600+once.X, -100+once.Y, 1000+once.X, 300+once.Y), viewport, 8);
        Check(again.Fits && again.X == 0 && again.Y == 0, "Repeated drawing accumulates translations.");
    }
    private static void HoverViewportOversized()
    {
        var fit = MixtureHoverViewport.Fit(new HoverBounds(100, -500, 1500, 400), new HoverBounds(0, 0, 1280, 720), 8);
        Check(!fit.Fits && fit.X == -92 && fit.Y == 312, "Oversized content was falsely certified or resized.");
    }
    private static void HoverViewportInvalid()
    {
        void Reject(System.Action action) { try { action(); } catch (ArgumentException) { return; } throw new Exception("Invalid hover geometry accepted."); }
        Reject(() => new HoverBounds(double.NaN,0,1,1));
        Reject(() => new HoverBounds(0,0,double.PositiveInfinity,1));
        Reject(() => new HoverBounds(1,0,0,1));
        var content = new HoverBounds(0,0,1,1); var view = new HoverBounds(0,0,100,100);
        Reject(() => MixtureHoverViewport.Fit(content,view,-1));
        Reject(() => MixtureHoverViewport.Fit(content,view,double.NaN));
        Reject(() => MixtureHoverViewport.Fit(content,view,50));
    }
    private static void HoverPoolContract()
    {
        MixtureHoverLayout.RequireContract();
        var begin = AccessTools.Method(typeof(HoverTextDrawer),nameof(HoverTextDrawer.BeginDrawing),new[]{typeof(UnityEngine.Vector2)});
        var end = AccessTools.Method(typeof(HoverTextDrawer),nameof(HoverTextDrawer.EndDrawing),Type.EmptyTypes);
        Check(begin != null && !begin.IsStatic && begin.ReturnType == typeof(void) && end != null && !end.IsStatic && end.ReturnType == typeof(void),
            "Native hover drawing lifetime changed.");
    }
    private static List<CodeInstruction> Apply(string type, MethodBase original, out List<CodeInstruction> before)
    {
        before = PatchProcessor.GetOriginalInstructions(original, out var generator);
        var method = Transpiler(type);
        return ((IEnumerable<CodeInstruction>)method.Invoke(null, method.GetParameters().Length == 2 ? new object[] { before, generator } : new object[] { before })!).ToList();
    }

    private static void HoverContract()
    {
        var original = AccessTools.Method(typeof(SelectToolHoverTextCard), nameof(SelectToolHoverTextCard.UpdateHoverElements));
        var after = Apply("MixtureCellHoverPatch", original, out var before);
        Check(after.Count == before.Count + 11, "Unexpected hover instruction replacement.");
        Check(before.All(item => after.Contains(item)), "A vanilla instruction was removed.");
        var draw = after.FindIndex(item => item.operand is MethodInfo method && method.Name == "TryDrawCell");
        Check(draw > 0 && after[draw + 1].opcode == OpCodes.Brtrue, "Missing conditional owned-cell bypass.");
        var target = (Label)after[draw + 1].operand;
        var destination = after.FindIndex(item => item.labels.Contains(target));
        var mass = after.FindIndex(item => item.Calls(AccessTools.Method(typeof(HoverTextHelper), nameof(HoverTextHelper.MassStringsReadOnly))));
        var wall = after.FindIndex(destination, item => item.operand is MethodInfo method && method.DeclaringType == typeof(BackwallManager) && method.Name == "HasBackwall");
        Check(draw < mass && mass < destination && wall >= destination, "Bypass did not isolate the terminal cell block.");
        var previousEnd = after.FindLastIndex(draw, item => item.operand is MethodInfo method && method.Name == "EndShadowBar");
        Check(previousEnd >= 0 && previousEnd < draw, "Existing selectable shadow bars were not retained.");
        var containers = after.FindIndex(item => item.operand is MethodInfo method && method.Name == "DrawContainers");
        var end = after.FindLastIndex(item => item.Calls(AccessTools.Method(typeof(HoverTextDrawer), nameof(HoverTextDrawer.EndDrawing))));
        Check(containers > destination && containers < end, "Container readout is outside drawing lifetime.");
        Check(MixtureInspection.CellHoverHookReady, "Hover hook diagnostic was not set.");
    }

    private static void DetailsContract()
    {
        var original = AccessTools.Method(typeof(SimpleInfoScreen), "RefreshInfoPanel");
        var after = Apply("MixtureDetailsPanelPatch", original, out var before);
        Check(after.Count == before.Count + 3 && before.All(item => after.Contains(item)), "Details patch removed vanilla content.");
        var append = after.FindIndex(item => item.operand is MethodInfo method && method.Name == "AddDetails");
        var commit = after.FindIndex(item => item.Calls(AccessTools.Method(typeof(CollapsibleDetailContentPanel), nameof(CollapsibleDetailContentPanel.Commit))));
        Check(append > 0 && append + 2 == commit, "Inspection was not inserted immediately before vanilla Commit.");
        Check(MixtureInspection.DetailsHookReady, "Details hook diagnostic was not set.");
    }

    private static void RejectUnknownContracts()
    {
        var method = Transpiler("MixtureDetailsPanelPatch"); var rejected = false;
        try { _ = method.Invoke(null, new object[] { Array.Empty<CodeInstruction>() }); }
        catch (TargetInvocationException error) when (error.InnerException is InvalidOperationException) { rejected = true; }
        Check(rejected, "Unknown details IL was accepted.");
    }

    private static (FluidMaterialCatalog catalog, MixturePresentationModel model) Model()
    {
        var catalog = new FluidMaterialCatalog("inspection-tests-v1", new[]
        {
            new FluidMaterial("oxygen", NativeMatterPhase.Gas, .032, 660),
            new FluidMaterial("nitrogen", NativeMatterPhase.Gas, .028, 740),
            new FluidMaterial("carbon_dioxide", NativeMatterPhase.Gas, .044, 655),
            new FluidMaterial("helium", NativeMatterPhase.Gas, .004, 3116),
            new FluidMaterial("chlorine", NativeMatterPhase.Gas, .071, 360),
            new FluidMaterial("water", NativeMatterPhase.Liquid, .018, 4184, 997),
            new FluidMaterial("brine", NativeMatterPhase.Liquid, .024, 3400, 1200)
        });
        var styles = catalog.Materials.Keys.Select(id => new MixtureSpeciesStyle(id, id, new MixtureSrgbColor(.5, .5, .5)));
        return (catalog, new MixturePresentationModel(catalog, styles, new AtmosphereSettings(), "oxygen", "carbon_dioxide",
            new Dictionary<string, double> { ["chlorine"] = 1e-6 }));
    }

    private static void FullTrace()
    {
        var (catalog, model) = Model();
        var reading = model.Describe(catalog.CreateInventory(new Dictionary<string, double>
        { ["oxygen"] = .23, ["nitrogen"] = .77, ["helium"] = 1e-28 }, 300), 1);
        var text = MixtureInspection.FormatFullComposition(reading);
        Check(text.Contains("1E-28 kg") && text.Contains("helium") && text.Contains("partial pressure"), "Positive trace inventory disappeared.");
        Check(text.Contains("by moles") && text.Contains("300 K") && text.Contains("Gas pressure"), "Required mixture measurements are absent.");
        Check(reading.Constituents.All(row => text.Contains(row.DisplayName)), "Full inspection omitted a species.");
        Check(reading.Constituents.All(row => text.Contains(row.MolesText)), "Full inspection omitted a constituent's mole quantity.");
    }

    private static void CompactContaminant()
    {
        var (catalog, model) = Model();
        var reading = model.Describe(catalog.CreateInventory(new Dictionary<string, double>
        { ["oxygen"] = .23, ["nitrogen"] = .77, ["helium"] = .01, ["chlorine"] = .0001 }, 300), 1);
        var lines = MixtureInspection.FormatCompactComposition(reading);
        Check(reading.GasConstituents.Single(row => row.MaterialId == "chlorine").IsTrace, "Fixture contaminant is not a trace.");
        Check(!lines.Any(line => line.StartsWith("chlorine ", StringComparison.Ordinal)), "Trace leaked into the non-trace contents list.");
        Check(reading.Warnings.Any(warning => warning.Contains("chlorine")), "Omitting a trace discarded its hazard warning.");
        Check(MixtureInspection.FormatFullComposition(reading).Contains("chlorine"), "Expanded details discarded a trace.");
        Check(!lines.Any(line => line.Contains("omitted") || line.StartsWith("Select ", StringComparison.Ordinal)), "Hover kept a selection hint line.");
    }

    private static void HoverAllNonTrace()
    {
        var (catalog, model) = Model();
        var fractions = new Dictionary<string, double>
        { ["nitrogen"] = .45, ["oxygen"] = .25, ["carbon_dioxide"] = .15, ["helium"] = .149998, ["chlorine"] = .000002 };
        var inventory = catalog.CreateInventory(fractions.ToDictionary(item => item.Key,
            item => item.Value * catalog.Materials[item.Key].MolarMassKgPerMol), 300);
        var reading = model.Describe(inventory, 1); var lines = MixtureInspection.FormatCompactComposition(reading);
        var gases = reading.GasConstituents.Where(row => !row.IsTrace).ToArray();
        Check(gases.Length == 4, "Fixture does not exceed the old three-gas cap.");
        foreach (var row in gases)
            Check(lines.Any(line => line.StartsWith(row.DisplayName + " " + row.MolePercentText + " by moles", StringComparison.Ordinal)),
                "A non-trace gas or its original mole percentage is missing: " + row.MaterialId);
        Check(lines.Count(line => line.Contains(" by moles")) == gases.Length, "Hover composition duplicated or omitted a gas.");
        Check(gases.Sum(row => row.GasMoleFraction!.Value) < 1, "Fixture lacks excluded trace moles.");
    }

    private static void HoverTraceBoundary()
    {
        var (catalog, model) = Model();
        var inventory = catalog.CreateInventory(new Dictionary<string, double>
        { ["oxygen"] = .032, ["nitrogen"] = .028 * 98, ["helium"] = .004 }, 300);
        var threshold = model.Describe(inventory, 1).GasConstituents.Single(row => row.MaterialId == "oxygen").GasMoleFraction!.Value;
        MixturePresentation At(double value) => new MixturePresentationModel(catalog,
            catalog.Materials.Keys.Select(id => new MixtureSpeciesStyle(id, id, new MixtureSrgbColor(.5, .5, .5))),
            new AtmosphereSettings(), "oxygen", "carbon_dioxide", new Dictionary<string, double>(),
            new MixtureVisualOptions { MeaningfulGasMoleFraction = value }).Describe(inventory, 1);
        var boundary = At(threshold);
        Check(!boundary.GasConstituents.Single(row => row.MaterialId == "oxygen").IsTrace &&
            MixtureInspection.FormatCompactComposition(boundary).Any(line => line.StartsWith("oxygen ", StringComparison.Ordinal)),
            "Gas at the trace threshold was omitted.");
        var above = At(Math.BitIncrement(threshold));
        Check(above.GasConstituents.Single(row => row.MaterialId == "oxygen").IsTrace &&
            !MixtureInspection.FormatCompactComposition(above).Any(line => line.StartsWith("oxygen ", StringComparison.Ordinal)),
            "Hover ignored the shared trace classification.");
    }

    private static void LiquidShares()
    {
        var (catalog, model) = Model();
        var reading = model.Describe(catalog.CreateInventory(new Dictionary<string, double>
            { ["water"] = 30, ["brine"] = 70, ["oxygen"] = 2 }, 300), 1);
        var hover = string.Join(" ", MixtureInspection.FormatCompactComposition(reading));
        Check(hover.Contains("water 30%") && hover.Contains("brine 70%") && hover.Contains("by mass"), hover);
        foreach (var layout in new[] { "A", "B", "C" })
        {
            MixtureInspection.SetGasDisplay(layout, 1);
            var rows = MixtureInspection.BuildDetailRows(reading, true);
            foreach (var (id, share) in new[] { ("water", "30%"), ("brine", "70%") })
            {
                var row = rows.Single(r => r.Key == "Constituent." + id);
                Check(row.Text.Contains(share + " by mass") && row.Tooltip.Contains(share + " by mass"), row.Text);
            }
        }
        MixtureInspection.SetGasDisplay("C", 0);
    }

    private static void TracePurity()
    {
        var (catalog, model) = Model();
        var exact = MixtureInspection.ExactReadings;
        try
        {
            var errors = new List<string>();
            foreach (var layout in new[] { "A", "B", "C" })
            foreach (var fullPrecision in new[] { true, false })
            foreach (var gasTrace in new[] { 0.0, 1e-28, 1e-9 })
            foreach (var liquidTrace in new[] { 0.0, 1e-28, 1e-9 })
            {
                MixtureInspection.SetGasDisplay(layout, 1);
                MixtureInspection.ExactReadings = fullPrecision;
                var masses = new Dictionary<string, double> { ["oxygen"] = 1, ["water"] = 2 };
                if (gasTrace != 0) masses.Add("chlorine", gasTrace);
                if (liquidTrace != 0) masses.Add("brine", liquidTrace);
                var reading = model.Describe(catalog.CreateInventory(masses, 300), 1);
                var rows = MixtureInspection.BuildDetailRows(reading, true);
                var hover = string.Join(" ", MixtureInspection.FormatCompactComposition(reading));
                var full = MixtureInspection.FormatFullComposition(reading).Split('\n');
                foreach (var id in new[] { "oxygen", "water" })
                {
                    var row = rows.Single(r => r.Key == "Constituent." + id);
                    var trace = id == "water" ? liquidTrace : gasTrace;
                    string share = trace == 0 ? "100%" : "<100%";
                    bool Correct(string text) => text.Contains(share) && (trace != 0 || !text.Contains("<100%"));
                    var line = full.Single(s => s.StartsWith(id + " · "));
                    var label = id == "water" && trace == 0 ? "(water)" : id + " " + share;
                    if (!Correct(row.Text) || !Correct(row.Tooltip) || !Correct(line) || !hover.Contains(label))
                        errors.Add($"{layout} exact={fullPrecision} gas={gasTrace:R} liquid={liquidTrace:R} {id}: {row.Text} / {hover}");
                }
                if (liquidTrace != 0)
                {
                    var tiny = rows.Single(r => r.Key == "Constituent.brine");
                    var percent = hover.Split("brine ")[1].Split('%')[0];
                    var value = double.Parse(percent, System.Globalization.CultureInfo.InvariantCulture);
                    Check(Math.Abs(value / (liquidTrace * 100 / (2 + liquidTrace)) - 1) < .001 &&
                        tiny.Text.Contains(percent + "%") && tiny.Tooltip.Contains(percent + "%"),
                        "Trace brine lost its share on selection or hover: " + hover);
                }
                if (gasTrace != 0)
                    Check(full.Any(s => s.StartsWith("chlorine · ") && s.Contains("trace")),
                        "Trace chlorine missing from full composition");
            }
            Check(errors.Count == 0, string.Join(Environment.NewLine, errors));
        }
        finally { MixtureInspection.ExactReadings = exact; MixtureInspection.SetGasDisplay("C", 0); }
    }

    private static void FractionInvariance()
    {
        var (catalog, model) = Model();
        var random = new Random(20909);
        for (var sample = 0; sample < 512; ++sample)
        {
            var water = random.Next(1, 1000);
            var oxygen = random.Next(1, 1000);
            // Independent integer ratios, gas moles and liquid grams.
            var mixture = new Dictionary<string, double> {
                ["oxygen"] = oxygen * .032, ["helium"] = (1000 - oxygen) * .004,
                ["water"] = water * .001, ["brine"] = (1000 - water) * .001
            };
            foreach (var scale in new[] { 1.0, 1e-24, 100.0 })
            {
                var scaled = (scale == 1 ? mixture.AsEnumerable() : mixture.Reverse()).ToDictionary(x => x.Key,
                    x => x.Value * (x.Key is "water" or "brine" ? scale : 1));
                var reading = model.Describe(catalog.CreateInventory(scaled, 300), 1);
                Check(reading.Constituents.Count == 4, $"sample {sample} at {scale} lost a constituent");
                foreach (var row in reading.Constituents)
                {
                    var gas = row.MaterialId is "oxygen" or "helium";
                    var expected = row.MaterialId switch
                    {
                        "oxygen" => oxygen, "helium" => 1000 - oxygen,
                        "water" => water, "brine" => 1000 - water, _ => throw new Exception(row.MaterialId)
                    };
                    Check(row.LiquidMassFraction.HasValue != gas && row.GasMoleFraction.HasValue == gas &&
                        Math.Abs((row.LiquidMassFraction ?? row.GasMoleFraction ?? double.NaN) - expected / 1000d) < 1e-14,
                        $"sample {sample} {row.MaterialId} at scale {scale} changed shares");
                }
            }
        }
    }

    private static void LiquidRows()
    {
        var (catalog, model) = Model();
        var reading = model.Describe(catalog.CreateInventory(new Dictionary<string, double> { ["water"] = 100 }, 300), 1);
        var text = MixtureInspection.FormatFullComposition(reading);
        Check(text.Contains("gas partial pressure not applicable") && text.Contains("No gas phase"), "Liquid was assigned a fake gas partial pressure.");
        Check(reading.Constituents.All(row => text.Contains(row.MolesText)), "Liquid constituent mole amount was omitted.");
        Check(text.Contains("Fluid pressure unavailable") && !text.Contains("Vacuum / no atmosphere"),
            "Legacy liquid inventory invented a fluid pressure or was labelled vacuum.");
        Check(reading.DisplayName.EndsWith(reading.BreathingStatus, StringComparison.Ordinal) && text.Contains(reading.BreathingStatus),
            "Liquid name and inspection disagree about breathing status.");
    }

    private static void ActualLiquidPressure()
    {
        var (_, model) = Model();
        var facts = new MixtureThermodynamicReading(new[]
        {
            new MixtureThermodynamicConstituent("water", NativeMatterPhase.Liquid, 1100, .018, 1)
        }, 1100, 1100 * 4184 * 300, 0, 300, 0, 220e6, 1, 0, 1, 0, "inspection-supplied-v1", "inspection-supplied-fingerprint");
        var reading = model.Describe(facts);
        var text = MixtureInspection.FormatFullComposition(reading);
        Check(text.Contains("Fluid pressure 220 MPa (220000000 Pa)") && text.Contains("No gas phase / not breathable"),
            "Compressed liquid lost supplied mechanical pressure or clear breathing status.");
        Check(!text.Contains("Vacuum / no atmosphere") && reading.TotalPressurePa == 0 && reading.MechanicalPressurePa == 220e6,
            "Liquid pressure was confused with vacuum or gas pressure.");
        Check(reading.Failures == BreathingFailure.Vacuum && reading.Warnings.All(text.Contains),
            "Contextual liquid wording changed the numerical breathing failure or suppressed warnings.");
        var state = MixtureInspection.BuildDetailRows(reading).Single(row => row.Key == "State").Text;
        Check(state == MixtureInspection.FormatState(reading) && state.Contains("220 MPa") && reading.DisplayName.EndsWith(reading.BreathingStatus, StringComparison.Ordinal),
            "Hover, selected details and shared name disagree about compressed liquid.");
        var vacuum = model.Describe(new MixtureThermodynamicReading(Array.Empty<MixtureThermodynamicConstituent>(),
            0, 0, 0, 0, 0, 0, 1, 0, 0, 1, "inspection-supplied-v1", "inspection-supplied-fingerprint"));
        Check(vacuum.BreathingStatus == "Vacuum / no atmosphere" && !MixtureInspection.FormatState(vacuum).Contains("Fluid pressure"),
            "True empty vacuum was relabelled as liquid or assigned a fluid pressure.");
    }

    private static MixturePresentation Wet(MixturePresentationModel model, double headspace, double liquidMass)
    {
        var pressure = 40 * FluidMaterialCatalog.GasConstantJoulesPerMolKelvin * 300 / headspace;
        return model.Describe(new MixtureThermodynamicReading(new[]
        {
            new MixtureThermodynamicConstituent("oxygen", NativeMatterPhase.Gas, 8 * .032, .032, headspace * .2),
            new MixtureThermodynamicConstituent("nitrogen", NativeMatterPhase.Gas, 32 * .028, .028, headspace * .8),
            new MixtureThermodynamicConstituent("water", NativeMatterPhase.Liquid, liquidMass, .018, 1 - headspace)
        }, liquidMass + 8 * .032 + 32 * .028, 251040000, 0, 300, pressure, pressure, 1, headspace, 1 - headspace, 0,
            "inspection-supplied-v1", "inspection-supplied-fingerprint"));
    }

    private static void WetCellNames()
    {
        var (_, model) = Model();
        var damp = Wet(model, .8, 200); var flooded = Wet(model, .3, 700); var trace = Wet(model, 1 - 1e-7, 1e-4);
        var water = flooded.Constituents.Single(row => row.MaterialId == "water").DisplayName;
        var gas = MixtureInspection.FormatHeader(trace);
        Check(MixtureInspection.FormatHeader(damp) == gas + " + " + water, "A damp cell's name omits its liquid: " + MixtureInspection.FormatHeader(damp));
        Check(MixtureInspection.FormatHeader(flooded) == water + " + " + gas, "A mostly liquid cell is not named for its liquid first: " + MixtureInspection.FormatHeader(flooded));
        Check(flooded.IsBreathable && flooded.BreathingStatus == "Breathable headspace" && damp.BreathingStatus == "Breathable",
            "A mostly liquid cell's breathable gas is not called a headspace.");
        Check(!gas.Contains(water), "A trace of liquid renamed a gas cell.");
    }

    private static void SubmergedCell()
    {
        var (_, model) = Model();
        var submerged = Wet(model, .02, 980); var flooded = Wet(model, .3, 700);
        var saved = MixtureInspection.ExactReadings;
        try
        {
            MixtureInspection.ExactReadings = false;
            Check(MixtureInspection.Submerged(submerged) && !MixtureInspection.Submerged(flooded), "The submerged threshold misclassified a cell.");
            var state = MixtureInspection.FormatState(submerged, true);
            Check(state.EndsWith("Submerged", StringComparison.Ordinal) && !state.Contains("Gas pressure") && state.Contains("Fluid pressure"),
                "A submerged hover line kept its trapped gas pressure: " + state);
            Check(!MixtureInspection.FormatCompactComposition(submerged).Any(line => line.Contains(" by moles")),
                "A submerged hover listed its trapped gas.");
            Check(MixtureInspection.FormatState(submerged) == MixtureInspection.BuildDetailRows(submerged).Single(row => row.Key == "State").Text &&
                MixtureInspection.FormatState(submerged).Contains(submerged.BreathingStatus),
                "The selected details lost the submerged cell's full state.");
            Check(MixtureInspection.FormatState(flooded, true) == MixtureInspection.FormatState(flooded),
                "A headspace cell changed its hover state.");
            MixtureInspection.ExactReadings = true;
            Check(!MixtureInspection.Submerged(submerged) && MixtureInspection.FormatCompactComposition(submerged).Any(line => line.Contains(" by moles")),
                "Exact readings hid a submerged cell's gas.");
        }
        finally { MixtureInspection.ExactReadings = saved; }
    }

    private static void SignificantFigures()
    {
        string F(double value, int figures) => MixtureInspection.Friendly(value, figures);
        Check(F(1247.3, 4) == "1247" && F(12345.6, 4) == "12346" && F(1247.3, 3) == "1250" && F(1247.3, 2) == "1200" && F(1247.3, 1) == "1000",
            "Integers keep 4 figures' digits but round at fewer figures.");
        Check(F(269.7, 1) == "300" && F(22.47, 3) == "22.5" && F(1.765, 2) == "1.8" && F(1.765, 4) == "1.765" && F(9.96, 2) == "10",
            "Ordinary magnitudes round to the requested figures.");
        Check(F(.0004123, 4) == "4.123E-4" && F(.0004123, 2) == "4.1E-4" && F(.0004123, 1) == "4E-4" && F(-0.25, 1) == "-0.3" && F(0, 1) == "0",
            "Small and signed values keep the requested figures.");
        var saved = MixtureInspection.SignificantFigures;
        try { MixtureInspection.SignificantFigures = 1; Check(MixtureInspection.Friendly(269.7) == "300", "The precision setting is not applied."); }
        finally { MixtureInspection.SignificantFigures = saved; }
    }

    private static void PipeSharePrecision()
    {
        var exact = MixtureInspection.ExactReadings; var figures = MixtureInspection.SignificantFigures;
        try
        {
            MixtureInspection.ExactReadings = false;
            for (var precision = 1; precision <= 4; ++precision)
            {
                MixtureInspection.SignificantFigures = precision;
                Check(MixtureInspection.Number(3.96127e-50) != "0", "A positive trace was rounded to zero.");
                Check(MixtureInspection.MassPercent(.999999, 1) == "<100%", "An impure packet was labelled 100 percent.");
                Check(MixtureInspection.MassPercent(1, 1) == "100%", "A pure packet lost its exact share.");
                Check(MixtureInspection.MassPercent(double.Epsilon, 100) == "below numeric range", "A positive underflowed trace was labelled zero.");
            }
            MixtureInspection.SignificantFigures = 2;
            Check(MixtureInspection.PacketMass(1.2345) == "1.2 kg" && MixtureInspection.PacketMass(.12345) == "120 g" &&
                MixtureInspection.PacketMass(.00012345) == "120 mg" && MixtureInspection.PacketMass(1e-50) == "1E-50 kg",
                "Packet mass units lost ordinary readability or a positive sub-float parcel.");
            Check(MixtureInspection.PacketMass(0, true) == "below numeric range kg", "An exact positive amount below binary64 range was labelled zero.");
            MixtureInspection.SignificantFigures = 4;
            Check(MixtureInspection.PacketTemperature(300, GameUtil.TemperatureUnit.Celsius, "°C") == "26.85 °C" &&
                MixtureInspection.PacketTemperature(300, GameUtil.TemperatureUnit.Fahrenheit, "°F") == "80.33 °F" &&
                MixtureInspection.PacketTemperature(300, GameUtil.TemperatureUnit.Kelvin, "K") == "300 K",
                "Packet temperatures ignore the selected player unit or lose requested precision.");
            MixtureInspection.SignificantFigures = 2;
            Check(MixtureInspection.Number(.123456) == "0.12" && MixtureInspection.MassPercent(.123456, 1) == "12%",
                "Pipe amounts and shares ignore the precision preference.");
            MixtureInspection.ExactReadings = true;
            Check(MixtureInspection.Number(3.96127e-50) == "3.96127E-50", "Exact packet trace lost digits.");
        }
        finally { MixtureInspection.ExactReadings = exact; MixtureInspection.SignificantFigures = figures; }
    }

    private static void PipePacketIdentity()
    {
        var first = (ConduitFlow)RuntimeHelpers.GetUninitializedObject(typeof(ConduitFlow));
        var second = (ConduitFlow)RuntimeHelpers.GetUninitializedObject(typeof(ConduitFlow));
        MixturePipeReading Packet(ConduitFlow? flow, int cell) => new MixturePipeReading("Same visible contents", new[] { "identical" }, new[] { "identical" }, flow, cell);
        var seen = new HashSet<(ConduitFlow, int)>();
        Check(MixtureInspection.FirstPipePacket(Packet(first, 12), seen), "First pipe packet was hidden.");
        Check(!MixtureInspection.FirstPipePacket(Packet(first, 12), seen), "Building and pipe both drew the same packet.");
        Check(MixtureInspection.FirstPipePacket(Packet(first, 13), seen), "Separate cell with identical contents was hidden.");
        Check(MixtureInspection.FirstPipePacket(Packet(second, 12), seen), "Coincident gas/liquid networks were conflated.");
        Check(MixtureInspection.FirstPipePacket(Packet(null, -1), seen) && MixtureInspection.FirstPipePacket(Packet(null, -1), seen),
            "Independent stored inventories were deduplicated by their contents.");
        Check(MixtureInspection.FirstPipePacket(Packet(first, 12), new HashSet<(ConduitFlow, int)>()), "The next hover retained a prior hover's deduplication.");
    }

    private static void CompactPacketRows()
    {
        var entries = Enumerable.Range(0, 20).Select(i => "Species " + i + " 1.25%").ToArray();
        var compact = MixtureInspection.CompactLines(entries, 45);
        Check(compact.Count < entries.Length && compact.All(line => line.Length <= 45), "Packet composition is not compact and bounded per line.");
        Check(compact.SelectMany(line => line.Split(" · ")).SequenceEqual(entries), "Compacting packet rows discarded, reordered or duplicated an entry.");
        var germ = "Food Poisoning: 3.96127E-50 germs";
        Check(MixtureInspection.CompactLines(new[] { germ, "SlimeLung: 2 germs" }, 45).SelectMany(line => line.Split(" · ")).SequenceEqual(new[] { germ, "SlimeLung: 2 germs" }),
            "Compacting packets discarded a germ identity or positive trace.");
    }

    private static void WetMixturePressure()
    {
        var (_, model) = Model();
        const double headspace = .8;
        var pressure = 40 * FluidMaterialCatalog.GasConstantJoulesPerMolKelvin * 300 / headspace;
        var reading = model.Describe(new MixtureThermodynamicReading(new[]
        {
            new MixtureThermodynamicConstituent("oxygen", NativeMatterPhase.Gas, 8 * .032, .032, headspace * .2),
            new MixtureThermodynamicConstituent("nitrogen", NativeMatterPhase.Gas, 32 * .028, .028, headspace * .8),
            new MixtureThermodynamicConstituent("water", NativeMatterPhase.Liquid, 200, .018, .2)
        }, 200 + 8 * .032 + 32 * .028, 251040000, 0, 300, pressure, pressure, 1, headspace, .2, 0,
            "inspection-supplied-v1", "inspection-supplied-fingerprint"));
        var text = MixtureInspection.FormatState(reading);
        Check(text.Contains("Gas pressure ") && text.Contains("Fluid pressure ") && reading.IsBreathable && text.Contains(reading.BreathingStatus),
            "Wet reading omitted either pressure or changed its gas assessment.");
        var gases = reading.GasConstituents;
        Check(Math.Abs(gases.Sum(row => row.PartialPressurePa!.Value) - pressure) < 1e-9 &&
            reading.Constituents.Single(row => row.MaterialId == "water").PartialPressurePa == null,
            "Fluid pressure was assigned to liquid as a gas partial pressure.");
        Check(MixtureInspection.FormatCompactComposition(reading).Contains("oxygen 20% by moles") &&
            MixtureInspection.FormatCompactComposition(reading).Contains("nitrogen 80% by moles"),
            "Liquid volume altered gas mole percentages on hover.");
    }

    private static void BreathingWarnings()
    {
        var (catalog, model) = Model();
        var reading = model.Describe(catalog.CreateInventory(new Dictionary<string, double> { ["oxygen"] = .05, ["nitrogen"] = .8, ["carbon_dioxide"] = .15 }, 300), 1);
        var text = MixtureInspection.FormatFullComposition(reading);
        Check(!reading.IsBreathable && reading.Warnings.Count > 0 && reading.Warnings.All(text.Contains), "Mixture breathing warning was discarded.");
        Check(MixtureInspection.FormatState(reading).Contains("Unsafe atmosphere"), "Unsafe mixture lacks explicit status.");
    }

    private static void PlayerUnitsAndStatus()
    {
        var (catalog, model) = Model();
        var moles = 101325 / (FluidMaterialCatalog.GasConstantJoulesPerMolKelvin * 300);
        var reading = model.Describe(catalog.CreateInventory(new Dictionary<string, double>
        { ["oxygen"] = .21 * moles * .032, ["nitrogen"] = .79 * moles * .028 }, 300), 1);
        var text = MixtureInspection.FormatState(reading);
        Check(text.Contains("101.325 kPa") && text.Contains("101325 Pa") && text.Contains("26.85 °C (300 K)"),
            "State omitted player pressure/temperature units or exact reference values.");
        Check(reading.IsBreathable && text.Contains("Breathable"), "Safe mixture lacks explicit status.");
        var vacuum = MixtureInspection.FormatState(model.Describe(FluidInventory.Empty, 1));
        Check(vacuum.Contains("Vacuum / no atmosphere") && vacuum.Contains("temperature unavailable"), "Vacuum was assigned a normal temperature or safe status.");
    }

    private static void GasLayouts()
    {
        var (catalog, model) = Model();
        var reading = model.Describe(catalog.CreateInventory(new Dictionary<string, double>
        { ["oxygen"] = .3, ["nitrogen"] = .8, ["chlorine"] = 1e-8 }, 300), 1);
        var exact = MixtureInspection.ExactReadings;
        try
        {
            MixtureInspection.ExactReadings = false;
            var hover = MixtureInspection.FormatCompactComposition(reading, true);
            var details = MixtureInspection.BuildDetailRows(reading, true);
            var bar = details.Single(r => r.Key == "GasBar").Text;
            Check(hover[0] == bar && bar.Contains("#91E5FF") && bar.Contains("#7BE2CF"), "Wrong default or mismatched color key.");
            Check(bar.Count(c => c == '-') == 48, "Composition strip width changed.");
            Check(!hover.Any(line => line.Contains("chlorine")) && hover.Any(line => line.Contains("#91E5FF") && line.Contains("oxygen")), "Color markers or trace filter changed.");
            var trace = details.Single(r => r.Key == "Constituent.chlorine");
            Check(trace.Text.Contains("(trace)") && trace.Text.Contains("µg") && trace.Text.Contains(" mol") && trace.Text.Contains(" Pa") &&
                trace.Tooltip.Contains("partial pressure") && !trace.Tooltip.Contains("<color"), "Selected trace measurements missing.");
            MixtureInspection.SetGasDisplay("B", 0);
            var column = MixtureInspection.BuildDetailRows(reading, true).Single(r => r.Key == "Constituent.oxygen");
            Check(column.Text.Contains("<pos=10em>") && column.Text.Contains("<pos=15em>") && !column.Text.Contains("<color"), "Expected aligned columns.");
            var header = MixtureInspection.BuildDetailRows(reading, true).Single(r => r.Key == "Composition");
            Check(header.Text == "Gas<pos=10em>Mole %<pos=15em>Mass", "Column header uses different tab stops.");
            Check(MixtureInspection.FormatCompactComposition(reading, true)[0].StartsWith("Gas<pos="), "Missing column key.");
            MixtureInspection.ExactReadings = true;
            var gas = reading.GasConstituents[0];
            Check(MixtureInspection.BuildDetailRows(reading, true).Single(r => r.Key == "Constituent." + gas.MaterialId).Text.Contains(gas.MolesText), "Exact amount lost.");
        }
        finally { MixtureInspection.ExactReadings = exact; MixtureInspection.SetGasDisplay("C", 0); }
    }

    private static void GasLimit()
    {
        var (catalog, model) = Model();
        var inventory = catalog.CreateInventory(new Dictionary<string, double>
        { ["oxygen"] = .23, ["nitrogen"] = .77, ["chlorine"] = .0001, ["water"] = 1 }, 300);
        var reading = model.Describe(inventory, 1);
        try
        {
            foreach (var layout in new[] { "A", "B", "C" })
            {
                MixtureInspection.SetGasDisplay(layout, 1);
                var hover = MixtureInspection.FormatCompactComposition(reading, true);
                var detail = MixtureInspection.BuildDetailRows(reading, true);
                var panel = MixtureInspection.PanelComposition(reading);
                Check(MixtureInspection.FormatHeader(reading) == "nitrogen mixture + water", "Gas cap lost the liquid name.");
                Check(hover.Any(line => line.Contains("nitrogen") && !line.Contains("100%")) && hover.Any(line => line.Contains("+2 more gases")) &&
                    !hover.Any(line => line.Contains("oxygen")), "Cap lost original order or share.");
                Check(panel.Contains("nitrogen") && !panel.Contains("oxygen") && panel.Contains("+2 more"), "Panel count differs from tile count.");
                Check(detail.Count(r => r.Key.StartsWith("Constituent.")) == 2 && detail.Any(r => r.Key == "Constituent.water") &&
                    detail.Any(r => r.Key == "OtherGases"), "Hidden gas rows displaced a liquid.");
                Check(detail.Any(r => r.Key.StartsWith("Warning.") && r.Text.Contains("chlorine")), "Gas limit suppressed a warning.");
                Check(MixtureInspection.FormatFullComposition(reading).Contains("chlorine") && MixtureInspection.BuildDetailRows(reading).Any(r => r.Key == "Constituent.oxygen"),
                    "The UI cap affected an inventory or diagnostic.");
            }
            var allTrace = model.WithVisualOptions(new MixtureVisualOptions { MeaningfulGasMoleFraction = 1 }).Describe(inventory, 1);
            MixtureInspection.SetGasDisplay("C", 0);
            Check(MixtureInspection.FormatHeader(allTrace) == "Gas mixture + water", "Header exposed trace gases.");
            Check(MixtureInspection.PanelComposition(allTrace) == "Trace gases only" && MixtureInspection.FormatCompactComposition(allTrace, true)[0].StartsWith("Trace gases only"),
                "Trace-only cell lost its gas status.");
        }
        finally { MixtureInspection.SetGasDisplay("C", 0); }
    }

    private static void TileNames()
    {
        MixtureInspection.SetGasDisplay("A", 0);
        try { CheckTileNames(); }
        finally { MixtureInspection.SetGasDisplay("C", 0); }
    }

    private static void CheckTileNames()
    {
        var (catalog, model) = Model();
        var reading = model.Describe(catalog.CreateInventory(new Dictionary<string, double>
        { ["oxygen"] = .3, ["nitrogen"] = .8, ["chlorine"] = 1e-8, ["water"] = 100 }, 300), 1);
        string Plain(string line) => line.Replace("<b><size=115%>", "").Replace("</size></b>", "");
        string Bold(string name) => "<b><size=115%>" + name + "</size></b>";
        var hover = MixtureInspection.FormatCompactComposition(reading, highlightNames: true);
        Check(hover.Select(Plain).SequenceEqual(MixtureInspection.FormatCompactComposition(reading)),
            "Styling changed the hover measurements or trace policy.");
        var details = MixtureInspection.BuildDetailRows(reading, highlightNames: true);
        Check(details.Select(row => Plain(row.Text)).SequenceEqual(MixtureInspection.BuildDetailRows(reading).Select(row => row.Text)),
            "Styling changed the selected tile readings.");
        foreach (var row in reading.Constituents)
        {
            Check(hover.Any(line => line.Contains(Bold(row.DisplayName))) == !row.IsTrace, "Visible hover name lost emphasis.");
            var detail = details.Single(item => item.Key == "Constituent." + row.MaterialId);
            Check(detail.Text.StartsWith(Bold(row.DisplayName), StringComparison.Ordinal) && !detail.Tooltip.Contains("<size="),
                "Selected element needs a large bold name and a plain tooltip, including traces.");
        }
    }

    private static void DetailRows()
    {
        var (catalog, model) = Model();
        var reading = model.Describe(catalog.CreateInventory(new Dictionary<string, double>
        { ["oxygen"] = .1, ["nitrogen"] = .8, ["carbon_dioxide"] = .1, ["chlorine"] = .0001, ["helium"] = 1e-28, ["water"] = 100 }, 300), 1);
        var rows = MixtureInspection.BuildDetailRows(reading).ToList();
        var firstConstituent = rows.FindIndex(row => row.Key.StartsWith("Constituent.", StringComparison.Ordinal));
        Check(firstConstituent > 0 && rows.FindIndex(row => row.Key == "Warnings") < firstConstituent,
            "Breathing warnings remain below the composition fold.");
        Check(reading.Warnings.All(warning => rows.Take(firstConstituent).Any(row => row.Text == warning)), "A warning was hidden after constituent rows.");
        Check(rows.Any(row => row.Key == "GasDensity" && row.Text.Contains("kg/m³")), "Full details omitted gas density.");
        var constituents = rows.Where(row => row.Key.StartsWith("Constituent.", StringComparison.Ordinal)).ToArray();
        Check(constituents.Length == reading.Constituents.Count, "Species do not have separate layout rows.");
        foreach (var row in reading.Constituents)
        {
            var detail = constituents.Single(value => value.Key == "Constituent." + row.MaterialId);
            Check(detail.Text.Contains(row.MassTextKg) && detail.Text.Contains(row.MolesText) && detail.Text.Count(character => character == '\n') == 2,
                "Constituent table row lost measurements or its bounded three-line layout.");
            if (row.GasMoleFraction.HasValue) Check(detail.Text.Contains(row.MolePercentText) && detail.Text.Contains(row.PartialPressureText), "Gas row omitted fraction/partial pressure.");
        }
        var text = MixtureInspection.FormatFullComposition(reading);
        Check(text.IndexOf("Breathing warnings", StringComparison.Ordinal) < text.IndexOf(MixtureInspection.FormatConstituent(reading.Constituents[0]), StringComparison.Ordinal),
            "Diagnostic full text still puts critical warnings below the species.");
    }

    private static void HeaderAndAssessment()
    {
        var (catalog, model) = Model();
        var reading = model.Describe(catalog.CreateInventory(new Dictionary<string, double> { ["oxygen"] = .1, ["nitrogen"] = .9 }, 300), 1);
        Check(!MixtureInspection.FormatHeader(reading).Contains('\n') && MixtureInspection.FormatHeader(reading) == reading.DisplayName.Split('\n')[0],
            "Selected header includes the shared assessment's second line.");
        Check(MixtureInspection.FormatState(reading).Contains("Unsafe atmosphere"), "Single-line header caused the actual assessment to disappear.");
    }

    private static void NativePortGuards()
    {
        var reads = 0; ConduitFlow.ConduitContents Read() { ++reads; return default; }
        foreach (var condition in new[] { (false, 0, 100, 100), (true, -1, 100, 100), (true, 45, 100, 40),
                     (true, 25, 20, 40), (true, int.MaxValue, 100, 100), (true, 0, 100, 0) })
        {
            Check(!MixtureInspection.TryReadNativePort(condition.Item1, condition.Item2, condition.Item3, condition.Item4, Read, out _, out var reason) && reason.Length > 0,
                "An invalid native port was accepted.");
        }
        Check(reads == 0, "Invalid native ports still invoked the unsafe packet reader.");
        Check(!MixtureInspection.TryReadNativePort(true, 0, 100, 100, null, out _, out var missing) && missing.Contains("not initialized"), "Missing manager was not identified.");
        Check(MixtureInspection.TryReadNativePort(true, 39, 100, 40, Read, out var empty, out var available) && empty.mass == 0 && available.Length == 0 && reads == 1,
            "A valid empty native packet was treated as an error.");
    }

    private static void NativePortReadFailures()
    {
        Check(!MixtureInspection.TryReadNativePort(true, 0, 100, 100, () => throw new IndexOutOfRangeException(), out _, out var changed) && changed.Contains("changed"),
            "A native network bounds race escaped into the inspection UI.");
        var propagated = false;
        try { MixtureInspection.TryReadNativePort(true, 0, 100, 100, () => throw new InvalidOperationException("unexpected contract failure"), out _, out _); }
        catch (InvalidOperationException) { propagated = true; }
        Check(propagated, "An unexpected native contract failure was silently swallowed.");
    }

    private static void DetailLayoutContract()
    {
        var text = typeof(DetailLabel).GetField("label")!.FieldType;
        Check(text.GetProperty("maxVisibleLines")?.CanWrite == true && text.GetProperty("overflowMode")?.CanWrite == true,
            "Actual detail label layout cannot lift description truncation.");
    }

    private static void DetailSiblingOrderingContract()
    {
        // Native SetLabel only instantiates missing IDs. A safe reading creates
        // density/composition first; a later unsafe reading's new warning IDs
        // otherwise remain below those cached rows regardless of SetLabel order.
        var native = PatchProcessor.GetOriginalInstructions(AccessTools.Method(typeof(CollapsibleDetailContentPanel), nameof(CollapsibleDetailContentPanel.SetLabel)));
        var sibling = AccessTools.Method(typeof(UnityEngine.Transform), nameof(UnityEngine.Transform.SetAsLastSibling));
        Check(!native.Any(item => item.Calls(sibling)), "Native SetLabel changed its hierarchy-order contract; review the mixture ordering adapter.");
        var refresh = PatchProcessor.GetOriginalInstructions(AccessTools.Method(typeof(MixtureInspection), "AddReadingDetails"));
        var setLabel = refresh.FindIndex(item => item.Calls(AccessTools.Method(typeof(CollapsibleDetailContentPanel), nameof(CollapsibleDetailContentPanel.SetLabel))));
        var moves = refresh.Select((item, index) => (item, index)).Where(value => value.item.Calls(sibling)).Select(value => value.index).ToArray();
        Check(setLabel >= 0 && moves.Length == 2 && moves.All(index => index > setLabel),
            "Mixture refresh no longer moves the inventory title and current detail rows after populating cached labels.");
        var prioritize = typeof(MixtureInspection).GetMethod(nameof(MixtureInspection.PrioritizeOwnedDetailRows), BindingFlags.Static | BindingFlags.NonPublic)!;
        var append = PatchProcessor.GetOriginalInstructions(AccessTools.Method(typeof(MixtureInspection), nameof(MixtureInspection.AddDetails)));
        var priorityCall = append.FindIndex(item => item.operand is MethodInfo method && method.IsGenericMethod && method.GetGenericMethodDefinition() == prioritize);
        var nativeLabels = append.Select((item, index) => (item, index)).Where(value => value.item.Calls(
            AccessTools.Method(typeof(CollapsibleDetailContentPanel), nameof(CollapsibleDetailContentPanel.SetLabel)))).Select(value => value.index).ToArray();
        Check(priorityCall >= 0 && nativeLabels.All(index => index < priorityCall), "Container priority does not run after all current labels are populated.");
        var moveFirst = PatchProcessor.GetOriginalInstructions(AccessTools.Method(typeof(MixtureInspection), "MoveDetailToFirst"));
        Check(moveFirst.Any(item => item.Calls(AccessTools.Method(typeof(UnityEngine.Transform), nameof(UnityEngine.Transform.SetAsFirstSibling)))),
            "Owned-container priority no longer moves actual native cached labels to the front.");
    }

    private sealed class CachedDetail
    {
        internal readonly string Key, Text, Tooltip;
        internal CachedDetail(string key, string text = "", string tooltip = "") { Key = key; Text = text; Tooltip = tooltip; }
    }

    private static void DetailLabelIndex()
    {
        const string prefix = "MixedAtmospheres.Cell";
        var native = new CachedDetail("Description");
        var title = new CachedDetail(prefix);
        var old = new CachedDetail(prefix + ".Constituent.Hydrogen");
        var gas = new CachedDetail(prefix + ".Constituent.Oxygen");
        var warning = new CachedDetail(prefix + ".Warning.0");
        var duplicate = new CachedDetail(warning.Key);
        var cache = new[] { native, title, old, gas, warning, duplicate };
        var reads = 0;
        var index = MixtureInspection.IndexDetailLabels(cache, prefix, row => { ++reads; return row.Key; });
        Check(reads == cache.Length && index.Count == 4 && !index.ContainsKey(native.Key), "Expected one name read per cached row.");
        Check(index[old.Key].Single() == old, "A stale label lost its layout settings.");
        var current = new[] { prefix, warning.Key, gas.Key };
        Check(current.SelectMany(key => index[key]).SequenceEqual(new[] { title, warning, duplicate, gas }),
            "An appended warning or duplicate label would not move into the expected position.");
    }

    private static void OwnedContainerDetailPriority()
    {
        var (catalog, model) = Model();
        var nativeDescription = new CachedDetail("Description", "Native <link=GASPIPING>pipe</link> description.\nPreserve this entire text.", "Native tooltip");
        var nativeContents = new CachedDetail("Contents", "Native packet contents and game status");
        var nativeExtra = new CachedDetail("Effects", "Native effects");
        var nativeRows = new[] { nativeDescription, nativeContents, nativeExtra };
        var cache = nativeRows.ToList();
        var ownedKeys = new List<string>(); var observedMoves = new List<string>();
        var moles = 101325 / (FluidMaterialCatalog.GasConstantJoulesPerMolKelvin * 300);
        var safe = model.Describe(catalog.CreateInventory(new Dictionary<string, double>
            { ["oxygen"] = .21 * moles * .032, ["nitrogen"] = .79 * moles * .028 }, 300), 1);
        var unsafeReading = model.Describe(catalog.CreateInventory(new Dictionary<string, double>
            { ["oxygen"] = .21 * moles * .032, ["nitrogen"] = .79 * moles * .028, ["chlorine"] = .0001 }, 300), 1);
        void Populate(string prefix, MixturePresentation reading)
        {
            ownedKeys.Add(prefix);
            foreach (var row in MixtureInspection.BuildDetailRows(reading)) ownedKeys.Add(prefix + "." + row.Key);
            foreach (var key in ownedKeys)
                if (!cache.Any(row => row.Key == key)) cache.Add(new CachedDetail(key));
        }
        void Reorder() => MixtureInspection.PrioritizeOwnedDetailRows(cache, ownedKeys, row => row.Key, row =>
        { observedMoves.Add(row.Key); cache.Remove(row); cache.Insert(0, row); });
        void CheckNativePreserved()
        {
            Check(cache.Where(row => nativeRows.Contains(row)).SequenceEqual(nativeRows), "Priority changed native objects or their relative hierarchy order.");
            Check(nativeDescription.Text == "Native <link=GASPIPING>pipe</link> description.\nPreserve this entire text." &&
                nativeDescription.Tooltip == "Native tooltip" && nativeContents.Text == "Native packet contents and game status",
                "Mixture ordering overwrote native description, tooltip or packet contents.");
        }
        Populate("MixedAtmospheres.Inventory.0", safe); Reorder(); CheckNativePreserved();
        ownedKeys.Clear(); Populate("MixedAtmospheres.Inventory.0", unsafeReading);
        // These warning labels were created after cached native and constituent labels.
        Check(cache.FindIndex(row => row.Key.Contains(".Warning.", StringComparison.Ordinal)) > cache.IndexOf(nativeDescription),
            "The fixture did not reproduce newly created warnings below native description.");
        Populate("MixedAtmospheres.Inventory.1", unsafeReading); Reorder(); CheckNativePreserved();
        Check(cache.Take(ownedKeys.Count).Select(row => row.Key).SequenceEqual(ownedKeys), "Current owned inventory blocks were not moved first in their declared display order.");
        var descriptionIndex = cache.IndexOf(nativeDescription);
        foreach (var prefix in new[] { "MixedAtmospheres.Inventory.0", "MixedAtmospheres.Inventory.1" })
        {
            Check(cache.FindIndex(row => row.Key == prefix + ".State") < descriptionIndex, "An owned assessment remains below native description.");
            Check(cache.Where(row => row.Key.StartsWith(prefix + ".Warning.", StringComparison.Ordinal)).All(row => cache.IndexOf(row) < descriptionIndex),
                "A newly created breathing warning remains below native description.");
        }
        var count = cache.Count; var order = cache.ToArray(); Reorder();
        Check(cache.Count == count && cache.SequenceEqual(order), "Repeated refresh duplicated or shuffled cached detail labels.");
        Check(observedMoves.Count > 0, "Production priority path was not exercised.");
    }

    private static void OwnedUnavailableAndNativeDetailPriority()
    {
        var native = new[] { new CachedDetail("Description", "Keep native description"), new CachedDetail("Contents", "Native contents") };
        var oldOwned = new CachedDetail("MixedAtmospheres.Inventory.0.Warning.0", "Inactive prior selection warning");
        var unavailable = new CachedDetail("MixedAtmospheres.InventoryUnavailable", "Owned inventory unavailable: provider failed");
        var cache = new List<CachedDetail> { native[0], oldOwned, native[1], unavailable };
        var moved = new List<string>();
        void Move(CachedDetail row) { moved.Add(row.Key); cache.Remove(row); cache.Insert(0, row); }
        MixtureInspection.PrioritizeOwnedDetailRows(cache, new[] { unavailable.Key }, row => row.Key, Move);
        Check(ReferenceEquals(cache[0], unavailable) && moved.SequenceEqual(new[] { unavailable.Key }), "Explicit adapter failure did not precede description or moved stale owned rows.");
        Check(cache.Where(row => native.Contains(row)).SequenceEqual(native), "Adapter failure changed native label order.");
        var beforeNativeFallback = cache.ToArray(); moved.Clear();
        MixtureInspection.PrioritizeOwnedDetailRows(cache, Array.Empty<string>(), row => row.Key, Move);
        Check(moved.Count == 0 && cache.SequenceEqual(beforeNativeFallback), "Unowned fallback reordered native or stale cached labels.");
        Check(native[0].Text == "Keep native description" && native[1].Text == "Native contents", "Native fallback contents changed.");
    }

    private static void PipeSurface()
    {
        Check(typeof(Conduit).GetMethod(nameof(Conduit.GetFlowManager), Type.EmptyTypes)?.ReturnType == typeof(ConduitFlow), "Pipe flow accessor changed.");
        Check(typeof(Conduit).GetProperty(nameof(Conduit.Cell))?.PropertyType == typeof(int), "Pipe cell accessor changed.");
        var packet = typeof(ConduitFlow.ConduitContents);
        Check(packet.GetProperty("mass")?.PropertyType == typeof(float) && packet.GetField("temperature")?.FieldType == typeof(float) &&
            packet.GetField("element")?.FieldType == typeof(SimHashes), "Pipe packet fields changed.");
    }
    private static void StorageSurfaces()
    {
        Check(typeof(IStorage).GetMethod(nameof(IStorage.GetItems)) != null && typeof(IStorage).IsAssignableFrom(typeof(Storage)), "Storage inspection contract changed.");
        var resolve = typeof(MixtureInspection).GetMethod("ResolveContainers", BindingFlags.Static | BindingFlags.NonPublic)!;
        var code = PatchProcessor.GetOriginalInstructions(resolve);
        Check(code.Any(item => item.operand is MethodInfo method && method.Name == nameof(IStorage.GetItems) && method.DeclaringType == typeof(IStorage)),
            "Reservoir/machine inspection no longer enumerates actual stored packets.");
    }
    private static void BottleSurface()
    {
        foreach (var property in new[] { nameof(PrimaryElement.Mass), nameof(PrimaryElement.Temperature) })
            Check(typeof(PrimaryElement).GetProperty(property) != null, "Bottle inventory accessor changed: " + property);
        Check(typeof(PrimaryElement).GetField(nameof(PrimaryElement.ElementID))?.FieldType == typeof(SimHashes), "Bottle element identity accessor changed.");
    }
    private static void SuitSurface()
    {
        Check(typeof(SuitTank).GetField(nameof(SuitTank.storage))?.FieldType == typeof(Storage), "Suit tank storage contract changed.");
        Check(typeof(MinionIdentity).GetMethod(nameof(MinionIdentity.GetEquipment))?.ReturnType == typeof(Equipment), "Equipped suit lookup changed.");
        Check(typeof(Assignables).GetProperty(nameof(Assignables.Slots)) != null && typeof(Equippable).GetField(nameof(Equippable.isEquipped)) != null,
            "Equipped slot inspection contract changed.");
    }
    private static void VentSurface()
    {
        Check(typeof(ConduitDispenser).GetProperty(nameof(ConduitDispenser.ConduitContents))?.PropertyType == typeof(ConduitFlow.ConduitContents),
            "Vent output packet accessor changed.");
        Check(AccessTools.Field(typeof(ConduitConsumer), "utilityCell")?.FieldType == typeof(int) && typeof(Vent).GetField(nameof(Vent.conduitType)) != null,
            "Actual gas/liquid vent input packet contract changed.");
    }
    private static void ProjectionOnly()
    {
        foreach (var method in typeof(MixtureInspection).GetMethods(BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic))
        {
            if (method.GetMethodBody() == null) continue;
            // Harmony's dynamic IL reader cannot import an open generic
            // parameter. Closing it preserves the method body and every call
            // site, so generic UI helpers receive the same projection scan.
            var inspected = method.IsGenericMethodDefinition
                ? method.MakeGenericMethod(Enumerable.Repeat(typeof(object), method.GetGenericArguments().Length).ToArray())
                : method;
            foreach (var item in PatchProcessor.GetOriginalInstructions(inspected))
                if (item.operand is MethodBase called)
                    Check(called.DeclaringType != typeof(FluidInventory) && called.DeclaringType != typeof(MixturePresentationModel) && called.DeclaringType != typeof(FluidMaterialCatalog),
                        "UI layer started creating/inferencing authoritative inventory or chemistry: " + called.Name);
        }
    }
    private static void UnregisterSurface()
    {
        var method = typeof(MixtureInspection).GetMethod(nameof(MixtureInspection.UnregisterInventory))!;
        var calls = PatchProcessor.GetOriginalInstructions(method).Where(item => item.operand is MethodInfo).Select(item => (MethodInfo)item.operand).ToArray();
        Check(calls.Any(item => item.Name == nameof(MixtureInspection.UnregisterInventoryOwner)) &&
            calls.Any(item => item.Name == "UnregisterInventory" && item.DeclaringType?.Name == "MixturePresentationRuntime"),
            "Unregister left a runtime mixture provider attached.");
    }
    private static void AdapterFailureSurface()
    {
        var method = typeof(MixtureInspection).GetMethod("ResolveContainers", BindingFlags.Static | BindingFlags.NonPublic)!;
        Check(PatchProcessor.GetOriginalInstructions(method).Any(item => item.operand is MethodInfo called && called.Name == "TryGetInventoryError"),
            "Registered adapter errors silently fall back to a projected native element.");
    }

    private static void OwnedAllocationResolution()
    {
        var (catalog, model) = Model();
        MixturePresentationRuntime.ResetProviders(); MixturePresentationRuntime.Configure(model);
        var state = TestState(catalog); FluidContainerHandle first, replacement;
        using (var tx = state.BeginTransaction())
        {
            tx.Inject(0, catalog.CreateInventory(new Dictionary<string, double> { ["oxygen"] = .2, ["nitrogen"] = .8, ["chlorine"] = 1e-5 }, 300), "test");
            first = tx.CreateContainer("owned", new FluidContainerDefinition(1, 10, FluidContainerPhases.Gas));
            tx.TransferAllCellToContainer(0, first); tx.Commit();
        }
        MixturePresentationRuntime.Publish(state.CaptureSnapshot());
        var old = MixturePresentationRuntime.AcquireFrameFor(100)!;
        Check(MixtureInspection.TryResolveContainerBinding(old, first, out var reading, out var error) &&
            reading!.Constituents.Any(row => row.MaterialId == "chlorine" && row.MassKg > 0) && reading.Warnings.Count > 0 && error.Length == 0,
            "Exact allocation did not resolve its trace or warning.");
        using (var tx = state.BeginTransaction())
        {
            tx.RetireContainerToCell(first, 0);
            replacement = tx.CreateContainer(first.Id, new FluidContainerDefinition(1, 10, FluidContainerPhases.Gas));
            tx.TransferAllCellToContainer(0, replacement); tx.Commit();
        }
        MixturePresentationRuntime.Publish(state.CaptureSnapshot());
        var next = MixturePresentationRuntime.AcquireFrameFor(101)!;
        Check(!MixtureInspection.TryResolveContainerBinding(next, first, out var missing, out error) && missing == null && error.Contains("retired, replaced"),
            "Retired allocation silently resolved the replacement.");
        Check(MixtureInspection.TryResolveContainerBinding(next, replacement, out _, out error) && error.Length == 0 &&
            MixtureInspection.TryResolveContainerBinding(old, first, out var prior, out _) && ReferenceEquals(prior, reading),
            "New allocation or retained immutable frame failed.");
        Check(!MixtureInspection.TryResolveContainerBinding(null, first, out _, out error) && error.Contains("completed"), "Missing frame was not explicit.");
        MixturePresentationLifecycle.EndSession();
    }

    private static void OwnedBindingSurface()
    {
        var registration = typeof(MixtureInspection).GetMethod(nameof(MixtureInspection.RegisterContainerOwner))!;
        var called = PatchProcessor.GetOriginalInstructions(registration).Where(item => item.operand is MethodBase).Select(item => (MethodBase)item.operand).ToArray();
        Check(called.All(item => item.DeclaringType != typeof(MixturePresentationRuntime)), "Owned object binding registered a second provider.");
        var resolver = typeof(MixtureInspection).GetMethod("ResolveContainers", BindingFlags.Static | BindingFlags.NonPublic)!;
        var instructions = PatchProcessor.GetOriginalInstructions(resolver);
        Check(instructions.Any(item => item.operand is MethodInfo method && method.Name == "TryResolveContainerBinding"),
            "Object inspection bypassed exact-handle resolution.");
        Check(instructions.Any(item => item.operand is MethodInfo method && method.Name == "TryResolveIndependentInventory") &&
            instructions.All(item => item.operand is not MethodInfo method || method.Name != "TryResolveInventory"),
            "An ID-only independent object binding can adopt an owned container.");
        var rejected = false;
        try { MixtureInspection.RegisterContainerOwner(null!, default); }
        catch (ArgumentException) { rejected = true; }
        Check(rejected, "Invalid allocation reached the Unity object API.");
    }

    private static ColonyFluidState TestState(FluidMaterialCatalog catalog)
    {
        using var memory = new MemoryStream(); using var writer = new BinaryWriter(memory);
        const int count = 9;
        writer.Write(29 + 36 * count); writer.Write(System.Text.Encoding.ASCII.GetBytes("SIMSAVE\0")); writer.Write(15);
        writer.Write(3); writer.Write(3); writer.Write(0); writer.Write(0); writer.Write((byte)0);
        for (var i = 0; i < count; ++i) { writer.Write(1); writer.Write(0f); writer.Write(0f); writer.Write(0f); }
        for (var i = 0; i < count; ++i) { writer.Write(0); writer.Write(0); }
        for (var i = 0; i < count; ++i) { writer.Write(1); writer.Write(0f); writer.Write(0f); }
        var imported = NativeColonyImport.StageNewColony(1, 1, new[] { new NativeWorldPlacement(0, 1, 1, 0, 0) },
            new[] { new NativeWorldSource(0, memory.ToArray()) }, new Dictionary<int, NativeMatterPhase> { [1] = NativeMatterPhase.Vacuum },
            new Dictionary<int, NativeFluidBinding>(), 1);
        return ColonyFluidState.Import(imported, catalog);
    }

    private static void SessionBindingReset()
    {
        // A live Asset prefab can retain its managed key between games. Use an
        // identity-only key here; no Unity native object or constructor runs.
        var prefab = RuntimeHelpers.GetUninitializedObject(typeof(UnityEngine.GameObject));
        foreach (var name in new[] { "Owners", "Cache" })
        {
            var field = typeof(MixtureInspection).GetField(name, BindingFlags.Static | BindingFlags.NonPublic)!;
            var table = field.GetValue(null)!;
            var value = Activator.CreateInstance(table.GetType().GenericTypeArguments[1], true)!;
            table.GetType().GetMethod("Add")!.Invoke(table, new[] { prefab, value });
        }
        typeof(MixtureInspection).GetField("sessionBindingCount", BindingFlags.Static | BindingFlags.NonPublic)!.SetValue(null, 2);
        MixtureInspection.CellHoverObserver = (_, _, _, _) => { };
        MixturePresentationLifecycle.EndSession();
        Check(MixtureInspection.SessionBindingCount == 0, "Previous colony retained its binding count.");
        Check(MixtureInspection.CellHoverObserver == null, "Previous colony retained its private hover observer.");
        foreach (var name in new[] { "Owners", "Cache" })
        {
            var table = typeof(MixtureInspection).GetField(name, BindingFlags.Static | BindingFlags.NonPublic)!.GetValue(null)!;
            var arguments = new object?[] { prefab, null };
            Check(!(bool)table.GetType().GetMethod("TryGetValue")!.Invoke(table, arguments)!, "A previous colony retained prefab " + name);
        }
    }
}
