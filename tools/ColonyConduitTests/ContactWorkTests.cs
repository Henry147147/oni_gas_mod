using System;
using System.IO;
using System.Numerics;
using MixedAtmospheres.Oni;

static class ContactWorkTests
{
    static void Check(bool okay,string reason){if(!okay)throw new Exception(reason);}
    static BigInteger SingleUnits(float value)
    {
        var bits=(uint)BitConverter.SingleToInt32Bits(value);var exponent=(int)(bits>>23&255);var mantissa=bits&0x7fffff;
        return exponent==0?mantissa:new BigInteger(mantissa|0x800000)<<(exponent-1);
    }
    static BigInteger DoubleUnits(double value)
    {
        var bits=(ulong)BitConverter.DoubleToInt64Bits(value);var exponent=(int)(bits>>52&2047);var mantissa=bits&0xfffffffffffff;
        var exact=exponent==0?mantissa:new BigInteger(mantissa|0x10000000000000)<<(exponent-1);
        return (bits>>63)==0?exact:-exact;
    }
    static BigInteger Exact(PipeAmount amount)
    {
        using var stream=new MemoryStream();using(var writer=new BinaryWriter(stream,System.Text.Encoding.UTF8,true))amount.Write(writer);
        stream.Position=0;using var reader=new BinaryReader(stream);var count=reader.ReadInt32();var exact=BigInteger.Zero;
        for(var i=0;i<count;++i)exact+=DoubleUnits(reader.ReadDouble());return exact;
    }
    // Regular heat exchange with a large reference offset and a small
    // residual from an earlier contact. Benchmark the same immutable rows
    // on both paths, interleaving samples in reverse order on odd rounds.
    private static void BenchmarkLimits()
    {
        const int count=1024, repeats=50;
        var gas=new PipeMaterial(1,1420,2e6);
        Func<int,PipeMaterial> material=_=>gas;
        var rows=new (PipeInventory Parcel,PipeAmount Offset,PipeAmount Work)[count];
        var random=new Random(1938);
        PipeInventory.RememberTemperatures(material);
        try
        {
            for(var i=0;i<count;++i)
            {
                var parcel=PipeInventory.Single(gas,.1+random.NextDouble(),290+20*random.NextDouble())
                    .WithHeat(random.NextDouble()).WithHeat(1e-23);
                parcel.Temperature(material);
                rows[i]=(parcel,parcel.Total.Times(gas.EnergyOffset),new PipeAmount(i%2==0?1:-1));
            }
            double Measure(int mode)
            {
                double sum=0;
                for(var j=0;j<repeats;++j)foreach(var row in rows)
                {
                    switch(mode)
                    {
                        case 0:sum+=row.Parcel.Energy.Minus(row.Offset).Value;break;
                        case 1:sum+=row.Parcel.Energy.DifferenceValue(row.Offset);break;
                        case 2:if(PipeContactWork.CanTransfer(row.Work,row.Parcel.HeatToBody(300f,material)))++sum;break;
                        case 3:if(row.Parcel.AllowsContact(300f,material,default,row.Work,out _))++sum;break;
                    }
                }
                return sum;
            }
            var reference=new[]{Measure(0),Measure(2)};
            var timings=new[]{new double[9],new double[9],new double[9],new double[9]};
            for(var round=-2;round<9;++round)for(var i=0;i<4;++i)
            {
                var mode=(round&1)==0?i:3-i;
                var start=System.Diagnostics.Stopwatch.GetTimestamp();
                var sum=Measure(mode);
                var elapsed=System.Diagnostics.Stopwatch.GetElapsedTime(start);
                Check(sum==reference[mode/2],"unequal heat benchmark results");
                if(round>=0)timings[mode][round]=elapsed.TotalNanoseconds/(count*repeats);
            }
            foreach(var sample in timings)Array.Sort(sample);
            Console.WriteLine($"Temperature numerator {timings[0][4]:F1} -> {timings[1][4]:F1} ns, contact decision {timings[2][4]:F1} -> {timings[3][4]:F1} ns");
        }
        finally{PipeInventory.RememberTemperatures(null);}
    }
    internal static void Benchmark()
    {
        BenchmarkLimits();
        const int count = 1024, repeats = 100;
        var rows=new (float Capacity,float Before,float After)[count];
        var random=new Random(3864);
        foreach(var label in new[] {"close","far","kJ"})
        {
            for(var i=0;i<count;i++)
            {
                var capacity=.1f+200*random.NextSingle();
                var before=250f+100*random.NextSingle();
                var after=label=="far"?before*(1.5f+random.NextSingle()):before+(random.NextSingle()-.5f)*.05f;
                rows[i]=(capacity,before,after);
            }
            double Measure()
            {
                double checksum=0;
                if(label=="kJ")
                {
                    for(var j=0;j<repeats;j++)foreach(var row in rows)
                        checksum+=PipeContactWork.Kilojoules(row.Before).Value;
                }
                else
                {
                    for(var j=0;j<repeats;j++)foreach(var row in rows)
                        checksum+=PipeContactWork.IntoFluid(row.Capacity,row.Before,row.After).Value;
                }
                return checksum;
            }
            var expected=Measure();
            var samples=new double[7];
            for(var n=0;n<samples.Length;n++)
            {
                var start=System.Diagnostics.Stopwatch.GetTimestamp();
                var value=Measure();
                samples[n]=System.Diagnostics.Stopwatch.GetElapsedTime(start).TotalNanoseconds/(count*repeats);
                Check(value==expected,"unstable heat result");
            }
            Array.Sort(samples);
            Console.WriteLine($"{label} {samples[3]:F1} ns x {count*repeats} check {expected:R}");
        }
    }

    // Compare the exact expansion, including every serialized atom, with
    // the previous per-endpoint conversion on both sides of the cutoff.
    private static void ContactExpansion()
    {
        static PipeAmount Joules(double value) => new PipeAmount(value*1024)
            .Minus(new PipeAmount(value*16)).Minus(new PipeAmount(value*8));
        static byte[] Bytes(PipeAmount amount)
        {
            using var stream=new MemoryStream();
            using(var writer=new BinaryWriter(stream))amount.Write(writer);
            return stream.ToArray();
        }
        var random=new Random(30521);
        for(var exponent=0;exponent<255;exponent++)
        {
            var before=BitConverter.Int32BitsToSingle(exponent<<23|random.Next(1,1<<23));
            var capacity=BitConverter.Int32BitsToSingle(random.Next(1,255)<<23|random.Next(1<<23));
            var cutoff=before*1.25f;
            foreach(var after in new[]{before,MathF.BitIncrement(before),MathF.BitDecrement(cutoff),
                cutoff,MathF.BitIncrement(cutoff),capacity})
            {
                if(!(after>0)||!float.IsFinite(after))continue;
                var expected=Joules((double)capacity*before).Minus(Joules((double)capacity*after));
                var work=PipeContactWork.IntoFluid(capacity,before,after);
                Check(Bytes(work).AsSpan().SequenceEqual(Bytes(expected))&&
                    Bytes(PipeContactWork.IntoFluid(capacity,after,before)).AsSpan().SequenceEqual(Bytes(expected.Negated())),
                    "Body contact expansion changed");
                Check(Exact(work)==(SingleUnits(capacity)*(SingleUnits(before)-SingleUnits(after))*1000)<<776,
                    "Contact step lost a low bit");
            }
            foreach(var value in new[]{before,-before})
                Check(Bytes(PipeContactWork.Kilojoules(value)).AsSpan().SequenceEqual(Bytes(Joules(value))),
                    "Native message expansion changed");
        }
    }

    private static void ConductionPanel()
    {
        var water = new PipeMaterial(1, 4179, 0);
        var polluted = new PipeMaterial(2, 4179, 2e6);
        PipeMaterial Material(int id) => id == 1 ? water : polluted;
        PipeInventory Liquid(double a, double b) => PipeInventory.Single(water, a, 350)
            .Joined(PipeInventory.Single(polluted, b, 350, 7, 13));

        var source = Liquid(1.98f, .02f);
        var target = PipeInventory.Single(water, 8, 300);
        var legacy = PipeInventory.Transfer(source, target, 2, 10, Material);
        Check(legacy.Source.Count > 0 && legacy.Source.Mass < 2e-8, "Expected the old panel's mixed residue");
        var accepted = PipeMoves.Accepted(10, source, target, 10);
        var move = PipeMoves.Move(source, target, accepted, 10, Material);
        Check(accepted == 2 && move.Source.Count == 0 && move.Parcel == source && PipeMoves.WithinBound(move.Target, 10),
            "A panel separated a whole packet or exceeded the liquid capacity bound");
        var full = Liquid(9.9f, .1f);
        Check(full.Mass < 10 && PipeMoves.Accepted(10, source, full, 10) == 0,
            "Panel admitted a rounding-sized packet into a full outlet");

        const float body = 80, bodyCapacity = 7.7f;
        var step = (MathF.BitIncrement(body) - body) * bodyCapacity;
        var mass = .625 * step * 1000 / (water.HeatCapacity * (350 - body));
        var trace = Liquid(mass * .99, mass * .01);
        var unbounded = trace.WithHeat(PipeContactWork.Kilojoules(step).Negated());
        try { _ = unbounded.Temperature(Material); throw new Exception("The former panel heat did not overdraw a trace"); }
        catch (InvalidOperationException) { }
        foreach (var (temperature, request) in new[] { (body, step), (9000f, -1f) })
        {
            var limit = trace.HeatToBody(temperature, Material);
            var message = PipeContactWork.PanelKilojoules(request, limit);
            var heat = PipeContactWork.Kilojoules(message);
            var output = trace.WithHeat(heat.Negated());
            Check(output.Energy.Plus(heat).Minus(trace.Energy).Sign == 0, "Panel heat is not balanced");
            var actual = output.Temperature(Material);
            Check(actual >= Math.Min(350, temperature) && actual <= Math.Max(350, temperature) &&
                Math.Abs(actual - temperature) < .001, $"Panel let a trace cross the body temperature ({actual:R} K)");
            Check(PipeContactWork.PanelKilojoules(message * .5f, limit) == message * .5f &&
                PipeContactWork.PanelKilojoules(-message, limit) == 0, "Panel altered normal work or sent heat the wrong way");
        }
        Console.WriteLine("PASS conduction panel, 99/1 water, whole packet, full outlet, bounded heating and cooling of traces with exact heat exchange");
    }
    private static void MixedTrace()
    {
        var hydrogen = new PipeMaterial(1, 2400, 0);
        var chlorine = new PipeMaterial(2, 480, 2e6);
        PipeMaterial Material(int id) => id == 1 ? hydrogen : chlorine;
        foreach (var (gas, wall) in new[]{(600f, 100f), (100f, 600f)})
        {
            var trace = PipeInventory.Single(hydrogen, .00055, gas)
                .Joined(PipeInventory.Single(chlorine, .00045, gas));
            var limit = trace.HeatToBody(wall, Material);
            var dominant = new PipeAmount(.001 * 2400 * (gas-wall));
            Check(!PipeContactWork.CanTransfer(dominant, limit), "dominant heat crossed the other endpoint");
            Check(!PipeContactWork.CanTransfer(limit.Negated(), limit), "contact flowed in the wrong direction");
            Check(PipeContactWork.CanTransfer(limit, limit) && PipeContactWork.CanTransfer(PipeAmount.Zero, limit),
                "endpoint work was refused");
            var mass = PipeContactWork.ThermalMass(limit, gas, wall, 2.4f);
            Check(Math.Abs(mass - .00064) < 1e-10, "trace carrier has the wrong heat capacity");
            Check(PipeContactWork.ThermalMass(limit.Negated(), gas, wall, 2.4f) == 0 &&
                PipeContactWork.ThermalMass(limit, wall, wall, 2.4f) == 0, "invalid carrier mass near equilibrium");
            var step = new PipeAmount(Math.Sign(gas-wall) * 1e-20);
            Check(!PipeContactWork.CanTransfer(limit.Plus(step), limit) &&
                PipeContactWork.CanTransfer(limit.Minus(step), limit), "lost the final heat component");
        }
        Console.WriteLine("PASS mixed radiant pipe traces, bounded heating and cooling with phase offsets");
    }
    internal static void Run()
    {
        ContactExpansion();
        ConductionPanel();
        MixedTrace();
        const float cutoff = 1e-6f;
        var smaller = BitConverter.Int32BitsToSingle(BitConverter.SingleToInt32Bits(cutoff)-1);
        var larger = BitConverter.Int32BitsToSingle(BitConverter.SingleToInt32Bits(cutoff)+1);
        var cooler = BitConverter.Int32BitsToSingle(BitConverter.SingleToInt32Bits(300f)-1);
        foreach (var sign in new[]{1f,-1f})
        {
            var before=sign>0 ? 300f : cooler;
            var after=sign>0 ? cooler : 300f;
            // Both endpoint temperatures are representable, so the earlier
            // nonzero-wire test declared a message ONI never submitted.
            var wire=(before-after)*.03125f;
            Check(wire!=0 && Math.Abs(wire)<cutoff,"The small conduit control must have nonzero wire energy");
            foreach (var work in new[]{0f,smaller,cutoff})
                Check(PipeContactWork.BodyMessageKilojoules(sign*work,before,after,.03125f)==0,
                    "A sub-threshold conduit contact left a phantom save receipt");
            Check(PipeContactWork.BodyMessageKilojoules(sign*larger,before,after,.03125f)==wire,
                "A genuine message below the cutoff after carrier rounding lost its exact wire energy");
            Check(PipeContactWork.BodyMessageKilojoules(sign*larger,before,before,.03125f)==0,
                "An unchanged carrier endpoint left pending body work");
        }
        Check(PipeContactWork.IntoFluid(1.5f,400,300).Value==150000,"Registered body heat units/sign changed");
        var random=new Random(912037);
        for(var i=0;i<2000;++i)
        {
            float Scalar()=>BitConverter.Int32BitsToSingle(random.Next(1,255)<<23|random.Next(0,1<<23));
            var capacity=Scalar();var before=Scalar();var after=Scalar();var between=Scalar();
            var work=PipeContactWork.IntoFluid(capacity,before,after);
            var expected=(SingleUnits(capacity)*(SingleUnits(before)-SingleUnits(after))*1000)<<776;
            Check(Exact(work)==expected,"Body work lost an exact binary32 product component");
            Check(work.Plus(PipeContactWork.IntoFluid(capacity,after,before)).Sign==0,"Opposite body work did not cancel");
            Check(PipeContactWork.IntoFluid(capacity,before,between).Plus(PipeContactWork.IntoFluid(capacity,between,after)).Minus(work).Sign==0,
                "Partitioned represented work differs from endpoint body energy");
        }
        foreach(var invalid in new[]{0f,-1,float.NaN,float.PositiveInfinity})
        {try{_=PipeContactWork.IntoFluid(invalid,300,301);throw new Exception("Invalid registered body capacity accepted");}catch(ArgumentOutOfRangeException){}}
        Console.WriteLine("PASS conduit body work: exact full-range binary32 capacity/temperature products against independent integer oracle, units/sign, cancellation and partition closure");
    }
}
