using System;
using System.Linq;
using HarmonyLib;
using UnityEngine;

namespace MixedAtmospheres.Oni
{
    internal static partial class ColonyScenarios
    {
        // In mixed air a wild plant stores several constituents on each
        // inhale but can exhale only one at a time. Stop its intake and let
        // those emissions settle before comparing the room and the plant.
        private static void WildWheezewort(int frame)
        {
            double InRoom(SimHashes element)
            {
                double kg = 0;
                for (var y = 1; y < Height; ++y)
                    for (var x = 0; x < Width; ++x) kg += SpeciesMass(Cell(x, y), element);
                return kg;
            }

            if (Once(0, "arena"))
            {
                PinColonySettings((SettingCatalog.SourceEnergy, "enthalpy"), (SettingCatalog.EvaporationBelowBoiling, true));
                wheezewort = null;
                Arena((x, y) => y == 0 ? (SimHashes.Granite, 1000f, 300f) : (SimHashes.Oxygen, 1.2f, 300f));
            }
            if (Once(4, "mix"))
                for (var y = 1; y < Height; ++y)
                    for (var x = 0; x < Width; ++x)
                        SimMessages.AddRemoveSubstance(Cell(x, y), SimHashes.CarbonDioxide,
                            CellEventLogger.Instance.OxygenModifierSimUpdate, .012f, 300, byte.MaxValue, 0);
            if (Once(8, "plant"))
            {
                recorded["oxygen"] = InRoom(SimHashes.Oxygen);
                recorded["carbon"] = InRoom(SimHashes.CarbonDioxide);
                recorded["temperature"] = GasTemperature(2);
                recorded["peak oxygen"] = recorded["peak carbon"] = 0;
                wheezewort = GameUtil.KInstantiate(Assets.GetPrefab(ColdBreatherConfig.ID),
                    Grid.CellToPosCBC(Cell(3, 1), Grid.SceneLayer.BuildingFront), Grid.SceneLayer.BuildingFront);
                wheezewort.SetActive(true);
            }
            if (wheezewort != null && frame < 150)
            {
                recorded["peak oxygen"] = Math.Max(recorded["peak oxygen"], Stored(wheezewort, SimHashes.Oxygen));
                recorded["peak carbon"] = Math.Max(recorded["peak carbon"], Stored(wheezewort, SimHashes.CarbonDioxide));
            }
            if (Once(150, "stop intake"))
            {
                Record("the wild plant took both gases", recorded["peak oxygen"] > 0 && recorded["peak carbon"] > 0,
                    $"peak oxygen {recorded["peak oxygen"]:G6} kg, carbon dioxide {recorded["peak carbon"]:G6} kg");
                wheezewort!.GetComponent<ElementConsumer>().EnableConsumption(false);
            }
            if (Once(175, "check mixed air and queue an exhale"))
            {
                void Check(SimHashes element, string key)
                {
                    var room = InRoom(element);
                    var held = Stored(wheezewort, element);
                    Record($"the wild plant returned its {element}", held < 1e-5 && Math.Abs(room + held - recorded[key]) < 1e-4,
                        $"{recorded[key]:G9} -> {room:G9} kg in room, {held:G6} kg held, row temperature {recorded["temperature"]:F2} -> {GasTemperature(2):F2} K");
                }
                Check(SimHashes.Oxygen, "oxygen");
                Check(SimHashes.CarbonDioxide, "carbon");
                // Issue a real exhale, cross the save barrier, then recreate
                // the loss of the transient field on load. An immediate second
                // exhale must wait for the first receipt to empty storage.
                var plant = wheezewort!.GetComponent<ColdBreather>();
                var exhale = AccessTools.Method(typeof(ColdBreather), "Exhale");
                wheezewort.GetComponent<Storage>().AddGasChunk(SimHashes.Oxygen, .125f, 300f, byte.MaxValue, 0, true, true);
                exhale.Invoke(plant, null);
                try { ColonySaveBarrier.Settle(); }
                finally { ColonySaveBarrier.SaveFinished(); }
                var owner = ColonyOwner.Checkpoint();
                var requests = ColonyCallbackRequests.Capture() ?? throw new InvalidOperationException("The save lost the plant's exhale.");
                var identity = ColonyCallbackRequests.Identify(plant);
                var entry = ColonyCallbackRequestImage.DecodeForRestore(requests, owner)
                    .Single(e => e.Kind == ColonyCallbackRequestImage.Emitted && e.Target?.CompareTo(identity) == 0);
                AccessTools.Field(typeof(ColdBreather), "lastEmitTag").SetValue(plant, Tag.Invalid);
                ColonyCallbackRequests.RestoreExhale(plant, entry.NativeIndex);
                exhale.Invoke(plant, null);
            }
            if (Once(190, "check restored exhale"))
            {
                var oxygen = InRoom(SimHashes.Oxygen) - recorded["oxygen"];
                var held = Stored(wheezewort, SimHashes.Oxygen);
                Record("a restored exhale releases its stored oxygen exactly once", held < 1e-5 && Math.Abs(oxygen - .125) < 1e-4,
                    $"oxygen added {oxygen:G9} kg, {held:G6} kg held");
                LedgersClosed("wild wheezewort");
                Finish();
            }
        }
    }
}
