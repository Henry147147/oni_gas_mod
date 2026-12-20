using System;
using System.Collections.Generic;
using UnityEngine;

namespace MixedAtmospheres.Oni
{
    internal static partial class ColonyScenarios
    {
        private static readonly List<GameObject> conductionPanels = new List<GameObject>();

        // Two 99/1 water packets straddle a float boundary. The first must fit
        // whole in the 2 kg the outlet shows. The second leaves less than half
        // a float step of exact room, which must not admit a second packet.
        // A third panel receives an isolated trace from a previous split.
        private static void MixedConductionPanel(int frame)
        {
            var flow = Game.Instance.liquidConduitFlow;
            ContactConductivePipeBridge.Instance Panel(int index) => conductionPanels[index].GetSMI<ContactConductivePipeBridge.Instance>();
            if (Once(0, "prepare an isolated conduction panel arena"))
            {
                PinColonySettings((SettingCatalog.EvaporationBelowBoiling, true), (SettingCatalog.SourceEnergy, "enthalpy"));
                conductionPanels.Clear();
                Arena((x, y) => (SimHashes.Vacuum, 0f, 300f));
            }
            if (Once(5, "build three conduction panels"))
                foreach (var row in new[] { 1, 3, 5 }) conductionPanels.Add(Build(ContactConductivePipeBridgeConfig.ID, Cell(3, row)));
            if (Once(7, "connect isolated panel ports"))
            {
                var paths = new List<List<int>>();
                for (var i = 0; i < conductionPanels.Count; ++i)
                {
                    paths.Add(new List<int> { Panel(i).inputCell });
                    paths.Add(new List<int> { Panel(i).outputCell });
                }
                Pipe(Game.Instance.liquidConduitSystem, LiquidConduitConfig.ID, paths.ToArray());
                conductionPanels[2].GetComponent<PrimaryElement>().Temperature = 80;
            }
            if (Once(14, "supply two mixed liquid packets"))
            {
                ColonyPipeRuntime.Start();
                ColonyConduits.SupplyControlInventory(flow, Panel(0).inputCell, Liquid(1.98f, .02f, 350, 0));
                ColonyConduits.SupplyControlInventory(flow, Panel(0).outputCell, Liquid(8, 0, 300, 0));
                ColonyConduits.SupplyControlInventory(flow, Panel(1).inputCell, Liquid(9.9f, .1f, 350, 0));
            }
            if (Once(26, "check the first flow and supply a blocked input"))
            {
                ColonyConduits.TryRead(flow, Panel(0).inputCell, out var left);
                ColonyConduits.TryRead(flow, Panel(0).outputCell, out var passed);
                var dirty = ColonyConduits.MaterialOf(SimHashes.DirtyWater).Id;
                Record("the panel moves the entire 99/1 packet into the displayed room", left.Count == 0 &&
                    passed.SpeciesMass(dirty) == .02f && PipeMoves.WithinBound(passed, 10f) && flow.GetContents(Panel(0).outputCell).mass == 10f,
                    $"left {left.Mass:R} kg, passed {passed.Mass:R} kg including {passed.SpeciesMass(dirty):R} kg polluted water");
                ColonyConduits.SupplyControlInventory(flow, Panel(1).inputCell, Liquid(.99f, .01f, 350, 0));

                // The exact heat available down to the body temperature is
                // 0.625 of one representable body step. Rounding up to a full
                // step before charging the liquid would take it below 0 K.
                var body = conductionPanels[2].GetComponent<PrimaryElement>();
                var capacity = body.GetComponent<Building>().Def.MassForTemperatureModification * body.Element.specificHeatCapacity;
                var next = BitConverter.Int32BitsToSingle(BitConverter.SingleToInt32Bits(body.Temperature) + 1);
                var mass = .625 * (next - body.Temperature) * capacity * 1000 / ((350 - body.Temperature) * ColonyConduits.MaterialOf(SimHashes.Water).HeatCapacity);
                recorded["panel body"] = body.Temperature;
                recorded["panel trace"] = mass;
                ColonyConduits.SupplyControlInventory(flow, Panel(2).inputCell, Liquid(.99 * mass, .01 * mass, 350, 0));
            }
            if (Once(40, "check backpressure and trace heat"))
            {
                ColonyConduits.TryRead(flow, Panel(1).inputCell, out var held);
                ColonyConduits.TryRead(flow, Panel(1).outputCell, out var full);
                Record("a full outlet refuses another mixed packet", held.Mass == (double).99f + .01f &&
                    full.Mass == (double)9.9f + .1f && flow.GetContents(Panel(1).outputCell).mass == 10f,
                    $"held {held.Mass:R} kg, outlet {full.Mass:R} kg");
                ColonyConduits.TryRead(flow, Panel(2).outputCell, out var passed);
                var temperature = passed.Temperature(ColonyConduits.Material);
                Record("a cold panel cannot draw more heat than the mixed trace holds", passed.Count == 2 &&
                    recorded["panel body"] < 100 && temperature >= recorded["panel body"] && temperature <= 350,
                    $"body {recorded["panel body"]:R} K, input {recorded["panel trace"]:R} kg, output {passed.Mass:R} kg at {temperature:R} K");
                Record("the panel run closes every pipe account", ColonyConduits.Audit(out var detail), detail);
                Finish();
            }
        }
    }
}
