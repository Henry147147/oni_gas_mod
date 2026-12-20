using System;
using System.Collections.Generic;
using UnityEngine;

namespace MixedAtmospheres.Oni
{
    internal static partial class ColonyScenarios
    {
        private static void MixedPipeTraceContact(int frame)
        {
            const float cold = 100, hot = 600;
            const double hydrogen = .00055, chlorine = .00045;
            var flow = Game.Instance.gasConduitFlow;
            if (Once(0, "isolate the radiant pipe")) Arena((x, y) => (SimHashes.Vacuum, 0f, 300f));
            if (Once(5, "build the radiant gas pipe"))
            {
                Pipe(Game.Instance.gasConduitSystem, "GasConduitRadiant", new List<int> { ThermalCell });
                mixedThermalBody = Grid.Objects[ThermalCell, (int)ObjectLayer.GasConduit].GetComponent<PrimaryElement>();
            }
            if (Once(10, "cool the pipe wall")) mixedThermalBody!.Temperature = cold;
            if (Once(16, "feed one gram of hot gas"))
            {
                ColonyConduits.StartControl();
                var mix = PipeInventory.Single(ColonyConduits.MaterialOf(SimHashes.Hydrogen), hydrogen, hot, 255, 0)
                    .Joined(PipeInventory.Single(ColonyConduits.MaterialOf(SimHashes.ChlorineGas), chlorine, hot, 255, 0));
                var body = mixedThermalBody!;
                recorded["wall"] = body.Temperature;
                recorded["capacity"] = (double)(body.GetComponent<Building>().Def.MassForTemperatureModification * body.Element.specificHeatCapacity) * 1000;
                recorded["energy"] = mix.Energy.Value;
                recorded["contacts"] = ColonyPipeContactHeat.Contacts;
                recorded["low"] = hot;
                ColonyConduits.SupplyControlInventory(flow, ThermalCell, mix);
                ColonyPipeContactHeat.StartControl();
            }
            if (frame <= 16) return;
            ColonyConduits.TryRead(flow, ThermalCell, out var contents);
            var temperature = contents.Temperature(ColonyConduits.Material);
            recorded["low"] = Math.Min(recorded["low"], temperature);
            if (Once(36, "check finite thermal contact"))
            {
                var final = mixedThermalBody!.Temperature;
                var bodyHeat = recorded["capacity"] * (final - recorded["wall"]);
                var fluidHeat = contents.Energy.Value - recorded["energy"];
                Record("the small mixture cools without crossing the cold wall",
                    recorded["wall"] == cold && recorded["low"] >= cold && temperature < hot && final > cold &&
                    ColonyPipeContactHeat.Contacts > recorded["contacts"],
                    $"minimum {recorded["low"]:R} K, final gas {temperature:R} K, wall {final:R} K");
                Record("the pipe and mixed gas exchange the same heat",
                    bodyHeat > 0 && fluidHeat < 0 && Math.Abs(bodyHeat + fluidHeat) < 1e-5,
                    $"wall {bodyHeat:R} J, gas {fluidHeat:R} J");
                Record("the mixed trace retains both gases",
                    contents.SpeciesMass(ColonyConduits.MaterialOf(SimHashes.Hydrogen).Id) == hydrogen &&
                    contents.SpeciesMass(ColonyConduits.MaterialOf(SimHashes.ChlorineGas).Id) == chlorine,
                    $"{contents.Mass:R} kg, {contents.Count} gases");
                Record("the small contact closes every pipe account", ColonyConduits.Audit(out var detail), detail);
                Finish();
            }
        }
    }
}
