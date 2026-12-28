using System;
using System.Linq;

namespace MixedAtmospheres.Oni
{
    internal static partial class ColonyScenarios
    {
        // Recipes are in moles per isolated tile at 298 K. Pair high total
        // pressure with inadequate share, then high share with inadequate
        // pressure. Both oxygen species contribute, only one may be offered.
        private static readonly (SimHashes id, double moles)[][] AirRecipes =
        {
            new[] { (SimHashes.Oxygen, 7d), (SimHashes.Hydrogen, 43d) },
            new[] { (SimHashes.Oxygen, 5d), (SimHashes.Hydrogen, 15d) },
            new[] { (SimHashes.Oxygen, 3d), (SimHashes.ContaminatedOxygen, 5d), (SimHashes.Hydrogen, 42d) },
            new[] { (SimHashes.Oxygen, 5d), (SimHashes.ContaminatedOxygen, 3d), (SimHashes.Hydrogen, 42d) },
            new[] { (SimHashes.Oxygen, 46d), (SimHashes.ChlorineGas, 1.5), (SimHashes.SourGas, .5) },
            new[] { (SimHashes.Oxygen, 46d), (SimHashes.ChlorineGas, 1.5), (SimHashes.SourGas, 1.5) },
            new[] { (SimHashes.Oxygen, 39d), (SimHashes.CarbonDioxide, 1d) },
            new[] { (SimHashes.Oxygen, 120d), (SimHashes.CarbonDioxide, 2.2) }
        };

        private static void BreathingMatrix()
        {
            if (Once(0, "seal eight air samples"))
            {
                PinColonySettings((SettingCatalog.Co2Limits, false), (SettingCatalog.ToxicLimit, .05),
                    ("breathing.minimumOxygenFraction", .15), ("breathing.minimumOxygenPressurePa", 15000.0),
                    ("breathing.maximumCo2Fraction", .02), ("breathing.maximumCo2PressurePa", 5000.0));
                Chambers();
            }
            if (Once(5, "mix"))
                for (int i = 0; i < AirRecipes.Length; ++i)
                    foreach (var part in AirRecipes[i])
                        Dose(Chamber(i), part.id, GasKg(part.id, part.moles));

            void Expect(int i, string why, SimHashes wanted, double moles = 0)
            {
                var cell = Chamber(i);
                var owned = ColonyOwner.TryReadBreathingCell(cell, out var mass, out var offered);
                var exact = wanted == SimHashes.Vacuum ? 0 : SpeciesMass(cell, wanted);
                var expected = moles == 0 ? 0 : GasKg(wanted, moles);
                Record(why, owned && offered == wanted && mass <= exact && Math.Abs(mass - expected) < .00001,
                    $"offered {offered} {mass:R} kg, available {exact:R}, expected {wanted} {expected:R}");
            }
            if (Once(14, "read with carbon dioxide limits disabled"))
            {
                // A missing recipe could otherwise pass a rejection check as vacuum.
                for (int i = 0; i < AirRecipes.Length; ++i)
                {
                    var recipe = AirRecipes[i];
                    var cell = Chamber(i);
                    var count = ColonyOwner.Composition(cell, out _, out _);
                    Record("air recipe " + i, count == recipe.Length &&
                        recipe.All(p => Math.Abs(SpeciesMass(cell, p.id) - GasKg(p.id, p.moles)) < .00001),
                        $"{count} species, " + string.Join(", ", recipe.Select(p => $"{p.id} {SpeciesMass(cell, p.id):R} kg")));
                }
                Expect(0, "14% oxygen fails despite adequate partial pressure", SimHashes.Vacuum);
                Expect(1, "25% oxygen fails in thin air", SimHashes.Vacuum);
                Expect(2, "polluted majority supplies only its own mass", SimHashes.ContaminatedOxygen, 5);
                Expect(3, "clean majority supplies only its own mass", SimHashes.Oxygen, 5);
                Expect(4, "combined toxins below the limit", SimHashes.Oxygen, 46);
                Expect(5, "two individually low toxins exceed the limit together", SimHashes.Vacuum);
                Expect(6, "CO2 share initially allowed", SimHashes.Oxygen, 39);
                Expect(7, "CO2 pressure initially allowed", SimHashes.Oxygen, 120);
                PinColonySettings((SettingCatalog.Co2Limits, true));
            }
            if (Once(21, "enforce both carbon dioxide limits"))
            {
                Expect(6, "CO2 rejected by fraction alone", SimHashes.Vacuum);
                Expect(7, "CO2 rejected by partial pressure alone", SimHashes.Vacuum);
                Expect(2, "unaffected chamber remains breathable", SimHashes.ContaminatedOxygen, 5);
                PinColonySettings((SettingCatalog.Co2Limits, false));
                Dose(Chamber(0), SimHashes.Oxygen, GasKg(SimHashes.Oxygen, 2));
                Dose(Chamber(1), SimHashes.Oxygen, GasKg(SimHashes.Oxygen, 2));
            }
            if (Once(28, "recovery without rebuilding the colony"))
            {
                Expect(0, "oxygen fraction recovers", SimHashes.Oxygen, 9);
                Expect(1, "oxygen partial pressure recovers", SimHashes.Oxygen, 7);
                Expect(6, "CO2 fraction override restored", SimHashes.Oxygen, 39);
                Expect(7, "CO2 pressure override restored", SimHashes.Oxygen, 120);
                Expect(5, "disabling CO2 checks leaves combined toxicity active", SimHashes.Vacuum);
                Finish();
            }
        }

        // The two upper test cells hold the local gas ratio fixed to within a
        // percentage point of the threshold. Confinement can suppress scale
        // production independently, so measure actual yield in the open pen.
        private static ScaleGrowthMonitor.Instance[] cycleCritters = Array.Empty<ScaleGrowthMonitor.Instance>();
        private static void RanchCycle()
        {
            int Perch(int i) => Cell(1 + 3 * i, 5);
            void Change(SimHashes gas, double perch, double pen)
            {
                for (var i = 0; i < 2; ++i) Dose(Perch(i), gas, GasKg(gas, perch));
                for (int y = 0; y < 4; ++y)
                    for (int x = 0; x < Width; ++x) Dose(Cell(x, y), gas, GasKg(gas, pen));
            }
            if (Once(0, "separate the perches and open pen"))
                Arena((x, y) => y < 4 || (y == 5 && (x == 1 || x == 4))
                    ? (SimHashes.Vacuum, 0f, 0f) : (SimHashes.Granite, 1000f, 298f));
            if (Once(5, "49% hydrogen on wet and dry perches"))
            {
                Change(SimHashes.Oxygen, 25.5, 28);
                Change(SimHashes.Hydrogen, 24.5, 22);
                Dose(Perch(0), SimHashes.Water, 2);
            }
            if (Once(11, "place both morphs in both conditions"))
                cycleCritters = new[] { DreckoConfig.ID, DreckoPlasticConfig.ID, DreckoConfig.ID, DreckoPlasticConfig.ID }
                    .Select((id, i) => SpawnCreature(id, i < 2 ? Perch(i) : Cell(1 + (i - 2) * 4, 0))
                    .GetSMI<ScaleGrowthMonitor.Instance>()).ToArray();
            if (Once(16, "shear"))
                foreach (var m in cycleCritters) m.Shear();
            void Observe(string stage, double expected, bool grows)
            {
                for (int i = 0; i < 4; ++i)
                {
                    var m = cycleCritters[i];
                    var c = Grid.PosToCell(m);
                    var share = ColonySensors.GasShare(c, ElementLoader.FindElementByHash(SimHashes.Hydrogen));
                    var before = recorded[i.ToString()];
                    var now = m.scaleGrowth.value;
                    var active = m.IsInsideState(m.sm.growing.growing);
                    var detail = $"cell {c}, H2 {share:P4}, scales {before:R} -> {now:R}, state {m.GetCurrentState()?.name}, " +
                        $"rate {m.scaleGrowth.deltaAttribute.GetTotalValue()}, shown {Grid.Element[c].id}";
                    if (i < 2)
                    {
                        var modifiers = m.scaleGrowth.deltaAttribute.Modifiers;
                        for (int k = 0; k < modifiers.Count; ++k) detail += $" {modifiers[k].GetDescription()} {modifiers[k].Value}";
                        Record(m.gameObject.name + " perch " + stage, c == Perch(i) && Math.Abs(share - expected) < .001 &&
                            active == grows && Grid.Element[c].id == (i == 0 ? SimHashes.Water : SimHashes.Oxygen), detail);
                    }
                    else Record(m.gameObject.name + " pen " + stage, active == grows && (share >= .5) == grows &&
                        (grows ? now > before : now == before), detail);
                }
            }
            void Baseline()
            {
                for (int i = 0; i < 4; ++i) recorded[i.ToString()] = cycleCritters[i].scaleGrowth.value;
            }
            if (Once(32, "below baseline")) Baseline();
            if (Once(56, "raise hydrogen"))
            {
                Observe("waits", .49, false);
                Change(SimHashes.Hydrogen, 2, 14);
            }
            if (Once(76, "growth baseline")) Baseline();
            if (Once(100, "dilute"))
            {
                Observe("starts", 26.5 / 52, true);
                Change(SimHashes.Oxygen, 2, 18);
            }
            if (Once(120, "pause baseline")) Baseline();
            if (Once(144, "raise hydrogen again"))
            {
                Observe("pauses", 26.5 / 54, false);
                Change(SimHashes.Hydrogen, 2, 24);
            }
            if (Once(164, "second growth baseline")) Baseline();
            if (Once(188, "resume"))
            {
                Observe("resumes", 28.5 / 56, true);
                cycleCritters = Array.Empty<ScaleGrowthMonitor.Instance>();
                Finish();
            }
        }
    }
}
