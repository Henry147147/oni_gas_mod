using System;
using System.Collections.Generic;
using System.Reflection.Emit;
using HarmonyLib;

namespace MixedAtmospheres.Oni
{
    // An ordinary bank explodes by replacing the cell with a hotter copy
    // of its displayed element. In an owned cell that would erase every
    // hidden gas and liquid. Keep the explosion, debris and sound intact.
    [HarmonyPatch(typeof(Electrobank), nameof(Electrobank.Explode))]
    internal static class ColonyElectrobankHeat
    {
        private static void HeatCell(int cell, SimHashes element, CellElementEvent source, float mass, float temperature,
            byte disease, int germs, int callback, Electrobank bank)
        {
            if (ColonyOwner.Active && (ColonyRouting.Owned(cell) ?? ColonyOwner.OwnsFluidCell(cell)))
            {
                // Charge is in joules. ModifyEnergy takes kilojoules and
                // applies the heat to the actual contents of the cell.
                SimMessages.ModifyEnergy(cell, bank.Charge / 1000f, 9999f, SimMessages.EnergySourceID.Overheatable);
                return;
            }
            SimMessages.ReplaceElement(cell, element, source, mass, temperature, disease, germs, callback);
        }

        private static IEnumerable<CodeInstruction> Transpiler(IEnumerable<CodeInstruction> instructions)
        {
            var replace = AccessTools.Method(typeof(SimMessages), nameof(SimMessages.ReplaceElement));
            var heat = AccessTools.Method(typeof(ColonyElectrobankHeat), nameof(HeatCell));
            var calls = 0;
            foreach (var instruction in instructions)
            {
                if (!instruction.Calls(replace))
                {
                    yield return instruction;
                    continue;
                }
                instruction.opcode = OpCodes.Ldarg_0;
                instruction.operand = null;
                yield return instruction;
                yield return new CodeInstruction(OpCodes.Call, heat);
                ++calls;
            }
            if (calls != 1)
                throw new InvalidOperationException($"Expected one electrobank cell replacement, found {calls}.");
        }
    }
}
