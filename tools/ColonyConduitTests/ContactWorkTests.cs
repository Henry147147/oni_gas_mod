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
