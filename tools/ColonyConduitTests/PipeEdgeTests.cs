using System;
using MixedAtmospheres.Oni;

internal static class PipeEdgeTests
{
    private static readonly PipeMaterial Oxygen = new(1, 1005, 0), Methane = new(2, 2191, 0);
    private static PipeMaterial Material(int id) => id switch { 1 => Oxygen, 2 => Methane, _ => throw new ArgumentException() };
    private static void Check(bool ok, string why) { if (!ok) throw new Exception(why); }
    private const int Spores = 7;

    private static (PipeInventory Source, PipeInventory Target, PipeInventory Parcel) Bridge(
        PipeInventory input, PipeInventory output, float request = .2f)
    {
        var amount = PipeMoves.Accepted(request, input, output, 1);
        return PipeMoves.Move(input, output, amount, 1, Material);
    }

    internal static void Run()
    {
        // Both inputs are exact floats. Filtering 7/100 of the mass moves
        // 7.000000000000001 germs, so the remaining 93 shown are just short
        // of 93. A Biobot Builder with room for all of them must leave
        // the fraction in the gas even if the output starts empty.
        var input = PipeInventory.Single(Oxygen, 93f / 1024, 300, Spores, 100)
            .Joined(PipeInventory.Single(Methane, 7f / 1024, 300));
        var filtered = PipeInventory.Transfer(input, PipeInventory.Empty, 1, 1, Material, Methane.Id);
        var packet = Bridge(filtered.Source, PipeInventory.Empty).Parcel;
        Check(packet.Germs[0].Mass == 93 && packet.Germs[0].Amount.CompareTo(93) < 0, "filter did not produce a rounded-up germ count");
        var taken = packet.WholeGerms(Spores);
        var output = packet.WithDiseaseDelta(Spores, -taken);
        Check(taken == 92 && output.WholeGerms(Spores) == 0, "maker credited a fractional germ");
        Check(filtered.Target.Germs[0].Amount.Plus(output.Germs[0].Amount).Plus(new PipeAmount(taken)).CompareTo(100) == 0,
            "filter and maker changed the total germ count");

        // The maker uses the bridge decision even when a float packet is
        // slightly smaller than the sum of its two native inputs.
        var mixed = PipeInventory.Single(Oxygen, .12375f, 300, Spores, 100)
            .Joined(PipeInventory.Single(Methane, .00125f, 300, 8, 5));
        var outlet = PipeInventory.Single(Oxygen, .875f, 300, Spores, 20);
        var whole = Bridge(mixed, outlet);
        Check(mixed.Mass > .125 && whole.Source.Count == 0 && ReferenceEquals(whole.Parcel, mixed)
            && PipeMoves.WithinBound(whole.Target, 1), "maker left a trace of a whole mixed packet");
        Check(whole.Parcel.WholeGerms(Spores) == 100 && whole.Parcel.WholeGerms(8) == 5 && whole.Parcel.WholeGerms(9) == 0,
            "maker included unrelated or preexisting outlet germs");
        Check(mixed.WithDiseaseDelta(Spores, int.MaxValue).WholeGerms(Spores) == int.MaxValue, "large germ count overflowed");

        var full = PipeInventory.Single(Oxygen, .9f, 300).Joined(PipeInventory.Single(Methane, .1f, 300));
        var blocked = Bridge(mixed, full);
        Check(full.Mass < 1 && PipeMoves.Shown(full, 1) == 1 && blocked.Parcel.Count == 0
            && ReferenceEquals(blocked.Source, mixed) && ReferenceEquals(blocked.Target, full), "maker pumped into a full outlet");
        var partial = Bridge(mixed, outlet, .0625f);
        Check(partial.Parcel.Mass == .0625 && partial.Parcel.WholeGerms(Spores) == 49
            && partial.Source.Germs[0].Amount.Plus(partial.Parcel.Germs[0].Amount).CompareTo(100) == 0,
            "rate-limited maker credited germs left at its inlet");
        Console.WriteLine("PASS Biobot Builder after a 93/7 gas filter, exact spore withdrawals, whole packets, blocked outlets and rate limits");
    }
}
