using System.Reflection;
using HarmonyLib;

internal static class UiInspectionTests
{
    internal static void Run(Assembly assembly)
    {
        void Check(bool condition, string why) { if (!condition) throw new Exception(why); }
        const BindingFlags flags = BindingFlags.NonPublic | BindingFlags.Static;
        var display = assembly.GetType("MixedAtmospheres.Oni.MixtureStatusDisplay")!;
        var classify = display.GetMethod("IsFullscreenManagementScreen", flags)!;
        bool Fullscreen(Type? type) => (bool)classify.Invoke(null, new object?[] { type })!;
        foreach (var type in new[] { typeof(ResearchScreen), typeof(SkillsScreen), typeof(StarmapScreen), typeof(ClusterMapScreen) })
            Check(Fullscreen(type), type.Name + " remains obscured by the fluid status panel.");
        foreach (var type in new Type?[] { null, typeof(ScheduleScreen), typeof(VitalsTableScreen), typeof(ReportScreen) })
            Check(!Fullscreen(type), "An ordinary colony panel incorrectly hides the fluid status.");
        Check(AccessTools.Field(typeof(ManagementMenu), "activeScreen").FieldType == typeof(ManagementMenu.ScreenData) &&
            typeof(KScreen).IsAssignableFrom(typeof(ManagementMenu.ScreenData).GetField("screen")!.FieldType),
            "The supported management menu's actual active-screen contract changed.");
        var active = PatchProcessor.GetOriginalInstructions(display.GetMethod("FullscreenManagementActive", flags));
        Check(!active.Any(i => i.operand is MethodInfo method && method.Name == "IsFullscreenUIActive"),
            "The panel still relies on the game's uninitialized fullscreen toggle list.");
        TopBarButton(assembly);
        NativeContentsShares(assembly);
        Console.WriteLine("PASS management visibility: actual Research/Skills/Starmap/ClusterMap screens hide the panel, ordinary colony panels retain it; installed active-screen contract matches");
    }

    // The status panel's top-bar button (beside Vitals) binds the installed
    // menu declarations its Harmony patches and click handler rely on.
    private static void TopBarButton(Assembly assembly)
    {
        void Check(bool condition, string why) { if (!condition) throw new Exception(why); }
        // Setup(IList<ToggleInfo>) up to build 744825, Setup(List<ToggleInfo>) since 763796.
        var setups = AccessTools.GetDeclaredMethods(typeof(KIconToggleMenu)).Where(method => method.Name == "Setup" && method.GetParameters().Length == 1 &&
            typeof(IList<KIconToggleMenu.ToggleInfo>).IsAssignableFrom(method.GetParameters()[0].ParameterType)).ToArray();
        Check(setups.Length == 1 && setups[0].IsPublic, "KIconToggleMenu has no single public Setup taking a list of toggles.");
        var refresh = AccessTools.Method(typeof(KIconToggleMenu), "RefreshButtons");
        Check(refresh != null && refresh.IsVirtual && refresh.GetParameters().Length == 0, "KIconToggleMenu.RefreshButtons() changed.");
        Check(AccessTools.Field(typeof(ManagementMenu), "vitalsInfo")?.FieldType == typeof(ManagementMenu.ManagementMenuToggleInfo),
            "ManagementMenu.vitalsInfo changed; the button would lose its place beside Vitals.");
        Check(typeof(ManagementMenu.ManagementMenuToggleInfo).GetConstructor(new[] { typeof(string), typeof(string), typeof(object),
            typeof(global::Action), typeof(string), typeof(string) }) != null, "ManagementMenuToggleInfo's constructor changed.");
        Check(typeof(KToggle).GetMethod("ClearOnClick") != null && typeof(KToggle).GetEvent("onClick") != null,
            "KToggle click callbacks changed.");
        var button = assembly.GetType("MixedAtmospheres.Oni.StatusPanelMenuButton")!;
        var setupTarget = button.GetNestedType("SetupPatch", BindingFlags.NonPublic)?.GetMethod("TargetMethod", BindingFlags.NonPublic | BindingFlags.Static);
        Check(setupTarget != null && ReferenceEquals(setupTarget.Invoke(null, null), setups[0]),
            "The top-bar button patches are missing.");
        var menu = (ManagementMenu)System.Runtime.CompilerServices.RuntimeHelpers.GetUninitializedObject(typeof(ManagementMenu));
        var vitals = new ManagementMenu.ManagementMenuToggleInfo("Vitals", "vitals", null, global::Action.NumActions, "", "");
        AccessTools.Field(typeof(ManagementMenu), "vitalsInfo").SetValue(menu, vitals);
        var other = new ManagementMenu.ManagementMenuToggleInfo("Atmospheres", "other_mod", null, global::Action.NumActions, "", "");
        var items = new List<KIconToggleMenu.ToggleInfo> { other, vitals };
        var setup = button.GetNestedType("SetupPatch", BindingFlags.NonPublic)!.GetMethod("Prefix", BindingFlags.NonPublic | BindingFlags.Static)!;
        void Setup() => setup.Invoke(null, new object[] { menu, items });
        Setup();
        Check(items.Count == 3 && items[0] == other && items[2] == vitals, "Atmospheres must be inserted immediately before Vitals.");
        var owned = items[1];
        Setup();
        Check(items.SequenceEqual(new[] { other, owned, vitals }), "Second Setup duplicated the Atmospheres button.");
        items.Add(owned);
        Setup();
        Check(items.SequenceEqual(new[] { other, owned, vitals }), "Setup left an old duplicate in the list.");
        var binding = owned.GetType().GetMethod("SetToggle")!;
        Check(binding.DeclaringType == owned.GetType() && binding.GetBaseDefinition().DeclaringType == typeof(KIconToggleMenu.ToggleInfo),
            "The panel toggle must replace ONI's screen callback when assigned.");
        var instructions = PatchProcessor.GetOriginalInstructions(refresh!);
        int CallIndex(string method) => instructions.FindIndex(i => i.operand is MethodInfo call && call.Name == method);
        Check(CallIndex("add_onClick") >= 0 && CallIndex("SetToggle") > CallIndex("add_onClick"),
            "The game no longer registers its screen callback before assigning the toggle.");
        instructions = PatchProcessor.GetOriginalInstructions(binding);
        Check(CallIndex("ClearOnClick") >= 0 && CallIndex("add_onClick") > CallIndex("ClearOnClick"),
            "The panel must remove ONI's screen callback before attaching its own handler.");
        Console.WriteLine("PASS repeated menu setup keeps one Atmospheres button beside Vitals and preserves a same-named foreign button");
        var display = assembly.GetType("MixedAtmospheres.Oni.MixtureStatusDisplay")!;
        Check(display.GetMethod("ToggleVisible", BindingFlags.NonPublic | BindingFlags.Static)?.ReturnType == typeof(bool),
            "The status panel has no visibility toggle for the top-bar button.");
        Console.WriteLine("PASS top-bar status button: Setup/RefreshButtons/vitalsInfo/toggle-info/KToggle declarations bind the installed menu");
    }

    private static void NativeContentsShares(Assembly assembly)
    {
        const BindingFlags flags=BindingFlags.NonPublic|BindingFlags.Static;
        var inspection=assembly.GetType("MixedAtmospheres.Oni.MixtureInspection")!;
        var exact=inspection.GetField("ExactReadings",flags)!;
        var figures=inspection.GetField("SignificantFigures",flags)!;
        var format=assembly.GetType("MixedAtmospheres.Oni.ColonyPipeInspection")!.GetMethod("StatusMassPercent",flags)!;
        string Share(double mass,double total)=>(string)format.Invoke(null,new object[]{mass,total})!;
        void Check(bool condition,string why){if(!condition)throw new Exception(why);}
        var savedExact=exact.GetValue(null);var savedFigures=figures.GetValue(null);
        try
        {
            foreach(var isExact in new[]{true,false})
                for(var precision=1;precision<=4;++precision)
                {
                    exact.SetValue(null,isExact);figures.SetValue(null,precision);
                    // The fixed mixed-pipe-readers scene: 3 kg water, 1 kg
                    // polluted water, and .003 kg salt. Do not change its
                    // inputs or expected native status-line share contract.
                    Check(Share(3,4.003)=="74.9%"&&Share(1,4.003)=="25%",
                        "Native Contents shares changed with exact/precision preferences.");
                    Check(Share(.999999,1)=="<100%"&&Share(1,1)=="100%",
                        "Native Contents labels an impure packet as pure.");
                    Check(Share(1e-50,1)=="1E-48%"&&Share(double.Epsilon,100)=="below numeric range",
                        "Native Contents rounds a positive share to zero.");
                }
        }
        finally{exact.SetValue(null,savedExact);figures.SetValue(null,savedFigures);}
        Console.WriteLine("PASS native Contents status shares: fixed water/polluted-water/salt recipe retains 74.9/25 percent in every display mode; positive traces and impure packets remain explicit");
    }
}
