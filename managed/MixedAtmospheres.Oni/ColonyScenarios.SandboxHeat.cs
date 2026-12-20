using System;
using System.Collections.Generic;
using HarmonyLib;
using UnityEngine;
using UnityEngine.UI;

namespace MixedAtmospheres.Oni
{
    internal static partial class ColonyScenarios
    {
        private static void SandboxHeatMixture(int frame)
        {
            if (Once(0, "isolated sandbox heat cells"))
                Arena((x, y) => y == 1 && x == 1 ? (SimHashes.Oxygen, 1f, 300f) :
                    y == 1 && x == 3 ? (SimHashes.Water, 400f, 300f) :
                    y == 1 && x == 5 ? (SimHashes.Vacuum, 0f, 0f) : (SimHashes.Unobtanium, 20000f, 300f));
            float delta;
            if (Once(7, "heat mixtures with the sandbox brush")) delta = 6f;
            else if (Once(12, "cool mixtures with the sandbox brush")) delta = -3f;
            else if (Once(17, "check brush callbacks")) delta = 0;
            else return;

            var tool = SandboxHeatTool.instance ?? throw new InvalidOperationException("No sandbox heat brush.");
            var pending = (HashSet<int>)AccessTools.Field(typeof(SandboxHeatTool), "recentlyAffectedCells").GetValue(tool);
            var gas = Cell(1, 1);
            var liquid = Cell(3, 1);
            var floor = Cell(5, 1);
            // Let the game's callback manager run between brush strokes.
            if (delta <= 0)
                Record($"sandbox {(delta < 0 ? "heating" : "cooling")} releases the brush cells",
                    !pending.Contains(gas) && !pending.Contains(liquid) && !pending.Contains(floor),
                    $"gas pending {pending.Contains(gas)}, liquid pending {pending.Contains(liquid)}, floor pending {pending.Contains(floor)}");
            if (delta == 0)
            {
                LedgersClosed("sandbox heat brush");
                Finish();
                return;
            }

            var settings = SandboxToolParameterMenu.instance?.settings ?? throw new InvalidOperationException("No sandbox brush settings.");
            var paint = AccessTools.Method(typeof(SandboxHeatTool), "OnPaintCell");
            const string key = SandboxSettings.KEY_TEMPERATURE_ADDITIVE;
            var previous = settings.GetFloatSetting(key);
            SpeedControlScreen.Instance.Pause(false);
            try
            {
                if (delta > 0)
                {
                    SimMessages.AddRemoveSubstance(gas, SimHashes.CarbonDioxide, CellEventLogger.Instance.OxygenModifierSimUpdate,
                        .25f, 300f, byte.MaxValue, 0);
                    SimMessages.AddRemoveSubstance(liquid, SimHashes.DirtyWater, CellEventLogger.Instance.OxygenModifierSimUpdate,
                        4f, 300f, byte.MaxValue, 0);
                    // Without a rounding margin the 321 K drop for this
                    // 404 kg mixture rounds past the liquid's 1 K floor.
                    SimMessages.AddRemoveSubstance(floor, SimHashes.Water, CellEventLogger.Instance.OxygenModifierSimUpdate,
                        400f, 322f, byte.MaxValue, 0);
                    SimMessages.AddRemoveSubstance(floor, SimHashes.DirtyWater, CellEventLogger.Instance.OxygenModifierSimUpdate,
                        4f, 322f, byte.MaxValue, 0);
                }
                ActivityFlush();
                Stroke(gas, SimHashes.Oxygen, SimHashes.CarbonDioxide, delta);
                Stroke(liquid, SimHashes.Water, SimHashes.DirtyWater, delta);
                if (delta > 0) Stroke(floor, SimHashes.Water, SimHashes.DirtyWater, -500f);
                else DebugPaint(gas);
            }
            finally
            {
                settings.SetFloatSetting(key, previous);
                SpeedControlScreen.Instance.Unpause(false);
            }

            void Stroke(int cell, SimHashes shown, SimHashes hidden, float request)
            {
                var before = Sample(cell);
                var visible = SpeciesMass(cell, shown);
                var minority = SpeciesMass(cell, hidden);
                var temperature = Grid.Temperature[cell];
                var projection = Grid.Element[cell].id;
                var expected = Math.Max(1f, temperature + request) - temperature;
                settings.SetFloatSetting(key, GameUtil.GetTemperatureConvertedToKelvin(0f) + request);
                // The brush must ignore a second visit until the first edit is acknowledged.
                paint.Invoke(tool, new object[] { cell, 0 });
                var queued = pending.Contains(cell);
                paint.Invoke(tool, new object[] { cell, 0 });
                ActivityFlush();
                var after = Sample(cell);
                var change = Grid.Temperature[cell] - temperature;
                var heat = (after.U - before.U) / before.Capacity;
                Record($"sandbox brush changes {shown} mixture by {expected} K",
                    queued && projection == shown && visible > 0 && minority > 0 &&
                    before.Frame == after.Frame && before.Mass == after.Mass && SpeciesMass(cell, shown) == visible &&
                    SpeciesMass(cell, hidden) == minority && Grid.Temperature[cell] >= 1f &&
                    Math.Abs(change - expected) < .001 && Math.Abs(heat - expected) < .001,
                    $"shown {projection}, {shown} {visible:R} to {SpeciesMass(cell, shown):R} kg, " +
                    $"{hidden} {minority:R} to {SpeciesMass(cell, hidden):R} kg, temperature change {change:R} K, " +
                    $"heat/capacity {heat:R} K, queued {queued}");
                // Undo the extreme cooling before unpausing and allowing phase changes.
                if (cell == floor)
                {
                    SimMessages.ModifyEnergy(cell, (float)((before.U - after.U) / 1000), 9999f, SimMessages.EnergySourceID.DebugHeat);
                    ActivityFlush();
                }
            }

            void DebugPaint(int cell)
            {
                // Exercise the real paint method without opening the debug UI
                // or changing the player's selections.
                var original = DebugPaintElementScreen.Instance;
                var setMenu = AccessTools.PropertySetter(typeof(DebugPaintElementScreen), nameof(DebugPaintElementScreen.Instance));
                var owner = new GameObject("Mixed Atmospheres debug paint test");
                owner.SetActive(false);
                try
                {
                    var menu = owner.AddComponent<DebugPaintElementScreen>();
                    var on = owner.AddComponent<Toggle>();
                    var child = new GameObject("Off");
                    child.transform.SetParent(owner.transform, false);
                    var off = child.AddComponent<Toggle>();
                    on.isOn = true;
                    off.isOn = false;
                    menu.affectCells = menu.paintTemperature = on;
                    menu.affectBuildings = menu.paintElement = menu.paintMass = menu.paintDisease = menu.paintDiseaseCount = off;
                    menu.temperature = 315f;
                    setMenu.Invoke(null, new object[] { menu });
                    var oxygen = SpeciesMass(cell, SimHashes.Oxygen);
                    var carbon = SpeciesMass(cell, SimHashes.CarbonDioxide);
                    DebugTool.DoReplaceSubstance(cell);
                    ActivityFlush();
                    Record("debug temperature-only paint keeps both gases",
                        Math.Abs(Grid.Temperature[cell] - 315f) < .001 && oxygen > 0 && carbon > 0 &&
                        SpeciesMass(cell, SimHashes.Oxygen) == oxygen && SpeciesMass(cell, SimHashes.CarbonDioxide) == carbon,
                        $"temperature {Grid.Temperature[cell]:R} K, oxygen {oxygen:R} kg, carbon dioxide {carbon:R} kg");
                    menu.paintElement = menu.paintMass = on;
                    menu.element = SimHashes.Oxygen;
                    menu.mass = 2f;
                    DebugTool.DoReplaceSubstance(cell);
                    ActivityFlush();
                    Record("debug element and mass paint still replaces the cell",
                        SpeciesMass(cell, SimHashes.Oxygen) == 2 && SpeciesMass(cell, SimHashes.CarbonDioxide) == 0,
                        $"oxygen {SpeciesMass(cell, SimHashes.Oxygen):R} kg, carbon dioxide {SpeciesMass(cell, SimHashes.CarbonDioxide):R} kg");
                }
                finally
                {
                    setMenu.Invoke(null, new object[] { original });
                    UnityEngine.Object.Destroy(owner);
                }
            }

            StoredHeatRegion Sample(int cell)
            {
                var status = ColonyOwner.Status;
                var sample = new StoredHeatRegion { Size = 88, Version = 1 };
                OniNativeColony.Check(StoredRegionEnergy(status.Session, status.CompletedFrames, new[] { (uint)cell }, 1, ref sample));
                return sample;
            }
        }
    }
}
