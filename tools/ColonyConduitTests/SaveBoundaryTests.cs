using System;
using System.Buffers.Binary;
using System.IO;
using System.Linq;
using MixedAtmospheres.Oni;

// The surrounding game's reader owns the stream. A complete envelope must
// leave the following record intact, even when the input arrives in chunks.
internal static class SaveBoundaryTests
{
    private const int Build = 766861;
    private const int Model = ColonySaveEnvelope.CurrentMaterialModel;
    private static readonly byte[] Catalog = Enumerable.Range(0, 32).Select(i => (byte)i).ToArray();

    private sealed class Chunked : MemoryStream
    {
        private readonly int chunk;
        internal Chunked(byte[] bytes, int size) : base(bytes, false) => chunk = size;
        public override int Read(byte[] buffer, int offset, int count) =>
            base.Read(buffer, offset, Math.Min(chunk, count));
        public override int Read(Span<byte> buffer) => base.Read(buffer[..Math.Min(chunk, buffer.Length)]);
    }

    private static byte[] Native(int width, int height)
    {
        var bytes = new byte[29 + 36 * width * height];
        "SIMSAVE\0"u8.CopyTo(bytes);
        BinaryPrimitives.WriteInt32LittleEndian(bytes.AsSpan(8), 15);
        BinaryPrimitives.WriteInt32LittleEndian(bytes.AsSpan(12), width);
        BinaryPrimitives.WriteInt32LittleEndian(bytes.AsSpan(16), height);
        return bytes;
    }
    private static void Check(bool condition, string failure)
    {
        if (!condition) throw new Exception(failure);
    }
    private static void Refuse(Action action, string what)
    {
        try { action(); }
        catch (Exception e) when (e is InvalidDataException or EndOfStreamException or NotSupportedException) { return; }
        throw new Exception("Accepted invalid save " + what);
    }
    private static ColonySaveEnvelope Read(BinaryReader reader) =>
        ColonySaveEnvelope.ReadLengthPrefixed(reader, Build, Model, Catalog);

    internal static void Run()
    {
        // Non-square native payload, mixed data including the envelope marker.
        byte[] native = Native(3, 5), custom = "MACOLONY\0\u00ffSIMSAVE\0"u8.ToArray();
        var catalog = Catalog.ToArray();
        var first = ColonySaveEnvelope.Create(Build, Model, 0, catalog, native, custom);
        var last = ColonySaveEnvelope.Create(Build, Model, ulong.MaxValue, catalog, native, custom);
        Array.Fill(native, (byte)0); Array.Fill(custom, (byte)0); Array.Fill(catalog, (byte)0);
        var copy = first.CopyEncodedData();
        var parsed = ColonySaveEnvelope.Parse(copy, Build, Model, Catalog);
        Array.Fill(copy, (byte)0);
        Check(parsed.NativeData.SequenceEqual(Native(3, 5)) &&
              parsed.CustomData.SequenceEqual("MACOLONY\0\u00ffSIMSAVE\0"u8) &&
              parsed.MaterialCatalogHash.SequenceEqual(Catalog) &&
              first.CopyEncodedData().SequenceEqual(parsed.CopyEncodedData()), "mutable save aliases caller bytes");

        using var stream = new MemoryStream();
        using var writer = new BinaryWriter(stream);
        first.WriteLengthPrefixed(writer);
        var one = stream.ToArray();
        last.WriteLengthPrefixed(writer);
        writer.Write(0x13579BDF);
        foreach (var chunk in new[] { 1, 2, 3, 7, 31, 64, 4096 })
        {
            using var reader = new BinaryReader(new Chunked(stream.ToArray(), chunk));
            var a = Read(reader);
            Check(reader.BaseStream.Position == one.Length && a.CompletedFrame == 0 &&
                  a.CopyEncodedData().SequenceEqual(first.CopyEncodedData()), $"overread first record in {chunk} byte reads");
            var b = Read(reader);
            Check(b.CompletedFrame == ulong.MaxValue && b.CopyEncodedData().SequenceEqual(last.CopyEncodedData()) &&
                  reader.ReadInt32() == 0x13579BDF && reader.BaseStream.Position == stream.Length,
                  $"lost second record or following marker in {chunk} byte reads");
        }
        for (var cut = 0; cut < one.Length; ++cut)
        {
            using var reader = new BinaryReader(new MemoryStream(one, 0, cut, false));
            Refuse(() => Read(reader), "interrupted at byte " + cut);
        }
        foreach (var size in new[] { int.MinValue, -1, 0, 107, first.EncodedLength - 1, first.EncodedLength + 1,
                                     ColonySaveEnvelope.MaximumPayloadBytes + 1, int.MaxValue })
        {
            var bytes = stream.ToArray();
            BinaryPrimitives.WriteInt32LittleEndian(bytes, size);
            using var reader = new BinaryReader(new Chunked(bytes, 5));
            Refuse(() => Read(reader), "prefix " + size);
        }
        foreach (int field in new[] { 12, 16 })
            foreach (int size in new[] { int.MinValue, -1, 0, 2, 4, int.MaxValue })
            {
                var bytes = Native(3, 5);
                BinaryPrimitives.WriteInt32LittleEndian(bytes.AsSpan(field), size);
                Refuse(() => ColonySaveEnvelope.Create(Build, Model, 1, Catalog, bytes, one),
                    $"geometry at {field} = {size}");
            }
        Console.WriteLine($"PASS save framing at all {one.Length} cut points, 7 read chunk sizes, 8 invalid lengths, 12 bad dimensions and detached inputs");
    }
}
