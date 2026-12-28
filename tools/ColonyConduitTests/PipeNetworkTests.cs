using System;
using System.IO;
using System.Linq;
using System.Numerics;
using MixedAtmospheres.Oni;

// Compare a continuously running network against one repeatedly saved and
// restored. The balance oracle reads the wire atoms as integers in units
// of 2^-1074. It never adds or subtracts with the production PipeAmount.
internal static class PipeNetworkTests
{
    private static readonly PipeMaterial[] Materials =
    {
        new(1, 1005, 0), new(2, 2191, 2e6), new(3, 846, -1e5), new(4, 4179, 0)
    };
    private static PipeMaterial Material(int id) => Materials[id - 1];
    private static void Require(bool ok, string message)
    {
        if (!ok) throw new InvalidDataException(message);
    }

    private static BigInteger Units(double value)
    {
        Require(double.IsFinite(value), "non-finite atom");
        var bits = BitConverter.DoubleToUInt64Bits(value);
        int exponent = (int)((bits >> 52) & 2047);
        var fraction = bits & ((1UL << 52) - 1);
        BigInteger magnitude = exponent == 0 ? fraction :
            (BigInteger)(fraction | (1UL << 52)) << (exponent - 1);
        return (bits >> 63) == 0 ? magnitude : -magnitude;
    }

    private static byte[] Image(PipeInventory pipe)
    {
        using var stream = new MemoryStream();
        using var writer = new BinaryWriter(stream);
        pipe.Write(writer);
        return stream.ToArray();
    }

    private static PipeInventory Restore(PipeInventory pipe)
    {
        var bytes = Image(pipe);
        using var reader = new BinaryReader(new MemoryStream(bytes));
        var restored = PipeInventory.Read(reader);
        Require(reader.BaseStream.Position == bytes.Length && Image(restored).SequenceEqual(bytes),
            "checkpoint changed a pipe");
        return restored;
    }

    private static BigInteger[] Inventory(byte[] bytes)
    {
        using var reader = new BinaryReader(new MemoryStream(bytes));
        var total = new BigInteger[8]; // energy, four species, three germ identities
        BigInteger Amount()
        {
            var sum = BigInteger.Zero;
            var count = reader.ReadInt32();
            for (var i = 0; i < count; ++i) sum += Units(reader.ReadDouble());
            return sum;
        }
        void Rows(int offset, int kinds)
        {
            var count = reader.ReadInt32();
            int previous = 0;
            for (var i = 0; i < count; ++i)
            {
                var id = reader.ReadInt32();
                Require(id > previous && id <= kinds, "unexpected or unordered identity");
                total[offset + id] = Amount();
                Require(total[offset + id] > 0, "nonpositive constituent");
                previous = id;
            }
        }
        Rows(0, 4);
        total[0] = Amount();
        Rows(4, 3);
        Require(reader.BaseStream.Position == bytes.Length, "trailing data");
        return total;
    }

    private static BigInteger Mass(BigInteger[] parts) => parts[1] + parts[2] + parts[3] + parts[4];

    private static void RunNetwork(int seed, float capacity)
    {
        var random = new Random(seed);
        var pipes = Enumerable.Repeat(PipeInventory.Empty, 10).ToArray();
        for (var i = 0; i < 7; ++i)
        {
            var bulk = i == 0 ? .9f : random.Next(10, 80) / 100f;
            pipes[i] = PipeInventory.Single(Material(1 + i % 4), capacity * bulk, 260 + i * 60, 1, 111 + i)
                .Joined(PipeInventory.Single(Material(1 + (i + 1) % 4), capacity * .1f, 320, 2, .25))
                .Joined(PipeInventory.Single(Material(1 + (i + 2) % 4), Math.ScaleB(1, -90 - i), 400, 3, 1e-90));
        }
        var replay = pipes.Select(Restore).ToArray();
        var requests = new[] { 0f, capacity, capacity / 7, MathF.BitDecrement(capacity),
            MathF.BitIncrement(capacity / 2), capacity / 1024, capacity * 2, 1e-20f };
        int whole = 0, partial = 0, stopped = 0, included = 0, excluded = 0;
        for (var step = 0; step < 512; ++step)
        {
            var a = random.Next(pipes.Length);
            var b = (a + random.Next(1, pipes.Length)) % pipes.Length;
            var request = requests[random.Next(requests.Length)];
            var kind = random.Next(4); // network, pump, selected and rejected filter outlets
            int? only = kind < 2 ? null : random.Next(1, 6); // 5 is never present
            var exclude = kind == 3;
            (PipeInventory Source, PipeInventory Target, PipeInventory Parcel) Move(PipeInventory[] graph)
            {
                var from = graph[a];
                var to = graph[b];
                if (kind != 0) return PipeMoves.ToOutlet(from, to, request, capacity, Material, only, exclude);
                var accepted = PipeMoves.Accepted(request, from, to, capacity);
                return PipeMoves.Move(from, to, accepted, capacity, Material);
            }
            try
            {
                var sourceBytes = Image(pipes[a]);
                var targetBytes = Image(pipes[b]);
                var source = Inventory(sourceBytes);
                var target = Inventory(targetBytes);
                var moved = Move(pipes);
                Require(Image(pipes[a]).SequenceEqual(sourceBytes) && Image(pipes[b]).SequenceEqual(targetBytes),
                    "move edited an input in place");
                var kept = Inventory(Image(moved.Source));
                var filled = Inventory(Image(moved.Target));
                var parcel = Inventory(Image(moved.Parcel));
                for (var k = 0; k < parcel.Length; ++k)
                {
                    Require(source[k] == kept[k] + parcel[k], $"source account {k}");
                    Require(target[k] + parcel[k] == filled[k], $"target account {k}");
                }
                BigInteger eligible = 0;
                for (var id = 1; id <= 4; ++id)
                {
                    if (only == null || (only == id) != exclude) eligible += source[id];
                    else Require(parcel[id] == 0, $"misrouted species {id}");
                }
                var amount = Mass(parcel);
                var limit = Units(capacity);
                var full = Math.Min(capacity, (float)pipes[b].Mass) == capacity;
                if (request == 0 || eligible == 0 || full)
                    Require(amount == 0, "zero request, absent species or blocked target leaked");
                if (kind != 0 && !full)
                {
                    Require(amount <= Units(request) && Mass(filled) <= limit, "pump/filter exceeded request or room");
                    if (Mass(target) + Units(request) <= limit)
                        Require(amount == BigInteger.Min(eligible, Units(request)), "unblocked outlet lost throughput");
                }
                if (kind == 0 && amount > 0)
                {
                    // Only a whole network packet may use the documented float projection allowance.
                    var slack = 1.25 * (capacity - MathF.BitDecrement(capacity)) + Math.ScaleB(capacity, -50);
                    Require(Mass(filled) <= limit + (Mass(kept) == 0 ? Units(slack) : 0), "network overfill");
                    if (Mass(kept) != 0) Require(amount <= Units(request), "partial move exceeded request");
                }
                if (amount == 0)
                {
                    ++stopped;
                    Require(sourceBytes.SequenceEqual(Image(moved.Source)) && targetBytes.SequenceEqual(Image(moved.Target)),
                        "blocked move rewrote inventory");
                }
                else
                {
                    if (Mass(kept) == 0) ++whole; else ++partial;
                    if (kind == 2) ++included;
                    if (kind == 3) ++excluded;
                    var temperature = moved.Parcel.Temperature(Material);
                    Require(double.IsFinite(temperature) && temperature > 0 && temperature <= PipeInventory.MaximumTemperature,
                        $"invalid parcel temperature {temperature:R}");
                }

                if (step % 17 == 0) replay = replay.Select(Restore).ToArray();
                var resumed = Move(replay);
                Require(Image(moved.Source).SequenceEqual(Image(resumed.Source)) &&
                        Image(moved.Target).SequenceEqual(Image(resumed.Target)) &&
                        Image(moved.Parcel).SequenceEqual(Image(resumed.Parcel)), "restart diverged");
                (pipes[a], pipes[b]) = (moved.Source, moved.Target);
                (replay[a], replay[b]) = (resumed.Source, resumed.Target);
            }
            catch (Exception ex)
            {
                throw new Exception($"Pipe seed {seed}, capacity {capacity}, step {step}, {a}->{b}, " +
                    $"kind {kind}, species {only}, request {request:R}", ex);
            }
        }
        Require(whole > 0 && partial > 0 && stopped > 0 && included > 0 && excluded > 0, "missing traffic type");
    }

    internal static void Run()
    {
        foreach (var capacity in new[] { 1f, 10f })
            foreach (var seed in new[] { 1, 37, 151, 479, 1021, 3457, 8108, 65535 })
                RunNetwork(seed, capacity);
        Console.WriteLine("PASS 8192 pipe operations with repeated restarts, exact per-species, germ and energy accounts");
    }
}
