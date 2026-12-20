using System;
using System.Linq;

namespace MixedAtmospheres.Oni
{
    internal static partial class ColonyScenarios
    {
        private static ElementConsumer? planetPackConsumer;

        // Clearing the old occupants can reopen a boundary cell after the
        // arena's first wall placement. Reapply the same wall before mixing.
        private static int OpenPlantWalls(bool repair)
        {
            var open = 0;
            for (var y = 0; y <= Height; ++y)
                for (var x = -1; x <= Width; ++x)
                {
                    if (x >= 0 && x < Width && y > 0 && y < Height) continue;
                    var cell = Cell(x, y);
                    if (Grid.Solid[cell] && !ColonyOwner.OwnsFluidCell(cell)) continue;
                    ++open;
                    if (!repair) continue;
                    var floor = y == 0 && x >= 0 && x < Width;
                    SimMessages.ReplaceElement(cell, floor ? SimHashes.Granite : SimHashes.Unobtanium,
                        CellEventLogger.Instance.SandBoxTool, floor ? 1000f : 20000f, floor ? 255f : 300f);
                }
            return open;
        }

        // These wild plants enable their own gas intake while growing. Their
        // ElementConsumer credits consumedMass directly, without a storage.
        private static void PlanetPackPlant(int frame, bool frosty)
        {
            const float temperature = 255f;
            var pack = frosty ? "DLC2_ID" : "DLC4_ID";
            var id = frosty ? BlueGrassConfig.ID : DinofernConfig.ID;
            var plant = frosty ? "Alveo Vera" : "Megafrond";
            var feed = frosty ? SimHashes.CarbonDioxide : SimHashes.ChlorineGas;
            if (Once(0, "arena"))
            {
                if (!DlcManager.GetActiveDLCIds().Contains(pack) || Assets.GetPrefab(id) == null)
                    throw new InvalidOperationException($"{plant} requires the active {pack} prefab {id}.");
                planetPackConsumer = null;
                Arena((x, y) => y == 0 ? (SimHashes.Granite, 1000f, temperature) : (feed, 1.5f, temperature));
            }
            if (Once(3, "seal plant room after clearing the old occupants"))
                recorded["reopened"] = OpenPlantWalls(true);
            if (Once(4, "mix"))
                for (var y = 1; y < Height; ++y)
                    for (var x = 0; x < Width; ++x)
                        SimMessages.AddRemoveSubstance(Cell(x, y), SimHashes.Oxygen,
                            CellEventLogger.Instance.OxygenModifierSimUpdate, .1f, temperature, byte.MaxValue, 0);
            if (Once(8, "plant"))
            {
                var cell = Cell(3, 1);
                var open = OpenPlantWalls(false);
                Record($"{plant} starts in a sealed room", open == 0,
                    $"repaired {recorded["reopened"]} boundary cells, {open} still open");
                recorded["feed"] = ArenaSpecies(feed);
                recorded["oxygen"] = ArenaSpecies(SimHashes.Oxygen);
                Record($"{plant} starts in mixed gas", SpeciesMass(cell, feed) > 0 && SpeciesMass(cell, SimHashes.Oxygen) > 0,
                    $"{feed} {SpeciesMass(cell, feed):G6} kg, oxygen {SpeciesMass(cell, SimHashes.Oxygen):G6} kg");
                planetPackConsumer = SpawnPlant(id, cell).GetComponent<ElementConsumer>();
            }
            // Stop further requests and allow pending receipts to arrive.
            if (Once(72, "stop intake")) planetPackConsumer!.EnableConsumption(false);
            if (Once(80, "check"))
            {
                var taken = recorded["feed"] - ArenaSpecies(feed);
                var received = planetPackConsumer!.consumedMass;
                var oxygen = ArenaSpecies(SimHashes.Oxygen);
                Record($"{plant} receives the {feed} removed from the room", received > 0 && taken > 0 && Math.Abs(taken - received) < 1e-5,
                    $"room loss {taken:G9} kg, received {received:G9} kg");
                Record($"{plant} leaves oxygen in the room", Math.Abs(oxygen - recorded["oxygen"]) < 1e-5,
                    $"{recorded["oxygen"]:G9} -> {oxygen:G9} kg");
                planetPackConsumer = null;
                LedgersClosed(plant);
                Finish();
            }
        }
    }
}
