using System.Collections.Generic;
using HarmonyLib;
using KSerialization;
using STRINGS;
using TUNING;
using UnityEngine;

namespace MixedAtmospheres.Oni
{
    public sealed class GasShareSensorConfig : IBuildingConfig
    {
        public const string ID = "MixedAtmospheresGasShareSensor";
        public override BuildingDef CreateBuildingDef() => ShareSensorBuildings.Create(ID, false);
        public override void DoPostConfigureComplete(GameObject go) => ShareSensorBuildings.Configure(go, Filterable.ElementState.Gas);
    }

    public sealed class LiquidShareSensorConfig : IBuildingConfig
    {
        public const string ID = "MixedAtmospheresLiquidShareSensor";
        public override BuildingDef CreateBuildingDef() => ShareSensorBuildings.Create(ID, true);
        public override void DoPostConfigureComplete(GameObject go) => ShareSensorBuildings.Configure(go, Filterable.ElementState.Liquid);
    }

    internal static class ShareSensorBuildings
    {
        private static string Prefix(string id) => "STRINGS.BUILDINGS.PREFABS." + id.ToUpperInvariant() + ".";

        // ThresholdSwitchSideScreen formats LocString as an object. ToString()
        // looks up its key even when the constructor was given the right text.
        internal static LocString Label(string id, string name)
        {
            var key = Prefix(id) + name;
            return new LocString(Strings.Get(key).String, key);
        }

        internal static void InitializeStrings()
        {
            Register(GasShareSensorConfig.ID, "Gas", "gas", "gas by moles");
            Register(LiquidShareSensorConfig.ID, "Liquid", "liquid", "liquid by mass");
        }

        private static void Register(string id, string title, string phase, string basis)
        {
            var prefix = Prefix(id);
            Strings.Add(prefix + "NAME", UI.FormatAsLink(title + " Share Sensor", id));
            Strings.Add(prefix + "DESC", "Measures the selected " + phase + "'s percentage of the " + basis + " in this tile.");
            Strings.Add(prefix + "EFFECT", "Sends a " + UI.FormatAsAutomationState("Green Signal", UI.AutomationState.Active) +
                " when the selected " + phase + "'s share of the " + basis + " rises above or falls below the chosen percentage.");
            Strings.Add(prefix + "LOGIC_PORT", title + " share");
            Strings.Add(prefix + "LOGIC_PORT_ACTIVE", "Sends a " + UI.FormatAsAutomationState("Green Signal", UI.AutomationState.Active) +
                " while the share is on the chosen side of the threshold");
            Strings.Add(prefix + "LOGIC_PORT_INACTIVE", "Otherwise, sends a " + UI.FormatAsAutomationState("Red Signal", UI.AutomationState.Standby));
            Strings.Add(prefix + "SIDESCREEN_TITLE", title + " Share");
            Strings.Add(prefix + "THRESHOLD_NAME", title + " Share");
            Strings.Add(prefix + "UNITS", "%");
        }

        internal static BuildingDef Create(string id, bool liquid)
        {
            string Text(string key) => Strings.Get(Prefix(id) + key).String;
            var def = BuildingTemplates.CreateBuildingDef(id, 1, 1, liquid ? "world_liquid_sensor_kanim" : "world_element_sensor_kanim",
                30, 30f, TUNING.BUILDINGS.CONSTRUCTION_MASS_KG.TIER0, MATERIALS.REFINED_METALS, 1600f, BuildLocationRule.Anywhere,
                TUNING.BUILDINGS.DECOR.PENALTY.TIER0, NOISE_POLLUTION.NONE, 0.2f);
            def.Overheatable = false; def.Floodable = !liquid; def.Entombable = true;
            def.ViewMode = OverlayModes.Logic.ID; def.AudioCategory = "Metal"; def.SceneLayer = Grid.SceneLayer.Building;
            def.LogicOutputPorts = new List<LogicPorts.Port>
            {
                LogicPorts.Port.OutputPort(LogicSwitch.PORT_ID, new CellOffset(0, 0), Text("LOGIC_PORT"), Text("LOGIC_PORT_ACTIVE"), Text("LOGIC_PORT_INACTIVE"), true, false)
            };
            GeneratedBuildings.RegisterWithOverlay(OverlayModes.Logic.HighlightItemIDs, id);
            return def;
        }

        internal static void Configure(GameObject go, Filterable.ElementState phase)
        {
            go.AddOrGet<Filterable>().filterElementState = phase;
            var sensor = go.AddOrGet<GasShareSensor>();
            sensor.manuallyControlled = false;
            sensor.defaultState = false;
        }
    }

    // ONI restricts its logic picker to two built-in component types.
    [HarmonyPatch(typeof(FilterSideScreen), nameof(FilterSideScreen.IsValidForTarget))]
    internal static class ShareSensorPicker
    {
        private static void Postfix(FilterSideScreen __instance, GameObject target, ref bool __result)
        {
            if (!__result && __instance.isLogicFilter && target.GetComponent<GasShareSensor>() != null)
                __result = target.GetComponent<Filterable>() != null;
        }
    }

    // Keep the component name and serialized fields of existing gas sensors.
    [SerializationConfig(MemberSerialization.OptIn)]
    public sealed class GasShareSensor : Switch, ISaveLoadable, IThresholdSwitch, ISim200ms
    {
        [MyCmpGet] private Filterable filterable = null!;
        [MyCmpGet] private KBatchedAnimController animation = null!;
        [Serialize] private float threshold = 25f;
        [Serialize] private bool activateAbove = true;
        private float share;
        private bool shownOn, shown;

        private bool Liquid => filterable != null && filterable.filterElementState == Filterable.ElementState.Liquid;
        private string Id => Liquid ? LiquidShareSensorConfig.ID : GasShareSensorConfig.ID;

        protected override void OnPrefabInit()
        {
            base.OnPrefabInit();
            // Filterable copies the element. Copy the comparison as well.
            Subscribe((int)GameHashes.CopySettings, data =>
            {
                var source = ((GameObject)data).GetComponent<GasShareSensor>();
                if (source == null || source.Liquid != Liquid) return;
                Threshold = source.Threshold;
                ActivateAboveThreshold = source.ActivateAboveThreshold;
            });
        }

        protected override void OnSpawn()
        {
            base.OnSpawn();
            OnToggle += _ => Publish();
            Publish();
        }
        public void Sim200ms(float dt)
        {
            var tag = filterable == null ? GameTags.Void : filterable.SelectedTag;
            var element = tag != GameTags.Void && tag.IsValid ? ElementLoader.GetElement(tag) : null;
            share = (float)(100 * ColonySensors.Share(Grid.PosToCell(this), element, !Liquid));
            var on = element != null && (Liquid ? element.IsLiquid : element.IsGas) && (activateAbove ? share > threshold : share < threshold);
            if (on != switchedOn) Toggle();
        }
        private void Publish()
        {
            GetComponent<LogicPorts>()?.SendSignal(LogicSwitch.PORT_ID, switchedOn ? 1 : 0);
            if (animation == null || (shown && shownOn == switchedOn)) return;
            animation.Play(switchedOn ? "on_pre" : "on_pst");
            animation.Queue(switchedOn ? "on" : "off");
            shown = true; shownOn = switchedOn;
        }

        public float Threshold { get => threshold; set => threshold = value; }
        public bool ActivateAboveThreshold { get => activateAbove; set => activateAbove = value; }
        public float CurrentValue => share;
        public float RangeMin => 0f;
        public float RangeMax => 100f;
        public float GetRangeMinInputField() => 0f;
        public float GetRangeMaxInputField() => 100f;
        public LocString Title => ShareSensorBuildings.Label(Id, "SIDESCREEN_TITLE");
        public LocString ThresholdValueName => ShareSensorBuildings.Label(Id, "THRESHOLD_NAME");
        public string AboveToolTip => "Sends a green signal above {0} of the " + (Liquid ? "liquid by mass" : "gas by moles");
        public string BelowToolTip => "Sends a green signal below {0} of the " + (Liquid ? "liquid by mass" : "gas by moles");
        public string Format(float value, bool units) => GameUtil.FloatToString(value, "0.#") + (units ? "%" : "");
        public LocString ThresholdValueUnits() => ShareSensorBuildings.Label(Id, "UNITS");
        public float ProcessedSliderValue(float input) => Mathf.Round(input * 10f) / 10f;
        public float ProcessedInputValue(float input) => Mathf.Clamp(input, 0f, 100f);
        public ThresholdScreenLayoutType LayoutType => ThresholdScreenLayoutType.SliderBar;
        public int IncrementScale => 1;
        public NonLinearSlider.Range[] GetRanges => NonLinearSlider.GetDefaultRange(RangeMax);
    }

    // Place each sensor next to its element sensor and share its research.
    [HarmonyPatch(typeof(GeneratedBuildings), nameof(GeneratedBuildings.LoadGeneratedBuildings))]
    internal static class ShareSensorPlanScreen
    {
        private static void Prefix()
        {
            Add(LogicElementSensorGasConfig.ID, GasShareSensorConfig.ID);
            Add(LogicElementSensorLiquidConfig.ID, LiquidShareSensorConfig.ID);
        }

        private static void Add(string original, string id)
        {
            var sorting = TUNING.BUILDINGS.PLANSUBCATEGORYSORTING;
            var subcategory = sorting.TryGetValue(original, out var vanilla) ? vanilla : "sensors";
            sorting[id] = subcategory;
            ModUtil.AddBuildingToPlanScreen("Automation", id, subcategory, original);
        }
    }
    [HarmonyPatch(typeof(Db), nameof(Db.Initialize))]
    internal static class ShareSensorResearch
    {
        private static void Postfix()
        {
            Add(LogicElementSensorGasConfig.ID, GasShareSensorConfig.ID);
            Add(LogicElementSensorLiquidConfig.ID, LiquidShareSensorConfig.ID);
        }

        private static void Add(string original, string id)
        {
            var tech = Db.Get().Techs.TryGetTechForTechItem(original);
            if (tech == null) { Debug.LogWarning("[Mixed Atmospheres] No research found for " + original + "."); return; }
            if (!tech.unlockedItemIDs.Contains(id)) tech.unlockedItemIDs.Add(id);
        }
    }
}
