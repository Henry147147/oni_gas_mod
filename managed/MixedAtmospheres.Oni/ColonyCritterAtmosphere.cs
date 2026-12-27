using HarmonyLib;

namespace MixedAtmospheres.Oni
{
    // The grid displays the heaviest constituent by total mass. Even an
    // equimolar hydrogen/oxygen room shows oxygen. Read the local gas share
    // above films, retaining the normal submerged-cell and off-world rules.
    [HarmonyPatch(typeof(ScaleGrowthMonitor), "IsInCorrectAtmosphere")]
    internal static class ColonyScaleGrowth
    {
        private static void Postfix(ScaleGrowthMonitor.Instance smi, ref bool __result)
        {
            if (smi.def.targetAtmosphere != SimHashes.Hydrogen) return;
            var cell = Grid.PosToCell(smi);
            if (!ColonyOwner.TryReadView(cell, out var view)) return;
            __result = view.LiquidFraction < ColonyAtmosphereReaders.LiquidCell &&
                ColonySensors.GasShare(cell, ElementLoader.FindElementByHash(SimHashes.Hydrogen)) >= .5;
        }
    }

    // A Parrotfish looks for two liquid cells under a supply of oxygen.
    // Keep the pool geometry and the prefab's minimum mass. Only the gas
    // the fish actually consumes contributes to that minimum.
    [HarmonyPatch(typeof(SurfaceAirConsumerMonitor.Instance), nameof(SurfaceAirConsumerMonitor.Instance.IsSurfaceLiquidCell))]
    internal static class ColonySurfaceAir
    {
        private static void Postfix(SurfaceAirConsumerMonitor.Instance __instance, int cell, ref bool __result)
        {
            if (!ColonyOwner.Active || !Grid.IsValidCell(cell) || !Grid.Element[cell].IsLiquid) return;
            var air = Grid.CellAbove(cell);
            if (!Grid.IsValidCell(air) || !ColonyOwner.TryReadView(air, out var view)) return;
            var below = Grid.CellBelow(cell);
            if (!Grid.IsValidCell(below) || !Grid.Element[below].IsLiquid) return;
            try
            {
                __result = false;
                if (view.LiquidFraction >= ColonyAtmosphereReaders.LiquidCell || (view.Flags & OniNativeColony.ViewGas) == 0) return;
                var count = ColonyOwner.Composition(air, out var indices, out var masses);
                for (var i = 0; i < count; ++i)
                {
                    if (ElementLoader.elements[(int)indices[i]].id != __instance.def.element) continue;
                    __result = masses[i] >= __instance.def.minimumMassThreshold;
                    return;
                }
            }
            catch (System.Exception error) { ColonyFault.Raise("surface air", error); }
        }
    }
}
