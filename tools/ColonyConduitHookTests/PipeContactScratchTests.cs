using System.Collections;
using System.Reflection;
using System.Runtime.CompilerServices;

// Exercise the actual packing, fallback and lifetime code with no native
// simulator attached. Only the pure contact replay itself is substituted.
internal static class PipeContactScratchTests
{
    private const BindingFlags Static=BindingFlags.Static|BindingFlags.NonPublic;
    private const BindingFlags Instance=BindingFlags.Instance|BindingFlags.NonPublic|BindingFlags.Public;
    private static void Check(bool value,string why){if(!value)throw new Exception(why);}
    private static object? Field(object instance,string name)=>instance.GetType().GetField(name,Instance)!.GetValue(instance);
    private static void Set(object instance,string name,object value)=>instance.GetType().GetField(name,Instance)!.SetValue(instance,value);

    internal static void Run(Assembly assembly)
    {
        var heat=assembly.GetType("MixedAtmospheres.Oni.ColonyPipeContactHeat")!;
        var row=heat.GetNestedType("Row",BindingFlags.NonPublic)!;
        var input=heat.GetNestedType("Input",BindingFlags.NonPublic)!;
        var enabled=heat.GetProperty("Enabled",Static)!;
        var begin=heat.GetMethod("Begin",Static)!;
        var end=heat.GetMethod("End",Static)!;
        var replay=heat.GetNestedType("Scope",BindingFlags.NonPublic)!.GetMethod("ReplayRows",Static)!;
        var flow=(ConduitFlow)RuntimeHelpers.GetUninitializedObject(typeof(ConduitFlow));
        var inventory=assembly.GetType("MixedAtmospheres.Oni.PipeInventory")!.GetField("Empty",Static)!.GetValue(null)!;
        var calls=new List<(int Count,int First)>();
        var refuse=true;

        int Replay(Array source,int count,Array destination)
        {
            var first=(int)(float)Field(source.GetValue(0)!,"FluidTemperature")!;
            calls.Add((count,first));
            for(var i=0;i<count;++i)
            {
                var output=destination.GetValue(i)!;
                Check((uint)Field(output,"Size")! == 0,"A previous contact result reached the next batch or retry.");
                var marker=(float)Field(source.GetValue(i)!,"FluidTemperature")!;
                if(refuse&&count==1&&marker==104)continue; // A missing output cannot inherit a valid header.
                Set(output,"Size",20u);Set(output,"Version",1u);
                Set(output,"CarrierTemperature",refuse&&count>1?-1f:marker);
                destination.SetValue(output,i);
            }
            return refuse&&(count>1||first==103)?1:0;
        }
        Func<Array,int,Array,int> stub=Replay;
        var run=stub.Method.CreateDelegate(replay.GetParameters()[1].ParameterType,stub.Target);
        void Reset()
        {
            // No native completion tracker has been installed in this process.
            enabled.SetValue(null,false);
            heat.GetMethod("Reset",Static)!.Invoke(null,null);
        }
        object Start()
        {
            enabled.SetValue(null,true);
            return begin.Invoke(null,new object[]{.2f})!;
        }
        void End(object scope)=>end.Invoke(null,new[]{scope});
        object? Spare()=>heat.GetField("spare",Static)!.GetValue(null);
        void Add(object table,int index,float capacity=1f)
        {
            var sample=Activator.CreateInstance(input)!;
            Set(sample,"FluidTemperature",100f+index);Set(sample,"FluidCapacity",capacity);Set(sample,"BodyCapacity",1f);
            var record=Activator.CreateInstance(row,Instance,null,new[]{flow,(object)index,inventory,
                default(ConduitFlow.ConduitContents),default(ConduitFlow.ConduitContents),sample},null)!;
            Set(record,"Handle",index);
            table.GetType().GetMethod("Add",Instance)!.Invoke(table,new[]{record});
        }
        object At(object table,int index)=>((Array)Field(table,"Rows")!).GetValue(index)!;
        float Result(object table,int index)=>(float)Field(Field(At(table,index),"Result")!,"CarrierTemperature")!;
        void Cleared(object table)
        {
            Check((int)Field(table,"Count")! == 0&&new[]{"ByCell","Bodies","Admitted","Adjusted"}.All(name=>
                ((ICollection)Field(table,name)!).Count==0),"Released pipe scratch kept its old indices.");
            foreach(var record in (Array)Field(table,"Rows")!)
                Check(Field(record!,"Flow")==null&&Field(record!,"Inventory")==null,"Released pipe scratch retained a game reference.");
        }
        try
        {
            var first=Start();var table=Field(first,"scratch")!;
            try{Start();throw new Exception("A nested thermal update stole the active contact table.");}
            catch(TargetInvocationException error)when(error.InnerException is InvalidOperationException){}
            for(var i=0;i<6;++i)Add(table,i,i==2?1e-4f:1f);
            var shared=table.GetType().GetMethod("SharedBody",Instance)!;
            for(var i=0;i<2;++i)Check((bool)shared.Invoke(table,new object[]{1})!,"A shared body was admitted.");
            replay.Invoke(null,new[]{table,run});
            Check(calls.SequenceEqual(new[]{(4,100),(1,100),(1,103),(1,104),(1,105)})&&
                Enumerable.Range(0,6).Where(i=>(bool)Field(At(table,i),"Invalid")!).SequenceEqual(new[]{1,3,4})&&
                Result(table,0)==100&&Result(table,2)==102&&Result(table,5)==105&&
                (long)heat.GetProperty("Excluded",Static)!.GetValue(null)! == 5,
                "A refused contact batch changed order, overwrote a skipped contact, or credited an invalid result.");
            var inputs=Field(table,"Inputs");var outputs=Field(table,"Outputs");
            End(first);Cleared(table);
            var second=Start();End(first);
            Check(!ReferenceEquals(first,second)&&ReferenceEquals(table,Field(second,"scratch"))&&Spare()==null,
                "A stale finalizer affected the next scope or a small contact table was not reused.");
            refuse=false;calls.Clear();Add(table,0);Add(table,1);replay.Invoke(null,new[]{table,run});
            Check(calls.SequenceEqual(new[]{(2,100)})&&Result(table,1)==101&&
                ReferenceEquals(inputs,Field(table,"Inputs"))&&ReferenceEquals(outputs,Field(table,"Outputs")),
                "A shorter second contact batch lost order or did not reuse both buffers.");
            Reset();Cleared(table);
            Check(Spare()==null&&Field(second,"scratch")==null,"Reset retained the prior colony's contact table.");
            var third=Start();End(second);
            var large=Field(third,"scratch")!;calls.Clear();
            for(var i=0;i<4098;++i)Add(large,i);
            replay.Invoke(null,new[]{large,run});
            Check(calls.SequenceEqual(new[]{(4096,100),(2,4196)})&&Enumerable.Range(0,4098).All(i=>Result(large,i)==100+i),
                "A second native batch changed contact order or reused a previous result.");
            End(third);Cleared(large);
            Check(Spare()==null,"Oversized contact tables must be released.");
            var fault=Start();var partial=Field(fault,"scratch")!;
            Add(partial,0);((List<int>)Field(partial,"Adjusted")!).Add(int.MaxValue);
            try{End(fault);throw new Exception("Invalid restore slot did not trigger cleanup.");}
            catch(TargetInvocationException error)when(error.InnerException is IndexOutOfRangeException){}
            Cleared(partial);
            Check(ReferenceEquals(Spare(),partial)&&Field(fault,"scratch")==null,"Contact restore failure leaked the lease.");
        }
        finally{Reset();}
        Console.WriteLine("PASS conduit heat scratch: reuse, reset, failed restoration, shared bodies, ordered retry and multiple batches");
    }
}
