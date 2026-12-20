using System;
using System.Collections.Generic;
using System.Reflection;
using HarmonyLib;

namespace MixedAtmospheres.Oni
{
    // Keep the brush's temperature units, limits and repeated-cell handling.
    // Only its final write assumes the displayed element is the whole cell.
    [HarmonyPatch(typeof(SandboxHeatTool), "OnPaintCell")]
    internal static class ColonySandboxHeat
    {
        internal static void HeatCell(int cell, SimHashes element, CellElementEvent source, float mass, float temperature,
            byte disease, int germs, int callback)
        {
            if (!ColonyOwner.Active || !(ColonyRouting.Owned(cell) ?? ColonyOwner.OwnsFluidCell(cell)))
            {
                SimMessages.ReplaceElement(cell, element, source, mass, temperature, disease, germs, callback);
                return;
            }

            var current = Grid.Temperature[cell];
            // Liquids reject a result even slightly below 1 K. Both the
            // displayed temperature and the energy message can round away
            // from zero by up to 2^-24 relative, so protect just that margin.
            double target = temperature;
            if (temperature < current)
                target = Math.Min(current, Math.Max(target, 1.0 + current / (1 << 23)));
            var count = ColonyOwner.Composition(cell, out var indices, out var masses);
            double joules = 0;
            for (var k = 0; k < count; ++k)
            {
                var material = ElementLoader.elements[(int)indices[k]];
                joules += ColonyBalance.Energy(material, masses[k], target) - ColonyBalance.Energy(material, masses[k], current);
            }
            // The sandbox brush clamps at 9999 K. The debug painter also
            // accepts higher temperatures. Allow for rounding to float kJ.
            if (joules != 0)
                SimMessages.ModifyEnergy(cell, (float)(joules / 1000), Math.Max(10000f, temperature + 1f),
                    joules > 0 ? SimMessages.EnergySourceID.DebugHeat : SimMessages.EnergySourceID.DebugCool);

            // ModifyEnergy has no completion callback. Setting no property
            // bits lets ONI acknowledge the brush normally, even in vacuum.
            if (callback != SimMessages.InvalidCallback) SimMessages.SetCellProperties(cell, 0, callback);
        }

        private static IEnumerable<CodeInstruction> Transpiler(IEnumerable<CodeInstruction> instructions)
            => ReplaceCall(instructions, AccessTools.Method(typeof(ColonySandboxHeat), nameof(HeatCell)));

        internal static IEnumerable<CodeInstruction> ReplaceCall(IEnumerable<CodeInstruction> instructions, MethodInfo heat)
        {
            var replace = AccessTools.Method(typeof(SimMessages), nameof(SimMessages.ReplaceElement));
            var calls = 0;
            foreach (var instruction in instructions)
            {
                if (instruction.Calls(replace))
                {
                    instruction.operand = heat;
                    ++calls;
                }
                yield return instruction;
            }
            if (calls != 1)
                throw new InvalidOperationException($"Expected one cell replacement for {heat.Name}, found {calls}.");
        }
    }

    // Paint and flood fill share this method. A player can ask to set
    // temperature alone, without replacing the element, mass or disease.
    [HarmonyPatch(typeof(DebugTool), nameof(DebugTool.DoReplaceSubstance))]
    internal static class ColonyDebugHeat
    {
        private static void PaintCell(int cell, SimHashes element, CellElementEvent source, float mass, float temperature,
            byte disease, int germs, int callback)
        {
            var menu = DebugPaintElementScreen.Instance;
            if (menu.paintTemperature.isOn && !menu.paintElement.isOn && !menu.paintMass.isOn &&
                !menu.paintDisease.isOn && !menu.paintDiseaseCount.isOn)
                ColonySandboxHeat.HeatCell(cell, element, source, mass, temperature, disease, germs, callback);
            else
                SimMessages.ReplaceElement(cell, element, source, mass, temperature, disease, germs, callback);
        }

        private static IEnumerable<CodeInstruction> Transpiler(IEnumerable<CodeInstruction> instructions)
            => ColonySandboxHeat.ReplaceCall(instructions, AccessTools.Method(typeof(ColonyDebugHeat), nameof(PaintCell)));
    }
}
