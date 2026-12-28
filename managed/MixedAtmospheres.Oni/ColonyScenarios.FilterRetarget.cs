using System;
using System.Collections.Generic;
using System.Linq;
using UnityEngine;

namespace MixedAtmospheres.Oni
{
    internal static partial class ColonyScenarios
    {
        // Block the selected output before the first packet. Change the
        // selected material while the old one is trapped, then free exactly
        // one outlet at a time. Each port is a separate, real conduit cell.
        private static void FilterRetarget(int frame)
        {
            var ports = new[] { "inputCell", "outputCell", "filteredCell" };
            int Port(int phase, int i) => MixedPort(mixedFilters[phase], ports[i]);
            ConduitFlow Flow(int phase) => phase == 0 ? Game.Instance.gasConduitFlow : Game.Instance.liquidConduitFlow;
            if (Once(0, "isolate filters")) Arena((x, y) => (SimHashes.Oxygen, 1f, 300f));
            if (Once(5, "build both filters"))
            {
                mixedFilters.Add(Build(GasFilterConfig.ID, Cell(5, 1)));
                mixedFilters.Add(Build(LiquidFilterConfig.ID, Cell(5, 3)));
            }
            if (Once(7, "connect three ports and two receivers per phase"))
                for (int phase = 0; phase < 2; ++phase)
                {
                    var cells = new[] { Port(phase, 0), Port(phase, 1), Port(phase, 2), Cell(1, 1), Cell(1, 3) };
                    Pipe(phase == 0 ? Game.Instance.gasConduitSystem : Game.Instance.liquidConduitSystem,
                        phase == 0 ? GasConduitConfig.ID : LiquidConduitConfig.ID,
                        cells.Select(c => new List<int> { c }).ToArray());
                }
            if (frame < 8) return;
            if (!recorded.ContainsKey("connected"))
            {
                for (int phase = 0; phase < 2; ++phase)
                    if (!Flow(phase).HasConduit(Cell(1, 1)) || !Flow(phase).HasConduit(Cell(1, 3)) ||
                        ports.Any(name => !Flow(phase).HasConduit(MixedPort(mixedFilters[phase], name))))
                    {
                        if (frame >= 30) throw new InvalidOperationException("Filter topology never connected");
                        return;
                    }
                recorded["connected"] = frame;
                ColonyConduits.StartControl();
            }

            // One step per stage across both phases, never one per filter.
            var start = (int)recorded["connected"];
            var stage = Once(start, "hold back selected species") ? 0 :
                Once(start + 10, "retarget under backpressure") ? 1 :
                Once(start + 20, "feed both blocked ports") ? 2 :
                Once(start + 30, "unblock selected outlet") ? 3 :
                Once(start + 40, "unblock normal outlet") ? 4 :
                Once(start + 50, "check all inventories") ? 5 : -1;
            if (stage < 0) return;
            for (int phase = 0; phase < 2; ++phase)
            {
                var flow = Flow(phase);
                var capacity = phase == 0 ? 1f : 10f;
                var species = phase == 0 ? new[] { SimHashes.Oxygen, SimHashes.CarbonDioxide, SimHashes.Hydrogen } :
                    new[] { SimHashes.Water, SimHashes.DirtyWater, SimHashes.Brine };
                var ids = species.Select(s => ColonyConduits.MaterialOf(s).Id).ToArray();
                var input = Port(phase, 0);
                var main = Port(phase, 1);
                var chosen = Port(phase, 2);
                void Seed(int cell, int id, float fraction)
                {
                    var kg = capacity * fraction;
                    var supplied = ColonyConduits.Seed(flow, cell, species[id], kg, 300, (byte)(id % 2), 1024);
                    if (supplied != kg) throw new InvalidOperationException($"Filter fixture accepted {supplied} of {kg} kg");
                }
                void CheckPort(int cell, string label, double a, double b, double c)
                {
                    var found = ColonyConduits.TryRead(flow, cell, out var contents);
                    var expected = new[] { a, b, c };
                    var actual = ids.Select(id => contents.SpeciesMass(id) / capacity).ToArray();
                    Record($"{flow.conduitType} {label} stage {stage}",
                        found && actual.SequenceEqual(expected) && contents.Count == expected.Count(x => x > 0),
                        $"fractions of capacity {string.Join(", ", actual)}, expected {string.Join(", ", expected)}");
                }
                switch (stage)
                {
                    case 0:
                        Choose(mixedFilters[phase], species[1]);
                        Seed(chosen, 2, 1);
                        Seed(input, 0, .25f); Seed(input, 1, .5f); Seed(input, 2, .25f);
                        break;
                    case 1:
                        CheckPort(input, "held selection", 0, .5, 0);
                        CheckPort(main, "passed two species", .25, 0, .25);
                        CheckPort(chosen, "blocked by third species", 0, 0, 1);
                        Choose(mixedFilters[phase], species[0]);
                        break;
                    case 2:
                        CheckPort(input, "released old selection", 0, 0, 0);
                        CheckPort(main, "old selection now in main", .25, .5, .25);
                        Seed(input, 0, .5f); Seed(input, 1, .25f); Seed(input, 2, .25f);
                        break;
                    case 3:
                        CheckPort(input, "both outputs blocked", .5, .25, .25);
                        ColonyConduits.TransferSelected(flow, chosen, Cell(1, 1), ids[2]);
                        break;
                    case 4:
                        CheckPort(input, "held rejected species", 0, .25, .25);
                        CheckPort(chosen, "only new selection passed", .5, 0, 0);
                        CheckPort(main, "blocked main unchanged", .25, .5, .25);
                        ColonyConduits.TransferSelected(flow, main, Cell(1, 3), ids[1]);
                        break;
                    case 5:
                        CheckPort(input, "input drained", 0, 0, 0);
                        CheckPort(chosen, "new selection retained", .5, 0, 0);
                        CheckPort(main, "main replenished", .25, .25, .5);
                        CheckPort(Cell(1, 1), "first receiver", 0, 0, 1);
                        CheckPort(Cell(1, 3), "second receiver", 0, .5, 0);
                        break;
                }
            }
            Record("closed filter accounts at stage " + stage, ColonyConduits.Audit(out var detail), detail);
            if (stage == 5) Finish();
        }
    }
}
