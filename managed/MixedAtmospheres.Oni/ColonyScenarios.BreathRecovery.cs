using System;
using System.Linq;

namespace MixedAtmospheres.Oni
{
    internal static partial class ColonyScenarios
    {
        // Every duplicant tries every room. A swimmer can briefly gain breath
        // on entering CO2, so sample the loss after the transition settles.
        // Keep the original suit and hazards tests and their bounds unchanged.
        private static void BreathRecovery()
        {
            if (Once(0, "seal three rooms"))
                Arena((x, y) => x == 2 || x == 5 || y == 0 || y == Height - 1 ? (SimHashes.Granite, 1000f, 298f) :
                    x < 2 ? (SimHashes.CarbonDioxide, 1.5f, 298f) : x < 5 ? (SimHashes.Water, 990f, 298f) :
                    (SimHashes.Oxygen, .8f, 298f));
            if (Once(6, "mix oxygen sources"))
                for (int x = 6; x < 8; ++x)
                    for (int y = 1; y < Height - 1; ++y)
                        Dose(Cell(x, y), SimHashes.ContaminatedOxygen, .6f);

            float Breath(int i) => Db.Get().Amounts.Breath.Lookup(visitors[i].minion.gameObject).value;
            int Room(int i, int turn) => (i + turn) % 3;
            if (Once(12, "three visitors"))
            {
                if (visitors.Count != 0 || Components.LiveMinionIdentities.Items.Count < 3)
                    throw new InvalidOperationException("Breath recovery requires three available duplicants");
                for (int i = 0; i < 3; ++i)
                {
                    var visitor = Visit(i, Cell(i * 3, 1));
                    Db.Get().Amounts.Breath.Lookup(visitor.gameObject).SetValue(65);
                    recorded["entry" + i] = Breath(i);
                }
                Record("three distinct visitors", visitors.Select(v => v.minion).Distinct().Count() == 3, "one in each room");
            }
            // A fourth visit brings the first mixed-air visitor back from
            // being underwater. Do not reset breath between rooms.
            for (int turn = 0; turn < 4; ++turn)
            {
                if (Once(24 + turn * 40, "settle " + turn))
                    for (int i = 0; i < 3; ++i) recorded["settled" + i] = Breath(i);
                if (!Once(52 + turn * 40, "observe " + turn)) continue;
                for (int i = 0; i < 3; ++i)
                {
                    var current = visitors[i].minion;
                    int room = Room(i, turn);
                    int feet = Grid.PosToCell(current), head = Grid.CellAbove(feet);
                    var present = feet == Cell(room * 3, 1) || feet == Cell(room * 3 + 1, 1);
                    var before = recorded[(room == 2 ? "entry" : "settled") + i];
                    var now = Breath(i);
                    var air = room == 0 ? SpeciesMass(head, SimHashes.CarbonDioxide) > 0 :
                        room == 1 ? SpeciesMass(head, SimHashes.Water) > 900 :
                        SpeciesMass(head, SimHashes.Oxygen) > 0 && SpeciesMass(head, SimHashes.ContaminatedOxygen) > 0;
                    Record($"visitor {i} room {room} turn {turn}", present && air && now > 0 &&
                        (room == 2 ? now > before : now < before),
                        $"cell {feet}, head {Grid.Element[head].id}, breath {before:R} -> {now:R}");
                    if (turn == 3) continue;
                    recorded["entry" + i] = now;
                    Teleport(current, Cell(Room(i, turn + 1) * 3, 1));
                }
                if (turn == 3) { SendVisitorsHome(); Finish(); }
            }
        }
    }
}
