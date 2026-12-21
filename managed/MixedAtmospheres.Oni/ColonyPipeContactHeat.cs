using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using UnityEngine;

namespace MixedAtmospheres.Oni
{
    // Native helpers replay work without editing either endpoint. Actual carrier
    // bits must agree before any represented body heat can enter the inventory.
    // A contact that cannot be replayed exactly (shared or missing body
    // registration, changed inventory, carrier mismatch) is excluded and
    // counted; it keeps the carrier-inferred exchange instead of faulting.
    internal static unsafe class ColonyPipeContactHeat
    {
        [StructLayout(LayoutKind.Sequential)]
        internal struct Input
        {
            public uint Size,Version,Flags,Reserved;
            public float Seconds,FluidTemperature,FluidCapacity,FluidConductivity,BodyTemperature,BodyCapacity,ConduitConductivity;
        }
        [StructLayout(LayoutKind.Sequential)]
        internal struct Output
        {public uint Size,Version;public float NativeHeatToBody,CarrierTemperature,BodyTemperature;}
        [DllImport("mixed_atmospheres_oni",EntryPoint="ma_oni_conduit_contact_version",CallingConvention=CallingConvention.Cdecl)]
        private static extern uint Version();
        [DllImport("mixed_atmospheres_oni",EntryPoint="ma_oni_conduit_contact_replay",CallingConvention=CallingConvention.Cdecl)]
        private static extern int Replay(Input* inputs,uint count,Output* outputs,uint capacity);
        [DllImport("mixed_atmospheres_oni",EntryPoint="ma_oni_conduit_heat_version",CallingConvention=CallingConvention.Cdecl)]
        private static extern uint CompletionVersion();
        [DllImport("mixed_atmospheres_oni",EntryPoint="ma_oni_conduit_heat_expect",CallingConvention=CallingConvention.Cdecl)]
        private static extern int ExpectCompletion(int handle,float energy,float minimum,float maximum);
        [DllImport("mixed_atmospheres_oni",EntryPoint="ma_oni_conduit_heat_pending",CallingConvention=CallingConvention.Cdecl)]
        private static extern int PendingCompletions(out uint count);
        [DllImport("mixed_atmospheres_oni",EntryPoint="ma_oni_conduit_heat_reset",CallingConvention=CallingConvention.Cdecl)]
        private static extern int ResetCompletions();
        private struct Row
        {
            internal readonly ConduitFlow Flow;internal readonly int Cell;internal readonly PipeInventory Inventory;
            internal readonly ConduitFlow.ConduitContents Before,Shadow;internal Input Input;
            internal Output Result;internal bool Consumed,Invalid;internal int Handle;
            internal Row(ConduitFlow flow,int cell,PipeInventory inventory,ConduitFlow.ConduitContents before,ConduitFlow.ConduitContents shadow,Input input)
            {this=default;Flow=flow;Cell=cell;Inventory=inventory;Before=before;Shadow=shadow;Input=input;}
            internal PipeAmount EarlierHeat()
            {
                if(Before.temperature==Shadow.temperature)return PipeAmount.Zero;
                var carrier=ElementLoader.FindElementByHash(Shadow.element);
                return new PipeAmount((double)Shadow.mass*carrier.specificHeatCapacity*1000*((double)Before.temperature-Shadow.temperature));
            }
        }
        // Retain at most one native batch between calls. Larger networks
        // still replay in full, but release their oversized contact table.
        private const int BatchSize=4096;
        private sealed class Scratch
        {
            internal Row[] Rows=Array.Empty<Row>();
            internal int Count;
            internal readonly Dictionary<(ConduitFlow,int),int> ByCell=new Dictionary<(ConduitFlow,int),int>();
            internal readonly Dictionary<int,int> Bodies=new Dictionary<int,int>();
            internal readonly List<int> Admitted=new List<int>(),Adjusted=new List<int>();
            internal Input[] Inputs=Array.Empty<Input>();
            internal Output[] Outputs=Array.Empty<Output>();

            internal void Add(Row row)
            {
                if(Count==Rows.Length)Array.Resize(ref Rows,Math.Max(16,Count*2));
                var index=Count++;
                Rows[index]=row;
                ByCell.Add((row.Flow,row.Cell),index);
                Bodies.Add(row.Handle,index);
            }
            // Leave a hole so the remaining indices and contact order stay stable.
            internal bool SharedBody(int handle)
            {
                if(!Bodies.TryGetValue(handle,out var index))return false;
                ref var prior=ref Rows[index];
                if(!prior.Invalid){prior.Invalid=true;ByCell.Remove((prior.Flow,prior.Cell));++Excluded;}
                ++Excluded;return true;
            }
            internal void Clear()
            {
                // Rows hold game objects and inventories. The other arrays
                // contain only unmanaged data or indices into this scan.
                Array.Clear(Rows,0,Count);
                Count=0;ByCell.Clear();Bodies.Clear();Admitted.Clear();Adjusted.Clear();
            }
        }
        private static Scratch? spare;
        private static readonly Func<Input[],int,Output[],int> replayBatch=ReplayBatch;
        private static int ReplayBatch(Input[] inputs,int count,Output[] outputs)
        {
            fixed(Input* source=inputs)fixed(Output* destination=outputs)
                return Replay(source,(uint)count,destination,(uint)count);
        }
        internal sealed class Scope
        {
            // Only the scratch storage is reused. An old Harmony finalizer
            // must never be able to close a later call through a reused Scope.
            private readonly long epoch=Epoch;
            private Scratch? scratch;
            private bool validated;
            internal Scope(){scratch=spare??new Scratch();spare=null;}
            internal void Release()
            {
                var data=scratch;if(data==null)return;
                scratch=null;data.Clear();
                if(epoch==Epoch&&data.Rows.Length<=BatchSize)spare=data;
            }
            internal void Capture(float seconds)
            {
                var data=scratch!;
                foreach(var sample in ColonyConduits.ThermalProbeSamples())
                {
                    if(!(sample.Native.mass>0))continue; // Exact unprojectable traces remain held.
                    var conduit=sample.Flow.GetConduit(sample.Cell);
                    var go=sample.Flow.soaInfo.GetConduitGO(conduit.idx);
                    var body=go==null?null:go.GetComponent<PrimaryElement>();var building=go==null?null:go.GetComponent<Building>();
                    if(body==null||building==null){++Excluded;continue;}
                    var payload=GameComps.StructureTemperatures.GetPayload(GameComps.StructureTemperatures.GetHandle(go));
                    var handle=payload.simHandleCopy;
                    if(!payload.enabled||payload.bypass||!Sim.IsValidHandle(handle)||Game.Instance.simData.buildingTemperatures==null){++Excluded;continue;}
                    var record=Game.Instance.simData.buildingTemperatures[Sim.GetHandleIndex(handle)];
                    if(record.handle!=handle){++Excluded;continue;}
                    // Several contacts on one body would need the native's
                    // sequential body update; exclude all of them.
                    if(data.SharedBody(handle))continue;
                    var carrier=ElementLoader.FindElementByHash(sample.Native.element);var definition=building.Def;
                    var input=new Input{Size=44,Version=1,Flags=definition.ThermalConductivity<1?1u:0,
                        Seconds=seconds,FluidTemperature=sample.Native.temperature,FluidCapacity=sample.Native.mass*carrier.specificHeatCapacity,
                        FluidConductivity=carrier.thermalConductivity,BodyTemperature=record.temperature,
                        BodyCapacity=definition.MassForTemperatureModification*body.Element.specificHeatCapacity,
                        ConduitConductivity=body.Element.thermalConductivity*definition.ThermalConductivity};
                    data.Add(new Row(sample.Flow,sample.Cell,sample.Inventory,sample.Native,sample.Shadow,input){Handle=handle});
                }
                ReplayRows(data,replayBatch);
            }
            private static void ReplayRows(Scratch data,Func<Input[],int,Output[],int> replay)
            {
                // Replay is pure; batching changes no native contact ordering or
                // state. Shared bodies were excluded before making any call. A
                // refused batch is replayed row by row to exclude only the
                // inputs outside the native helper's range.
                var admitted=data.Admitted;
                for(var index=0;index<data.Count;++index)
                {
                    ref var row=ref data.Rows[index];
                    if(row.Invalid)continue;
                    // The pinned Update on both platforms skips contacts with
                    // either capacity <=1e-4 kJ/K; its pure helpers do not.
                    if(row.Input.FluidCapacity<=1e-4f||row.Input.BodyCapacity<=1e-4f)
                        row.Result=new Output{Size=20,Version=1,CarrierTemperature=row.Input.FluidTemperature,BodyTemperature=row.Input.BodyTemperature};
                    else admitted.Add(index);
                }
                var capacity=Math.Min(BatchSize,data.Rows.Length);
                if(data.Inputs.Length<capacity){data.Inputs=new Input[capacity];data.Outputs=new Output[capacity];}
                var inputs=data.Inputs;var outputs=data.Outputs;
                for(var first=0;first<admitted.Count;first+=BatchSize)
                {
                    var count=Math.Min(BatchSize,admitted.Count-first);
                    for(var i=0;i<count;++i)inputs[i]=data.Rows[admitted[first+i]].Input;
                    // Preserve fresh-array semantics if a helper omits a result.
                    Array.Clear(outputs,0,count);
                    var result=replay(inputs,count,outputs);
                    for(var i=0;i<count;++i)
                    {
                        ref var row=ref data.Rows[admitted[first+i]];var output=outputs[i];
                        if(result!=0)
                        {
                            // A refused batch has no usable output. Retry
                            // each original input with an empty result slot.
                            inputs[0]=row.Input;outputs[0]=default;
                            if(replay(inputs,1,outputs)!=0){row.Invalid=true;++Excluded;continue;}
                            output=outputs[0];
                        }
                        if(output.Size!=20||output.Version!=1){row.Invalid=true;++Excluded;continue;}
                        row.Result=output;
                    }
                }
            }
            // A trace can reach equilibrium in one tick. For example, treating
            // H2 + chlorine as pure H2 can debit more energy than the mixture
            // contains. Change only ONI's thermal registration for this call.
            // The network, its staged mass and the actual inventory stay intact.
            internal void PrepareContacts()
            {
                var data=scratch;if(data==null||epoch!=Epoch)return;
                for(var index=0;index<data.Count;++index)
                {
                    ref var row=ref data.Rows[index];
                    var input=row.Input;
                    if(row.Invalid||row.Result.BodyTemperature==input.BodyTemperature||
                        PipeContactWork.BodyMessageKilojoules(row.Result.NativeHeatToBody,input.FluidTemperature,
                            row.Result.CarrierTemperature,input.FluidCapacity)==0)continue;
                    var work=PipeContactWork.IntoFluid(input.BodyCapacity,input.BodyTemperature,row.Result.BodyTemperature).Negated();
                    var limit=row.Inventory.HeatToBody(input.BodyTemperature,ColonyConduits.MaterialLookup).Plus(row.EarlierHeat());
                    if(PipeContactWork.CanTransfer(work,limit))continue;
                    var carrier=ElementLoader.FindElementByHash(row.Before.element);
                    var mass=Math.Min(row.Before.mass,PipeContactWork.ThermalMass(limit,input.FluidTemperature,
                        input.BodyTemperature,carrier.specificHeatCapacity));
                    Output result;
                    for(;;mass*=.5f)
                    {
                        input.FluidCapacity=mass*carrier.specificHeatCapacity;
                        result=new Output{Size=20,Version=1,CarrierTemperature=input.FluidTemperature,BodyTemperature=input.BodyTemperature};
                        if(input.FluidCapacity<=1e-4f)break;
                        if(Replay(&input,1,&result,1)!=0||result.Size!=20||result.Version!=1)
                            throw new InvalidOperationException("Cannot replay the bounded pipe contact.");
                        // Equilibration can change the carrier endpoint after
                        // clamping. Check the rounded body step from that message.
                        var queued=PipeContactWork.BodyMessageKilojoules(result.NativeHeatToBody,
                            input.FluidTemperature,result.CarrierTemperature,input.FluidCapacity);
                        result.BodyTemperature=input.BodyTemperature+queued/input.BodyCapacity;
                        var represented=PipeContactWork.IntoFluid(input.BodyCapacity,input.BodyTemperature,result.BodyTemperature).Negated();
                        if(PipeContactWork.CanTransfer(represented,limit))break;
                    }
                    row.Input=input;row.Result=result;
                    var projection=new ConduitFlow.ConduitContents(row.Before.element,mass,input.FluidTemperature,byte.MaxValue,0);
                    data.Adjusted.Add(index);
                    row.Flow.soaInfo.SetConduitTemperatureData(row.Flow.GetConduit(row.Cell).idx,ref projection);
                }
            }
            internal void RestoreContacts()
            {
                var data=scratch;if(data==null||epoch!=Epoch)return;
                foreach(var slot in data.Adjusted)
                {
                    ref var row=ref data.Rows[slot];
                    if(!row.Flow.HasConduit(row.Cell))continue;
                    var index=row.Flow.GetConduit(row.Cell).idx;
                    var original=row.Before;
                    original.temperature=row.Flow.soaInfo.GetConduitTemperature(index);
                    row.Flow.soaInfo.SetConduitTemperatureData(index,ref original);
                }
                data.Adjusted.Clear();
            }
            internal void Validate()
            {
                var data=scratch;if(data==null||epoch!=Epoch)return;
                RestoreContacts();
                for(var index=0;index<data.Count;++index)
                {
                    ref var row=ref data.Rows[index];
                    if(row.Invalid)continue;
                    if(!row.Flow.HasConduit(row.Cell)||!ColonyConduits.TryRead(row.Flow,row.Cell,out var held)||!ReferenceEquals(held,row.Inventory))
                    {row.Invalid=true;++Excluded;continue;}
                    var actual=ColonyConduits.ThermalProbeNative(row.Flow,row.Cell);
                    if(BitConverter.SingleToInt32Bits(actual.temperature)!=BitConverter.SingleToInt32Bits(row.Result.CarrierTemperature))
                    {
                        if(RuntimeInformation.IsOSPlatform(OSPlatform.Windows))Debug.Log("[Mixed Atmospheres] Windows conduit contact mismatch: "+
                            $"cell {row.Cell}, flags {row.Input.Flags}, dt {row.Input.Seconds:R}, fluid T/C/k {row.Input.FluidTemperature:R}/{row.Input.FluidCapacity:R}/{row.Input.FluidConductivity:R}, "+
                            $"body T/C/k {row.Input.BodyTemperature:R}/{row.Input.BodyCapacity:R}/{row.Input.ConduitConductivity:R}; "+
                            $"expected {row.Result.CarrierTemperature:R} ({BitConverter.SingleToInt32Bits(row.Result.CarrierTemperature):X8}), "+
                            $"actual {actual.temperature:R} ({BitConverter.SingleToInt32Bits(actual.temperature):X8}), heat {row.Result.NativeHeatToBody:R}");
                        row.Invalid=true;Mismatch();continue;
                    }
                    ValidationObserved?.Invoke(row.Flow,row.Cell,row.Input);
                }
                validated=true;
            }
            internal bool Take(ConduitFlow flow,int cell,ConduitFlow.ConduitContents after,ConduitFlow.ConduitContents shadow,out PipeAmount heat)
            {
                var data=scratch;
                heat=PipeAmount.Zero;if(data==null||epoch!=Epoch||!data.ByCell.TryGetValue((flow,cell),out var index))return false;
                ref var row=ref data.Rows[index];
                if(row.Invalid||!validated||row.Consumed)return false;
                if(BitConverter.SingleToInt32Bits(after.temperature)!=BitConverter.SingleToInt32Bits(row.Result.CarrierTemperature)||
                    BitConverter.SingleToInt32Bits(shadow.temperature)!=BitConverter.SingleToInt32Bits(row.Shadow.temperature))
                {row.Invalid=true;Mismatch();return false;}
                var lagged=row.EarlierHeat();
                var queuedEnergy=PipeContactWork.BodyMessageKilojoules(row.Result.NativeHeatToBody,
                    row.Input.FluidTemperature,row.Result.CarrierTemperature,row.Input.FluidCapacity);
                var contact=PipeAmount.Zero;
                if(queuedEnergy!=0)
                {
                    OniNativeColony.Check(ExpectCompletion(row.Handle,queuedEnergy,
                        Math.Min(row.Input.BodyTemperature,row.Input.FluidTemperature),Math.Max(row.Input.BodyTemperature,row.Input.FluidTemperature)));
                    contact=PipeContactWork.IntoFluid(row.Input.BodyCapacity,row.Input.BodyTemperature,row.Result.BodyTemperature);
                }
                heat=lagged.Plus(contact);row.Consumed=true;ContactHeat=ContactHeat.Plus(contact);LaggedHeat=LaggedHeat.Plus(lagged);
                // Restore/topology/save callbacks can validate at zero time.
                // Retained work still settles, while the diagnostic counts
                // timed contacts independently of those lifecycle callbacks.
                if(row.Input.Seconds>0)++Contacts;
                return true;
            }
            internal void Complete()
            {
                var data=scratch;if(data==null||epoch!=Epoch)return;
                for(var index=0;index<data.Count;++index)
                    if(!data.Rows[index].Consumed&&!data.Rows[index].Invalid)++Unsettled;
            }
        }
        private static Scope? active;
        private static long Epoch;
        internal static bool Enabled { get; private set; }
        internal static long Contacts { get; private set; }
        internal static PipeAmount ContactHeat { get; private set; }
        internal static PipeAmount LaggedHeat { get; private set; }
        internal static long Excluded { get; private set; }
        internal static long Mismatches { get; private set; }
        internal static Action<ConduitFlow,int,Input>? ValidationObserved;
        private static string failure="";
        private static void Mismatch()
        {
            ++Mismatches;
            if(RuntimeInformation.IsOSPlatform(OSPlatform.Windows))
            {
                failure="Windows conduit heat disagrees with its verified contact law. This colony cannot be saved; update Mixed Atmospheres and load your last save.";
                if(SpeedControlScreen.Instance!=null)SpeedControlScreen.Instance.Pause(false);
                ColonyNotices.Show("Mixed Atmospheres stopped",failure);
                throw new InvalidOperationException(failure);
            }
        }
        internal static long Unsettled { get; private set; }
        internal static string Report=>$"{Contacts} validated timed body contacts; {ContactHeat.Value:R} J contact and {LaggedHeat.Value:R} J retained earlier heat; {Excluded} excluded, {Mismatches} carrier mismatches, {Unsettled} unsettled";
        internal static void StartControl()
        {
            if(!ColonyConduits.Active)throw new InvalidOperationException("Contact heat requires owned pipe contents.");
            if(Marshal.SizeOf<Input>()!=44||Marshal.SizeOf<Output>()!=20||Version()!=1)throw new NotSupportedException("Native contact replay version/layout is unsupported.");
            try{if(CompletionVersion()!=1)throw new NotSupportedException("Native conduit heat completion observation is unsupported.");}
            catch(EntryPointNotFoundException error){throw new NotSupportedException("Native conduit heat completion observation needs a matching bundle.",error);}
            Enabled=true;
        }
        internal static void Reset()
        {
            if(Enabled)OniNativeColony.Check(ResetCompletions());
            Enabled=false;++Epoch;active?.Release();active=null;spare=null;
            failure="";ValidationObserved=null;Contacts=Excluded=Mismatches=Unsettled=0;ContactHeat=LaggedHeat=PipeAmount.Zero;
        }
        internal static void Capture(PipeRuntimeImage image)
        {image.Contacts=Contacts;image.Excluded=Excluded;image.Mismatches=Mismatches;image.Unsettled=Unsettled;image.ContactHeat=ContactHeat;image.LaggedHeat=LaggedHeat;}
        internal static void Restore(PipeRuntimeImage image)
        {Contacts=image.Contacts;Excluded=image.Excluded;Mismatches=image.Mismatches;Unsettled=image.Unsettled;ContactHeat=image.ContactHeat;LaggedHeat=image.LaggedHeat;}
        internal static bool Open=>active!=null;
        // Equality with a former temperature is not a pending-work test: an
        // intervening native contact can cool the body and its completed pipe
        // energy can warm it back to precisely that same binary32 value.
        // Confirm the original energy message was processed instead.
        internal static string? BodyHeatMismatch()
        {
            if(failure.Length>0)return failure;
            if(!Enabled)return null;
            OniNativeColony.Check(PendingCompletions(out var pending));
            return pending==0?null:$"{pending} native conduit body-energy messages have not completed";
        }
        internal static Scope? Begin(float seconds)
        {
            if(failure.Length>0)throw new InvalidOperationException(failure);
            if(!Enabled)return null;if(active!=null)throw new InvalidOperationException("Nested native conduit contacts are unsupported.");
            var scope=new Scope();active=scope;
            try{scope.Capture(seconds);return scope;}
            catch{End(scope);throw;}
        }
        internal static bool TryTake(ConduitFlow flow,int cell,ConduitFlow.ConduitContents after,ConduitFlow.ConduitContents shadow,out PipeAmount heat)
        {heat=PipeAmount.Zero;return active!=null&&active.Take(flow,cell,after,shadow,out heat);}
        internal static void End(Scope? scope)
        {
            if(scope==null||!ReferenceEquals(active,scope))return;
            try{scope.RestoreContacts();}
            finally{active=null;scope.Release();}
        }
    }
}
