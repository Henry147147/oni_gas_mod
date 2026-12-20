using System;
using HarmonyLib;

namespace MixedAtmospheres.Oni
{
    internal static partial class ColonyScenarios
    {
        // Uprooting runs the death animation first. Immediate destruction
        // can vent storage in the same tick that the plant queues an exhale.
        private static void WheezewortRemoval(int frame)
        {
            if (Once(0, "arena"))
                Arena((x, y) => y == 0 ? (SimHashes.Granite, 1000f, 300f) : (SimHashes.Oxygen, 1.2f, 300f));

            void Remove(int start, bool instant)
            {
                var mode = instant ? "immediate deletion" : "uprooting";
                if (Once(start, "spawn for " + mode))
                    wheezewort = SpawnPlant(ColdBreatherConfig.ID, Cell(3, 1));
                if (Once(start + 20, "stop intake before " + mode))
                    wheezewort!.GetComponent<ElementConsumer>().EnableConsumption(false);
                if (Once(start + 35, "request exhale before " + mode))
                {
                    const float packet = .125f, extra = .03125f, other = .0625f;
                    var plant = wheezewort!.GetComponent<ColdBreather>();
                    var storage = wheezewort.GetComponent<Storage>();
                    var tag = AccessTools.Field(typeof(ColdBreather), "lastEmitTag");
                    if (storage.MassStored() > 0 || (Tag)tag.GetValue(plant) != Tag.Invalid)
                        throw new InvalidOperationException("The Wheezewort still has an earlier packet.");
                    recorded["oxygen"] = ArenaSpecies(SimHashes.Oxygen) + packet + extra;
                    recorded["carbon"] = ArenaSpecies(SimHashes.CarbonDioxide) + other;
                    storage.AddGasChunk(SimHashes.Oxygen, packet, 300f, byte.MaxValue, 0, true, true);
                    AccessTools.Method(typeof(ColdBreather), "Exhale").Invoke(plant, null);
                    Record("oxygen exhale is pending before " + mode,
                        (Tag)tag.GetValue(plant) == SimHashes.Oxygen.CreateTag() && Stored(wheezewort, SimHashes.Oxygen) == packet,
                        $"tag {tag.GetValue(plant)}, held {Stored(wheezewort, SimHashes.Oxygen):G9} kg");
                    // Only the pending packet belongs to its callback. Ordinary
                    // teardown must still vent the rest of both gases.
                    storage.AddGasChunk(SimHashes.Oxygen, extra, 300f, byte.MaxValue, 0, true, true);
                    storage.AddGasChunk(SimHashes.CarbonDioxide, other, 300f, byte.MaxValue, 0, true, true);
                    if (instant) Util.KDestroyGameObject(wheezewort);
                    else wheezewort.GetComponent<Uprootable>().Uproot();
                }
                if (Once(start + 50, "check gases after " + mode))
                {
                    var oxygen = ArenaSpecies(SimHashes.Oxygen);
                    var carbon = ArenaSpecies(SimHashes.CarbonDioxide);
                    Record(mode + " vents each stored packet once", wheezewort == null &&
                        Math.Abs(oxygen - recorded["oxygen"]) < 1e-4 && Math.Abs(carbon - recorded["carbon"]) < 1e-4,
                        $"plant removed {wheezewort == null}, oxygen {oxygen:G9}/{recorded["oxygen"]:G9} kg, CO2 {carbon:G9}/{recorded["carbon"]:G9} kg");
                }
            }
            Remove(6, false);
            Remove(65, true);
            if (Once(120, "check ledgers"))
            {
                LedgersClosed("Wheezewort removal");
                Finish();
            }
        }
    }
}
