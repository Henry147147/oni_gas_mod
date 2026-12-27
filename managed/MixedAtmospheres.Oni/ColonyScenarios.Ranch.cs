using System;
using System.Collections.Generic;
using System.Linq;
using HarmonyLib;
using UnityEngine;

namespace MixedAtmospheres.Oni
{
    internal static partial class ColonyScenarios
    {
        private static ScaleGrowthMonitor.Instance[] sheared = Array.Empty<ScaleGrowthMonitor.Instance>();
        private static Growing[] crops = Array.Empty<Growing>();

        private static float GasKg(SimHashes gas, double moles) =>
            (float)(moles * OniMolarMass.KgPerMol(ElementLoader.FindElementByHash(gas)));

        private static void Ranch(int frame)
        {
            void AddGas(SimHashes gas, double moles)
            {
                for (var y = 1; y < Height; ++y)
                    for (var x = 0; x < Width; ++x)
                        SimMessages.AddRemoveSubstance(Cell(x, y), gas, CellEventLogger.Instance.OxygenModifierSimUpdate,
                            GasKg(gas, moles), 298, byte.MaxValue, 0);
            }

            if (Once(0, "ranch"))
                Arena((x, y) => y == 0 ? (SimHashes.Granite, 1000f, 298f) : (SimHashes.Oxygen, GasKg(SimHashes.Oxygen, 24), 298f));
            if (Once(5, "mixed air")) AddGas(SimHashes.Hydrogen, 27);
            if (Once(9, "plant and spawn"))
            {
                Build(FloorLampConfig.ID, Cell(4, 1));
                crops = new[] { BasicSingleHarvestPlantConfig.ID, PrickleFlowerConfig.ID }
                    .Select((id, i) => SpawnPlant(id, Cell(2 + i * 3, 1)).GetComponent<Growing>()).ToArray();
                sheared = new[] { DreckoConfig.ID, DreckoPlasticConfig.ID }
                    .Select((id, i) => SpawnCreature(id, Cell(1 + i * 5, 1)).GetSMI<ScaleGrowthMonitor.Instance>()).ToArray();
            }
            if (Once(14, "shear"))
            {
                foreach (var monitor in sheared) monitor.Shear();
                foreach (var crop in crops) crop.OverrideMaturityLevel(.1f);
            }
            if (Once(40, "baseline"))
            {
                foreach (var m in sheared) recorded[m.gameObject.name] = m.scaleGrowth.value;
                foreach (var crop in crops) recorded[crop.name] = crop.PercentGrown();
            }
            if (Once(85, "regrowth"))
            {
                foreach (var m in sheared)
                {
                    var cell = Grid.PosToCell(m);
                    var h = ColonySensors.GasShare(cell, ElementLoader.FindElementByHash(SimHashes.Hydrogen));
                    Record(m.gameObject.name + " regrows scales in oxygen-dominant air by mass",
                        h >= .5 && h < .57 && Grid.Element[cell].id == SimHashes.Oxygen && m.scaleGrowth.value > recorded[m.gameObject.name],
                        $"hydrogen {h:P4}, shown {Grid.Element[cell].id}, scales {recorded[m.gameObject.name]} -> {m.scaleGrowth.value}");
                }
                foreach (var crop in crops)
                {
                    var p = crop.GetComponent<PressureVulnerable>();
                    Record(crop.name + " grows in the same room", p.IsNormal && p.testAreaElementSafe && crop.PercentGrown() > recorded[crop.name],
                        $"normal {p.IsNormal}, safe {p.testAreaElementSafe}, maturity {recorded[crop.name]} -> {crop.PercentGrown()}");
                }
                AddGas(SimHashes.Oxygen, 10);
            }
            if (Once(110, "diluted"))
                foreach (var m in sheared) recorded[m.gameObject.name] = m.scaleGrowth.value;
            if (Once(145, "stunted"))
            {
                foreach (var m in sheared)
                {
                    var h = ColonySensors.GasShare(Grid.PosToCell(m), ElementLoader.FindElementByHash(SimHashes.Hydrogen));
                    Record(m.gameObject.name + " stops regrowth below half hydrogen",
                        h > .4 && h < .5 && m.scaleGrowth.value == recorded[m.gameObject.name],
                        $"hydrogen {h:P4}, scales {recorded[m.gameObject.name]} -> {m.scaleGrowth.value}");
                }
                Finish();
            }
        }

        private static GasShareSensor? gasSensor, liquidSensor, copySensor;
        private static void ShareSensors(int frame)
        {
            // Individual sealed cells keep the prepared ratios fixed despite
            // buoyancy. Each contains both phases and two species per phase.
            var cells = new[] { Cell(1, 2), Cell(3, 2), Cell(5, 2) };
            void Add(SimHashes id, float kg)
            {
                foreach (var cell in cells)
                    SimMessages.AddRemoveSubstance(cell, id, CellEventLogger.Instance.OxygenModifierSimUpdate, kg, 298, byte.MaxValue, 0);
            }
            if (Once(0, "cells"))
                Arena((x, y) => cells.Contains(Cell(x, y)) ? (SimHashes.Oxygen, GasKg(SimHashes.Oxygen, 30), 298f) :
                    (SimHashes.Granite, 1000f, 298f));
            if (Once(5, "mix"))
            {
                Add(SimHashes.Hydrogen, GasKg(SimHashes.Hydrogen, 20));
                Add(SimHashes.Water, 30);
                Add(SimHashes.Brine, 70);
            }
            if (Once(9, "build"))
            {
                CheckShareUnlock(GasShareSensorConfig.ID, LogicElementSensorGasConfig.ID);
                CheckShareUnlock(LiquidShareSensorConfig.ID, LogicElementSensorLiquidConfig.ID);
                gasSensor = Build(GasShareSensorConfig.ID, cells[0]).GetComponent<GasShareSensor>();
                liquidSensor = Build(LiquidShareSensorConfig.ID, cells[1]).GetComponent<GasShareSensor>();
                copySensor = Build(LiquidShareSensorConfig.ID, cells[2]).GetComponent<GasShareSensor>();
            }
            if (Once(13, "gas")) SelectTool.Instance.Select(gasSensor!.GetComponent<KSelectable>(), true);
            if (Once(18, "gas picker")) PickShare(gasSensor!, SimHashes.Hydrogen);
            if (Once(23, "liquid")) SelectTool.Instance.Select(liquidSensor!.GetComponent<KSelectable>(), true);
            if (Once(28, "liquid picker")) PickShare(liquidSensor!, SimHashes.Water);
            if (Once(35, "signals"))
            {
                CheckShare(gasSensor!, 40, true, "hydrogen by moles");
                CheckShare(liquidSensor!, 30, true, "water by mass");
                CheckShare(copySensor!, 0, false, "no selection");
                var found = MixturePresentationRuntime.TryGetCell(cells[1], out var view);
                var hover = found ? string.Join(" ", MixtureInspection.FormatCompactComposition(view!)) : "";
                Record("mixed liquid hover shows mass percentages beside tile fill",
                    hover.Contains("30%") && hover.Contains("70%") && hover.Contains("by mass"), hover);
                liquidSensor!.Threshold = 35;
                liquidSensor.ActivateAboveThreshold = false;
                copySensor!.Trigger((int)GameHashes.CopySettings, liquidSensor.gameObject);
                SelectTool.Instance.Select(null, true);
            }
            if (Once(42, "copy"))
            {
                CheckShare(copySensor!, 30, true, "copied water below 35%");
                Record("copy settings transfers direction and threshold", !copySensor!.ActivateAboveThreshold && copySensor.Threshold == 35,
                    $"above {copySensor.ActivateAboveThreshold}, threshold {copySensor.Threshold}");
                Add(SimHashes.Water, 40);
                Add(SimHashes.Oxygen, GasKg(SimHashes.Oxygen, 50));
            }
            if (Once(55, "dilution"))
            {
                CheckShare(gasSensor!, 20, false, "diluted hydrogen");
                CheckShare(liquidSensor!, 50, false, "diluted brine");
                CheckShare(copySensor!, 50, false, "copied signal after dilution");
                Finish();
            }
        }

        private static void CheckShareUnlock(string id, string original)
        {
            var plan = TUNING.BUILDINGS.PLANORDER.Single(p => p.category == new HashedString("Automation"));
            var count = plan.buildingAndSubcategoryData.Count(pair => pair.Key == id);
            var tech = Db.Get().Techs.TryGetTechForTechItem(id);
            Record(id + " appears once in Automation with element sensor research",
                count == 1 && tech != null && tech == Db.Get().Techs.TryGetTechForTechItem(original),
                $"entries {count}, tech {tech?.Id}");
        }

        private static void CheckShare(GasShareSensor sensor, float percent, bool on, string name)
        {
            var signal = sensor.GetComponent<LogicPorts>().GetOutputValue(LogicSwitch.PORT_ID);
            Record(name, signal == (on ? 1 : 0) && Math.Abs(sensor.CurrentValue - percent) < .01,
                $"share {sensor.CurrentValue}, signal {signal}");
        }

        // Exercise the screens ONI actually offers for the selected building.
        private static void PickShare(GasShareSensor sensor, SimHashes element)
        {
            // Build 744825 predates the public side screen accessors.
            var screens = Traverse.Create(DetailsScreen.Instance).Field<List<DetailsScreen.SideScreenRef>>("sideScreens").Value
                .Select(reference => reference.screenInstance).Where(s => s != null && s.gameObject.activeSelf).ToArray();
            var threshold = screens.OfType<ThresholdSwitchSideScreen>().SingleOrDefault();
            var label = threshold == null ? "" : Traverse.Create(threshold).Field<LocText>("currentValue").Value.text;
            Record("current share label for " + element, label.Contains("%") && !label.Contains("MISSING"), label);
            var picker = screens.OfType<FilterSideScreen>().SingleOrDefault(s => s.isLogicFilter);
            var tag = ElementLoader.FindElementByHash(element).tag;
            var row = picker?.GetComponentsInChildren<SingleItemSelectionRow>(true).FirstOrDefault(r => r.tag == tag);
            if (row != null) row.Clicked(row);
            Record("choose " + element + " in the logic picker", row != null && row.IsSelected && sensor.GetComponent<Filterable>().SelectedTag == tag,
                $"picker {picker != null}, row {row != null}, selected {sensor.GetComponent<Filterable>().SelectedTag}");
        }

        private static void LiquidLock(int frame)
        {
            if (Once(0, "balanced water lock"))
                Arena((x, y) => x == 4 && y >= 2 ? (SimHashes.Unobtanium, 20000f, 298f) :
                    y <= 2 ? (SimHashes.Water, 1000f, 298f) : x < 4 ? (SimHashes.Oxygen, GasKg(SimHashes.Oxygen, 40), 298f) :
                    (SimHashes.Hydrogen, GasKg(SimHashes.Hydrogen, 40), 298f));
            if (Once(100, "seal"))
            {
                var crossed = 0.0;
                for (var y = 0; y < Height; ++y)
                    for (var x = 0; x < Width; ++x)
                        if (x != 4) crossed += SpeciesMass(Cell(x, y), x < 4 ? SimHashes.Hydrogen : SimHashes.Oxygen);
                Record("submerged passage separates equal-pressure gases", crossed < 1e-6 &&
                    SpeciesMass(Cell(4, 1), SimHashes.Water) > 950 && ArenaSpecies(SimHashes.Hydrogen) > .5 && ArenaSpecies(SimHashes.Oxygen) > 5,
                    $"crossed {crossed:G5} kg, under wall {SpeciesMass(Cell(4, 1), SimHashes.Water):G6} kg water");
                Finish();
            }
        }
    }
}
