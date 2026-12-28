using System;
using System.Linq;
using UnityEngine;

namespace MixedAtmospheres.Oni
{
    internal static partial class ColonyScenarios
    {
        // Two rows of isolated, single-cell chambers. Neither buoyancy nor a
        // neighbouring sensor can change the recipe under test.
        private static int Chamber(int i) => Cell(1 + 2 * (i % 4), 1 + 2 * (i / 4));
        private static void Chambers() => Arena((x, y) => x % 2 == 1 && (y == 1 || y == 3)
            ? (SimHashes.Vacuum, 0f, 0f) : (SimHashes.Granite, 1000f, 298f));

        private static void Dose(int cell, SimHashes element, float kg) =>
            SimMessages.AddRemoveSubstance(cell, element, CellEventLogger.Instance.OxygenModifierSimUpdate,
                kg, 298, byte.MaxValue, 0);

        private static void EmptyChamber(int cell) =>
            SimMessages.ReplaceElement(cell, SimHashes.Vacuum, CellEventLogger.Instance.SandBoxTool, 0, 0);

        private static void Choose(GameObject go, SimHashes element) =>
            go.GetComponent<Filterable>().SelectedTag = ElementLoader.FindElementByHash(element).tag;

        // First arena in the source game and the only one on load. Resolve
        // each building from the new grid, without retaining Unity references.
        private static GasShareSensor SavedSensor(int i)
        {
            var id = i == 0 ? GasShareSensorConfig.ID : LiquidShareSensorConfig.ID;
            var go = Grid.Objects[Chamber(i), (int)Assets.GetBuildingDef(id).ObjectLayer];
            if (go == null || go.GetComponent<Building>().Def.PrefabID != id)
                throw new InvalidOperationException($"Missing {id} in chamber {i}");
            return go.GetComponent<GasShareSensor>();
        }

        private static void SharePersistence()
        {
            var loading = ColonyRuntimeValidation.Settings?.Mode == "colony-owner-load";
            if (!loading)
            {
                if (Once(0, "seal the sensor cells")) Chambers();
                if (Once(5, "prepare three gases and three liquids"))
                {
                    for (int i = 0; i < 3; ++i)
                    {
                        var c = Chamber(i);
                        Dose(c, SimHashes.Hydrogen, GasKg(SimHashes.Hydrogen, 12));
                        Dose(c, SimHashes.Oxygen, GasKg(SimHashes.Oxygen, 20));
                        Dose(c, SimHashes.CarbonDioxide, GasKg(SimHashes.CarbonDioxide, 8));
                        Dose(c, SimHashes.Water, 10);
                        Dose(c, SimHashes.Brine, 15);
                        Dose(c, SimHashes.DirtyWater, 25);
                    }
                }
                if (Once(10, "build"))
                {
                    Build(GasShareSensorConfig.ID, Chamber(0));
                    Build(LiquidShareSensorConfig.ID, Chamber(1));
                    Build(LiquidShareSensorConfig.ID, Chamber(2));
                }
                if (Once(15, "configure"))
                {
                    Choose(SavedSensor(0).gameObject, SimHashes.Hydrogen);
                    SavedSensor(0).Threshold = 29.5f;
                    Choose(SavedSensor(1).gameObject, SimHashes.Brine);
                    SavedSensor(1).Threshold = 30.5f;
                    SavedSensor(1).ActivateAboveThreshold = false;
                }
                if (Once(20, "copy and edit independently"))
                {
                    SavedSensor(2).Trigger((int)GameHashes.CopySettings, SavedSensor(1).gameObject);
                    Choose(SavedSensor(1).gameObject, SimHashes.Water);
                }
            }
            if (Once(loading ? 8 : 27, "check settings and live signal"))
            {
                // The printing pod can be unavailable when Anchor runs during
                // load. Find the gas/liquid/liquid row by its layout alone.
                // Other arenas can have their own gas and liquid sensors.
                if (loading)
                {
                    var gas = (int)Assets.GetBuildingDef(GasShareSensorConfig.ID).ObjectLayer;
                    var liquid = (int)Assets.GetBuildingDef(LiquidShareSensorConfig.ID).ObjectLayer;
                    bool Has(int c, int layer, string id) =>
                        Grid.Objects[c, layer]?.GetComponent<Building>()?.Def.PrefabID == id;
                    var cell = Enumerable.Range(0, Grid.CellCount).Single(c =>
                        Has(c, gas, GasShareSensorConfig.ID) && Grid.CellColumn(c) + 4 < Grid.WidthInCells &&
                        Has(c + 2, liquid, LiquidShareSensorConfig.ID) && Has(c + 4, liquid, LiquidShareSensorConfig.ID));
                    Grid.CellToXY(cell, out var x, out var y);
                    x0 = x - 1;
                    y0 = y - 1;
                }
                var expected = new[] { SimHashes.Hydrogen, SimHashes.Water, SimHashes.Brine };
                for (var i = 0; i < expected.Length; ++i)
                {
                    var sensor = SavedSensor(i);
                    var tag = sensor.GetComponent<Filterable>().SelectedTag;
                    Record(expected[i] + " settings", tag == ElementLoader.FindElementByHash(expected[i]).tag &&
                        sensor.Threshold == (i == 0 ? 29.5f : 30.5f) && sensor.ActivateAboveThreshold == (i == 0),
                        $"tag {tag}, above {sensor.ActivateAboveThreshold}, threshold {sensor.Threshold}");
                    CheckShare(sensor, i == 1 ? 20 : 30, true, expected[i] + " signal");
                }
                if (!loading) { Finish(); return; }
                Record("restored sensor session", ColonyOwnerPersistence.Loads > 0, ColonyOwner.Status.Session.ToString());
                // A stale saved green signal cannot satisfy the following transitions.
                Dose(Chamber(0), SimHashes.Oxygen, GasKg(SimHashes.Oxygen, 20));
                Dose(Chamber(1), SimHashes.Water, 30);
                Dose(Chamber(2), SimHashes.Brine, 20);
            }
            if (loading && Once(17, "all outputs change after load"))
            {
                CheckShare(SavedSensor(0), 20, false, "hydrogen after loading");
                CheckShare(SavedSensor(1), 50, false, "water after loading");
                CheckShare(SavedSensor(2), 50, false, "brine after loading");
                Finish();
            }
        }

        private static void PhaseSensors()
        {
            // Each pair samples the same mixture with different sensor types.
            // The trace test straddles 0.1% by phase mass. Adding 20 kg of
            // liquid must not dilute the gas sensor, or vice versa.
            if (Once(0, "isolated phase sensors")) Chambers();
            if (Once(5, "place traces"))
                for (int i = 0; i < 8; ++i)
                {
                    Dose(Chamber(i), SimHashes.Oxygen, 1);
                    Dose(Chamber(i), SimHashes.CarbonDioxide, .0008f);
                    Dose(Chamber(i), SimHashes.Water, 20);
                    Dose(Chamber(i), SimHashes.Brine, .016f);
                }
            if (Once(10, "build sampling controls"))
            {
                foreach (var id in new[] { LogicElementSensorGasConfig.ID, LogicElementSensorLiquidConfig.ID,
                    LogicPressureSensorGasConfig.ID, LogicPressureSensorLiquidConfig.ID,
                    GasShareSensorConfig.ID, LiquidShareSensorConfig.ID, GasShareSensorConfig.ID, LiquidShareSensorConfig.ID })
                    Build(id, Chamber(powered.Count));
            }
            GasShareSensor Share(int i) => powered[i].GetComponent<GasShareSensor>();
            if (Once(14, "select and set thresholds"))
            {
                Choose(powered[0], SimHashes.CarbonDioxide);
                Choose(powered[1], SimHashes.Brine);
                for (int i = 2; i < 4; ++i)
                {
                    var sensor = powered[i].GetComponent<LogicPressureSensor>();
                    sensor.ActivateAboveThreshold = true;
                    sensor.Threshold = i == 2 ? .9f : 19;
                }
                Choose(powered[4], SimHashes.CarbonDioxide);
                Choose(powered[5], SimHashes.Brine);
                for (int i = 4; i < 8; ++i)
                {
                    Share(i).Threshold = .1f;
                    Share(i).ActivateAboveThreshold = false;
                }
            }
            void Sampling(bool tracePresent, float gas, float liquid)
            {
                for (int i = 0; i < 2; ++i)
                {
                    var signal = powered[i].GetComponent<LogicPorts>().GetOutputValue(LogicSwitch.PORT_ID);
                    Record((i == 0 ? "CO2" : "brine") + " element at " + gas + " kg gas",
                        signal == (tracePresent ? 1 : 0), $"signal {signal}");
                    var pressure = powered[i + 2].GetComponent<LogicPressureSensor>();
                    var expected = i == 0 ? gas : liquid;
                    Record((i == 0 ? "atmo" : "hydro") + " sensor at " + gas + " kg gas",
                        Math.Abs(pressure.CurrentValue - expected) < .0001 && pressure.IsSwitchedOn == (expected > 0),
                        $"observed {pressure.CurrentValue:R} kg, on {pressure.IsSwitchedOn}");
                }
            }
            if (Once(41, "below trace"))
            {
                Sampling(false, 1.0008f, 20.016f);
                CheckShare(Share(4), .0581f, true, "sub-trace CO2 by moles");
                CheckShare(Share(5), .07994f, true, "sub-trace brine by mass");
                CheckShare(Share(6), 0, false, "unconfigured gas below threshold stays red");
                CheckShare(Share(7), 0, false, "unconfigured liquid below threshold stays red");
                for (int i = 0; i < 8; ++i)
                {
                    Dose(Chamber(i), SimHashes.CarbonDioxide, .0004f);
                    Dose(Chamber(i), SimHashes.Brine, .008f);
                }
            }
            if (Once(68, "cross only the mass threshold for carbon dioxide"))
            {
                Sampling(true, 1.0012f, 20.024f);
                CheckShare(Share(4), .0872f, true, "CO2 still below 0.1 mole percent");
                CheckShare(Share(5), .11986f, false, "brine above 0.1 mass percent");
                for (int i = 0; i < 8; ++i) EmptyChamber(Chamber(i));
            }
            if (Once(95, "vacuum clears all eight sample windows"))
            {
                Sampling(false, 0, 0);
                CheckShare(Share(4), 0, true, "selected gas absent");
                CheckShare(Share(5), 0, true, "selected liquid absent");
                Dose(Chamber(4), SimHashes.CarbonDioxide, 1);
                Dose(Chamber(5), SimHashes.Brine, 50);
                Share(4).Threshold = Share(5).Threshold = 100;
                Share(4).ActivateAboveThreshold = true;
            }
            if (Once(102, "strict comparison at equality"))
            {
                CheckShare(Share(4), 100, false, "100 is not above 100");
                CheckShare(Share(5), 100, false, "100 is not below 100");
                Choose(powered[4], SimHashes.Oxygen);
                Choose(powered[5], SimHashes.Water);
                Share(4).Threshold = Share(5).Threshold = 0;
            }
            if (Once(109, "change selection while running"))
            {
                CheckShare(Share(4), 0, false, "zero is not above zero");
                CheckShare(Share(5), 0, false, "zero is not below zero");
                Finish();
            }
        }
    }
}
