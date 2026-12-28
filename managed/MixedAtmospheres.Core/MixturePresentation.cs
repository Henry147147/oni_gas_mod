using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.Globalization;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Threading;
using MixedAtmospheres.Core.Interop;

namespace MixedAtmospheres.Core
{
    public readonly struct MixtureSrgbColor
    {
        public double R { get; }
        public double G { get; }
        public double B { get; }
        public MixtureSrgbColor(double r, double g, double b)
        {
            Check(r); Check(g); Check(b); R = r; G = g; B = b;
        }
        private static void Check(double value)
        { FluidChecks.Nonnegative(value, "sRGB channel"); if (value > 1) throw new ArgumentOutOfRangeException(nameof(value)); }
        internal static double ToLinear(double value) => value <= 0.04045 ? value / 12.92 : Math.Pow((value + 0.055) / 1.055, 2.4);
        internal static double FromLinear(double value)
        {
            value = Math.Max(0, Math.Min(1, value));
            return value <= 0.0031308 ? 12.92 * value : 1.055 * Math.Pow(value, 1 / 2.4) - 0.055;
        }
        internal static MixtureSrgbColor Linear(double r, double g, double b) => new MixtureSrgbColor(FromLinear(r), FromLinear(g), FromLinear(b));
    }

    public sealed class MixtureSpeciesStyle
    {
        public string MaterialId { get; }
        public string DisplayName { get; }
        public MixtureSrgbColor Color { get; }
        public MixtureSpeciesStyle(string materialId, string displayName, MixtureSrgbColor color)
        {
            FluidChecks.Identity(materialId, nameof(materialId)); FluidChecks.Identity(displayName, nameof(displayName));
            MaterialId = materialId; DisplayName = displayName; Color = color;
        }
    }

    public sealed class MixtureVisualOptions
    {
        public bool PatternEnabled { get; set; } = true;
        public double PatternContrast { get; set; } = 0.04;
        public double MeaningfulGasMoleFraction { get; set; } = 0.01;
        /// <summary>Significant figures (1-4) of warning numbers, in kPa and percent; 0 keeps the exact form (every digit, Pa).</summary>
        public int ReadingSignificantFigures { get; set; }
        internal MixtureVisualOptions Copy()
        {
            FluidChecks.Nonnegative(PatternContrast, nameof(PatternContrast));
            FluidChecks.Nonnegative(MeaningfulGasMoleFraction, nameof(MeaningfulGasMoleFraction));
            if (PatternContrast > 0.25 || MeaningfulGasMoleFraction > 1) throw new ArgumentOutOfRangeException(nameof(PatternContrast));
            if (ReadingSignificantFigures < 0 || ReadingSignificantFigures > 4) throw new ArgumentOutOfRangeException(nameof(ReadingSignificantFigures));
            return new MixtureVisualOptions { PatternEnabled = PatternEnabled, PatternContrast = PatternContrast, MeaningfulGasMoleFraction = MeaningfulGasMoleFraction,
                ReadingSignificantFigures = ReadingSignificantFigures };
        }
    }

    public sealed class MixtureConstituentPresentation
    {
        internal bool HasOtherConstituentsInPhase { get; }
        public string MaterialId { get; }
        public string DisplayName { get; }
        public NativeMatterPhase Phase { get; }
        public double MassKg { get; }
        public double Moles { get; }
        /// <summary>Fraction of gas-phase moles. Condensed constituents have no gas fraction or partial pressure.</summary>
        public double? GasMoleFraction { get; }
        /// <summary>Share by mass among liquids only. Independent of tile fill and headspace.</summary>
        internal double? LiquidMassFraction { get; }
        public double? PartialPressurePa { get; }
        /// <summary>Supplied EOS partial volume; gas entries are thermodynamic shares, not separate spatial phases.</summary>
        public double? ThermodynamicPartialVolumeCubicMetres { get; }
        public double? ContaminantMoleFractionLimit { get; }
        public bool IsTrace { get; }
        /// <summary>This gas breaks a breathing limit: its own contaminant limit, or the toxic gas limit as one of the toxic gases.</summary>
        public bool IsContaminant { get; }
        /// <summary>This gas is above its own contaminant mole-fraction limit.</summary>
        internal bool ExceedsOwnLimit { get; }
        public string MolePercentText => GasMoleFraction.HasValue ?
            GasMoleFraction.Value == 1 && HasOtherConstituentsInPhase ? "<100%" : MixturePresentationText.Percent(GasMoleFraction.Value, true) : "not a gas";
        public string MassTextKg => MixturePresentationText.PositiveNumber(MassKg, true) + " kg";
        public string MolesText => MixturePresentationText.PositiveNumber(Moles, MassKg > 0) + " mol";
        public string PartialPressureText => PartialPressurePa.HasValue ? MixturePresentationText.PositiveNumber(PartialPressurePa.Value, MassKg > 0) + " Pa" : "not a gas";
        internal MixtureConstituentPresentation(string id, string name, NativeMatterPhase phase, double mass,
            double moles, double? fraction, double? partialPressure, double? limit, bool trace, bool contaminant, bool othersInPhase,
            double? thermodynamicPartialVolume, bool toxic, double? liquidMassFraction)
        {
            MaterialId = id; DisplayName = name; Phase = phase; MassKg = mass; Moles = moles;
            LiquidMassFraction = liquidMassFraction;
            GasMoleFraction = fraction; PartialPressurePa = partialPressure; ContaminantMoleFractionLimit = limit;
            IsTrace = trace; ExceedsOwnLimit = contaminant; IsContaminant = contaminant || toxic;
            HasOtherConstituentsInPhase = othersInPhase;
            ThermodynamicPartialVolumeCubicMetres = thermodynamicPartialVolume;
        }
    }

    // Friendly readings (the player's reading precision): `figures`
    // significant figures without an exponent for ordinary magnitudes. Four
    // figures keep every digit of a large integer; fewer round it too (1,247 kg
    // at 2 figures is 1200). The hover card and warnings share it.
    internal static class MixtureReadingText
    {
        internal static string Friendly(double value, int figures)
        {
            if (double.IsNaN(value) || double.IsInfinity(value)) return value.ToString(CultureInfo.InvariantCulture);
            figures = Math.Max(1, Math.Min(4, figures));
            var size = Math.Abs(value);
            if (size == 0) return "0";
            if (size < 1e-3 || size >= 1e7)
                return value.ToString(figures == 1 ? "0E+0" : "0." + new string('#', figures - 1) + "E+0", CultureInfo.InvariantCulture);
            var decimals = figures - 1 - (int)Math.Floor(Math.Log10(size));
            if (decimals >= 0)
            {
                var rounded = Math.Round(value, decimals, MidpointRounding.AwayFromZero);
                return rounded.ToString(decimals == 0 ? "0" : "0." + new string('#', decimals), CultureInfo.InvariantCulture);
            }
            if (figures >= 4) return Math.Round(value, 0, MidpointRounding.AwayFromZero).ToString("0", CultureInfo.InvariantCulture);
            var unit = Math.Pow(10, -decimals);
            return (Math.Round(value / unit, MidpointRounding.AwayFromZero) * unit).ToString("0", CultureInfo.InvariantCulture);
        }
        // A share as a percentage; a present gas never reads 0% or, beside another gas, 100%.
        internal static string Percent(double fraction, int figures, bool knownPresent = false)
        {
            if (fraction == 0 && knownPresent) return "below numeric range";
            var text = Friendly(fraction * 100, figures);
            return (fraction < 1 && text == "100" ? "<100" : fraction > 0 && text == "0" ? "<0.001" : text) + "%";
        }
        internal static string Kilopascals(double pascals, int figures, bool knownPresent = false) =>
            pascals == 0 && knownPresent ? "below numeric range kPa" : Friendly(pascals / 1000, figures) + " kPa";
    }

    internal static class MixturePresentationText
    {
        internal static string PositiveNumber(double number, bool knownPresent)
            => number == 0 && knownPresent ? "below numeric range" : number.ToString("G8", CultureInfo.InvariantCulture);
        internal static string Percent(double fraction, bool knownPresent = false)
        {
            if (fraction == 0 && knownPresent) return "below numeric range";
            var text = (fraction * 100).ToString("G6", CultureInfo.InvariantCulture);
            if (fraction < 1 && text == "100") return "<100%";
            return text + "%";
        }
    }

    /// <summary>Immutable read-only projection. Composition and warnings are independent of rendering colors.</summary>
    internal sealed class MixturePresentationData
    {
        private readonly MixturePresentationModel model;
        internal MixtureThermodynamicReading? ThermodynamicReading { get; }
        internal MixtureConstituentValue[] Values { get; }
        internal int GasConstituentCount { get; }
        private readonly bool patternEnabled;
        private readonly double patternContrast;
        private readonly double worldGasWeight = 1, liquidR, liquidG, liquidB;
        public bool HasPhaseVolumeAppearance { get; }
        private string? displayName;
        private IReadOnlyList<MixtureConstituentPresentation>? constituents, gasConstituents;
        private IReadOnlyList<string>? warnings;
        public string MaterialModelVersion => model.MaterialModelVersion;
        public string MaterialModelFingerprint => model.MaterialModelFingerprint;
        public string DisplayName
        {
            get
            {
                var existing = Volatile.Read(ref displayName); if (existing != null) return existing;
                var created = model.Name(Constituents, BreathingStatus, LiquidVolumeFraction); return Interlocked.CompareExchange(ref displayName, created, null) ?? created;
            }
        }
        public IReadOnlyList<MixtureConstituentPresentation> Constituents
        {
            get
            {
                var existing = Volatile.Read(ref constituents); if (existing != null) return existing;
                var created = model.BuildRows(this); return Interlocked.CompareExchange(ref constituents, created, null) ?? created;
            }
        }
        public IReadOnlyList<MixtureConstituentPresentation> GasConstituents
        {
            get
            {
                var existing = Volatile.Read(ref gasConstituents); if (existing != null) return existing;
                var all = Constituents;
                var created = all.Count == GasConstituentCount ? all : Array.AsReadOnly(all.Where(row => row.Phase == NativeMatterPhase.Gas).ToArray());
                return Interlocked.CompareExchange(ref gasConstituents, created, null) ?? created;
            }
        }
        public double TotalMassKg { get; }
        public double GasMassKg { get; }
        public double GasMoles { get; }
        public double TemperatureKelvin { get; }
        /// <summary>Total ideal-gas headspace pressure; this projection does not assign liquid mechanical pressure.</summary>
        public double TotalPressurePa { get; }
        public double GasPressurePa => TotalPressurePa;
        public double GasVolumeCubicMetres { get; }
        public double GasDensityKgPerCubicMetre { get; }
        public double LiquidVolumeFraction { get; }
        public double OxygenMoleFraction { get; }
        public double OxygenPartialPressurePa { get; }
        public double Co2MoleFraction { get; }
        public double Co2PartialPressurePa { get; }
        /// <summary>The toxic gases' share of gas moles together.</summary>
        public double ToxicMoleFraction { get; }
        public BreathingFailure Failures { get; }
        public bool IsBreathable => Failures == BreathingFailure.None;
        // A cell at least half liquid by volume is liquid in ONI's grid; its
        // gas is a headspace (duplicants still breathe it, ColonyOwner).
        public string BreathingStatus => IsBreathable ? (GasConstituentCount > 0 && LiquidVolumeFraction >= MixturePresentationModel.LiquidDominantVolumeFraction ? "Breathable headspace" : "Breathable") :
            (Failures & BreathingFailure.Vacuum) == 0 ? "Unsafe atmosphere" :
            GasConstituentCount == 0 && TotalMassKg > 0 ? "No gas phase / not breathable" : "Vacuum / no atmosphere";
        public IReadOnlyList<string> Warnings
        {
            get
            {
                if (Failures == BreathingFailure.None) return Array.Empty<string>();
                var existing = Volatile.Read(ref warnings); if (existing != null) return existing;
                IReadOnlyList<string> created = new ReadOnlyCollection<string>(model.Warnings(Failures, OxygenMoleFraction, Co2MoleFraction, OxygenPartialPressurePa, Co2PartialPressurePa, ToxicMoleFraction, Constituents));
                return Interlocked.CompareExchange(ref warnings, created, null) ?? created;
            }
        }
        public MixtureSrgbColor BaseColor { get; }
        public bool PatternEnabled => patternEnabled;
        public double PatternContrast => patternContrast;

        internal MixturePresentationData(MixturePresentationModel model, double totalMass,
            double gasMass, double gasMoles, FluidProperties properties,
            double gasVolume, double oxygen, double co2, BreathingFailure failures,
            MixtureConstituentValue[] values, int gasConstituentCount, MixtureVisualOptions options,
            MixtureThermodynamicReading? thermodynamicReading = null,
            double? oxygenPartialPressure = null, double? co2PartialPressure = null, double toxic = 0)
        {
            this.model = model; TotalMassKg = totalMass; ThermodynamicReading = thermodynamicReading;
            GasMassKg = gasMass; GasMoles = gasMoles; TemperatureKelvin = properties.Temperature;
            TotalPressurePa = properties.GasPressure; LiquidVolumeFraction = properties.LiquidFraction; GasVolumeCubicMetres = gasVolume;
            GasDensityKgPerCubicMetre = gasMass == 0 ? 0 : gasMass / gasVolume;
            FluidChecks.Nonnegative(GasDensityKgPerCubicMetre, nameof(GasDensityKgPerCubicMetre));
            OxygenMoleFraction = oxygen; OxygenPartialPressurePa = oxygenPartialPressure ?? oxygen * TotalPressurePa;
            Co2MoleFraction = co2; Co2PartialPressurePa = co2PartialPressure ?? co2 * TotalPressurePa;
            ToxicMoleFraction = toxic; Failures = failures;
            Values = values; GasConstituentCount = gasConstituentCount;
            patternEnabled = options.PatternEnabled; patternContrast = options.PatternContrast;
            if (thermodynamicReading != null && gasVolume > 0 && thermodynamicReading.LiquidVolumeCubicMetres > 0)
            {
                HasPhaseVolumeAppearance = true;
                worldGasWeight = gasVolume / thermodynamicReading.VolumeCubicMetres;
                foreach (var constituent in values)
                {
                    if (constituent.Definition.Material.Phase != NativeMatterPhase.Liquid) continue;
                    var weight = constituent.ThermodynamicPartialVolume!.Value / thermodynamicReading.VolumeCubicMetres;
                    liquidR += weight * constituent.Definition.LinearR;
                    liquidG += weight * constituent.Definition.LinearG;
                    liquidB += weight * constituent.Definition.LinearB;
                }
            }
            BaseColor = Blend(0, 0, false);
        }

        /// <summary>Smooth species-weighted 4-by-4-cell tile, anchored in world coordinates. No dominant-species switch.</summary>
        public MixtureSrgbColor ColorAt(double worldX, double worldY)
        {
            FluidChecks.Finite(worldX, nameof(worldX)); FluidChecks.Finite(worldY, nameof(worldY));
            return patternEnabled && patternContrast != 0 ? Blend(worldX % 4, worldY % 4, true) : BaseColor;
        }

        // Homogeneous, volume-averaged world colour. Gas composition colours
        // and their mole fractions remain separately available through ColorAt.
        // A partial volume supplies no liquid interface or surface geometry.
        public MixtureSrgbColor WorldFluidColorAt(double worldX, double worldY)
        {
            if (!HasPhaseVolumeAppearance) return ColorAt(worldX, worldY);
            FluidChecks.Finite(worldX, nameof(worldX)); FluidChecks.Finite(worldY, nameof(worldY));
            return Blend(worldX % 4, worldY % 4, patternEnabled && patternContrast != 0, true);
        }

        private MixtureSrgbColor Blend(double x, double y, bool textured, bool phaseVolumes = false)
        {
            var r = phaseVolumes ? liquidR : 0; var g = phaseVolumes ? liquidG : 0; var b = phaseVolumes ? liquidB : 0;
            var gasWeight = phaseVolumes ? worldGasWeight : 1;
            foreach (var species in Values)
            {
                var style = species.Definition.Pattern; if (style == null) continue;
                var modulation = textured ? 1 + patternContrast * style.Signal(x, y) : 1;
                r += gasWeight * species.GasFraction * style.R * modulation;
                g += gasWeight * species.GasFraction * style.G * modulation;
                b += gasWeight * species.GasFraction * style.B * modulation;
            }
            return MixtureSrgbColor.Linear(r, g, b);
        }
    }

    /// <summary>One source/revision label over shared immutable composition, warning and appearance analysis.</summary>
    public sealed class MixturePresentation
    {
        private readonly MixturePresentationData data;
        private string? sourceId;
        private readonly int cellIndex;
        public long Revision { get; }
        public string SourceId
        {
            get
            {
                var existing = Volatile.Read(ref sourceId); if (existing != null) return existing;
                var created = "owned-cell:" + cellIndex.ToString(CultureInfo.InvariantCulture);
                return Interlocked.CompareExchange(ref sourceId, created, null) ?? created;
            }
        }
        public bool IsReadOnly => true;
        public string MaterialModelVersion => data.MaterialModelVersion;
        public string MaterialModelFingerprint => data.MaterialModelFingerprint;
        /// <summary>Supplied actual-EOS facts, if this view came from Describe(reading); no completed-frame authority is implied.</summary>
        public MixtureThermodynamicReading? ThermodynamicReading => data.ThermodynamicReading;
        public double? MechanicalPressurePa => data.ThermodynamicReading?.MechanicalPressurePa;
        public string DisplayName => data.DisplayName;
        public IReadOnlyList<MixtureConstituentPresentation> Constituents => data.Constituents;
        public IReadOnlyList<MixtureConstituentPresentation> GasConstituents => data.GasConstituents;
        public double TotalMassKg => data.TotalMassKg;
        public double GasMassKg => data.GasMassKg;
        public double GasMoles => data.GasMoles;
        public double TemperatureKelvin => data.TemperatureKelvin;
        public double TotalPressurePa => data.TotalPressurePa;
        public double GasPressurePa => data.GasPressurePa;
        public double GasVolumeCubicMetres => data.GasVolumeCubicMetres;
        public double GasDensityKgPerCubicMetre => data.GasDensityKgPerCubicMetre;
        public double LiquidVolumeFraction => data.LiquidVolumeFraction;
        public double OxygenMoleFraction => data.OxygenMoleFraction;
        public double OxygenPartialPressurePa => data.OxygenPartialPressurePa;
        public double Co2MoleFraction => data.Co2MoleFraction;
        public double Co2PartialPressurePa => data.Co2PartialPressurePa;
        // The toxic gases' share of gas moles together (0 without toxic gas
        // identities). Internal: the golden reading digests cover every public property.
        internal double ToxicGasMoleFraction => data.ToxicMoleFraction;
        public BreathingFailure Failures => data.Failures;
        public bool IsBreathable => data.IsBreathable;
        public string BreathingStatus => data.BreathingStatus;
        public IReadOnlyList<string> Warnings => data.Warnings;
        public MixtureSrgbColor BaseColor => data.BaseColor;
        public bool HasPhaseVolumeAppearance => data.HasPhaseVolumeAppearance;
        public bool PatternEnabled => data.PatternEnabled;
        public double PatternContrast => data.PatternContrast;
        internal MixturePresentation(MixturePresentationData data, long revision, string sourceId)
        { this.data = data; Revision = revision; this.sourceId = sourceId; cellIndex = -1; }

        internal MixturePresentation(MixturePresentationData data, long revision, int cellIndex)
        { this.data = data; Revision = revision; this.cellIndex = cellIndex; }

        public MixtureSrgbColor ColorAt(double worldX, double worldY) => data.ColorAt(worldX, worldY);
        public MixtureSrgbColor WorldFluidColorAt(double worldX, double worldY) => data.WorldFluidColorAt(worldX, worldY);
    }

    internal sealed class MixturePatternStyle
    {
        internal double R { get; }
        internal double G { get; }
        internal double B { get; }
        private readonly double phaseX, phaseY;
        private readonly int harmonicX, harmonicY;
        internal MixturePatternStyle(string materialId, MixtureSrgbColor color)
        {
            R = MixtureSrgbColor.ToLinear(color.R); G = MixtureSrgbColor.ToLinear(color.G); B = MixtureSrgbColor.ToLinear(color.B);
            // FNV-1a over UTF-16 code units is fixed across processes and platforms,
            // unlike string.GetHashCode. Pattern identity never depends on rank.
            uint hash = 2166136261;
            foreach (var character in materialId) { hash ^= character; hash = unchecked(hash * 16777619); }
            phaseX = (hash & 1023) * (2 * Math.PI / 1024);
            phaseY = ((hash >> 10) & 1023) * (2 * Math.PI / 1024);
            harmonicX = 1 + (int)((hash >> 20) & 1); harmonicY = 1 + (int)((hash >> 21) & 1);
        }
        internal double Signal(double x, double y) => Math.Cos(x * Math.PI / 2 * harmonicX + phaseX) * Math.Cos(y * Math.PI / 2 * harmonicY + phaseY);
    }

    internal sealed class MixtureResolvedMaterial
    {
        internal FluidMaterial Material { get; }
        internal MixtureSpeciesStyle Style { get; }
        internal MixturePatternStyle? Pattern { get; }
        internal double LinearR { get; }
        internal double LinearG { get; }
        internal double LinearB { get; }
        internal double? ContaminantLimit { get; }
        // Oxygen for breathing: the oxygen identity and the gases counted as oxygen.
        internal bool IsOxygen { get; }
        internal bool IsCo2 { get; }
        internal bool IsToxic { get; }
        internal MixtureResolvedMaterial(FluidMaterial material, MixtureSpeciesStyle style, double? limit, bool oxygen, string co2Id, bool toxic)
        {
            Material = material; Style = style; ContaminantLimit = limit;
            if (material.Phase == NativeMatterPhase.Gas) Pattern = new MixturePatternStyle(material.Id, style.Color);
            LinearR = Pattern?.R ?? MixtureSrgbColor.ToLinear(style.Color.R);
            LinearG = Pattern?.G ?? MixtureSrgbColor.ToLinear(style.Color.G);
            LinearB = Pattern?.B ?? MixtureSrgbColor.ToLinear(style.Color.B);
            IsOxygen = oxygen; IsCo2 = material.Id == co2Id; IsToxic = toxic;
        }
    }

    internal readonly struct MixtureConstituentValue
    {
        internal MixtureResolvedMaterial Definition { get; }
        internal double MassKg { get; }
        internal double Moles { get; }
        internal double GasFraction { get; }
        internal double? ThermodynamicPartialVolume { get; }
        internal double? SuppliedPartialPressure { get; }
        internal MixtureConstituentValue(MixtureResolvedMaterial definition, double mass, double moles, double fraction = 0,
            double? thermodynamicPartialVolume = null, double? suppliedPartialPressure = null)
        {
            Definition = definition; MassKg = mass; Moles = moles; GasFraction = fraction;
            ThermodynamicPartialVolume = thermodynamicPartialVolume; SuppliedPartialPressure = suppliedPartialPressure;
        }
    }

    public sealed partial class MixturePresentationModel
    {
        /// <summary>The liquid volume share from which liquid fills most of a cell: it is then named first, and a breathable
        /// gas above it is reported as gas over liquid. (Since 1.13.0 ONI's grid shows a cell's liquid from
        /// <see cref="MeaningfulLiquidVolumeFraction"/>.)</summary>
        public const double LiquidDominantVolumeFraction = .5;
        /// <summary>Liquid below this share of a cell's volume (about 10 g of water) is a trace: names and friendly readings leave it out,
        /// and ONI's grid shows the cell's gas. From this share on the grid shows the liquid (the owner's projection).</summary>
        public const double MeaningfulLiquidVolumeFraction = 1e-5;
        private readonly FluidMaterialCatalog catalog;
        private readonly IReadOnlyDictionary<string, MixtureSpeciesStyle> styles;
        private readonly IReadOnlyDictionary<string, double> contaminantLimits;
        private readonly AtmosphereSettings settings;
        private readonly MixtureVisualOptions options;
        private readonly string oxygenId, co2Id;
        private readonly string[] toxicIds, oxygenEquivalentIds;
        // Shared only by WithVisualOptions descendants. A new constructor has
        // its own definitions identity even if some current readings coincide.
        private object definitionsIdentity = new object();
        private readonly Dictionary<string, MixtureResolvedMaterial> resolvedMaterials = new Dictionary<string, MixtureResolvedMaterial>(StringComparer.Ordinal);
        private readonly ConditionalWeakTable<FluidInventory, CachedAnalysis> analysisCache = new ConditionalWeakTable<FluidInventory, CachedAnalysis>();
        private static readonly ConditionalWeakTable<FluidInventory, CachedAnalysis>.CreateValueCallback CreateAnalysisCache = _ => new CachedAnalysis();
        public string MaterialModelVersion => catalog.Version;
        public string MaterialModelFingerprint => catalog.Fingerprint;
        public string OxygenMaterialId => oxygenId;
        public string CarbonDioxideMaterialId => co2Id;
        public bool HardMode => settings.HardMode;
        public double MinimumOxygenFraction => settings.MinimumOxygenFraction;
        public double MaximumOxygenFraction => settings.MaximumOxygenFraction;
        public double MinimumOxygenPartialPressurePa => settings.MinimumOxygenPartialPressurePa;
        public double MaximumCo2Fraction => settings.MaximumCo2Fraction;
        public double MaximumCo2PartialPressurePa => settings.MaximumCo2PartialPressurePa;
        public bool EnforceCarbonDioxideLimits => settings.EnforceCarbonDioxideLimits;
        public double MaximumToxicGasFraction => settings.MaximumToxicGasFraction;
        /// <summary>Explicit per-gas contaminant mole-fraction limits.</summary>
        public IReadOnlyDictionary<string, double> ContaminantMoleFractionLimits => contaminantLimits;
        /// <summary>Gases whose shares add up against the toxic gas limit.</summary>
        public IReadOnlyList<string> ToxicGasMaterialIds => toxicIds;
        /// <summary>Gases counted as oxygen for breathing besides the oxygen identity (polluted oxygen in the game).</summary>
        public IReadOnlyList<string> OxygenEquivalentMaterialIds => oxygenEquivalentIds;
        public IReadOnlyList<string> GasMaterialIds { get; }
        public IReadOnlyDictionary<string, MixtureSpeciesStyle> Styles => styles;
        public MixtureVisualOptions VisualOptions => options.Copy();
        public AtmosphereSettings BreathingSettings => AtmosphereSettings.FromJson(settings.ToJson());

        public MixturePresentationModel(FluidMaterialCatalog catalog, IEnumerable<MixtureSpeciesStyle> styles,
            AtmosphereSettings settings, string oxygenMaterialId, string carbonDioxideMaterialId,
            IReadOnlyDictionary<string, double>? contaminantMoleFractionLimits = null, MixtureVisualOptions? options = null,
            IEnumerable<string>? toxicGasMaterialIds = null, IEnumerable<string>? oxygenEquivalentMaterialIds = null)
        {
            this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
            if (styles == null) throw new ArgumentNullException(nameof(styles));
            if (settings == null) throw new ArgumentNullException(nameof(settings)); settings.Validate();
            this.settings = AtmosphereSettings.FromJson(settings.ToJson()); this.options = (options ?? new MixtureVisualOptions()).Copy();
            FluidChecks.Identity(oxygenMaterialId, nameof(oxygenMaterialId)); FluidChecks.Identity(carbonDioxideMaterialId, nameof(carbonDioxideMaterialId));
            if (oxygenMaterialId == carbonDioxideMaterialId || catalog.Get(oxygenMaterialId).Phase != NativeMatterPhase.Gas ||
                catalog.Get(carbonDioxideMaterialId).Phase != NativeMatterPhase.Gas) throw new ArgumentException("Distinct gas identities for oxygen and carbon dioxide are required.");
            oxygenId = oxygenMaterialId; co2Id = carbonDioxideMaterialId;
            var definitions = new Dictionary<string, MixtureSpeciesStyle>(StringComparer.Ordinal);
            foreach (var style in styles)
            {
                if (style == null || definitions.ContainsKey(style.MaterialId)) throw new ArgumentException("Null or duplicate species style.");
                catalog.Get(style.MaterialId); definitions.Add(style.MaterialId, style);
            }
            foreach (var material in catalog.Materials.Values)
                if (!definitions.ContainsKey(material.Id)) throw new ArgumentException("Missing explicit species style for " + material.Id);
            this.styles = new ReadOnlyDictionary<string, MixtureSpeciesStyle>(definitions);
            GasMaterialIds = Array.AsReadOnly(catalog.Materials.Values.Where(material => material.Phase == NativeMatterPhase.Gas)
                .Select(material => material.Id).OrderBy(id => id, StringComparer.Ordinal).ToArray());
            var limits = new Dictionary<string, double>(StringComparer.Ordinal);
            if (contaminantMoleFractionLimits != null)
                foreach (var entry in contaminantMoleFractionLimits)
                {
                    FluidChecks.Nonnegative(entry.Value, "contaminant mole-fraction limit");
                    if (entry.Value > 1 || catalog.Get(entry.Key).Phase != NativeMatterPhase.Gas) throw new ArgumentException("Contaminant limits require gas identities and fractions in [0,1].");
                    limits.Add(entry.Key, entry.Value);
                }
            contaminantLimits = new ReadOnlyDictionary<string, double>(limits);
            string[] Gases(IEnumerable<string>? ids, string what)
            {
                var result = (ids ?? Array.Empty<string>()).Distinct(StringComparer.Ordinal).OrderBy(id => id, StringComparer.Ordinal).ToArray();
                foreach (var id in result)
                    if (id == null || catalog.Get(id).Phase != NativeMatterPhase.Gas || id == oxygenId || id == co2Id)
                        throw new ArgumentException(what + " must be gases other than oxygen and carbon dioxide.");
                return result;
            }
            toxicIds = Gases(toxicGasMaterialIds, "Toxic gas identities");
            oxygenEquivalentIds = Gases(oxygenEquivalentMaterialIds, "Gases counted as oxygen");
            if (toxicIds.Intersect(oxygenEquivalentIds, StringComparer.Ordinal).Any()) throw new ArgumentException("A gas counted as oxygen cannot be toxic.");
            foreach (var material in catalog.Materials.Values)
                resolvedMaterials.Add(material.Id, new MixtureResolvedMaterial(material, definitions[material.Id],
                    limits.TryGetValue(material.Id, out var maximum) ? maximum : (double?)null,
                    material.Id == oxygenId || Array.IndexOf(oxygenEquivalentIds, material.Id) >= 0, co2Id, Array.IndexOf(toxicIds, material.Id) >= 0));
        }

        public MixturePresentationModel WithBreathingSettings(AtmosphereSettings breathingSettings) =>
            new MixturePresentationModel(catalog, styles.Values, breathingSettings, oxygenId, co2Id, contaminantLimits, options, toxicIds, oxygenEquivalentIds);

        public MixturePresentationModel WithVisualOptions(MixtureVisualOptions visualOptions)
        {
            if (visualOptions == null) throw new ArgumentNullException(nameof(visualOptions));
            var variant = new MixturePresentationModel(catalog, styles.Values, settings, oxygenId, co2Id, contaminantLimits, visualOptions, toxicIds, oxygenEquivalentIds);
            variant.definitionsIdentity = definitionsIdentity;
            return variant;
        }

        /// <summary>True only for models related through WithVisualOptions, which preserves all material, palette and assessment definitions.</summary>
        public bool IsVisualVariantOf(MixturePresentationModel other)
            => other != null && ReferenceEquals(definitionsIdentity, other.definitionsIdentity);

        internal void RequireCatalog(ColonyFrameSnapshot frame)
        {
            if (frame.MaterialModelVersion != catalog.Version || frame.MaterialModelFingerprint != catalog.Fingerprint)
                throw new InvalidOperationException("Presentation and inventory must use the same explicit material model.");
        }

        public MixturePresentation Describe(FluidInventory inventory, double volumeCubicMetres, long revision = 0, string sourceId = "inventory")
        {
            if (inventory == null) throw new ArgumentNullException(nameof(inventory));
            FluidChecks.Positive(volumeCubicMetres, nameof(volumeCubicMetres)); FluidChecks.Identity(sourceId, nameof(sourceId));
            if (revision < 0) throw new ArgumentOutOfRangeException(nameof(revision));
            return new MixturePresentation(analysisCache.GetValue(inventory, CreateAnalysisCache).Get(this, inventory, volumeCubicMetres), revision, sourceId);
        }

        /// <summary>Uses supplied actual-EOS facts without reconstructing heat, pressure or liquid volume from a bulk inventory.</summary>
        public MixturePresentation Describe(MixtureThermodynamicReading reading)
        {
            if (reading == null) throw new ArgumentNullException(nameof(reading));
            var values = new MixtureConstituentValue[reading.Constituents.Count];
            var oxygen = 0.0; var co2 = 0.0; var toxic = 0.0; var hasContaminant = false; var hasCo2 = false; var hasToxic = false;
            var oxygenPressure = 0.0; var co2Pressure = 0.0;
            var gasConstituentCount = 0; var index = 0;
            foreach (var entry in reading.Constituents)
            {
                if (!resolvedMaterials.TryGetValue(entry.MaterialId, out var resolved))
                    throw new InvalidOperationException("Unsupported fluid material: " + entry.MaterialId);
                if (resolved.Material.Phase != entry.Phase)
                    throw new InvalidOperationException("Thermodynamic constituent phase differs from its presentation definition: " + entry.MaterialId);
                // Moles use the canonical reading's M, which may intentionally differ
                // from the legacy catalog. The catalog supplies only ID/phase/style.
                var gas = entry.Phase == NativeMatterPhase.Gas;
                var fraction = gas ? entry.Moles / reading.GasMoles : 0;
                double? partialPressure = gas ? reading.GasPartialPressure(entry) : (double?)null;
                values[index++] = new MixtureConstituentValue(resolved, entry.MassKg, entry.Moles, fraction, entry.PartialVolumeCubicMetres, partialPressure);
                if (!gas) continue;
                ++gasConstituentCount;
                if (resolved.ContaminantLimit.HasValue && ExceedsLimit(resolved.ContaminantLimit.Value, fraction, true)) hasContaminant = true;
                if (resolved.IsOxygen) { oxygen += fraction; oxygenPressure += partialPressure!.Value; }
                if (resolved.IsCo2) { co2 = fraction; co2Pressure = partialPressure!.Value; hasCo2 = true; }
                if (resolved.IsToxic) { toxic += fraction; hasToxic = true; }
            }
            var failures = Assess(reading.GasMoles, oxygen, co2, hasContaminant, hasCo2, oxygenPressure, co2Pressure, toxic, hasToxic);
            var properties = new FluidProperties(reading.TemperatureKelvin, reading.GasPressurePa,
                reading.LiquidVolumeCubicMetres / reading.VolumeCubicMetres, null, NativeMatterPhase.Vacuum);
            var data = new MixturePresentationData(this, reading.TotalMassKg, reading.GasMassKg, reading.GasMoles,
                properties, reading.GasVolumeCubicMetres, oxygen, co2, failures, values, gasConstituentCount, options, reading, oxygenPressure, co2Pressure, toxic);
            return new MixturePresentation(data, reading.Revision, reading.SourceId);
        }

        private sealed class CachedAnalysis
        {
            private long firstVolume;
            private MixturePresentationData? first;
            private Dictionary<long, MixturePresentationData>? otherVolumes;
            internal MixturePresentationData Get(MixturePresentationModel model, FluidInventory inventory, double volume)
            {
                lock (this) return GetLocked(model, inventory, volume);
            }
            private MixturePresentationData GetLocked(MixturePresentationModel model, FluidInventory inventory, double volume)
            {
                var key = BitConverter.DoubleToInt64Bits(volume);
                if (first != null && firstVolume == key) return first;
                if (otherVolumes != null && otherVolumes.TryGetValue(key, out var cached)) return cached;
                var created = model.Analyze(inventory, volume);
                if (first == null) { firstVolume = key; first = created; }
                else if (otherVolumes != null && otherVolumes.Count == 3)
                { otherVolumes.Clear(); firstVolume = key; first = created; }
                else
                {
                    otherVolumes ??= new Dictionary<long, MixturePresentationData>(); otherVolumes.Add(key, created);
                }
                return created;
            }
        }

        internal MixturePresentation DescribeCell(FluidInventory inventory, double volume, long revision, int cell)
            => new MixturePresentation(analysisCache.GetValue(inventory, CreateAnalysisCache).Get(this, inventory, volume), revision, cell);

        private MixturePresentationData Analyze(FluidInventory inventory, double volumeCubicMetres)
        {
            // Preserve the catalog's summation order and constant-property equations,
            // but traverse the immutable sorted inventory only once. The captured
            // constituent values also serve rendering and lazy inspection.
            var values = inventory.MassesKg.Count == 0 ? Array.Empty<MixtureConstituentValue>() : new MixtureConstituentValue[inventory.MassesKg.Count];
            var gasMoles = 0.0; var gasMass = 0.0; var liquidVolume = 0.0;
            var gasConstituentCount = 0; var index = 0;
            var cv = 0.0; var offset = 0.0; var minimumTemperature = 0.0; var maximumTemperature = double.MaxValue;
            foreach (var entry in inventory.MassEntries)
            {
                if (!resolvedMaterials.TryGetValue(entry.Key, out var resolved)) throw new InvalidOperationException("Unsupported fluid material: " + entry.Key);
                var material = resolved.Material; var moles = entry.Value / material.MolarMassKgPerMol;
                FluidChecks.Nonnegative(moles, "constituent moles");
                values[index++] = new MixtureConstituentValue(resolved, entry.Value, moles);
                cv += entry.Value * material.SpecificHeatCvJoulesPerKgKelvin; offset += entry.Value * material.EnergyOffsetJoulesPerKg;
                minimumTemperature = Math.Max(minimumTemperature, material.MinimumTemperatureKelvin);
                maximumTemperature = Math.Min(maximumTemperature, material.MaximumTemperatureKelvin);
                if (material.Phase == NativeMatterPhase.Gas) { gasMoles += moles; gasMass += entry.Value; ++gasConstituentCount; }
                else liquidVolume += entry.Value / material.LiquidDensityKgPerCubicMetre;
            }
            FluidChecks.Nonnegative(gasMoles, "gas moles");
            var temperature = 0.0;
            if (inventory.TotalMassKg != 0)
            {
                temperature = (inventory.InternalEnergyJoules - offset) / cv;
                FluidChecks.Positive(temperature, "reconstructed temperature");
                if (temperature < minimumTemperature || temperature > maximumTemperature)
                    throw new InvalidOperationException("Temperature outside a declared material model.");
            }
            FluidChecks.Nonnegative(liquidVolume, "liquid volume");
            if (liquidVolume > volumeCubicMetres || (gasMoles > 0 && liquidVolume >= volumeCubicMetres))
                throw new InvalidOperationException("Fluid inventory exceeds cell volume or leaves no gas headspace.");
            var gasVolume = volumeCubicMetres - liquidVolume;
            var pressure = gasMoles == 0 ? 0 : gasMoles * FluidMaterialCatalog.GasConstantJoulesPerMolKelvin * temperature / gasVolume;
            FluidChecks.Nonnegative(pressure, "gas pressure");
            var oxygen = 0.0; var co2 = 0.0; var toxic = 0.0; var hasContaminant = false; var hasCo2 = false; var hasToxic = false;
            for (var i = 0; i < values.Length; ++i)
            {
                var value = values[i]; var resolved = value.Definition;
                if (resolved.Material.Phase != NativeMatterPhase.Gas) continue;
                var fraction = gasMoles == 0 ? 0 : value.Moles / gasMoles;
                values[i] = new MixtureConstituentValue(resolved, value.MassKg, value.Moles, fraction);
                if (resolved.ContaminantLimit.HasValue && ExceedsLimit(resolved.ContaminantLimit.Value, fraction, value.MassKg > 0)) hasContaminant = true;
                if (resolved.IsOxygen) oxygen += fraction;
                if (resolved.IsCo2) { co2 = fraction; hasCo2 = value.MassKg > 0; }
                if (resolved.IsToxic) { toxic += fraction; hasToxic |= value.MassKg > 0; }
            }
            var failures = Assess(gasMoles, oxygen, co2, hasContaminant, hasCo2, oxygen * pressure, co2 * pressure, toxic, hasToxic);
            var properties = new FluidProperties(temperature, pressure, liquidVolume / volumeCubicMetres, null, NativeMatterPhase.Vacuum);
            return new MixturePresentationData(this, inventory.TotalMassKg, gasMass, gasMoles,
                properties, gasVolume, oxygen, co2, failures, values, gasConstituentCount, options, toxic: toxic);
        }

        internal IReadOnlyList<MixtureConstituentPresentation> BuildRows(MixturePresentationData data)
        {
            var rows = new List<MixtureConstituentPresentation>(data.Values.Length);
            // Sum directly so a trace liquid is not lost to total minus gas.
            double liquidMass = 0;
            int liquidCount = 0;
            foreach (var value in data.Values)
            {
                if (value.Definition.Material.Phase != NativeMatterPhase.Liquid || value.MassKg <= 0) continue;
                liquidMass += value.MassKg;
                ++liquidCount;
            }
            foreach (var value in data.Values)
            {
                var resolved = value.Definition; var material = resolved.Material; var isGas = material.Phase == NativeMatterPhase.Gas;
                var limit = resolved.ContaminantLimit; var contaminant = isGas && limit.HasValue && ExceedsLimit(limit.Value, value.GasFraction, value.MassKg > 0);
                var toxic = isGas && resolved.IsToxic && value.MassKg > 0 && settings.ToxicLimitReached(data.ToxicMoleFraction, true);
                rows.Add(new MixtureConstituentPresentation(material.Id, resolved.Style.DisplayName, material.Phase, value.MassKg, value.Moles,
                    isGas ? value.GasFraction : (double?)null, isGas ? value.SuppliedPartialPressure ?? value.GasFraction * data.TotalPressurePa : (double?)null,
                    limit, isGas && value.GasFraction < options.MeaningfulGasMoleFraction, contaminant,
                    isGas ? data.GasConstituentCount > 1 : liquidCount > 1,
                    value.ThermodynamicPartialVolume, toxic,
                    material.Phase == NativeMatterPhase.Liquid && liquidMass > 0 ? value.MassKg / liquidMass : (double?)null));
            }
            rows.Sort((left, right) =>
            {
                var phase = PhaseOrder(left.Phase).CompareTo(PhaseOrder(right.Phase)); if (phase != 0) return phase;
                var amount = left.Phase == NativeMatterPhase.Gas ? right.GasMoleFraction!.Value.CompareTo(left.GasMoleFraction!.Value) : right.MassKg.CompareTo(left.MassKg);
                return amount != 0 ? amount : StringComparer.Ordinal.Compare(left.MaterialId, right.MaterialId);
            });
            return new ReadOnlyCollection<MixtureConstituentPresentation>(rows);
        }

        private static int PhaseOrder(NativeMatterPhase phase) => phase == NativeMatterPhase.Gas ? 0 : phase == NativeMatterPhase.Liquid ? 1 : 2;
        private static bool ExceedsLimit(double limit, double value, bool knownPresent) => AtmosphereSettings.ExceedsLimit(limit, value, knownPresent);

        // The colony's breathing rule (AtmosphereSettings.Assess) and any
        // explicit per-gas contaminant limit.
        private BreathingFailure Assess(double gasMoles, double oxygen, double co2, bool hasContaminant, bool hasCo2,
            double oxygenPartialPressure, double co2PartialPressure, double toxic = 0, bool hasToxic = false)
        {
            var result = settings.Assess(gasMoles, oxygen, oxygenPartialPressure, co2, co2PartialPressure, hasCo2, toxic, hasToxic);
            return result == BreathingFailure.Vacuum || !hasContaminant ? result : result | BreathingFailure.Contaminant;
        }

        internal List<string> Warnings(BreathingFailure failures, double oxygen, double co2, double oxygenPartialPressure,
            double co2PartialPressure, double toxic, IReadOnlyList<MixtureConstituentPresentation> rows)
        {
            var result = new List<string>();
            bool Has(BreathingFailure flag) => (failures & flag) != 0;
            var oxygenPresent = rows.Any(row => (row.MaterialId == oxygenId || Array.IndexOf(oxygenEquivalentIds, row.MaterialId) >= 0) && row.MassKg > 0);
            var co2Present = rows.Any(row => row.MaterialId == co2Id && row.MassKg > 0);
            // The reading precision: friendly kPa and percent, readings at the
            // player's significant figures and the colony's limits as chosen
            // (to four figures: a 15 kPa minimum never reads 20), or (0, exact
            // readings) every digit in Pa.
            var figures = options.ReadingSignificantFigures;
            string Share(double fraction, bool present = false) =>
                figures == 0 ? MixturePresentationText.Percent(fraction, present) : MixtureReadingText.Percent(fraction, figures, present);
            string ShareLimit(double fraction) => figures == 0 ? MixturePresentationText.Percent(fraction) : MixtureReadingText.Percent(fraction, 4);
            string Measured(double pascals, bool present) =>
                figures == 0 ? MixturePresentationText.PositiveNumber(pascals, present) + " Pa" : MixtureReadingText.Kilopascals(pascals, figures, present);
            string Limit(double pascals) => figures == 0 ? Number(pascals) + " Pa" : MixtureReadingText.Kilopascals(pascals, 4);
            if (Has(BreathingFailure.Vacuum)) result.Add("No gas is present; there is no breathable atmosphere.");
            if (Has(BreathingFailure.OxygenFractionLow)) result.Add("Oxygen fraction is too low: " + Share(oxygen, oxygenPresent) + "; minimum " + ShareLimit(settings.MinimumOxygenFraction) + ".");
            if (Has(BreathingFailure.OxygenFractionHigh)) result.Add("Oxygen fraction is too high: " + Share(oxygen, oxygenPresent) + "; maximum " + ShareLimit(settings.MaximumOxygenFraction) + ".");
            if (Has(BreathingFailure.OxygenPartialPressureLow)) result.Add("Oxygen partial pressure is too low: " + Measured(oxygenPartialPressure, oxygenPresent) + "; minimum " + Limit(settings.MinimumOxygenPartialPressurePa) + ".");
            if (Has(BreathingFailure.CarbonDioxideFractionHigh)) result.Add("Carbon dioxide fraction exceeds its limit: " + Share(co2, co2Present) + "; maximum " + ShareLimit(settings.MaximumCo2Fraction) + ".");
            if (Has(BreathingFailure.CarbonDioxidePartialPressureHigh)) result.Add("Carbon dioxide partial pressure exceeds its limit: " + Measured(co2PartialPressure, co2Present) + "; maximum " + Limit(settings.MaximumCo2PartialPressurePa) + ".");
            var toxicRows = rows.Where(row => row.Phase == NativeMatterPhase.Gas && row.MassKg > 0 && Array.IndexOf(toxicIds, row.MaterialId) >= 0).ToArray();
            if (Has(BreathingFailure.Contaminant) && settings.ToxicLimitReached(toxic, toxicRows.Length != 0))
                result.Add("Toxic gas fraction exceeds its limit: " + Share(toxic, true) + " (" +
                    string.Join(", ", toxicRows.Select(row => row.DisplayName)) + "); maximum " + ShareLimit(settings.MaximumToxicGasFraction) + ".");
            foreach (var row in rows.Where(row => row.ExceedsOwnLimit))
                result.Add("Contaminant limit exceeded: " + row.DisplayName + " " + (figures == 0 ? row.MolePercentText : Share(row.GasMoleFraction!.Value, row.MassKg > 0)) +
                    "; maximum " + ShareLimit(row.ContaminantMoleFractionLimit!.Value) + ".");
            return result;
        }

        // A wet cell names its liquid too, the phase that fills most of the
        // cell first (as ONI's grid shows it): "Water + Oxygen" for a cell
        // mostly water, "Oxygen + Water" for a damp one.
        internal string Name(IReadOnlyList<MixtureConstituentPresentation> rows, string status, double liquidFraction = 0)
        {
            var gases = rows.Where(row => row.Phase == NativeMatterPhase.Gas).ToArray();
            if (gases.Length == 0) return rows.Count == 0 ? status :
                (rows.Count == 1 ? rows[0].DisplayName + " (liquid)" : "Liquid mixture") + "\n" + status;
            string title;
            if (gases.Length == 1) title = gases[0].DisplayName;
            else
            {
                var meaningful = gases.Where(row => !row.IsTrace).Take(2).ToArray();
                if (meaningful.Length == 0) meaningful = gases.Take(2).ToArray();
                title = string.Join("–", meaningful.Select(row => row.DisplayName)) + " mixture";
                if (gases.Length > meaningful.Length) title += gases.Except(meaningful).All(row => row.IsTrace) ? " (+ traces)" : " (+ other gases)";
            }
            var liquids = rows.Where(row => row.Phase == NativeMatterPhase.Liquid && row.MassKg > 0).ToArray();
            if (liquids.Length != 0 && liquidFraction >= MeaningfulLiquidVolumeFraction)
            {
                var liquid = liquids.Length == 1 ? liquids[0].DisplayName : "Liquid mixture";
                title = liquidFraction >= LiquidDominantVolumeFraction ? liquid + " + " + title : title + " + " + liquid;
            }
            return title + "\n" + status;
        }

        private static string Number(double value) => value.ToString("G8", CultureInfo.InvariantCulture);

        public MixturePresentationFrame CaptureFrame(ColonyFrameSnapshot frame, IEnumerable<MixtureContainerSample>? containers = null)
            => new MixturePresentationFrame(this, frame, containers);

        public MixturePresentationFrame CaptureFrame(CoupledColonyFrame frame)
            => new MixturePresentationFrame(this, (frame ?? throw new ArgumentNullException(nameof(frame))).Projection, null, frame);
    }
}
