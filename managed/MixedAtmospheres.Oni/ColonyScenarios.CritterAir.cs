using UnityEngine;

namespace MixedAtmospheres.Oni
{
    internal static partial class ColonyScenarios
    {
        private static GameObject? airBee, airFish;

        // A Beeta over a wet floor and two pools, one with enough oxygen
        // hidden by CO2, one with over 2 kg of gas but too little oxygen.
        private static void CritterAir(int frame)
        {
            if (Once(0, "pools"))
                Arena((x, y) => x == 2 || x == 5 || y > 2 ? (SimHashes.Unobtanium, 20000f, 298f) :
                    x < 2 ? (SimHashes.CarbonDioxide, 1f, 298f) :
                    y < 2 ? (SimHashes.Water, 990f, 298f) : (SimHashes.CarbonDioxide, x < 5 ? 3.5f : 1.2f, 298f));
            if (Once(6, "mix"))
            {
                for (var x = 0; x < Width; ++x)
                {
                    if (x == 2 || x == 5) continue;
                    var wet = x < 2;
                    SimMessages.AddRemoveSubstance(Cell(x, wet ? 0 : 2), wet ? SimHashes.Water : SimHashes.Oxygen,
                        CellEventLogger.Instance.OxygenModifierSimUpdate, wet ? 10f : x < 5 ? 2.5f : 1.5f, 298, byte.MaxValue, 0);
                }
            }
            if (Once(12, "critters"))
            {
                airBee = SpawnCreature(BeeConfig.ID, Cell(1, 0));
                airFish = SpawnCreature(ParrotFishConfig.ID, Cell(3, 1));
            }
            if (Once(16, "surface"))
            {
                var wet = Cell(1, 0);
                airBee!.transform.SetPosition(Grid.CellToPosCBC(wet, Grid.SceneLayer.Creatures));
                var sleep = airBee.GetSMI<BeeSleepMonitor.Instance>();
                var exposed = sleep.sm.IsInCO2(sleep);
                Record("Beeta detects carbon dioxide over a water film", Grid.Element[wet].IsLiquid && exposed,
                    $"shown {Grid.Element[wet].id}, CO2 {SpeciesMass(wet, SimHashes.CarbonDioxide)} kg, exposed {exposed}");
                var surface = airFish!.GetSMI<SurfaceAirConsumerMonitor.Instance>();
                foreach (var x in new[] { 3, 6 })
                {
                    var air = Cell(x, 2);
                    var oxygen = SpeciesMass(air, SimHashes.Oxygen);
                    var available = surface.IsSurfaceLiquidCell(Cell(x, 1));
                    var enough = x == 3;
                    Record(enough ? "Parrotfish finds submerged access to minority oxygen" : "Parrotfish rejects insufficient oxygen",
                        available == enough && (oxygen >= surface.def.minimumMassThreshold) == enough &&
                        Grid.Mass[air] > surface.def.minimumMassThreshold && (Grid.Element[air].id == SimHashes.Oxygen) != enough,
                        $"shown {Grid.Element[air].id}, oxygen {oxygen} kg of {Grid.Mass[air]}, surface {available}");
                }
                Util.KDestroyGameObject(airBee);
                Util.KDestroyGameObject(airFish);
                Finish();
            }
        }
    }
}
