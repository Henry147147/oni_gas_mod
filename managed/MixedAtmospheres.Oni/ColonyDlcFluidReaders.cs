using System;
using System.Collections.Generic;
using System.Reflection.Emit;
using System.Threading;
using HarmonyLib;

namespace MixedAtmospheres.Oni
{
    // Pack readers share the owner's existing breathing rules and physical
    // liquid occupancy. Native recipe rates and chore/survival timers stay
    // in their original components.
    internal static class ColonyDlcFluidReaders
    {
        private static long aquaticReads,bionicSamples;
        internal static long AquaticReads=>Interlocked.Read(ref aquaticReads);
        internal static long BionicSamples=>Interlocked.Read(ref bionicSamples);
        internal static void Reset(){Interlocked.Exchange(ref aquaticReads,0);Interlocked.Exchange(ref bionicSamples,0);}
        internal static bool Liquid(int cell,float threshold,out bool result)
        {
            result=false;
            if(!ColonyOwner.TryReadView(cell,out var view))return false;
            Interlocked.Increment(ref aquaticReads);
            // A visible gas can coexist with substantial liquid. All liquid
            // phases contribute to the published physical volume fraction.
            result=(view.Flags&OniNativeColony.ViewLiquid)!=0&&view.LiquidFraction>=threshold;
            return true;
        }
        internal static void RefillRatio(int cell,MinionBrain brain,ref float ratio)
        {
            if(!ColonyOwner.Active||brain==null||brain.OxygenBreather==null||!Grid.IsValidCell(cell))return;
            var head=Grid.CellAbove(cell);
            if(!Grid.IsValidCell(head)||Grid.Solid[cell]||Grid.Solid[head]||Grid.IsTileUnderConstruction[cell]||Grid.IsTileUnderConstruction[head])return;
            var offsets=GasBreatherFromWorldProvider.DEFAULT_BREATHABLE_OFFSETS;
            var value=0f;var changed=false;
            foreach(var offset in offsets)
            {
                var sample=Grid.OffsetCell(cell,offset);
                if(!Grid.IsValidCell(sample)||!Grid.AreCellsInSameWorld(cell,sample))continue;
                bool breathable;
                if(ColonyOwner.TryReadBreathingCell(sample,out var mass,out _))
                {changed=true;Interlocked.Increment(ref bionicSamples);breathable=mass>0;}
                else breathable=Grid.Element[sample].HasTag(GameTags.Breathable);
                // Retain the game's denominator and binary32 addition order,
                // including invalid/foreign cells in the denominator.
                if(breathable)value+=1f/offsets.Length;
            }
            if(changed)ratio=value;
        }
    }
    // Pacu variants share the flopping chore but lack the aquatic survival
    // monitor. Its normal timer also handles rescue, storage and save/load.
    [HarmonyPatch(typeof(BasePacuConfig), nameof(BasePacuConfig.CreatePrefab))]
    internal static class PacuSurvivalPatch
    {
        private static void Postfix(UnityEngine.GameObject __result)
        {
            if (ColonyOwner.Available && GameplayPacks.ActiveUnsupported().Length == 0)
                __result.AddOrGetDef<AquaticCreatureSuffocationMonitor.Def>();
        }
    }

    [HarmonyPatch(typeof(Grid),nameof(Grid.IsSubstantialLiquidUnsafe))]
    internal static class ColonyAquaticHabitatPatch
    {
        private static bool Prefix(int cell,float threshold,ref bool __result)
        {
            try {if(!ColonyDlcFluidReaders.Liquid(cell,threshold,out var liquid))return true;__result=liquid;return false;}
            catch(Exception error){ColonyFault.Raise("aquatic liquid habitat reader",error);__result=false;return false;}
        }
    }
    [HarmonyPatch(typeof(AbsorbCellQuery),nameof(AbsorbCellQuery.GetAbsorbOxygenFlags))]
    internal static class ColonyBionicRefillScorePatch
    {
        private static void Postfix(int cell,MinionBrain brain,ref float breathableCellRatioInSample)
        {
            try {ColonyDlcFluidReaders.RefillRatio(cell,brain,ref breathableCellRatioInSample);}
            catch(Exception error){ColonyFault.Raise("bionic oxygen refill reader",error);breathableCellRatioInSample=0;}
        }
    }

    // The refill chore searches again after the duplicant arrives. Its own
    // reader must offer the same oxygen species and mass as the path query.
    [HarmonyPatch(typeof(BionicMassOxygenAbsorbChore), "GetBreathableMassInCell")]
    internal static class ColonyBionicAbsorbPatch
    {
        private static bool Prefix(int cell, ref SimHashes elementID, ref float __result)
        {
            try
            {
                if (!ColonyOwner.TryReadBreathingCell(cell, out var mass, out var element)) return true;
                elementID = element;
                __result = mass;
            }
            catch (Exception error)
            {
                ColonyFault.Raise("bionic oxygen intake", error);
                elementID = SimHashes.Vacuum;
                __result = 0;
            }
            return false;
        }
    }

    [HarmonyPatch(typeof(BionicMassOxygenAbsorbChore.Instance), nameof(BionicMassOxygenAbsorbChore.Instance.OnSimConsume))]
    internal static class ColonyBionicTankCreditPatch
    {
        // The game adds an emergency breathing allowance to the callback
        // when the tank is empty, even for an unsuccessful draw. The owner
        // removed only the received mass. Keep the chore's history, recovery
        // timers, overflow and tank-full signal in their normal order.
        private static float Credit(BionicOxygenTankMonitor.Instance tank, Sim.MassConsumedCallback adjusted,
            Sim.MassConsumedCallback receipt)
        {
            if (!ColonyOwner.Active) return tank.AddGas(adjusted);
            return receipt.mass > 0 ? tank.AddGas(receipt) : 0;
        }

        private static IEnumerable<CodeInstruction> Transpiler(IEnumerable<CodeInstruction> instructions, ILGenerator generator)
        {
            var add = AccessTools.Method(typeof(BionicOxygenTankMonitor.Instance), nameof(BionicOxygenTankMonitor.Instance.AddGas),
                new[] { typeof(Sim.MassConsumedCallback) });
            var credit = AccessTools.Method(typeof(ColonyBionicTankCreditPatch), nameof(Credit));
            var receipt = generator.DeclareLocal(typeof(Sim.MassConsumedCallback));
            yield return new CodeInstruction(OpCodes.Ldarg_1);
            yield return new CodeInstruction(OpCodes.Stloc, receipt);
            var calls = 0;
            foreach (var instruction in instructions)
            {
                if (!instruction.Calls(add))
                {
                    yield return instruction;
                    continue;
                }
                // Leave branch targets on the first instruction of the replacement.
                instruction.opcode = OpCodes.Ldloc;
                instruction.operand = receipt;
                yield return instruction;
                yield return new CodeInstruction(OpCodes.Call, credit);
                ++calls;
            }
            if (calls != 1)
                throw new InvalidOperationException($"Expected one bionic oxygen tank credit, found {calls}.");
        }
    }
}
