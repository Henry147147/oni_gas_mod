using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;
using MixedAtmospheres.Core;

namespace MixedAtmospheres.Oni
{
    public static partial class MixtureInspection
    {
        private static string gasLayout = "C";
        private static int maxGases;

        internal static void SetGasDisplay(string layout, int maximum)
        {
            if (layout != "A" && layout != "B" && layout != "C") throw new ArgumentOutOfRangeException(nameof(layout));
            if (maximum < 0) throw new ArgumentOutOfRangeException(nameof(maximum));
            gasLayout = layout;
            maxGases = maximum;
        }

        // GasConstituents is ordered by decreasing mole share, then material ID.
        // A display cap never changes the denominator or the assessment.
        private static int GasCount(MixturePresentation reading, bool selected)
        {
            var gases = reading.GasConstituents;
            var count = maxGases == 0 ? gases.Count : Math.Min(maxGases, gases.Count);
            if (!selected)
                while (count > 0 && gases[count - 1].IsTrace) --count;
            return count;
        }

        private static readonly Dictionary<string, string> GasColors = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase)
        {
            ["Oxygen"] = "91E5FF", ["ContaminatedOxygen"] = "BCE5A3", ["Polluted_Oxygen"] = "BCE5A3",
            ["Hydrogen"] = "F7A7CE", ["CarbonDioxide"] = "CDBEFF", ["carbon_dioxide"] = "CDBEFF",
            ["ChlorineGas"] = "E0ED85", ["Chlorine"] = "E0ED85", ["Methane"] = "FFC088",
            ["Natural_Gas"] = "FFC088", ["SourGas"] = "F6A699", ["Sour_Gas"] = "F6A699",
            ["Steam"] = "B4C9FF", ["Nitrogen"] = "7BE2CF", ["Helium"] = "FFD990",
            ["RockGas"] = "FFA68B", ["SulfurGas"] = "F4DB76"
        };
        private static readonly string[] OtherColors =
            { "F1ABEB", "FFC98B", "90DDCC", "ACCAFF", "EDBE9F", "E2E999", "D2BCFF", "F899A6" };

        private static string GasColor(string id)
        {
            if (GasColors.TryGetValue(id, out var color)) return color;
            // Unknown or modded gases keep the same key when ranks or locales change.
            uint hash = 0;
            foreach (var c in id) hash = unchecked(hash * 31 + c);
            return OtherColors[hash % (uint)OtherColors.Length];
        }

        private const string OtherGasColor = "949CA9";
        private static string KeyDot(string color) => "<color=#" + color + ">•</color> ";

        // Round cumulative boundaries, not individual widths. Very small
        // shares can disappear from the strip but always keep their number.
        private static string GasBar(IReadOnlyList<MixtureConstituentPresentation> gases, int shown)
        {
            const int steps = 48;
            var bar = new StringBuilder("<mspace=0.26em>");
            var cursor = 0;
            double fraction = 0;
            for (var i = 0; i <= shown && cursor < steps; ++i)
            {
                var hidden = i == shown;
                if (!hidden) fraction += gases[i].GasMoleFraction!.Value;
                var end = hidden || i == gases.Count - 1 ? steps : Math.Min(steps, (int)Math.Round(steps * fraction));
                if (end <= cursor) continue;
                var color = hidden ? OtherGasColor : GasColor(gases[i].MaterialId);
                bar.Append("<mark=#").Append(color).Append("FF><color=#").Append(color).Append('>')
                    .Append('-', end - cursor).Append("</color></mark>");
                cursor = end;
            }
            return bar.Append("</mspace>").ToString();
        }

        private static string RemainingGases(IReadOnlyList<MixtureConstituentPresentation> gases, int shown)
        {
            double share = 0;
            for (var i = shown; i < gases.Count; ++i) share += gases[i].GasMoleFraction!.Value;
            var count = gases.Count - shown;
            var percent = MixtureReadingText.Percent(share, ExactReadings ? 4 : SignificantFigures, true);
            return (gasLayout == "C" ? KeyDot(OtherGasColor) : "") + "+" + count.ToString(CultureInfo.InvariantCulture) +
                (count == 1 ? " more gas · " : " more gases · ") + percent;
        }

        private static string GasName(MixtureConstituentPresentation gas) =>
            (gasLayout == "C" ? KeyDot(GasColor(gas.MaterialId)) : "") + ElementName(gas.DisplayName, true);

        internal static string PanelComposition(MixturePresentation reading)
        {
            if (Submerged(reading)) return "";
            var gases = reading.GasConstituents;
            var shown = GasCount(reading, false);
            if (shown == 0) return gases.Count == 0 ? (reading.TotalMassKg > 0 ? reading.DisplayName : "") : "Trace gases only";
            var result = new StringBuilder();
            for (var i = 0; i < shown; ++i)
            {
                if (i > 0) result.Append(" · ");
                result.Append(gases[i].DisplayName).Append(' ').Append(Percent(gases[i]));
            }
            if (shown < gases.Count && !gases[shown].IsTrace) result.Append(" · +").Append(gases.Count - shown).Append(" more");
            return result.ToString();
        }

        private static void AddHoverGases(List<string> result, MixturePresentation reading)
        {
            var gases = reading.GasConstituents;
            var shown = GasCount(reading, false);
            if (shown == 0)
            {
                if (gases.Count > 0) result.Add("Trace gases only · select for details");
                return;
            }
            if (gasLayout == "C" && gases.Count > 1) result.Add(GasBar(gases, shown));
            if (gasLayout == "B") result.Add("Gas<pos=15em>Mole %");
            for (var i = 0; i < shown; ++i)
            {
                var gas = gases[i];
                var gap = gasLayout == "A" || gas.DisplayName.Length > 20 ? " " : "<pos=15em>";
                result.Add(GasName(gas) + gap + Percent(gas) + (gasLayout == "B" ? "" : " by moles") +
                    (gas.IsContaminant ? " — toxic" : ""));
            }
            if (shown < gases.Count && !gases[shown].IsTrace) result.Add(RemainingGases(gases, shown));
        }

        // Only the in-game pixel review observer needs the unstyled text.
        internal static string PlainHoverLine(string line)
        {
            var text = System.Text.RegularExpressions.Regex.Replace(line, @"</?(?:mark|color|mspace|size|b)(?:=[^>]+)?>", "");
            return text.Replace("• ", "").Replace("<pos=15em>", " ");
        }

        private static string GasMass(double kg)
        {
            if (kg >= 1 || kg <= 0) return Number(kg) + " kg";
            if (kg >= .001) return Number(kg * 1e3) + " g";
            if (kg >= 1e-6) return Number(kg * 1e6) + " mg";
            if (kg >= 1e-9) return Number(kg * 1e9) + " µg";
            return Number(kg * 1e12) + " ng";
        }

        // Each detail label sizes itself from its contents. Percentage offsets
        // drift between labels, so use the same em stops for the header and rows.
        private const string GasShareColumn = "<pos=10em>", GasMassColumn = "<pos=15em>";

        private static string GasDetails(MixtureConstituentPresentation gas)
        {
            var name = GasName(gas);
            var share = Percent(gas);
            var note = (gas.IsTrace ? " (trace)" : "") + (gas.IsContaminant ? " · toxic" : "");
            var mass = ExactReadings ? gas.MassTextKg : GasMass(gas.MassKg);
            var amount = ExactReadings ? gas.MolesText : Amount(gas.Moles, gas, " mol");
            var pressure = !gas.PartialPressurePa.HasValue ? "Partial pressure unavailable" :
                ExactReadings ? gas.PartialPressureText : gas.PartialPressurePa.Value >= 1000
                    ? Amount(gas.PartialPressurePa.Value / 1000, gas, " kPa") : Amount(gas.PartialPressurePa.Value, gas, " Pa");
            var measurements = amount + " · " + pressure;
            if (ExactReadings) measurements += "\n" + Number(gas.MassKg * 1000) + " g";
            // Long translations and exact numbers need a separate line.
            if (gasLayout == "B" && !ExactReadings && gas.DisplayName.Length <= 14 && share.Length <= 7 && mass.Length <= 10)
                return name + GasShareColumn + share + GasMassColumn + mass + "\n" + measurements + note;
            if (gasLayout == "C" && !ExactReadings && gas.DisplayName.Length <= 18 && share.Length <= 8)
                return name + "<pos=14em>" + share + "\n" + mass + " · " + measurements + note;
            return name + note + "\n" + share + " by moles · " + mass + "\n" + measurements;
        }
    }
}
