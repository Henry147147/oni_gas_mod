using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Security.Cryptography;
using HarmonyLib;

namespace MixedAtmospheres.Oni
{
    // Explicit acceptance control only. Every identity owns its own clock;
    // the native table remains a compatibility projection, never its inventory.
    internal static class ColonyPipeBiology
    {
        private sealed class Culture
        {
            internal readonly GermPopulationClock Clock;
            internal Culture(GermPopulationClock clock){Clock=clock;}
        }
        private sealed class CellState
        {
            internal readonly object TemperatureHandle,PipeIdentity;
            internal readonly Dictionary<int,Culture> Cultures=new Dictionary<int,Culture>();
            internal CellState(object handle,object pipeIdentity){TemperatureHandle=handle;PipeIdentity=pipeIdentity;}
        }
        private sealed class Update
        {
            internal readonly ConduitFlow Flow;internal readonly int Cell,Row;
            internal readonly ConduitDiseaseManager.Data Native;
            internal readonly CellState Before,After;
            internal readonly PipeInventory Inventory;
            internal readonly PipePart[] Changes;
            internal Update(ConduitFlow flow,int cell,int row,ConduitDiseaseManager.Data native,CellState before,CellState after,PipeInventory inventory,PipePart[] changes)
            {Flow=flow;Cell=cell;Row=row;Native=native;Before=before;After=after;Inventory=inventory;Changes=changes;}
        }
        internal sealed class Scope
        {
            private readonly List<ConduitDiseaseManager.Data> rows;
            private readonly List<Update> updates;
            private bool closed;
            private Scope(List<ConduitDiseaseManager.Data> rows,List<Update> updates){this.rows=rows;this.updates=updates;}
            internal void Finish(bool success)
            {
                if(closed)return;
                var started=TimingEnabled?Stopwatch.GetTimestamp():0;
                try{FinishCore(success);}
                finally{if(TimingEnabled){finishTicks+=Stopwatch.GetTimestamp()-started;++finishCalls;}}
            }
            private void FinishCore(bool success)
            {
                closed=true;
                foreach(var update in updates)rows[update.Row]=update.Native;
                if(!success)return;
                RetireEmptyCultures();
                foreach(var key in KeysOf(Restored.Keys))
                    if(!ColonyConduits.TryRead(key.Item1,key.Item2,out var held)||held.Count==0)Restored.Remove(key);
                foreach(var update in updates)
                {
                    States[(update.Flow,update.Cell)]=update.After;
                    ColonyConduits.CommitBiology(update.Flow,update.Cell,update.Inventory,update.Changes);
                    // SetContents refreshes the native ID/count/growth view.
                    // Publish the selected identity's own residue afterwards.
                    var data=rows[update.Row];
                    data.accumulatedError=update.After.Cultures.TryGetValue(data.diseaseIdx,out var selected)?selected.Clock.NativeResidue:0;
                    rows[update.Row]=data;
                    ColonyPipeBiologyOracle.Compare(update.Flow,update.Cell,update.Inventory,data);
                    foreach(var change in update.Changes)
                    {
                        var journal=change.Amount.Sign>0?Births:Deaths;
                        journal.TryGetValue(change.Id,out var previous);journal[change.Id]=previous.Plus(change.Amount.Sign>0?change.Amount:change.Amount.Negated());
                    }
                    ++UpdatedCells;UpdatedIdentities+=update.After.Cultures.Count;
                    foreach(var culture in update.After.Cultures.Values)if(culture.Clock.Expected)++ExpectedIdentities;
                }
                ++Ticks;
            }
            // One cell's cultures, in germ order. False when the exact rule
            // cannot take the cell this tick.
            private static bool StepGerms(ConduitDiseaseManager.Data data,PipeInventory held,float seconds,float temperature,CellState state,CellState after,
                ref PipeInventory inventory,ref PipePart[] changed)
            {
                List<PipePart>? changes=null;
                foreach(var germ in held.Germs)
                {
                    if(germ.Id<0||germ.Id>=byte.MaxValue||germ.Id>=Db.Get().Diseases.Count)return false;
                    ColonyFrameLog.Culture(germ.Amount.Words);
                    var definition=Db.Get().Diseases[(byte)germ.Id];
                    var clock=state.Cultures.TryGetValue(germ.Id,out var existing)?existing.Clock:
                        new GermPopulationClock(false,data.diseaseIdx==germ.Id?data.accumulatedError:0);
                    // One-material, one-ID integer cultures retain the
                    // actual native cached descriptor, including its native
                    // refresh semantics when material changes under an ID.
                    var nativeSingle=held.Count==1&&held.Germs.Length==1&&data.diseaseIdx==germ.Id;
                    Klei.AI.DiseaseGrowthRules.ElemGrowthInfo Growth(int ordinal)=>nativeSingle?data.growthInfo:definition.elemGrowthInfo[ordinal];
                    float Material(int count)
                    {
                        if(nativeSingle)return data.growthInfo.CalculateDiseaseCountDelta(count,data.mass,seconds);
                        var flux=0.0;
                        foreach(var part in held.Parts)
                            flux+=(part.Mass/held.Mass)*Growth(part.Id).CalculateDiseaseCountDelta(count,data.mass,seconds);
                        return (float)flux;
                    }
                    PipeAmount Expected(PipeAmount count)
                    {
                        var flux=PipeAmount.Zero;
                        foreach(var part in held.Parts)
                            flux=flux.Plus(ColonyNativeGermEffects.ExpectedMaterialChange(count,Growth(part.Id),data.mass,seconds).Times(part.Mass/held.Mass));
                        return flux;
                    }
                    var factor=Klei.AI.Disease.HalfLifeToGrowthRate(definition.CalculateTemperatureHalfLife(temperature),seconds);
                    if(!ColonyGermPopulation.TryStep(germ.Amount,clock,Material,Expected,factor,out var step))return false;
                    if(step.Population.Sign>0)after.Cultures.Add(germ.Id,new Culture(step.Clock));
                    if(step.Change.Sign!=0){inventory=inventory.WithDiseaseDelta(germ.Id,step.Change);(changes??=new List<PipePart>()).Add(new PipePart(germ.Id,step.Change));}
                }
                if(changes!=null)changed=changes.ToArray();
                return true;
            }
            internal static Scope Capture(ConduitDiseaseManager manager,float seconds)
            {
                var rows=(List<ConduitDiseaseManager.Data>)Rows.GetValue(manager);
                var temperatures=(ConduitTemperatureManager)Temperature.GetValue(manager);
                var byHandle=RowsByHandle;byHandle.Clear();
                for(var row=0;row<rows.Count;++row)
                {var key=rows[row].temperatureHandle;if(byHandle.ContainsKey(key))byHandle[key]=-1;else byHandle.Add(key,row);}
                var updates=new List<Update>();
                foreach(var sample in ColonyConduits.BiologicalCells())
                {
                    var data=sample.Flow.soaInfo.GetDiseaseData(sample.Flow.GetConduit(sample.Cell).idx);
                    // A cell the exact rule cannot take this tick keeps the
                    // native projected update and its reconciliation instead.
                    if(!byHandle.TryGetValue(data.temperatureHandle,out var row)||row<0){++Skipped;continue;}
                    // Handles compare by value (Equals(object)); one box serves the cell.
                    object handle=data.temperatureHandle;
                    var pipe=sample.Flow.soaInfo.GetConduitGO(sample.Flow.GetConduit(sample.Cell).idx);
                    if(Restored.TryGetValue((sample.Flow,sample.Cell),out var saved))
                    {
                        var bound=new CellState(handle,pipe);foreach(var culture in saved)bound.Cultures.Add(culture.Key,culture.Value);
                        States[(sample.Flow,sample.Cell)]=bound;Restored.Remove((sample.Flow,sample.Cell));
                    }
                    if(!States.TryGetValue((sample.Flow,sample.Cell),out var state)||!state.TemperatureHandle.Equals(handle)||!ReferenceEquals(state.PipeIdentity,pipe))state=new CellState(handle,pipe);
                    var inventory=sample.Inventory;PipePart[] changes=Array.Empty<PipePart>();
                    ColonyPipeBiologyOracle.Advance(manager,sample.Flow,sample.Cell,data,seconds);
                    var temperature=temperatures.GetTemperature(data.temperatureHandle);
                    // A germ-free cell's next state is its current one when that
                    // holds no culture: same handle, body and (no) clocks.
                    CellState after;
                    if(sample.Inventory.Germs.Length==0)after=state.Cultures.Count==0?state:new CellState(handle,pipe);
                    else
                    {
                        after=new CellState(handle,pipe);
                        if(!StepGerms(data,sample.Inventory,seconds,temperature,state,after,ref inventory,ref changes)){++Skipped;continue;}
                    }
                    updates.Add(new Update(sample.Flow,sample.Cell,row,data,state,after,inventory,changes));
                }
                // Only mask rows after all changes have been prepared without
                // mutating any physical population or saved culture clock.
                foreach(var update in updates){var data=rows[update.Row];data.diseaseIdx=byte.MaxValue;rows[update.Row]=data;}
                return new Scope(rows,updates);
            }
        }
        private static readonly FieldInfo Rows=AccessTools.Field(typeof(ConduitDiseaseManager),"data");
        private static readonly FieldInfo Temperature=AccessTools.Field(typeof(ConduitDiseaseManager),"temperatureManager");
        private static readonly Dictionary<(ConduitFlow,int),CellState> States=new Dictionary<(ConduitFlow,int),CellState>();
        // Native rows by temperature handle, refilled each tick. Keys compare as
        // the boxed handles did: the handle's own Equals(object) and GetHashCode.
        private sealed class HandleEquality:IEqualityComparer<HandleVector<int>.Handle>
        {
            public bool Equals(HandleVector<int>.Handle x,HandleVector<int>.Handle y)=>x.Equals((object)y);
            public int GetHashCode(HandleVector<int>.Handle handle)=>handle.GetHashCode();
        }
        private static readonly Dictionary<HandleVector<int>.Handle,int> RowsByHandle=new Dictionary<HandleVector<int>.Handle,int>(new HandleEquality());
        private static readonly Dictionary<(ConduitFlow,int),Dictionary<int,Culture>> Restored=new Dictionary<(ConduitFlow,int),Dictionary<int,Culture>>();
        private static readonly SortedDictionary<int,PipeAmount> Births=new SortedDictionary<int,PipeAmount>(),Deaths=new SortedDictionary<int,PipeAmount>();
        // Missing registration or a refused update is temporary, not an
        // extinction event. Keep every clock while its exact inventory is
        // still held; a replacement conduit resets its state when it binds.
        internal static void RetireEmptyCultures()
        {
            foreach(var key in KeysOf(States.Keys))
                if(!ColonyConduits.TryRead(key.Item1,key.Item2,out var held)||held.Count==0)States.Remove(key);
        }
        // A copy of a key collection (in its order) to remove from while
        // iterating; main thread only, one walk at a time.
        private static readonly List<(ConduitFlow,int)> keys=new List<(ConduitFlow,int)>();
        private static List<(ConduitFlow,int)> KeysOf(ICollection<(ConduitFlow,int)> collection){keys.Clear();keys.AddRange(collection);return keys;}
        private static readonly bool TimingEnabled=Environment.GetEnvironmentVariable("MA_COLONY_PIPE_BIOLOGY_TIMING")=="1";
        private static long captureTicks,finishTicks,captureCalls,finishCalls;
        internal static bool Enabled { get; private set; }
        internal static long Ticks { get; private set; }
        internal static long UpdatedCells { get; private set; }
        internal static long UpdatedIdentities { get; private set; }
        internal static long ExpectedIdentities { get; private set; }
        internal static long Skipped { get; private set; }
        internal static PipeAmount Born(int id)=>Births.TryGetValue(id,out var count)?count:PipeAmount.Zero;
        internal static PipeAmount Died(int id)=>Deaths.TryGetValue(id,out var count)?count:PipeAmount.Zero;
        internal static string Report=>$"{Ticks} native cadence ticks, {UpdatedCells} cells/{UpdatedIdentities} identities ({ExpectedIdentities} expected-population), {Skipped} skipped; {Births.Count}/{Deaths.Count} birth/death IDs"+
            (TimingEnabled?$"; capture {captureCalls} calls/{Milliseconds(captureTicks,captureCalls):F6} ms mean; commit {finishCalls} calls/{Milliseconds(finishTicks,finishCalls):F6} ms mean (includes fixture oracle)":"");
        private static double Milliseconds(long ticks,long calls)=>calls==0?0:1000.0*ticks/Stopwatch.Frequency/calls;
        internal static void StartControl()
        {
            if(!ColonyConduits.Active)throw new InvalidOperationException("All-ID biology needs owned pipe inventories.");
            if(!IsSupportedSchedulingSignature(SchedulingSignature())&&!ToleratedSchedulingBoundary())throw new NotSupportedException("All-ID pipe biology requires the validated synchronous native conduit scheduling boundary.");
            Enabled=true;
        }
        internal const string ExpectedSchedulingSignature="1CD6F26E9E76A9FB3F5CD1EF5BA0A5AA3D007EEDDF615AE593EC1A321BCD1B49";
        // ONI 744825 Windows has different metadata tokens. Resolved instructions,
        // locals, branches and exception regions match the inspected Linux bodies.
        internal const string ExpectedWindowsSchedulingSignature="75DCE186C3ABD9CA04D77941BC9B33EF1A7CF2A7870326266B9D9E79171E262B";
        // ONI 763796: the five bodies have the lengths and the decompiled text of
        // 744825 on both platforms; only metadata tokens moved (the signature is
        // over raw IL, so every rebuilt game assembly needs its own; the values
        // are reproduced from the assemblies on disk, docs/game-update-resilience.md).
        internal const string ExpectedSchedulingSignature763796="C1382C8AB2E19F8AFF6A318A6D867BA4D110C92C4D415806E6B1B9559B942D4A";
        internal const string ExpectedWindowsSchedulingSignature763796="390E13AF521FEEE37A02DE1EBE9F8E132B82D8733ADA51CA4167014689D5E631";
        // ONI 764961: on both platforms the five bodies are identical to 764025's
        // with their tokens resolved (ilspycmd IL); only metadata tokens moved.
        // 764025 kept 763796's raw IL, so it needs no signature of its own.
        internal const string ExpectedSchedulingSignature764961="B9CA816F01471B669B660CD0274D6BEEBBBCD079E728D5C0EADDEA28690CC43F";
        internal const string ExpectedWindowsSchedulingSignature764961="DEB759C7852FBC5B23EFEB566353072F16BD02F068CBFB87F8E144B5AEE91CCE";
        // 766087 retains the verified canonical scheduling bodies on both platforms.
        internal const string ExpectedSchedulingSignature766087="5E37081FC81B478854D33C67D88F123D2B4C4403621019F1F36A6C9445AA3412";
        internal const string ExpectedWindowsSchedulingSignature766087="B83860913B2B758160182568DD0E65725391E1C2C24842664EBB97FEE6EC6808";
        internal const string ExpectedSchedulingSignature766861="5010534AD20FCD84DF18FA4E40250BBCA57D777FDDB0D4EBC775754B06D75057";
        internal const string ExpectedWindowsSchedulingSignature766861="4337ECB5A9801A48A12046206B87796D871CB29739D87B4E9B9D3C5328710139";
        internal static bool IsSupportedSchedulingSignature(string signature)=>
            signature==ExpectedSchedulingSignature||signature==ExpectedWindowsSchedulingSignature||
            signature==ExpectedSchedulingSignature763796||signature==ExpectedWindowsSchedulingSignature763796||
            signature==ExpectedSchedulingSignature764961||signature==ExpectedWindowsSchedulingSignature764961||
            signature==ExpectedSchedulingSignature766087||signature==ExpectedWindowsSchedulingSignature766087||
            signature==ExpectedSchedulingSignature766861||signature==ExpectedWindowsSchedulingSignature766861;
        // A game newer than the contract's build, accepted because nothing the
        // mod uses changed apart from the build number (GameBuildCheck.Tolerated,
        // docs/game-update-resilience.md#tolerated-newer-builds), has moved
        // metadata tokens, so its raw signature above is new. The same five
        // bodies are then compared in the game contract's token-independent
        // canonical form, without the inlining mark that patching sets. The
        // value is that of 763796, 764025 and 764961 on both platforms
        // (tools/GameContract controls checks it against each installation).
        internal const string ExpectedCanonicalSchedulingSignature="3ac74fdb7b497ec950a6b968d66d722a7130d5238131eef61e9bf33c6cba9360";
        internal static bool ToleratedSchedulingBoundary()=>GameBuildCheck.Tolerated!=null&&CanonicalSchedulingSignature()==ExpectedCanonicalSchedulingSignature;
        private static IEnumerable<(Type? Owner,string Name)> SchedulingBodies()=>new (Type? Owner,string Name)[]{(typeof(Game),"StepTheSim"),(typeof(ConduitFlow),"Sim200ms"),
            (AccessTools.TypeByName("GlobalJobManager"),"Run"),(AccessTools.TypeByName("JobManager"),"Run"),(typeof(ConduitDiseaseManager),"Sim200ms")};
        internal static string CanonicalSchedulingSignature()
        {
            var text=new System.Text.StringBuilder();
            foreach(var (owner,name) in SchedulingBodies())
            {
                var method=owner==null?null:AccessTools.Method(owner,name);
                if(method?.GetMethodBody()==null)throw new NotSupportedException("Native pipe scheduling body is unavailable: "+name);
                text.Append(GameContractCanon.Body(method,System.Reflection.MethodImplAttributes.NoInlining)).Append('\n');
            }
            return GameContractCanon.Hash(text.ToString());
        }
        internal static string SchedulingSignature()
        {
            using var bytes=new MemoryStream();using(var writer=new BinaryWriter(bytes,System.Text.Encoding.UTF8,true))
                foreach(var pair in new[]{(typeof(Game),"StepTheSim"),(typeof(ConduitFlow),"Sim200ms"),
                    (AccessTools.TypeByName("GlobalJobManager"),"Run"),(AccessTools.TypeByName("JobManager"),"Run"),
                    (typeof(ConduitDiseaseManager),"Sim200ms")})
                {
                    var method=AccessTools.Method(pair.Item1,pair.Item2);var body=method?.GetMethodBody()?.GetILAsByteArray();
                    if(body==null)throw new NotSupportedException("Native pipe scheduling body is unavailable: "+pair.Item2);
                    writer.Write(pair.Item1.FullName+"::"+pair.Item2);writer.Write(body.Length);writer.Write(body);
                }
            using var hash=SHA256.Create();return BitConverter.ToString(hash.ComputeHash(bytes.ToArray())).Replace("-","");
        }
        internal static void Reset(){Enabled=false;States.Clear();Restored.Clear();keys.Clear();RowsByHandle.Clear();Births.Clear();Deaths.Clear();ColonyPipeCultureState.Reset();Ticks=UpdatedCells=UpdatedIdentities=ExpectedIdentities=Skipped=captureTicks=finishTicks=captureCalls=finishCalls=0;ColonyPipeBiologyOracle.Reset();}
        internal static void Capture(PipeRuntimeImage image,IEnumerable<PipeCellImage> cells)
        {
            image.NativeCultures=ColonyPipeCultureState.CaptureAll(cells);
            bool HasContext((ConduitFlow Flow,int Cell) key)=>key.Flow.HasConduit(key.Cell)||
                ColonyConduits.TryRead(key.Flow,key.Cell,out var held)&&held.Count>0;
            foreach(var item in States)
            {
                if(item.Value.Cultures.Count==0||Restored.ContainsKey(item.Key)||!HasContext(item.Key))continue;
                image.Cultures.Add(new PipeRuntimeImage.CultureRecord{Phase=item.Key.Item1.conduitType==ConduitType.Gas?(byte)1:(byte)2,Cell=item.Key.Item2,
                    Cultures=item.Value.Cultures.Select(c=>(c.Key,c.Value.Clock)).ToArray()});
            }
            foreach(var item in Restored)
                if(item.Value.Count>0&&HasContext(item.Key))
                    image.Cultures.Add(new PipeRuntimeImage.CultureRecord{Phase=item.Key.Item1.conduitType==ConduitType.Gas?(byte)1:(byte)2,Cell=item.Key.Item2,
                        Cultures=item.Value.Select(c=>(c.Key,c.Value.Clock)).ToArray()});
            foreach(var item in Births)image.Births.Add(item.Key,item.Value);foreach(var item in Deaths)image.Deaths.Add(item.Key,item.Value);
            image.BiologyTicks=Ticks;image.BiologyCells=UpdatedCells;image.BiologyIdentities=UpdatedIdentities;image.BiologyExpected=ExpectedIdentities;image.BiologySkipped=Skipped;
        }
        // Restored clocks bind to the conduit's current native temperature
        // handle and body, which a load re-creates.
        internal static void Restore(PipeRuntimeImage image)
        {
            if(image.NativeCultures==null)throw new InvalidDataException("Saved mixed pipes lack their native biology allocation/cache context.");
            ColonyPipeCultureState.RestoreAll(image.NativeCultures);
            // Conduit networks may not exist yet: clocks bind to the native
            // temperature handle and body at the cell's first biology tick.
            foreach(var record in image.Cultures)
            {
                var flow=record.Phase==1?Game.Instance.gasConduitFlow:Game.Instance.liquidConduitFlow;
                var cultures=new Dictionary<int,Culture>();foreach(var culture in record.Cultures)cultures.Add(culture.Id,new Culture(culture.Clock));
                Restored.Add((flow,record.Cell),cultures);
            }
            foreach(var item in image.Births)Births.Add(item.Key,item.Value);foreach(var item in image.Deaths)Deaths.Add(item.Key,item.Value);
            Ticks=image.BiologyTicks;UpdatedCells=image.BiologyCells;UpdatedIdentities=image.BiologyIdentities;ExpectedIdentities=image.BiologyExpected;Skipped=image.BiologySkipped;
        }
        internal static Scope? Begin(ConduitDiseaseManager manager,float seconds)
        {
            // The save barrier publishes native nonphysics work with dt=0.
            // It is not a biology cadence tick, and expected-population rules
            // require a positive interval. Do not retire clocks or count a
            // projected fallback for that publication.
            if(!Enabled||!(seconds>0)||!ReferenceEquals(manager,Game.Instance.conduitDiseaseManager))return null;
            ColonyPipeCultureState.RequireReady();
            var started=TimingEnabled?Stopwatch.GetTimestamp():0;
            try{return Scope.Capture(manager,seconds);}
            finally{if(TimingEnabled){captureTicks+=Stopwatch.GetTimestamp()-started;++captureCalls;}}
        }
    }
    [HarmonyPatch(typeof(ConduitDiseaseManager),"Sim200ms")]
    internal static class ColonyMixedPipeBiologyPatch
    {
        // After a fault the owned pipes' germs freeze with their contents.
        private static bool Prefix(ConduitDiseaseManager __instance,float __0,ref ColonyPipeBiology.Scope? __state)
        {
            if(ColonyFault.Faulted&&ColonyConduits.Active)return false;
            var begun=ColonyFrameLog.Now;
            try{__state=ColonyPipeBiology.Begin(__instance,__0);return true;}
            finally{ColonyFrameLog.Add(ColonyFrameLog.Part.Pipes,begun);}
        }
        private static void Postfix(ColonyPipeBiology.Scope? __state)
        {
            var begun=ColonyFrameLog.Now;
            try{__state?.Finish(true);}
            finally{ColonyFrameLog.Add(ColonyFrameLog.Part.Pipes,begun);}
        }
        private static Exception? Finalizer(Exception? __exception,ColonyPipeBiology.Scope? __state)
        {
            __state?.Finish(false);
            return __exception!=null&&ColonyConduits.Active?ColonyFault.Contain(__exception,"pipe germs"):ColonyFault.Pass(__exception);
        }
    }
}
