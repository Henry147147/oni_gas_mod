using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using UnityEngine;

namespace MixedAtmospheres.Oni
{
    // Normal-game owner of every gas and liquid in the colony
    // (docs/colony-owner.md). It starts on the first completed native frame
    // of a new colony or after import consent, publishes the owner's frame into the
    // game's data copy and routes mass and heat messages for owned cells.
    internal static unsafe partial class ColonyOwner
    {
        private const int NewGameFrame = -775326397, PrepareGameData = 1078620451, MassConsumption = 1727657959, MassEmission = 797274363,
            ModifyCell = -1252920804, ModifyCellEnergy = 818320644, Dig = 833038498, CellProperties = -469311643;
        private const byte LiquidImpermeable = 2;
        // Calm asteroids take full steps of this length; flow and the pressure
        // solve shorten them where needed (docs/colony-owner.md#pacing).
        // Two steps exactly cover the native binary32 0.2 s frame.
        internal const double MaximumTimestepSeconds = .1f;
        // New colonies run game profile 12 (core32: region activity, layered vertical remap, convective adjustment, thin-gas drag, boil-only
        // phase rule or with evaporation below boiling), the user's playtest
        // choice (docs/completion-plan.md#amendments); players cannot select
        // older solvers. Development floor runs alone still select the
        // production floor profile (MA_COLONY_GAME_FLOOR=1) or the game kernel
        // with its native selectors (MA_COLONY_KERNEL3=1). A restored colony
        // keeps the profile its save holds.
        internal static bool NewColoniesUseGameFloor => Environment.GetEnvironmentVariable("MA_COLONY_GAME_FLOOR") == "1";
        internal static bool NewColoniesUseGameKernel => Environment.GetEnvironmentVariable("MA_COLONY_KERNEL3") == "1";
        private static uint NewColonyFlags()
        {
            if (NewColoniesUseGameFloor && NewColoniesUseGameKernel)
                throw new InvalidOperationException("Select either MA_COLONY_KERNEL3 or MA_COLONY_GAME_FLOOR for a new colony, not both.");
            if (NewColoniesUseGameFloor) return OniNativeColony.PhysicsConduction | OniNativeColony.GameFloor;
            RequireGameKernel();
            var legacySurface = Environment.GetEnvironmentVariable("MA_COLONY_KERNEL3_PROFILE6") == "1" ||
                Environment.GetEnvironmentVariable("MA_COLONY_KERNEL3_PROFILE7") == "1" ||
                Environment.GetEnvironmentVariable("MA_COLONY_KERNEL3_PROFILE8") == "1";
            return OniNativeColony.PhysicsConduction | OniNativeColony.GameKernel |
                (NewColoniesUseGameKernel ? 0 : OniNativeColony.GameSurface | (legacySurface ? 0 : OniNativeColony.GameActivity));
        }
        private static void RequireGameKernel()
        {
            uint version;
            try { version = OniNativeColony.GameKernelVersion(); }
            catch (System.EntryPointNotFoundException) { version = 0; }
            if (version != 1)
                throw new NotSupportedException("This native bundle does not support the requested diagnostic game kernel. Use a matching native/managed package.");
        }
        // Native messages seen while the owner runs, by hash (development census).
        internal static readonly Dictionary<int, long> Census = new Dictionary<int, long>();
        internal static void Count(int message, int count) { if (Active) Census[message] = (Census.TryGetValue(message, out var n) ? n : 0) + count; }
        // Game-thread milliseconds spent inside native frame messages (pacing data).
        internal static readonly Dictionary<int, double> BlockedMilliseconds = new Dictionary<int, double>();
        internal static readonly Dictionary<int, double> LongestBlockMilliseconds = new Dictionary<int, double>();
        internal static void RecordBlocked(int message, long ticks)
        {
            var ms = ticks * 1000.0 / System.Diagnostics.Stopwatch.Frequency;
            BlockedMilliseconds[message] = (BlockedMilliseconds.TryGetValue(message, out var total) ? total : 0) + ms;
            LongestBlockMilliseconds[message] = Math.Max(LongestBlockMilliseconds.TryGetValue(message, out var longest) ? longest : 0, ms);
        }
        internal static bool Active { get; private set; }
        internal static OniNativeColony.Status Status => status;
        internal static string StartFailure { get; private set; } = "";
        internal static int OwnedCells { get; private set; }
        internal static long Publications { get; private set; }
        // Game-thread time of the last and longest publication (data copy,
        // views, events, receipts, actors, presentation hand-off).
        internal static double PublicationMilliseconds { get; private set; }
        internal static double MaximumPublicationMilliseconds { get; private set; }
        private static readonly bool publicationLog = Environment.GetEnvironmentVariable("MA_COLONY_PUBLICATION_LOG") == "1";
        private static long completionObservedAt;
        private static ulong completionObservedFrame = ulong.MaxValue;
        private static readonly ColonyFrameTiming frameTiming = new ColonyFrameTiming();
        internal static long PerformanceDroppedSubmissions => frameTiming.DroppedSubmissions;
        private static OniNativeColony.Status status = OniNativeColony.Status.Empty;
        private static bool considered, restoreAttempted;
        private static int x0, y0, width, height;
        private static int[] publicationCells=Array.Empty<int>();
        // Publication scratch, reused (main thread): a frame's substance changes
        // and irradiated owned cells, which their consumers copy.
        private static Sim.SubstanceChangeInfo[] substanceChanges=new Sim.SubstanceChangeInfo[256];
        private static uint[] irradiatedCells=new uint[256];private static float[] irradiatedRads=new float[256];
        private static readonly bool uncachedCellMap=Environment.GetEnvironmentVariable("MA_COLONY_UNCACHED_CELL_MAP")=="1";
        private static readonly bool cellMapControl=Environment.GetEnvironmentVariable("MA_COLONY_CELL_MAP_CONTROL")=="1";
        internal static long CellMapComparisons { get; private set; }
        private static readonly bool worldPassiveControl=Environment.GetEnvironmentVariable("MA_COLONY_WORLD_PASSIVE_CONTROL")=="1";
        private static ulong passiveSession,passiveFrame=ulong.MaxValue;
        internal static long WorldPassiveComparisons { get; private set; }
        internal static long WorldPassiveRows { get; private set; }
        internal static long WorldPassiveBusy { get; private set; }
        private static OniNativeColony.Config config;
        private static OniNativeColony.Material[] materials = Array.Empty<OniNativeColony.Material>();
        private static OniNativeColony.CellView[] views = Array.Empty<OniNativeColony.CellView>();
        private static OniNativeColony.Receipt[] receipts = new OniNativeColony.Receipt[4096];
        private static bool[] catalogued = Array.Empty<bool>();
        // The game's data copy: the snapshot last handed to the game stays
        // readable until the next publication has been handed over; the one
        // before it is the spare the next publication is copied into.
        private static readonly OwnedSnapshotPublisher publication = new OwnedSnapshotPublisher(reuseBuffers: true);
        // A property texture plane of the snapshot the game holds: its content
        // identity (equal identities, equal bytes; PropertyTextureUploads).
        internal static bool TryGetPublishedTexture(IntPtr data, int bytes, out long content) => publication.TryGetTextureContent(data, bytes, out content);
        private static string loggedFault = "";
        internal static string NoticedFault => loggedFault;

        // The owner needs the attached native hooks; development validation
        // scenes keep their own owners, except the colony-owner scene.
        internal static bool Available => NativeBackendObservation.Enabled &&
            (ColonyRuntimeValidation.Settings == null || ColonyRuntimeValidation.Settings.Mode.StartsWith("colony-owner", StringComparison.Ordinal));

        // Presentation is a reader: its failure leaves the vanilla projection.
        private static void ConfigurePresentation()
        {
            try { ColonyPresentation.Configure(); ColonyBreathingStatus.Install(); }
            catch (Exception error) { Debug.LogWarning("[Mixed Atmospheres] Colony presentation unavailable: " + error.Message); }
        }

        internal static void ResetForNewSession()
        {
            receiptPump.Reset();
            ColonyPresentation.Reset(); ColonyActivity.Reset(); ColonyActors.Reset(); ColonyGermCleaners.Reset(); ColonyViewCache.Reset(); ColonyConduits.Reset(); ColonyWorldGerms.Reset(); ColonyRadiationGerms.Reset(); ColonyNotices.Reset(); ColonyBalance.Reset(); ColonyDlcFluidReaders.Reset();
            publication.Clear();
            if (Active) { var s = OniNativeColony.Status.Empty; _ = OniNativeColony.Stop(ref s); }
            ColonyPacing.Reset(); ColonyOwnerPersistence.Reset(); ModSettingsRuntime.Reset();
            ColonyClusterWorlds.Reset();ColonyStartingAir.Reset();OwnedCells=0;
            outsideCells=Array.Empty<int>();outsideKg=0;ReleasedOutsideCells=0;ReleasedOutsideKg=0;
            publicationCells=Array.Empty<int>();CellMapComparisons=0;ColonyOverlay.Reset();
            exposureWorldIds = spaceZoneCells = Array.Empty<int>();
            exposureZones = null;
            exposedCells = Array.Empty<uint>();
            exposureState = Array.Empty<bool>();
            exposureCount = 0; exposureUnsent = false; exposureTicksUnsent = 0;
            passiveSession=0;passiveFrame=ulong.MaxValue;WorldPassiveComparisons=WorldPassiveRows=WorldPassiveBusy=0;
            Active = false; considered = false; restoreAttempted = false; StartFailure = ""; loggedFault = ""; ColonyFault.Reset(); Publications = 0; PublicationMilliseconds = MaximumPublicationMilliseconds = 0; Census.Clear(); molarMass = Array.Empty<double>();
            completionObservedAt = 0; completionObservedFrame = ulong.MaxValue; frameTiming.Reset();
        }

        private static bool InRect(int cell, out int index)
        {
            index = -1;
            if (cell < 0 || cell >= Grid.CellCount) return false;
            if(!ColonyClusterWorlds.Contains(cell))return false;
            var x = cell % Grid.WidthInCells - x0; var y = cell / Grid.WidthInCells - y0;
            if (x < 0 || y < 0 || x >= width || y >= height) return false;
            index = x + y * width; return true;
        }
        internal static bool PublishedActivityFluid(uint cell)
        {
            var x=(long)(cell % config.GridWidth)-config.OffsetX;var y=(long)(cell / config.GridWidth)-config.OffsetY;
            return x>=0 && y>=0 && x<config.Width && y<config.Height && (views[(int)(x+y*config.Width)].Flags & OniNativeColony.ViewOwned)!=0;
        }
        // Readers: the published frame's ownership.
        internal static bool OwnsFluidCell(int cell) => Active && InRect(cell, out var index) && (views[index].Flags & OniNativeColony.ViewOwned) != 0;
        // Message routing: that ownership with the changes known since (ColonyRouting).
        private static bool OwnsFluid(int cell) => Active && InRect(cell, out var index) &&
            (ColonyRouting.Owned(cell) ?? (views[index].Flags & OniNativeColony.ViewOwned) != 0);

        internal static OniNativeColony.Material[] BuildCatalogue()
        {
            var list = new List<OniNativeColony.Material>();
            foreach (var e in ElementLoader.elements)
            {
                if (e == null || e.disabled || !(e.IsGas || e.IsLiquid)) continue;
                if (!(e.molarMass > 0) || !(e.specificHeatCapacity > 0) || e.IsLiquid && !(e.maxMass > 0)) continue;
                list.Add(new OniNativeColony.Material
                {
                    Size = 168, Version = OniNativeColony.AbiVersion, ElementHash = (int)e.id, NativeIndex = (uint)e.idx, Phase = e.IsGas ? 1U : 2U,
                    MolarMassKgPerMol = OniMolarMass.KgPerMol(e), SpecificHeatJPerKgK = e.specificHeatCapacity * 1000.0,
                    ConductivityWPerMK = Math.Max(0, (double)e.thermalConductivity), DensityKgPerM3 = e.IsLiquid ? e.maxMass : 0,
                    LowTemperatureK = e.lowTemp, HighTemperatureK = e.highTemp,
                    LowTarget = (int)e.lowTempTransitionTarget, HighTarget = (int)e.highTempTransitionTarget,
                    LowByproduct = (int)e.lowTempTransitionOreID, HighByproduct = (int)e.highTempTransitionOreID,
                    LowByproductFraction = Finite(e.lowTempTransitionOreMassConversion), HighByproductFraction = Finite(e.highTempTransitionOreMassConversion),
                    Id = e.id.ToString()
                });
            }
            return list.ToArray();
        }
        private static double Finite(float value) => float.IsNaN(value) || float.IsInfinity(value) ? 0 : value;

        private static void TryStart(Sim.GameDataUpdate* source)
        {
            if (considered || restoreAttempted || ColonyLoadRefusal.Refused || Game.Instance == null ||
                SaveLoader.Instance == null || ClusterManager.Instance == null || source->numFramesProcessed <= 0) return;
            var importing = SaveLoader.Instance.loadedFromSave;
            if (importing && ColonyOwnerPersistence.Import is { Accepted: false }) return;
            considered = true;
            try
            {
                if (importing && ColonyOwnerPersistence.Import == null)
                {
                    StartFailure = "Unrecognized simulation data in the loaded save";
                    ColonyNotices.Show("Mixed Atmospheres inactive", "This save uses a simulation format that Mixed Atmospheres cannot import. ONI keeps its own gases and liquids.");
                    return;
                }
                var packs = GameplayPacks.ActiveUnsupported();
                if (packs.Length != 0)
                {
                    StartFailure = "Unsupported gameplay packs are active: " + string.Join(", ", packs);
                    ColonyNotices.Show("Mixed Atmospheres inactive", ModAdmission.PacksColonyNotice(packs));
                    return;
                }
                var layout=CaptureWorldLayout();
                var cluster=DlcManager.IsExpansion1Active();
                Debug.Log($"[Mixed Atmospheres] Cluster layout {layout.GridWidth}x{layout.GridHeight}, {layout.ActiveRectangleCells} world cells: "+
                    string.Join("; ",layout.Worlds.Select(w=>$"world {w.Id} {(w.RocketInterior?"rocket":"asteroid")} {w.X},{w.Y} {w.Width}x{w.Height}")));
                if (!cluster && layout.Worlds.Count != 1)
                {
                    StartFailure = "The colony owner needs exactly one asteroid";
                    ColonyNotices.Show("Mixed Atmospheres inactive", "Mixed Atmospheres needs a colony on exactly one asteroid. This colony keeps ONI's own gases and liquids.");
                    return;
                }
                OniNativeColony.CheckLayouts();
                (config, materials) = Describe();
                x0 = (int)config.OffsetX; y0 = (int)config.OffsetY; width = (int)config.Width; height = (int)config.Height;
                publicationCells=ColonyPublicationMap.Create(Grid.WidthInCells,Grid.HeightInCells,x0,y0,width,height);
                catalogued = new bool[ElementLoader.elements.Count];
                foreach (var m in materials) catalogued[m.NativeIndex] = true;
                var vacuum = ElementLoader.FindElementByHash(SimHashes.Vacuum).idx;
                var cells = new OniNativeColony.Cell[width * height];
                var zones = World.Instance.zoneRenderData;
                for (var i = 0; i < cells.Length; ++i)
                {
                    var global = uncachedCellMap ? (x0+i%width)+(y0+i/width)*Grid.WidthInCells : publicationCells[i];
                    var element = ElementLoader.elements[source->elementIdx[global]];
                    // Unregistered cells are walls, including base-game grid
                    // margins. Use the same world-identity proof as the native
                    // custody mask, rather than admitting an exterior vacuum.
                    if(!layout.TryFind(global,out var region)||Grid.WorldIdx[global]!=region.Id)
                    {
                        if(!element.IsSolid&&!element.IsVacuum&&source->mass[global]>0)
                            throw new InvalidOperationException("Fluid outside a registered world cannot be omitted at import.");
                        cells[i]=new OniNativeColony.Cell{Kind=OniNativeColony.Solid};continue;
                    }
                    if(cellMapControl)
                    {
                        if(global!=(x0+i%width)+(y0+i/width)*Grid.WidthInCells)
                            throw new InvalidOperationException("Cached owner publication cell differs from current geometry.");
                        ++CellMapComparisons;
                    }
                    uint kind = element.IsSolid ? OniNativeColony.Solid :
                        element.IsVacuum && zones != null && zones.GetSubWorldZoneType(global) == ProcGen.SubWorld.ZoneType.Space ? OniNativeColony.Space :
                        OniNativeColony.Fluid;
                    var germ = kind == OniNativeColony.Fluid && source->diseaseCount[global] > 0 ? OniNativeColony.Germ(source->diseaseIdx[global]) : 0u;
                    cells[i] = new OniNativeColony.Cell { NativeIndex = element.idx, Kind = kind,
                        MassKg = kind == OniNativeColony.Fluid ? source->mass[global] : 0, TemperatureK = kind == OniNativeColony.Fluid ? source->temperature[global] : 0,
                        Disease = germ, DiseaseCount = germ != 0 ? source->diseaseCount[global] : 0 };
                    if (kind == OniNativeColony.Fluid && element.idx != vacuum && !catalogued[element.idx])
                        throw new NotSupportedException("Fluid element " + element.id + " has no catalogue entry.");
                }
                var started = System.Diagnostics.Stopwatch.StartNew();
                ColonyWorldGerms.Configure(); ColonyRadiationGerms.Configure(); ColonySublimation.Configure();
                var output = OniNativeColony.Status.Empty;
                _ = ModSettingsRuntime.BeforeStart(config.Flags); // the player's colony settings (docs/settings.md)
                if (!importing)
                    ColonyStartingAir.Capture(source,
                        c => zones != null && ElementLoader.elements[source->elementIdx[c]].IsVacuum && zones.GetSubWorldZoneType(c) == ProcGen.SubWorld.ZoneType.Space);
                OniNativeColony.Check(OniNativeColony.Start(ref config, materials, (uint)materials.Length, cells, (uint)cells.Length, ref output));
                Interop.FaceForces.NativeStarted(); // other mods' fans (docs/face-forces.md)
                ConfigureInitialWorldMembership(layout);
                ModSettingsRuntime.AfterStart();
                status = output; views = new OniNativeColony.CellView[cells.Length]; Active = true; ColonyActivity.Started(config.Flags, status.Session); ColonyPacingDriver.Ensure(); ConfigurePresentation();
                ColonyClusterWorlds.Initialize(cluster?layout:null);
                if (ColonyPipeRuntime.NewColoniesUseMixedPipes) ColonyPipeRuntime.StartForNewColony(); // docs/mixed-pipes.md#runtime
                if (importing) Debug.Log($"[Mixed Atmospheres] Imported the existing ONI colony. {ColonyPipeRuntime.StatusLine}. Initial pipe mass {ColonyConduits.InitialMass:R} kg. Future saves will require Mixed Atmospheres.");
                OwnedCells = cells.Count(c => c.Kind != OniNativeColony.Solid);
                // Backwall cells are a native layer behind the cells; their transitions emit through AddRemoveSubstance.
                var backwalls = 0;
                for (var i = 0; i < cells.Length; ++i) if (BackwallManager.HasBackwall((x0 + i % width) + (y0 + i / width) * Grid.WidthInCells)) ++backwalls;
                Debug.Log($"[Mixed Atmospheres] Colony owner started: {width}x{height} cells, {OwnedCells} owned, {materials.Length} materials, " +
                    $"reservoir {status.ReservoirKg:G6} kg, {backwalls} backwall cells, {started.ElapsedMilliseconds} ms; world germs: " + (ColonyWorldGerms.Supported ? "owner" : "legacy (" + ColonyWorldGerms.ConfigureFailure + ")") + ".");
            }
            catch (Exception error)
            {
                StartFailure = error.Message;
                if (Active) { ColonyFault.Raise("colony startup", error); return; }
                Debug.LogWarning("[Mixed Atmospheres] Colony owner did not start; native physics remains: " + error.Message);
                ColonyNotices.Show("Mixed Atmospheres inactive", "Mixed Atmospheres could not take over this colony's gases and liquids (" + error.Message +
                    "). The colony keeps ONI's own fluid simulation.");
            }
        }

        internal static OniNativeColony.Config Config => config;
        internal static OniNativeColony.Material[] Materials => materials;
        internal static byte[] Checkpoint() => ColonyCheckpointCopy.Read(OniNativeColony.Checkpoint, OniNativeColony.Check);
        internal static ColonyWorldLayout CaptureWorldLayout()
        {
            if(ClusterManager.Instance==null)throw new InvalidOperationException("The cluster has not been constructed.");
            return new ColonyWorldLayout(Grid.WidthInCells,Grid.HeightInCells,
                ClusterManager.Instance.WorldContainers.Select(world=>new ColonyWorldRegion(world.id,
                    world.WorldOffset.x,world.WorldOffset.y,world.WorldSize.x,world.WorldSize.y,world.IsModuleInterior)));
        }
        private static void ConfigureInitialWorldMembership(ColonyWorldLayout layout, bool restored = false)
        {
            try
            {
                outsideCells = restored ? OpenCellsOutsideWorlds(layout, out outsideKg) : Array.Empty<int>();
                ConfigureWorldMembership(layout);
            }
            catch
            {
                // Do not leave a native owner running if actual world identity
                // refuses its saved/imported topology before managed activation.
                var stopped=OniNativeColony.Status.Empty;_=OniNativeColony.Stop(ref stopped);throw;
            }
        }
        // Native vacuum is also used in empty cluster slots. Prove actual
        // registered-world membership independently of the saved fluid mask,
        // so a room cell closed in an old owner can be repaired after loading.
        // `exposure` false leaves the space-exposure map as it is (a rocket
        // interior whose template is still being placed).
        internal static void ConfigureWorldMembership(ColonyWorldLayout layout, bool exposure = true)
        {
            if(layout.GridWidth!=Grid.WidthInCells||layout.GridHeight!=Grid.HeightInCells)
                throw new InvalidOperationException("World membership grid differs from the owner.");
            var identities=layout.CellWorldIds();
            var membership=new byte[publicationCells.Length];
            for(var i=0;i<membership.Length;++i)
            {
                var cell=publicationCells[i];
                if(identities[cell]>=0 && Grid.WorldIdx[cell]==identities[cell])membership[i]=1;
            }
            // 2: an open cell outside every world, released after the restore.
            foreach(var i in outsideCells)if(membership[i]==0)membership[i]=2;
            OniNativeColony.Check(OniNativeColony.SetWorldMask(membership,(uint)membership.Length));
            if(!exposure)return;
            exposureWorldIds = identities;
            exposureZones = null;
            RefreshSpaceExposure(true);
        }

        // A colony saved by a build before 0.1.9 can hold open cells outside
        // every world (docs/colony-owner.md#cells-outside-every-world): ONI
        // lets a meteor leave the grid's left edge still emitting exhaust, the
        // cell index wraps to the grid's last columns, and those builds took
        // the gas found there. The restore keeps the saved image; then these
        // cells give up their gas and close, and ONI holds them as it does
        // without the mod.
        private static int[] outsideCells = Array.Empty<int>();
        private static double outsideKg;
        private static int[] OpenCellsOutsideWorlds(ColonyWorldLayout layout, out double kg)
        {
            kg = 0;
            var identities=layout.CellWorldIds(); var current=OniNativeColony.Status.Empty; var cells=new OniNativeColony.CellView[width*height];
            OniNativeColony.Check(OniNativeColony.Copy(ref current, cells, (uint)cells.Length));
            var found=new List<int>();
            for(var i=0;i<cells.Length;++i)
            {
                var cell=publicationCells[i];
                if((cells[i].Flags&OniNativeColony.ViewOwned)==0||(identities[cell]>=0&&Grid.WorldIdx[cell]==identities[cell]))continue;
                found.Add(i); kg+=cells[i].MassKg;
            }
            return found.ToArray();
        }
        // After the restored image has been verified, before any advance.
        internal static void ReleaseCellsOutsideWorlds()
        {
            if(outsideCells.Length==0)return;
            var edits=new OniNativeColony.Terrain[outsideCells.Length*2];
            for(var k=0;k<outsideCells.Length;++k)
            {
                var cell=(uint)publicationCells[outsideCells[k]];
                edits[2*k]=new OniNativeColony.Terrain{PublicCell=cell,Kind=OniNativeColony.Clear};
                edits[2*k+1]=new OniNativeColony.Terrain{PublicCell=cell,Kind=OniNativeColony.Close};
            }
            OniNativeColony.Check(OniNativeColony.QueueTerrain(edits,(uint)edits.Length));
            foreach(var i in outsideCells)ColonyRouting.Queued(publicationCells[i],OniNativeColony.Close);
            ReleasedOutsideCells=outsideCells.Length; ReleasedOutsideKg=outsideKg;
            Debug.Log($"[Mixed Atmospheres] Released {outsideCells.Length} cells holding {outsideKg:F1} kg outside every asteroid " +
                "(meteor exhaust an earlier build took over past the map's edge). Nothing inside an asteroid changes.");
        }
        internal static int ReleasedOutsideCells { get; private set; }
        internal static double ReleasedOutsideKg { get; private set; }

        private static int[] exposureWorldIds = Array.Empty<int>();
        private static ProcGen.SubWorld.ZoneType[]? exposureZones;
        private static int[] spaceZoneCells = Array.Empty<int>();
        private static uint[] exposedCells = Array.Empty<uint>();
        private static bool[] exposureState = Array.Empty<bool>();
        // The native call that takes the exposed cells waits for the owner to
        // finish the step it is in, and at a tick that step is often still
        // running: the game thread would stand still for the rest of it (100
        // to 250 ms on a large colony whose solver sets the pace). A changed
        // set therefore goes to the owner when it is idle: at the tick itself
        // when it is (as before), else from the first Unity frame that finds
        // it idle (SendSpaceExposureWhenIdle), and at the latest
        // ExposureWaitTicks ticks later, waiting then as before.
        // `configured` sets (a start, a restore, a new world layout) are sent
        // at once: the owner is fenced and idle there.
        private const int ExposureWaitTicks = 5;
        private static uint exposureCount;
        private static bool exposureUnsent;
        private static int exposureTicksUnsent;
        internal static long SpaceExposureDeferred { get; private set; }
        private static void SendSpaceExposure()
        {
            OniNativeColony.Check(OniNativeColony.SetVentCells(exposedCells, exposureCount));
            exposureUnsent = false; exposureTicksUnsent = 0;
        }
        // Once per Unity frame (the pacing driver).
        internal static void SendSpaceExposureWhenIdle()
        {
            if (!exposureUnsent || !Active || ColonyFault.Faulted || OniNativeColony.Busy() != 0) return;
            try { SendSpaceExposure(); }
            catch (Exception error) { ColonyFault.Raise("space exposure", error); }
        }

        private static void RefreshSpaceExposure(bool changed = false)
        {
            var configured = changed;
            // Restore may precede SubworldZoneRenderData.OnSpawn. GenerateTexture
            // replaces the game's zone array when the real map becomes available.
            var zones = World.Instance.zoneRenderData?.worldZoneTypes;
            if (changed || !ReferenceEquals(zones, exposureZones))
            {
                var candidates = new List<int>();
                if (zones != null)
                    foreach (var cell in publicationCells)
                        if (cell < zones.Length && exposureWorldIds[cell] >= 0 && zones[cell] == ProcGen.SubWorld.ZoneType.Space)
                            candidates.Add(cell);
                exposureZones = zones;
                spaceZoneCells = candidates.ToArray();
                exposedCells = new uint[spaceZoneCells.Length];
                exposureState = new bool[spaceZoneCells.Length];
                changed = true;
            }

            // Doors and backwalls change independently of the biome map. Check
            // exposure at the current tick and fence native only on a change.
            for (int i = 0; i < spaceZoneCells.Length; ++i)
            {
                var cell = spaceZoneCells[i];
                var exposed = Grid.WorldIdx[cell] == exposureWorldIds[cell] &&
                    !Grid.Solid[cell] && CellSelectionObject.IsExposedToSpace(cell);
                if (exposureState[i] != exposed) changed = true;
                exposureState[i] = exposed;
            }
            if (changed)
            {
                uint count = 0;
                for (int i = 0; i < spaceZoneCells.Length; ++i)
                    if (exposureState[i]) exposedCells[count++] = (uint)spaceZoneCells[i];
                exposureCount = count;
                if (!exposureUnsent) { exposureUnsent = true; exposureTicksUnsent = 0; }
            }
            if (!exposureUnsent) return;
            if (configured || OniNativeColony.Busy() == 0 || ++exposureTicksUnsent > ExposureWaitTicks) SendSpaceExposure();
            else ++SpaceExposureDeferred;
        }
        // The configuration and catalogue the running game would give this asteroid.
        internal static (OniNativeColony.Config config, OniNativeColony.Material[] materials) Describe(uint? savedFlags = null)
        {
            var layout=CaptureWorldLayout();
            var cluster=DlcManager.IsExpansion1Active();
            if(cluster)ColonyClusterWorlds.RequireCapability();
            if (!cluster&&(layout.Worlds.Count != 1 || layout.Worlds[0].RocketInterior))
                throw new NotSupportedException("The colony owner needs exactly one asteroid.");
            var world = layout.Worlds[0];
            var described = new OniNativeColony.Config
            {
                Size = 56, Version = OniNativeColony.AbiVersion,
                Flags = savedFlags ?? NewColonyFlags(),
                VacuumIndex = ElementLoader.FindElementByHash(SimHashes.Vacuum).idx,
                GridWidth = (uint)Grid.WidthInCells, GridHeight = (uint)Grid.HeightInCells,
                OffsetX = cluster?0u:(uint)world.X, OffsetY = cluster?0u:(uint)world.Y,
                Width = cluster?(uint)layout.GridWidth:(uint)world.Width, Height = cluster?(uint)layout.GridHeight:(uint)world.Height,
                GravityMetresPerSecondSquared = 9.81, MaximumTimestepSeconds = MaximumTimestepSeconds
            };
            // A floor measurement under the owner owns only its arena, border
            // included; the rest of the asteroid stays native.
            if (FloorArenas.OwnerRectangle(out var ax, out var ay, out var aw, out var ah))
            {
                described.OffsetX = (uint)ax; described.OffsetY = (uint)ay; described.Width = (uint)aw; described.Height = (uint)ah;
            }
            return (described, BuildCatalogue());
        }
        // Resume a saved owner after the native simulator has started.
        internal static void Restore(OniNativeColony.Config saved, byte[] image)
        {
            if (Active) throw new InvalidOperationException("A colony owner is already active.");
            OniNativeColony.CheckLayouts();
            if ((saved.Flags & OniNativeColony.GameKernel) != 0) RequireGameKernel();
            var (live, catalogue) = Describe(saved.Flags);
            // New-colony defaults may change; the native image validates its saved timestep.
            live.MaximumTimestepSeconds = saved.MaximumTimestepSeconds;
            if (!live.Equals(saved)) throw new NotSupportedException("The saved colony geometry differs from the loaded asteroid.");
            config = saved; materials = catalogue;
            x0 = (int)config.OffsetX; y0 = (int)config.OffsetY; width = (int)config.Width; height = (int)config.Height;
            publicationCells=ColonyPublicationMap.Create(Grid.WidthInCells,Grid.HeightInCells,x0,y0,width,height);
            ColonyWorldGerms.Configure(); ColonyRadiationGerms.Configure(); ColonySublimation.Configure();
            var output = OniNativeColony.Status.Empty;
            ModSettingsRuntime.BeforeRestore(); // the gas source energy this colony recorded
            try { OniNativeColony.Check(OniNativeColony.Restore(ref config, materials, (uint)materials.Length, image, (uint)image.Length, ref output)); }
            catch (InvalidOperationException error) when (!ColonyWorldGerms.Supported && ColonyWorldGerms.ConfigureFailure.Length != 0)
            {
                // A save that evolves world germs needs the disease table; say why it is missing.
                throw new InvalidOperationException(error.Message + " (world germ rules unavailable: " + ColonyWorldGerms.ConfigureFailure + ")", error);
            }
            Interop.FaceForces.NativeStarted(); // other mods' fans (docs/face-forces.md)
            ConfigureInitialWorldMembership(CaptureWorldLayout(), restored: true);
            ModSettingsRuntime.Restored(); // the settings this colony recorded (docs/settings.md)
            status = output; views = new OniNativeColony.CellView[width * height]; considered = true; Active = true; ColonyActivity.Started(config.Flags, status.Session); ColonyPacingDriver.Ensure(); ConfigurePresentation();
            ColonyClusterWorlds.Initialize(DlcManager.IsExpansion1Active()?CaptureWorldLayout():null);
            OniNativeColony.Check(OniNativeColony.Copy(ref status, views, (uint)views.Length));
            OwnedCells = views.Count(v => (v.Flags & OniNativeColony.ViewOwned) != 0);
            Debug.Log($"[Mixed Atmospheres] Colony owner restored at frame {status.CompletedFrames}: {OwnedCells} owned cells.");
        }

        // After every native message: start at the first completed frame, then
        // publish each completed owner frame into the game's data copy.
        // On a failed publication, ONI can keep reading the last complete
        // snapshot. Its one-shot events have already been delivered.
        internal static IntPtr AfterNativeMessage(int message, IntPtr pointer)
        {
            if (message != PrepareGameData || pointer == IntPtr.Zero || !Available) return pointer;
            var begun = ColonyFrameLog.Now;
            var heap = ColonyFrameLog.Enabled ? GC.GetTotalMemory(false) : 0; var collectionsBefore = ColonyFrameLog.Enabled ? GC.CollectionCount(0) : 0;
            try { ColonyFault.Inject("publication"); return Publish(pointer); }
            catch (Exception error) { ColonyFault.Raise("owner publication", error); return publication.FreezeCurrent(); }
            finally { ColonyFrameLog.Add(ColonyFrameLog.Part.Publication, begun); ColonyFrameLog.Published(); ColonyFrameLog.HeapDone(heap, collectionsBefore); }
        }
        private static readonly bool presentationThread = Environment.GetEnvironmentVariable("MA_COLONY_PRESENTATION_THREAD") != "0";
        private static IntPtr Publish(IntPtr pointer)
        {
            var source = (Sim.GameDataUpdate*)pointer;
            ColonyActors.Observe(source);
            if (!Active && ClusterManager.Instance != null && ColonyOwnerPersistence.TakePending() is var (saved, image)) { restoreAttempted = true; ColonyOwnerPersistence.RestoreOwner(saved, image); }
            if (!Active) { TryStart(source); if (!Active) return pointer; }
            ColonyClusterWorlds.Synchronize(source);
            var receiptPublicationGeneration=receiptPump.Generation;
            var started = System.Diagnostics.Stopwatch.GetTimestamp();
            var lapStarted = started; var frameLap = started;
            var lapHeap = ColonyFrameLog.Enabled ? GC.GetTotalMemory(false) : 0; var lapCollections = GC.CollectionCount(0);
            var laps = publicationLog ? new System.Text.StringBuilder() : null;
            var previousCollections=publicationLog?GC.CollectionCount(0):0;
            void Lap(string name)
            {
                if (ColonyFrameLog.Enabled)
                {
                    var stamp = System.Diagnostics.Stopwatch.GetTimestamp();
                    ColonyFrameLog.AddTicks(name switch { "views" => ColonyFrameLog.Part.Views, "snapshot" => ColonyFrameLog.Part.Snapshot, "overlay" => ColonyFrameLog.Part.Overlay,
                        "receipts" => ColonyFrameLog.Part.Receipts, "presentation" => ColonyFrameLog.Part.Presentation, _ => ColonyFrameLog.Part.Actors }, stamp - frameLap);
                    frameLap = stamp;
                    var heapNow = GC.GetTotalMemory(false);
                    if (GC.CollectionCount(0) == lapCollections) ColonyFrameLog.AddHeap("lap_" + name, Math.Max(0, heapNow - lapHeap));
                    lapHeap = heapNow; lapCollections = GC.CollectionCount(0);
                }
                if (laps == null) return;
                var now = System.Diagnostics.Stopwatch.GetTimestamp();
                laps.AppendFormat(System.Globalization.CultureInfo.InvariantCulture, " {0} {1:F3}", name,
                    (now - lapStarted) * 1000.0 / System.Diagnostics.Stopwatch.Frequency);
                var collections=GC.CollectionCount(0);
                if(collections!=previousCollections)laps.AppendFormat(" [{0}_gc={1}]",name,unchecked(collections-previousCollections));
                previousCollections=collections;
                lapStarted = now;
            }
            ColonyReaderPin.Show(status.Session);
            var output = OniNativeColony.Status.Empty;
            // Both inputs are immutable until we return. Copy the native
            // planes into the publisher's spare while the main thread reads
            // the pinned fluid views. Join before invoking game callbacks.
            var width = Grid.WidthInCells;
            var height = Grid.HeightInCells;
            var snapshot = presentationThread && ColonyReaderPin.Pinned && publication.HasSpare &&
                views.Length >= 65536 && Environment.ProcessorCount >= 8
                ? publication.BeginAsync(pointer, width, height)
                : null;
            System.Threading.Tasks.Task? presenting = null;
            try
            {
            var viewsCopied = ColonyViewCache.Copy(ref output, views);
            Lap("views");
            status = output;
            // The presentation's copy of the completed frame's readings touches
            // nothing the rest of the publication does: it runs beside the
            // snapshot, overlay and receipts and is joined where it was called.
            var presentedFrame = status.CompletedFrames;
            // Only for a new frame (the views were written): a data request without one publishes nothing.
            if (presentationThread && viewsCopied)
                presenting = System.Threading.Tasks.Task.Run(() => ColonyPresentation.Publish(presentedFrame));
            var prepared = snapshot?.GetAwaiter().GetResult();
            var receiptPublicationSession=output.Session;var receiptPublicationFrame=output.CompletedFrames;
            if(worldPassiveControl)ObserveWorldPassives();
            var timedCompletion = false; var matchedCompletion = false; long submittedAt = 0;
            if ((publicationLog || ColonyPerformanceLog.Enabled) && status.CompletedFrames != completionObservedFrame)
            {
                var now = System.Diagnostics.Stopwatch.GetTimestamp();
                matchedCompletion = frameTiming.Observe(status.CompletedFrames, out submittedAt); timedCompletion = true;
                if (publicationLog)
                {
                    var elapsed = matchedCompletion ? (now - submittedAt) * 1000.0 / System.Diagnostics.Stopwatch.Frequency : 0;
                    Debug.Log(FormattableString.Invariant($"[Mixed Atmospheres] handoff frame {status.CompletedFrames} matched {(matchedCompletion ? 1 : 0)} submit_to_observed_ms {elapsed:F3} owner_ms {status.LastAdvanceMilliseconds:F3} frame_s {status.LastFrameSeconds:R}"));
                }
                completionObservedAt = now; completionObservedFrame = status.CompletedFrames;
            }
            if (status.State == 2 && loggedFault != status.Error)
            {
                loggedFault = status.Error;
                if (ColonyFault.InjectedFault) Debug.LogWarning("[Mixed Atmospheres] Colony owner stopped by its injected control fault: " + status.Error);
                else Debug.LogError("[Mixed Atmospheres] Colony owner faulted; fluids are frozen: " + status.Error);
                ColonyNotices.Show("Mixed Atmospheres stopped", "The gas and liquid simulation stopped: " + status.Error +
                    "\n\nGases and liquids, in the world and in pipes, are frozen and this colony cannot be saved. Load your last save to continue.");
            }
            var copy = prepared ?? publication.Begin(source, width, height);
            snapshot = null;
            Lap("snapshot");
            try
            {
                var masses = copy.CellBuffer<float>(nameof(Sim.GameDataUpdate.mass));
                var temperatures = copy.CellBuffer<float>(nameof(Sim.GameDataUpdate.temperature));
                var elements = copy.CellBuffer<ushort>(nameof(Sim.GameDataUpdate.elementIdx));
                var diseases = copy.CellBuffer<byte>(nameof(Sim.GameDataUpdate.diseaseIdx));
                var germs = copy.CellBuffer<int>(nameof(Sim.GameDataUpdate.diseaseCount));
                var changeCount=0;var irradiatedCount=0;
                var radiation = ColonyRadiationGerms.Enabled ? copy.CellBuffer<float>(nameof(Sim.GameDataUpdate.radiation)) : default;
                var ownedNow=0;
                // The loop reads the game's element tables once: nothing in it
                // changes them (main thread).
                var gridElements=Grid.Element;var catalogue=ElementLoader.elements;var cellMap=publicationCells;
                var mapped=!uncachedCellMap&&!cellMapControl;
                var solid=mapped?ColonyOverlay.SolidElements(catalogue):null;
                if(solid!=null)
                {
                    fixed(float* massPlane=masses)fixed(float* temperaturePlane=temperatures)fixed(float* radiationPlane=radiation)
                    fixed(ushort* elementPlane=elements)fixed(byte* diseasePlane=diseases)fixed(int* germPlane=germs)
                    {
                        var planes=new ColonyOverlay.Planes{Masses=massPlane,Temperatures=temperaturePlane,Radiation=radiation.Length!=0?radiationPlane:null,
                            Elements=elementPlane,Diseases=diseasePlane,Germs=germPlane};
                        ownedNow=ColonyOverlay.Apply(views,cellMap,in planes,gridElements,solid,!viewsCopied,
                            ref substanceChanges,ref changeCount,ref irradiatedCells,ref irradiatedRads,ref irradiatedCount);
                    }
                }
                else
                {
                ColonyOverlay.Forget();
                for (var i = 0; i < views.Length; ++i)
                {
                    ref readonly var view = ref views[i];
                    var owned=(view.Flags&OniNativeColony.ViewOwned)!=0;
                    if(owned)++ownedNow;
                    int global;
                    if(mapped)global=cellMap[i];
                    else
                    {
                        global = uncachedCellMap ? (x0+i%width)+(y0+i/width)*Grid.WidthInCells : cellMap[i];
                        if(cellMapControl)
                        {
                            if(global!=(x0+i%width)+(y0+i/width)*Grid.WidthInCells)
                                throw new InvalidOperationException("Cached owner publication cell differs from current geometry.");
                            ++CellMapComparisons;
                        }
                    }
                    // A cell the owner does not publish shows native's cell, as
                    // does one a solid has just replaced (the owner displaces its
                    // fluid at its next step). ONI's Grid.Element follows only
                    // substance-change events, so a cell the owner left gets one.
                    var published=elements[global];
                    if (!owned || catalogue[published].IsSolid)
                    {
                        var shown=gridElements[global];
                        if (shown != null && shown.idx != published)
                        {
                            if(changeCount==substanceChanges.Length)Array.Resize(ref substanceChanges,changeCount*2);
                            substanceChanges[changeCount++]=new Sim.SubstanceChangeInfo { cellIdx = global, newElemIdx = published };
                        }
                        continue;
                    }
                    var mass=view.MassKg;
                    if (radiation.Length != 0 && radiation[global] > 0 && mass > 0)
                    {
                        if(irradiatedCount==irradiatedCells.Length){Array.Resize(ref irradiatedCells,irradiatedCount*2);Array.Resize(ref irradiatedRads,irradiatedCount*2);}
                        irradiatedCells[irradiatedCount]=(uint)global;irradiatedRads[irradiatedCount++]=radiation[global];
                    }
                    var element = (ushort)view.ElementIndex;
                    masses[global] = mass; temperatures[global] = mass > 0 ? view.TemperatureK : 0;
                    diseases[global] = OniNativeColony.DiseaseIdx(view.Disease); germs[global] = view.Disease != 0 ? view.DiseaseCount : 0;
                    if (published != element || gridElements[global].idx != element)
                    {
                        if(changeCount==substanceChanges.Length)Array.Resize(ref substanceChanges,changeCount*2);
                        substanceChanges[changeCount++]=new Sim.SubstanceChangeInfo { cellIdx = global, newElemIdx = element };
                    }
                    elements[global] = element;
                }
                }
                OwnedCells=ownedNow;
                ColonyRadiationGerms.Apply(irradiatedCells,irradiatedRads,irradiatedCount);
                copy.AppendEvents<Sim.SubstanceChangeInfo>(SnapshotEventChannel.SubstanceChangeInfo, new ReadOnlySpan<Sim.SubstanceChangeInfo>(substanceChanges,0,changeCount));
                Lap("overlay");
                var receiptObservedThrough=DeliverReceipts(copy);
                Lap("receipts");
                ColonyActivity.ValidatePublication(status);
                ColonyActors.Publish(copy);
                Lap("actors");
                ++Publications;
                if (presenting != null) { var joined = presenting; presenting = null; joined.GetAwaiter().GetResult(); }
                else ColonyPresentation.Publish(status.CompletedFrames);
                ColonyStartingAir.Update();
                Lap("presentation");
                PublicationMilliseconds = (System.Diagnostics.Stopwatch.GetTimestamp() - started) * 1000.0 / System.Diagnostics.Stopwatch.Frequency;
                MaximumPublicationMilliseconds = Math.Max(MaximumPublicationMilliseconds, PublicationMilliseconds);
                if (timedCompletion) ColonyPerformanceLog.Published(status.Session, submittedAt, System.Diagnostics.Stopwatch.GetTimestamp(), matchedCompletion);
                if (laps != null) Debug.Log($"[Mixed Atmospheres] publication frame {status.CompletedFrames} native {source->numFramesProcessed}:{laps}");
                ArmReceiptPump(receiptPublicationGeneration,receiptPublicationSession,receiptPublicationFrame,receiptObservedThrough);
            }
            catch { publication.Abandon(copy); throw; }
            // Hand over the completed snapshot last so a failure can still
            // return the previous one. Nothing may follow the handover.
            return publication.Commit(copy, SpeedControlScreen.Instance != null && SpeedControlScreen.Instance.IsPaused);
            }
            finally
            {
                // A publication that failed before the join: let the copy finish; its own failures are reported by it.
                if (presenting != null) try { presenting.Wait(); } catch (AggregateException) { }
                if (snapshot != null) publication.DrainFailedPublication(snapshot);
            }
        }

        // Only a completed publication whose receipt epoch, owner and fault
        // state survived it fences the idle byproduct pump.
        private static void ArmReceiptPump(ulong generation,ulong session,ulong frame,ulong observedThrough)
        {
            if(receiptPump.Generation==generation && Active && !ColonyFault.Faulted)
                receiptPump.Published(session,frame,observedThrough,Time.frameCount);
        }
        private static void ObserveWorldPassives()
        {
            if(status.Session==passiveSession && status.CompletedFrames==passiveFrame)return;
            var selected=-1;
            for(var i=0;i<views.Length;++i)
                if((views[i].Flags&OniNativeColony.ViewOwned)!=0)
                {
                    if(selected<0)selected=i;
                    if(views[i].Disease!=0){selected=i;break;}
                }
            if(selected<0)return;
            var cell=(uint)publicationCells[selected];
            var result=ColonyWorldPassives.Read(OniNativeColony.ReadPassives,status.Session,status.CompletedFrames,new[]{cell},out var observation);
            if(result==ColonyWorldPassives.Busy){++WorldPassiveBusy;return;}
            OniNativeColony.Check(result);
            ColonyWorldPassives.ValidateLegacyProjection(observation!,cell,views[selected].Disease,views[selected].DiseaseCount);
            ++WorldPassiveComparisons;WorldPassiveRows+=observation!.Rows.Count;
            passiveSession=status.Session;passiveFrame=status.CompletedFrames;
        }
        internal static void InvalidateLifecycleReadings()
        {
            passiveSession=0;passiveFrame=ulong.MaxValue;
            ColonyPresentation.InvalidateLifecycleReadings();
        }
        // A conversion's solid byproduct (salt from boiling salt water, a hidden
        // liquid freezing) becomes debris. The owner batches them per cell and
        // element (docs/colony-owner.md#byproduct-batches): one receipt, one spawn.
        internal static void SpawnByproduct(in OniNativeColony.Receipt r)
        {
            var element = ElementLoader.FindElementByHash((SimHashes)r.Callback);
            if (element == null || !(r.MassKg > 0)) return;
            var cell = (int)r.PublicCell;
            var target = MergeTarget(cell, element.tag, r.MassKg);
            if (ColonyFrameLog.Enabled) ColonyFrameLog.CountByproduct(element.id.ToString(), r.MassKg, target == Merge.Live);
            // A debris item carries one disease (ONI's own item disease): the receipt's germs, if any.
            element.substance.SpawnResource(Grid.CellToPosCCC(cell, Grid.SceneLayer.Ore), r.MassKg, r.TemperatureK, OniNativeColony.DiseaseIdx(r.Disease), r.Disease != 0 ? r.DiseaseCount : 0,
                prevent_merge: target == Merge.Dying);
        }
        internal enum Merge { None, Live, Dying }
        // Substance.SpawnResource adds the mass to the first same-element item in
        // the cell's pickupable layer (Live). Debris that landed there this frame
        // may already have been absorbed by its neighbour and only await
        // destruction at the end of the frame (Dying); a byproduct merged into it
        // would vanish with it. Spawn a separate item then; ONI's own landing
        // merge still joins it.
        internal static Merge MergeTarget(int cell, Tag tag, float mass)
        {
            if (!Grid.IsValidCell(cell)) return Merge.None;
            var head = Grid.Objects[cell, (int)ObjectLayer.Pickupables];
            var first = head != null ? head.GetComponent<Pickupable>() : null;
            for (var item = first != null ? first.objectLayerListItem : null; item != null; item = item.nextItem)
            {
                var id = item.gameObject != null ? item.gameObject.GetComponent<KPrefabID>() : null;
                if (id == null || id.PrefabTag != tag) continue;
                var element = id.GetComponent<PrimaryElement>();
                if (element == null || element.Mass + mass > PrimaryElement.MAX_MASS) continue;
                return id.pendingDestruction || item.pickupable != null && item.pickupable.wasAbsorbed ? Merge.Dying : Merge.Live;
            }
            return Merge.None;
        }
        internal static bool MergeTargetIsDying(int cell, Tag tag, float mass) => MergeTarget(cell, tag, mass) == Merge.Dying;
        // A receipt the adapter cannot settle (a pipe outcome it must refuse)
        // faults the owner (ColonyFault); a faulted owner's receipts are not
        // delivered again (they would refuse again).
        // Main-thread time one publication may spend on receipts before it
        // leaves the remaining byproducts for the next one (0: no limit;
        // MA_COLONY_RECEIPT_BUDGET_MS overrides, for measurements). A backlog
        // beyond ReceiptBacklogLimit is delivered at once.
        private static readonly long ReceiptBudgetTicks = (long)(ReceiptBudgetMilliseconds() * System.Diagnostics.Stopwatch.Frequency / 1000);
        private const int ReceiptBacklogLimit = 1500;
        private static double ReceiptBudgetMilliseconds() =>
            double.TryParse(Environment.GetEnvironmentVariable("MA_COLONY_RECEIPT_BUDGET_MS"), System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out var value) && value >= 0 ? value : 2;
        internal static long DeferredReceiptPublications { get; private set; }
        private static ulong DeliverReceipts(OwnedGameDataSnapshot copy)
        {
            if (ColonyFault.Faulted || !receiptPump.TryEnter(out var lease)) return 0;
            using(lease)
            {
                try { ColonyFault.Inject("receipts"); return DeliverReceiptsOrThrow(copy,lease); }
                catch (Exception error) { ColonyFault.Raise("receipt settlement", error); return 0; }
            }
        }
        private static ulong DeliverReceiptsOrThrow(OwnedGameDataSnapshot copy,ColonyReceiptPumpState.Lease lease)
        {
            var begunAt = System.Diagnostics.Stopwatch.GetTimestamp();
            var begun=publicationLog ? begunAt : 0;
            OniNativeColony.Check(OniNativeColony.CopyReceipts(receipts, (uint)receipts.Length, out var count));
            var copied=publicationLog ? System.Diagnostics.Stopwatch.GetTimestamp() : 0;
            if (count == 0)
            {
                if(publicationLog && (copied-begun)*1000.0/System.Diagnostics.Stopwatch.Frequency>.1)
                    Debug.Log(FormattableString.Invariant($"[Mixed Atmospheres] receipt delivery frame {status.CompletedFrames} available 0 delivered 0 copy_ms {(copied-begun)*1000.0/System.Diagnostics.Stopwatch.Frequency:F3}"));
                return 0;
            }
            var consumed = new List<Sim.MassConsumedCallback>(); var emitted = new List<Sim.MassEmittedCallback>();
            var removed = new List<Sim.ConsumedMassInfo>();
            var through = 0UL; var delivered = (int)Math.Min(count, (uint)receipts.Length);
            var observedThrough=receipts[delivered-1].Sequence;
            var byproducts=0;long byproductTicks=0,maximumByproductTicks=0;
            var receiptCollections=publicationLog ? GC.CollectionCount(0) : 0;
            // Spawning a byproduct is a game object: a burst of them is spread
            // over publications. The rest stay unacknowledged in the owner and
            // arrive, in order, with the next ones (docs/colony-owner.md#main-thread-smoothness).
            var stepSeconds = ColonySaveBarrier.StepSeconds;
            var limited = ReceiptBudgetTicks > 0 && delivered <= ReceiptBacklogLimit && stepSeconds > 0;
            for (var k = 0; k < delivered; ++k)
            {
                // A fault latches: this session never delivers these receipts again.
                if(ColonyFault.Faulted)return 0;
                if(!receiptPump.Current(lease))break;
                var r = receipts[k];
                if (limited && k > 0 && r.Kind == OniNativeColony.Byproduct && System.Diagnostics.Stopwatch.GetTimestamp() - begunAt > ReceiptBudgetTicks)
                { delivered = k; ++DeferredReceiptPublications; break; }
                through = r.Sequence;
                if (ColonyPipePorts.Receipt(in r)) continue;
                if (ColonyActors.IsConsumerReceipt(r)) { if (r.MassKg > 0) removed.Add(ColonyActors.Event(r)); }
                else if (r.Kind == OniNativeColony.Byproduct)
                {
                    var before=publicationLog ? System.Diagnostics.Stopwatch.GetTimestamp() : 0;
                    SpawnByproduct(r);
                    if(publicationLog)
                    {
                        var elapsed=System.Diagnostics.Stopwatch.GetTimestamp()-before;
                        byproductTicks+=elapsed;maximumByproductTicks=Math.Max(maximumByproductTicks,elapsed);++byproducts;
                    }
                }
                else if (r.Kind == OniNativeColony.Extract)
                    consumed.Add(new Sim.MassConsumedCallback { callbackIdx = r.Callback, elemIdx = (ushort)r.NativeIndex, mass = r.MassKg,
                        temperature = r.MassKg > 0 ? r.TemperatureK : 0, diseaseIdx = OniNativeColony.DiseaseIdx(r.Disease), diseaseCount = r.DiseaseCount });
                else
                    emitted.Add(new Sim.MassEmittedCallback { callbackIdx = r.Callback, elemIdx = (ushort)r.NativeIndex, suceeded = (byte)(r.MassKg > 0 ? 1 : 0),
                        mass = r.MassKg, temperature = r.TemperatureK, diseaseIdx = OniNativeColony.DiseaseIdx(r.Disease), diseaseCount = r.DiseaseCount });
            }
            var dispatched=publicationLog ? System.Diagnostics.Stopwatch.GetTimestamp() : 0;
            if(ColonyFault.Faulted)return 0;
            // A lifecycle reset during a spawn ended the lease. Its debris and
            // collected callbacks already belong to this prefix: settle it exactly
            // as below while its own session still holds it unacknowledged, so a
            // surviving session cannot deliver (and spawn) it again.
            var leased=receiptPump.Current(lease);
            if(!leased && (through==0 || ReceiptPrefixHead(status.Session)!=receipts[0].Sequence))return 0;
            copy.AppendEvents<Sim.MassConsumedCallback>(SnapshotEventChannel.MassConsumedCallbacks, consumed.ToArray());
            copy.AppendEvents<Sim.MassEmittedCallback>(SnapshotEventChannel.MassEmittedCallbacks, emitted.ToArray());
            copy.AppendEvents<Sim.ConsumedMassInfo>(SnapshotEventChannel.RemovedMassEntries, removed.ToArray());
            var appended=publicationLog ? System.Diagnostics.Stopwatch.GetTimestamp() : 0;
            if(ColonyFault.Faulted || leased && !receiptPump.Current(lease))return 0;
            OniNativeColony.Check(OniNativeColony.AckReceipts(through));
            var acknowledged=publicationLog ? System.Diagnostics.Stopwatch.GetTimestamp() : 0;
            ColonyPipePorts.Acknowledged(through);
            if(publicationLog)
            {
                var finished=System.Diagnostics.Stopwatch.GetTimestamp();var factor=1000.0/System.Diagnostics.Stopwatch.Frequency;
                var receiptCollectionsAfter=GC.CollectionCount(0);
                Debug.Log(FormattableString.Invariant($"[Mixed Atmospheres] receipt delivery frame {status.CompletedFrames} available {count} delivered {delivered} copy_ms {(copied-begun)*factor:F3} dispatch_ms {(dispatched-copied)*factor:F3} byproducts {byproducts} byproduct_ms {byproductTicks*factor:F3} append_ms {(appended-dispatched)*factor:F3} ack_ms {(acknowledged-appended)*factor:F3} settle_ms {(finished-acknowledged)*factor:F3} step_s {stepSeconds:R} limited {(limited?1:0)} budget_ms {ReceiptBudgetTicks*factor:F3} byproduct_max_ms {maximumByproductTicks*factor:F3} gc_delta {unchecked(receiptCollectionsAfter-receiptCollections)}"));
            }
            return leased ? observedThrough : 0;
        }

        // Mass and heat messages for owned fluid cells go to the owner. Returns
        // true when the whole batch was claimed.
        // A message the owner cannot handle faults the owner (ColonyFault). A
        // fluid edit is then dropped (fluids are frozen); frames, digs, cell
        // properties and germ edits still reach ONI for its solids.
        internal static bool TryHandle(int message, int length, int count, byte* payload)
        {
            if (count <= 0 || payload == null || !Available) return false;
            var begun = ColonyFrameLog.Now;
            try
            {
                if (message == MassEmission || message == MassConsumption || message == ModifyCellEnergy) ColonyFault.Inject("messages");
                return Handle(message, length, count, payload);
            }
            catch (Exception error)
            {
                ColonyFault.Raise("owner messages", error);
                return message != NewGameFrame && message != Dig && message != CellProperties && message != ColonyWorldGerms.CellDiseaseModification;
            }
            finally { ColonyFrameLog.Add(ColonyFrameLog.Part.Messages, begun); }
        }
        private static bool Handle(int message, int length, int count, byte* payload)
        {
            ColonyGermCleaners.Observe(message, length, count, payload);
            if (ColonyActors.TryHandle(message, length, count, payload, Active)) return true;
            if (!Active) return false;
            if (message == NewGameFrame && length >= 4)
            {
                var begun = publicationLog ? System.Diagnostics.Stopwatch.GetTimestamp() : 0;
                if (*(float*)payload > 0) { ColonyFrameLog.TickPosted(); using (ColonyFrameLog.Track("tick_space_exposure")) RefreshSpaceExposure(); }
                ColonyGermCleaners.Tick(*(float*)payload);
                ColonyActivity.QueueFrame(*(float*)payload, settle: true);
                if ((publicationLog || ColonyPerformanceLog.Enabled) && *(float*)payload > 0)
                {
                    var now = System.Diagnostics.Stopwatch.GetTimestamp();
                    var submittedFrame = frameTiming.Submit(status.CompletedFrames, now);
                    if (publicationLog)
                    {
                        var factor = 1000.0 / System.Diagnostics.Stopwatch.Frequency;
                        var ready = completionObservedAt == 0 ? 0 : (now - completionObservedAt) * factor;
                        Debug.Log(FormattableString.Invariant($"[Mixed Atmospheres] submit target_frame {submittedFrame} observed_frame {status.CompletedFrames} since_observed_ms {ready:F3} queue_actors_ms {(now - begun) * factor:F3}; busy {OniNativeColony.Busy()}"));
                    }
                }
                return false;
            }
            switch (message)
            {
                case MassEmission: return Claim(length, 24, count, payload, (data, list) =>
                {
                    var cell = BinaryPrimitives.ReadInt32LittleEndian(data);
                    // cell, callback, mass, temperature, germs, element, disease
                    var germs = BinaryPrimitives.ReadInt32LittleEndian(data.Slice(16)); var germ = germs > 0 ? OniNativeColony.Germ(data[22]) : 0u;
                    var callback = BinaryPrimitives.ReadInt32LittleEndian(data.Slice(4));
                    // A comet's exhaust (ColonyCometExhaust): the owner may sink it at once.
                    var exhaust = callback == -1 && ColonyCometExhaust.Emitting ? OniNativeColony.CometExhaustFlag : 0u;
                    list.Add(new OniNativeColony.Transfer { PublicCell = (uint)cell, NativeIndex = BinaryPrimitives.ReadUInt16LittleEndian(data.Slice(20)),
                        Kind = OniNativeColony.Inject | exhaust, Callback = callback,
                        MassKg = BitConverter.Int32BitsToSingle(BinaryPrimitives.ReadInt32LittleEndian(data.Slice(8))),
                        TemperatureK = BitConverter.Int32BitsToSingle(BinaryPrimitives.ReadInt32LittleEndian(data.Slice(12))),
                        Disease = germ, DiseaseCount = germ != 0 ? germs : 0 });
                }, rectAnywhere: true);
                case MassConsumption:
                    // A withdrawal of a solid element is ONI's: the owner holds no solids. A Beeta mines
                    // a uranium ore tile this way (BeeForageStates.MineTarget: the tile's own element,
                    // radius 1); claimed here, the request never reached ONI, the Beeta's callback got
                    // 0 kg and the tile kept its mass (until 1.13.8; scenario message-edges).
                    if (length == 16 && SolidWithdrawal(count, payload)) return false;
                    return Claim(length, 16, count, payload, (data, list) =>
                {
                    var cell = BinaryPrimitives.ReadInt32LittleEndian(data);
                    list.Add(new OniNativeColony.Transfer { PublicCell = (uint)cell, NativeIndex = BinaryPrimitives.ReadUInt16LittleEndian(data.Slice(12)),
                        Kind = OniNativeColony.Extract, Radius = Math.Max((uint)data[14], (uint)data[15]), Callback = BinaryPrimitives.ReadInt32LittleEndian(data.Slice(4)),
                        MassKg = BitConverter.Int32BitsToSingle(BinaryPrimitives.ReadInt32LittleEndian(data.Slice(8))) });
                }, rectAnywhere: true);
                case ColonyWorldGerms.CellDiseaseModification:
                    ColonyWorldGerms.Route(length, count, payload, OwnsFluid);
                    return false;
                case CellProperties when length == 12:
                {
                    // An airflow tile (liquid-impermeable, not solid) passes gas
                    // but no liquid; ONI still records the property natively.
                    for (var k = 0; k < count; ++k)
                    {
                        var d = payload + k * length;
                        var cell = *(int*)d;
                        if ((d[8] & LiquidImpermeable) != 0 && InRect(cell, out _))
                            QueueTerrain(cell, d[9] != 0 ? OniNativeColony.BlockLiquid : OniNativeColony.PassLiquid);
                    }
                    return false;
                }
                case Dig:
                {
                    // ONI digs the tile natively; the owner opens the cell, for
                    // every dig of a batch.
                    if (length < 4) return false;
                    for (var k = 0; k < count; ++k)
                    {
                        var cell = *(int*)(payload + k * length);
                        // An open of an owned cell changes nothing: never let a stale view skip one.
                        if (InRect(cell, out _)) QueueTerrain(cell, OniNativeColony.Open);
                    }
                    return false;
                }
                case ModifyCell when length == 28 && payload[22] != 0:
                {
                    // Element replacement (building, deconstruction, placement):
                    // ONI replaces natively; the owner closes or opens the cell
                    // and books any fluid the replacement places.
                    for (var k = 0; k < count; ++k)
                    {
                        var d = new ReadOnlySpan<byte>(payload + k * length, length);
                        var cell = BinaryPrimitives.ReadInt32LittleEndian(d);
                        if (!InRect(cell, out _)) continue;
                        var element = ElementLoader.elements[BinaryPrimitives.ReadUInt16LittleEndian(d.Slice(20))];
                        var mass = BitConverter.Int32BitsToSingle(BinaryPrimitives.ReadInt32LittleEndian(d.Slice(12)));
                        // The owner resolves each edit against the cell as it is when
                        // the edit applies (a close of a wall, an open of an owned
                        // cell and a clear of a wall change nothing), never against a
                        // view that may predate the cell's last open or close.
                        if (element.IsSolid) { QueueTerrain(cell, OniNativeColony.Close); continue; }
                        QueueTerrain(cell, OniNativeColony.Open);
                        // A plain replacement replaces the cell's fluid; replace-and-displace adds to it.
                        if (d[22] == 1) QueueTerrain(cell, OniNativeColony.Clear);
                        if ((element.IsGas || element.IsLiquid) && mass > 0)
                        {
                            singleTransfer[0] = WithGerms(new OniNativeColony.Transfer { PublicCell = (uint)cell,
                                NativeIndex = element.idx, Kind = OniNativeColony.Inject, Callback = -1, MassKg = mass,
                                TemperatureK = BitConverter.Int32BitsToSingle(BinaryPrimitives.ReadInt32LittleEndian(d.Slice(8))) }, d);
                            OniNativeColony.Check(OniNativeColony.QueueTransfers(singleTransfer, 1));
                        }
                    }
                    return false;
                }
                case ModifyCell:
                {
                    // Additive mass edits (no callback or replacement), with their germs.
                    if (length != 28) return false;
                    var cell = *(int*)payload;
                    // A solid added to an owned cell (falling sand or snow landing)
                    // becomes a tile there, as in ONI: the owner displaces the
                    // cell's fluid and closes it, and ONI places the tile as a
                    // plain replacement (its native addition never lands).
                    if (count == 1 && payload[22] == 0 && ElementLoader.elements[*(ushort*)(payload + 20)].IsSolid)
                    {
                        if (OwnsFluid(cell) && *(float*)(payload + 12) > 0) { QueueTerrain(cell, OniNativeColony.Close); payload[22] = 1; }
                        return false;
                    }
                    if (!OwnsFluid(cell)) return false;
                    var data = new ReadOnlySpan<byte>(payload, length * count);
                    var list = messageTransfers; list.Clear();
                    for (var k = 0; k < count; ++k)
                    {
                        var d = data.Slice(k * length, length);
                        // Byte 24 is ONI's vertical-solid-displacement flag, not
                        // the edit kind: landing water particles leave it clear.
                        if (!OwnsFluid(BinaryPrimitives.ReadInt32LittleEndian(d)) || d[22] != 0) return false;
                        // A solid in a batch stays ONI's.
                        var added = ElementLoader.elements[BinaryPrimitives.ReadUInt16LittleEndian(d.Slice(20))];
                        if (!(added.IsGas || added.IsLiquid)) return false;
                        var mass = BitConverter.Int32BitsToSingle(BinaryPrimitives.ReadInt32LittleEndian(d.Slice(12)));
                        if (mass < 0)
                        {
                            // A negative edit removes that element there.
                            list.Add(new OniNativeColony.Transfer { PublicCell = (uint)BinaryPrimitives.ReadInt32LittleEndian(d), NativeIndex = added.idx,
                                Kind = OniNativeColony.Extract, Callback = -1, MassKg = -mass });
                            continue;
                        }
                        if (!(mass > 0)) continue;
                        ColonyBalance.WorldOutput(added.idx, mass, BitConverter.Int32BitsToSingle(BinaryPrimitives.ReadInt32LittleEndian(d.Slice(8))));
                        list.Add(WithGerms(new OniNativeColony.Transfer { PublicCell = (uint)BinaryPrimitives.ReadInt32LittleEndian(d),
                            NativeIndex = BinaryPrimitives.ReadUInt16LittleEndian(d.Slice(20)), Kind = OniNativeColony.Inject, Callback = -1, MassKg = mass,
                            TemperatureK = BitConverter.Int32BitsToSingle(BinaryPrimitives.ReadInt32LittleEndian(d.Slice(8))) }, d));
                    }
                    if (list.Count > 0) OniNativeColony.Check(OniNativeColony.QueueTransfers(Batch(list, ref transferBatch), (uint)list.Count));
                    return true;
                }
                case ModifyCellEnergy:
                {
                    if (length != 16) return false;
                    var list = messageHeat; list.Clear();
                    for (var k = 0; k < count; ++k)
                    {
                        var d = new ReadOnlySpan<byte>(payload + k * length, length);
                        var cell = BinaryPrimitives.ReadInt32LittleEndian(d);
                        if (!OwnsFluid(cell)) return k == 0 ? false : throw new NotSupportedException("A heat batch spans owned and native cells.");
                        list.Add(new OniNativeColony.Heat { PublicCell = (uint)cell,
                            Joules = 1000.0 * BitConverter.Int32BitsToSingle(BinaryPrimitives.ReadInt32LittleEndian(d.Slice(4))),
                            MaximumTemperatureK = BitConverter.Int32BitsToSingle(BinaryPrimitives.ReadInt32LittleEndian(d.Slice(8))) });
                    }
                    OniNativeColony.Check(OniNativeColony.QueueHeat(Batch(list, ref heatBatch), (uint)list.Count));
                    return true;
                }
            }
            return false;
        }
        // A ModifyCell message's germs: count at 16, disease at 23.
        private static OniNativeColony.Transfer WithGerms(OniNativeColony.Transfer t, ReadOnlySpan<byte> d)
        {
            var germs = BinaryPrimitives.ReadInt32LittleEndian(d.Slice(16));
            if (germs > 0 && d[23] != byte.MaxValue) { t.Disease = OniNativeColony.Germ(d[23]); t.DiseaseCount = germs; }
            return t;
        }
        private static void QueueTerrain(int cell, uint kind)
        {
            terrainEdit[0] = new OniNativeColony.Terrain { PublicCell = (uint)cell, Kind = kind };
            OniNativeColony.Check(OniNativeColony.QueueTerrain(terrainEdit, 1));
            ColonyRouting.Queued(cell, kind);
        }
        // Message scratch (main thread, not reentered: a message's decoding
        // calls nothing that sends one). The native queues copy each batch.
        private static readonly List<OniNativeColony.Transfer> messageTransfers = new List<OniNativeColony.Transfer>();
        private static readonly List<OniNativeColony.Heat> messageHeat = new List<OniNativeColony.Heat>();
        private static OniNativeColony.Transfer[] transferBatch = new OniNativeColony.Transfer[16];
        private static OniNativeColony.Heat[] heatBatch = new OniNativeColony.Heat[16];
        private static readonly OniNativeColony.Transfer[] singleTransfer = new OniNativeColony.Transfer[1];
        private static readonly OniNativeColony.Terrain[] terrainEdit = new OniNativeColony.Terrain[1];
        private static T[] Batch<T>(List<T> list, ref T[] buffer)
        {
            if (buffer.Length < list.Count) buffer = new T[Math.Max(list.Count, buffer.Length * 2)];
            list.CopyTo(buffer); return buffer;
        }
        // Whether a MassConsumption batch asks for a solid element (records of 16 bytes, the element index at 12).
        private static bool SolidWithdrawal(int count, byte* payload)
        {
            var solid = 0;
            for (var k = 0; k < count; ++k)
            {
                var index = *(ushort*)(payload + k * 16 + 12);
                if (index < ElementLoader.elements.Count && ElementLoader.elements[index].IsSolid) ++solid;
            }
            if (solid != 0 && solid != count) throw new NotSupportedException("A withdrawal batch asks for solid and fluid elements.");
            return solid != 0;
        }
        private delegate void TransferDecoder(ReadOnlySpan<byte> data, List<OniNativeColony.Transfer> list);
        private static bool Claim(int length, int expected, int count, byte* payload, TransferDecoder decode, bool rectAnywhere)
        {
            if (length != expected) return false;
            var list = messageTransfers; list.Clear();
            for (var k = 0; k < count; ++k)
            {
                var d = new ReadOnlySpan<byte>(payload + k * length, length);
                var cell = BinaryPrimitives.ReadInt32LittleEndian(d);
                var inside = rectAnywhere ? InRect(cell, out _) : OwnsFluid(cell);
                if (!inside) { if (k == 0) return false; throw new NotSupportedException("A transfer batch spans owned and native cells."); }
                decode(d, list);
            }
            OniNativeColony.Check(OniNativeColony.QueueTransfers(Batch(list, ref transferBatch), (uint)list.Count));
            return true;
        }

        // Owned pressure, oxygen and composition readers.
        internal static bool TryReadView(int cell, out OniNativeColony.CellView view)
        {
            view = default;
            if (!Active || !InRect(cell, out var index) || (views[index].Flags & OniNativeColony.ViewOwned) == 0) return false;
            view = views[index]; return true;
        }
        // Grid.Pressure's kPa scale.
        internal static bool TryReadPressure(int cell, out float kilopascals)
        {
            kilopascals = 0;
            if (!TryReadView(cell, out var view)) return false;
            kilopascals = view.PressurePa / 1000f; return true;
        }
        private static readonly uint[] partIndices = new uint[128];
        private static readonly double[] partMasses = new double[128];
        private static double[] molarMass = Array.Empty<double>();
        internal static int Composition(int cell, out uint[] indices, out double[] masses)
        {
            indices = partIndices; masses = partMasses;
            if (!Active || !InRect(cell, out _)) return 0;
            OniNativeColony.Check(OniNativeColony.Composition((uint)cell, partIndices, partMasses, (uint)partIndices.Length, out var count));
            return (int)Math.Min(count, (uint)partIndices.Length);
        }
        // Breathing by the colony's recorded rules (docs/settings.md), the
        // same AtmosphereSettings.Assess that the hover card, overlays and
        // suffocation tooltip use: by default easy mode, at least 15% oxygen
        // by moles and 15 kPa oxygen partial pressure, and chlorine, sour gas
        // and nuclear fallout together below 5%. Optional CO2 limits default
        // off; an advanced oxygen ceiling fails above its maximum share.
        // Polluted oxygen counts as oxygen. A breathable cell offers its
        // oxygen of the more abundant kind; otherwise none.
        private static object? rulesOf;
        private static Core.AtmosphereSettings breathingRules = new Core.AtmosphereSettings { HardMode = false, EnforceCarbonDioxideLimits = false };
        private static bool[] toxicGas = Array.Empty<bool>();
        // The gases whose shares add up against the toxic gas limit (fallout
        // only where the loaded content has it).
        internal static bool IsToxicGas(SimHashes id) => id == SimHashes.ChlorineGas || id == SimHashes.SourGas || id == SimHashes.Fallout;
        private static void RefreshBreathingRules()
        {
            var colony = ModSettingsRuntime.Colony;
            if (ReferenceEquals(colony, rulesOf) && rulesOf != null) return;
            breathingRules = ModSettingsRuntime.Breathing; rulesOf = colony;
        }
        internal static bool TryReadBreathingCell(int cell, out float mass, out SimHashes element)
        {
            mass = 0; element = SimHashes.Vacuum;
            if (!TryReadView(cell, out var view)) return false;
            RefreshBreathingRules();
            if ((view.Flags & OniNativeColony.ViewGas) == 0 || status.State != 1) return true;
            if (molarMass.Length == 0)
            {
                var masses0 = new double[ElementLoader.elements.Count]; var toxic0 = new bool[masses0.Length];
                foreach (var m in materials) { masses0[m.NativeIndex] = m.MolarMassKgPerMol; toxic0[m.NativeIndex] = IsToxicGas(ElementLoader.elements[(int)m.NativeIndex].id); }
                toxicGas = toxic0; molarMass = masses0;
            }
            var count = Composition(cell, out var indices, out var masses);
            double moles = 0, oxygenMoles = 0, carbonMoles = 0, toxicMoles = 0, oxygen = 0, polluted = 0;
            for (var k = 0; k < count; ++k)
            {
                var e = ElementLoader.elements[(int)indices[k]]; if (!e.IsGas) continue;
                var n = masses[k] / molarMass[indices[k]]; moles += n;
                if (e.id == SimHashes.Oxygen) { oxygenMoles += n; oxygen += masses[k]; }
                else if (e.id == SimHashes.ContaminatedOxygen) { oxygenMoles += n; polluted += masses[k]; }
                else if (e.id == SimHashes.CarbonDioxide) carbonMoles += n;
                else if (toxicGas[indices[k]]) toxicMoles += n;
            }
            if (!(moles > 0)) return true;
            var pressure = (double)view.PressurePa;
            var xo = oxygenMoles / moles; var xc = carbonMoles / moles;
            if (breathingRules.Assess(moles, xo, xo * pressure, xc, xc * pressure, carbonMoles > 0, toxicMoles / moles, toxicMoles > 0) != Core.BreathingFailure.None) return true;
            element = oxygen >= polluted ? SimHashes.Oxygen : SimHashes.ContaminatedOxygen;
            // Rounded down so the advertised amount never exceeds the cell.
            var offered = (float)(oxygen >= polluted ? oxygen : polluted);
            if (offered > (oxygen >= polluted ? oxygen : polluted)) offered = BitConverter.Int32BitsToSingle(BitConverter.SingleToInt32Bits(offered) - 1);
            mass = offered; return true;
        }
    }
}
