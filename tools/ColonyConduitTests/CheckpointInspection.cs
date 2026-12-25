using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text.Json;
using MixedAtmospheres.Oni;

// Private saved-state diagnosis. Decode a copy through the production codec;
// never load the game or change the source checkpoint. Separate fingerprints
// localize a complete-image mismatch without exposing a whole private capture.
internal static class CheckpointInspection
{
    private static string Fingerprint(Action<BinaryWriter> write)
    {
        using var stream=new MemoryStream();
        using(var writer=new BinaryWriter(stream,System.Text.Encoding.UTF8,true))write(writer);
        return Convert.ToHexStringLower(SHA256.HashData(stream.ToArray()));
    }
    private static string Amount(PipeAmount value)
    {
        using var stream=new MemoryStream();using(var writer=new BinaryWriter(stream))value.Write(writer);
        return Convert.ToBase64String(stream.ToArray());
    }
    private static ColonyConduitCheckpoint Decode(byte[] bytes,out int schema)
    {
        using var reader=new BinaryReader(new MemoryStream(bytes));
        _=reader.ReadBytes(8);schema=reader.ReadInt32();
        var geometry=PipeGeometry.Read(reader);var catalogue=reader.ReadBytes(32);
        return ColonyConduitCheckpoint.Decode(bytes,geometry,catalogue);
    }
    // Repeat whole-packet transfers on immutable, saved inventories. The
    // pairs measure the cost of moves, not ONI's scheduling or topology.
    internal static void BenchmarkMoves(string path)
    {
        var image=Decode(File.ReadAllBytes(path),out _);
        var cells=image.Cells.ToDictionary(c=>(c.Phase,c.Cell),c=>c.Inventory);
        var width=(int)image.Geometry.GridWidth;
        var offsets=new[]{-width,-1,1,width};
        foreach(var merge in new[]{false,true})
        {
            var pairs=new List<(PipeInventory Source,PipeInventory Target,float Cap)>();
            foreach(var cell in image.Cells)
            {
                var cap=cell.Phase==1?1f:10f;
                if(PipeMoves.Shown(cell.Inventory,cap)==0)continue;
                if(!merge){pairs.Add((cell.Inventory,PipeInventory.Empty,cap));continue;}
                foreach(var offset in offsets)
                {
                    var index=cell.Cell+offset;
                    if(Math.Abs(index%width-cell.Cell%width)>1||!cells.TryGetValue((cell.Phase,index),out var target))continue;
                    if(PipeMoves.Shown(cell.Inventory,cap)<=PipeMoves.Room(target,cap)&&
                        PipeMoves.WithinBound(target.Joined(cell.Inventory),cap))pairs.Add((cell.Inventory,target,cap));
                }
            }
            if(pairs.Count==0)continue;
            var loops=1+50000/pairs.Count;
            double Run()
            {
                double check=0;
                for(var i=0;i<loops;++i)
                    foreach(var (source,target,cap) in pairs)
                    {
                        var amount=PipeMoves.Accepted(cap,source,target,cap);
                        var move=PipeMoves.Move(source,target,amount,cap,_=>throw new Exception("Expected a whole move"));
                        if(move.Source.Count!=0)throw new Exception("Source not emptied");
                        check+=move.Target.Mass;
                    }
                return check;
            }
            var expected=Run();var times=new double[7];var allocations=new double[times.Length];
            var count=loops*pairs.Count;
            for(var n=0;n<times.Length;++n)
            {
                var bytes=GC.GetAllocatedBytesForCurrentThread();var start=Stopwatch.GetTimestamp();
                var actual=Run();
                times[n]=Stopwatch.GetElapsedTime(start).TotalNanoseconds/count;
                allocations[n]=(GC.GetAllocatedBytesForCurrentThread()-bytes)/(double)count;
                if(expected!=actual)throw new Exception("Move checksum changed");
            }
            Array.Sort(times);Array.Sort(allocations);
            Console.WriteLine($"{(merge?"merge":"empty")} pairs={pairs.Count} moves={count} median={times[3]:F1} ns/move " +
                $"allocated={allocations[3]:F1} B/move check={expected:R}");
        }
    }
    internal static void Print(string path)
    {
        var bytes=File.ReadAllBytes(path);var image=Decode(bytes,out var schema);var geometry=image.Geometry;
        var sections=new SortedDictionary<string,string>();
        sections["cells"]=Fingerprint(w=>{foreach(var cell in image.Cells){w.Write(cell.Phase);w.Write(cell.Cell);cell.Inventory.Write(w);}});
        sections["accounts"]=Fingerprint(w=>{
            image.Initial.Write(w);image.Supplied.Write(w);image.Removed.Write(w);image.ExternalHeat.Write(w);
            foreach(var germ in image.DiseaseExchange){w.Write(germ.Id);germ.Amount.Write(w);}
        });
        if(image.Boundary!=null)sections["boundary"]=Fingerprint(image.Boundary.Write);
        var runtime=image.Runtime;var stores=runtime?.OwnedStorage;var schedule=runtime?.NativeSchedule;
        if(runtime!=null)
        {
            // Only this decoded copy is edited; preserve all pre-schema5 state
            // while fingerprinting storage and scheduling independently.
            runtime.OwnedStorage=null;runtime.NativeSchedule=null;
            try{sections["runtime_without_storage_schedule"]=Fingerprint(w=>runtime.Write(w,geometry));}
            finally{runtime.OwnedStorage=stores;runtime.NativeSchedule=schedule;}
        }
        if(stores!=null)sections["storage"]=Fingerprint(stores.Write);
        if(schedule!=null)sections["native_schedule"]=Fingerprint(w=>schedule.Write(w,geometry));
        var details=stores?.Stores.Select(store=>new{
            store.Address.Prefab,store.Address.Ordinal,store.Phase,store.Revision,
            Hash=Fingerprint(store.Write),Mass=store.Inventory.Mass,Energy=store.Inventory.Energy.Value,ExactEnergy=Amount(store.Inventory.Energy),
            Heat=store.Heat.Value,ExactHeatUnits=store.Heat.Units.ToString(System.Globalization.CultureInfo.InvariantCulture),
            Parts=store.Inventory.Parts.ToArray().Select(part=>new{part.Id,part.Mass,ExactMass=Amount(part.Amount)}),
            Germs=store.Inventory.Germs.ToArray().Select(germ=>new{germ.Id,Count=germ.Mass,ExactCount=Amount(germ.Amount)}),
            Clocks=store.Clocks.ToDictionary(pair=>pair.Key,pair=>Fingerprint(pair.Value.Write)),
            Contexts=store.CultureContexts.ToDictionary(pair=>pair.Key,pair=>Fingerprint(pair.Value.Write))
        });
        var runtimeInfo=runtime==null?null:new{
            runtime.Contacts,ContactHeat=runtime.ContactHeat.Value,LaggedHeat=runtime.LaggedHeat.Value,
            runtime.Excluded,runtime.Mismatches,runtime.Unsettled,runtime.BiologyTicks,runtime.BiologyCells,runtime.BiologyIdentities,
            runtime.BiologyExpected,runtime.BiologySkipped,runtime.PhaseEvents,
            NativeFlows=schedule?.Flows.Select(flow=>new{flow.Phase,ElapsedBits=BitConverter.SingleToInt32Bits(flow.Elapsed),Cells=flow.Cells.Count,Updaters=flow.Updaters.Count})
        };
        var completed=stores?.Retired.Select(history=>new{history.Phase,Hash=Fingerprint(history.Write),AuditClosed=history.Audit(),
            ExactHeatUnits=history.Heat.Units.ToString(System.Globalization.CultureInfo.InvariantCulture),
            Initial=Fingerprint(history.Initial.Write),Admitted=Fingerprint(history.Admitted.Write),Withdrawn=Fingerprint(history.Withdrawn.Write),
            Births=history.Births.ToDictionary(pair=>pair.Key,pair=>pair.Value.Units.ToString(System.Globalization.CultureInfo.InvariantCulture)),
            Deaths=history.Deaths.ToDictionary(pair=>pair.Key,pair=>pair.Value.Units.ToString(System.Globalization.CultureInfo.InvariantCulture))});
        Console.WriteLine(JsonSerializer.Serialize(new{Schema=schema,Sha256=Convert.ToHexStringLower(SHA256.HashData(bytes)),Sections=sections,Stores=details,Completed=completed,Runtime=runtimeInfo},new JsonSerializerOptions{WriteIndented=true}));
    }
}
