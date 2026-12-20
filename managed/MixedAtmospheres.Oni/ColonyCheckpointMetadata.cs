using System;
using System.Buffers.Binary;
using System.IO;

namespace MixedAtmospheres.Oni
{
    // The physical profile a restored owner actually runs: its MACCLS01
    // version and, for game kernels (20-27), the saved gas heat mixing, liquid
    // law and solver caps. Read from the owner image itself, never from
    // generic config flags.
    internal readonly struct ColonyPhysicalProfile : IEquatable<ColonyPhysicalProfile>
    {
        internal readonly uint OwnerVersion, PhysicalVersion, LiquidLaw, PressureIterationCap, HeatIterationCap;
        internal readonly double GasHeatMixing;
        internal ColonyPhysicalProfile(uint owner, uint physical, uint law, uint pressure, uint heat, double mixing = 0)
        { OwnerVersion=owner;PhysicalVersion=physical;LiquidLaw=law;PressureIterationCap=pressure;HeatIterationCap=heat;GasHeatMixing=mixing; }
        public bool Equals(ColonyPhysicalProfile other) => OwnerVersion==other.OwnerVersion && PhysicalVersion==other.PhysicalVersion &&
            LiquidLaw==other.LiquidLaw && PressureIterationCap==other.PressureIterationCap && HeatIterationCap==other.HeatIterationCap &&
            BitConverter.DoubleToInt64Bits(GasHeatMixing)==BitConverter.DoubleToInt64Bits(other.GasHeatMixing);
        public override bool Equals(object? other) => other is ColonyPhysicalProfile value && Equals(value);
        public override int GetHashCode() => HashCode.Combine(OwnerVersion,PhysicalVersion,LiquidLaw,PressureIterationCap,HeatIterationCap,GasHeatMixing);
    }

    // Read the durable counter, never a potentially older publication status.
    // This is the existing owner framing (MACOLN01, native/src/oni_colony.cpp).
    internal static class ColonyCheckpointMetadata
    {
        private static readonly byte[] OwnerMagic={77,65,67,79,76,78,48,49}, PhysicalMagic={77,65,67,67,76,83,48,49};
        private const int ConfigBytes=56, TransferBytes=48, HeatBytes=24, TerrainBytes=8, FreezeBytes=16, DigestBytes=64;
        private const int GermClockBytes=18, GermEditBytes=16, GermAccountBytes=8+6*16;
        // Removed custom game element hashes; these are refusal markers only.
        internal static void RefuseRemovedNitrogen(ReadOnlySpan<byte> image)
        {
            LedgerOffset(image, out _, out var count, out var table);
            for (var k = 0U; k < count; ++k)
            {
                var hash = BinaryPrimitives.ReadInt32LittleEndian(image.Slice(table + (int)k * 168 + 8, 4));
                if (hash == -1109340048 || hash == 1078696428 || hash == 418600943)
                    throw new NotSupportedException("This save contains removed nitrogen content. Start a new colony with this R&D build.");
            }
        }

        // The saved 168-byte material records (OniNativeColony.Material), in
        // the order the owner received them (ColonyCatalogueDifference).
        internal static ReadOnlySpan<byte> MaterialTable(ReadOnlySpan<byte> image, out int count)
        {
            LedgerOffset(image, out _, out var materials, out var table);
            if (materials > (uint)((image.Length - table) / 168)) throw new InvalidDataException("Truncated colony material table.");
            count = (int)materials;
            return image.Slice(table, count * 168);
        }

        internal static void RefuseUnboundedPressure(ReadOnlySpan<byte> image)
        {
            var version=Profile(image).PhysicalVersion;
            if(version>=20 && version<=23)
                throw new NotSupportedException("This R&D save uses the earlier pressure update, which can cause large temperature swings while digging. " +
                    "Start a new colony to use the corrected pressure update.");
        }

        internal static void RefuseExperimentalActivity(ReadOnlySpan<byte> image)
        {
            var profile = Profile(image);
            if((profile.PhysicalVersion==28 || profile.PhysicalVersion==30 || profile.PhysicalVersion==31 || profile.PhysicalVersion==32) && profile.OwnerVersion!=14 && profile.OwnerVersion!=15)
                throw new NotSupportedException("This save uses experimental region activity tiers. " +
                    "It lacks the integrated owner frame and lifecycle records required by this build.");
        }

        internal static ulong CompletedFrames(ReadOnlySpan<byte> image)
        {
            var at=CountersOffset(image,out _);
            Skip(image,ref at,8);
            return BinaryPrimitives.ReadUInt64LittleEndian(image.Slice(at-8,8));
        }

        // Walks the complete owner framing to its physical image. Versions 20
        // (linear law 0, caps 200/200), 21–27 (saved law and caps at the
        // same offsets; 22/23/24 imply profile families 4/5/6, 25 is
        // profile 6 with boil-only phase change, 26/27 are profiles 7/8 with
        // either phase rule, 28/30/31/32 are profiles 9/10/11/12) report the game kernel;
        // older physical versions report zero law/caps.
        internal static uint OwnerVersion(ReadOnlySpan<byte> image) { CountersOffset(image,out var version); return version; }
        internal static uint CallbackRequestCount(ReadOnlySpan<byte> image)
        {
            LedgerOffset(image,out _,out _,out _);
            return BinaryPrimitives.ReadUInt32LittleEndian(image.Slice(8,4))==13 ?
                BinaryPrimitives.ReadUInt32LittleEndian(image.Slice(16,4)) : 0;
        }
        // Wrapper 13 stores the callback ordinal in each answered transfer.
        // Anonymous transfers can occur anywhere in the same queue.
        internal static uint[] CallbackElements(ReadOnlySpan<byte> image)
        {
            var elements = new uint[CallbackRequestCount(image)];
            if (elements.Length == 0) return elements;
            var at = CountersOffset(image, out _);
            Skip(image, ref at, 7 * 8 + 7 * 8);
            var count = U32(image, ref at);
            var next = 0;
            for (var i = 0U; i < count; ++i)
            {
                var start = at;
                Skip(image, ref at, TransferBytes);
                var callback = BinaryPrimitives.ReadInt32LittleEndian(image.Slice(start + 16, 4));
                if (callback == -1) continue;
                if (callback != next || next >= elements.Length)
                    throw new InvalidDataException("Invalid colony callback ordinal in the transfer queue.");
                elements[next++] = BinaryPrimitives.ReadUInt32LittleEndian(image.Slice(start + 4, 4));
            }
            if (next != elements.Length) throw new InvalidDataException("Missing colony callback transfer.");
            return elements;
        }
        // The embedded MACCLS01 physical image.
        internal static ReadOnlySpan<byte> PhysicalImage(ReadOnlySpan<byte> image) => image.Slice(PhysicalOffset(image,out _,out var length),length);

        internal static ColonyPhysicalProfile Profile(ReadOnlySpan<byte> image)
        {
            var at=PhysicalOffset(image,out var version,out var length);
            var body=image.Slice(at,length);
            var p=8;var physicalVersion=U32(body,ref p);
            // Versions 30, 31 and 32 (profiles 10, 11 and 12) keep version 28's layout.
            var activity=physicalVersion==28 || physicalVersion==30 || physicalVersion==31 || physicalVersion==32;
            if(physicalVersion<20 || physicalVersion>28 && !activity || activity && version<14) return new ColonyPhysicalProfile(version,physicalVersion,0,0,0);
            var model=U32(body,ref p);Skip(body,ref p,model);
            // time, revision, width/height, spacing/depth, timestep, gravity,
            // conduction, trace threshold, stiffness, flow parts, tolerance;
            // then heat mixing; then sharpening, interface detail, phase relaxation.
            Skip(body,ref p,8+8+4+4+8+8+8+8+1+8+8+4+8);
            var mixingAt=p;Skip(body,ref p,8);
            var mixing=BitConverter.Int64BitsToDouble(BinaryPrimitives.ReadInt64LittleEndian(body.Slice(mixingAt,8)));
            Skip(body,ref p,1+8+8);
            if(physicalVersion==20) return new ColonyPhysicalProfile(version,20,0,200,200,mixing);
            var law=U32(body,ref p);var pressure=U32(body,ref p);var heat=U32(body,ref p);
            return new ColonyPhysicalProfile(version,physicalVersion,law,pressure,heat,mixing);
        }

        private static int PhysicalOffset(ReadOnlySpan<byte> image,out uint version,out int length)
        {
            var at=CountersOffset(image,out version);
            Skip(image,ref at,7*8+7*8);
            foreach(var size in new[]{TransferBytes,HeatBytes,TerrainBytes,FreezeBytes})
            {var count=U32(image,ref at);Skip(image,ref at,(long)count*size);}
            if(version>=8)
            {
                Skip(image,ref at,8);
                var jobs=U32(image,ref at);
                for(var k=0U;k<jobs;++k)
                {
                    Skip(image,ref at,12);var passives=U32(image,ref at);Skip(image,ref at,(long)passives*16);
                    if(version>=9){var wire=U32(image,ref at);Skip(image,ref at,wire);}
                }
            }
            if(version>=10)
            {
                // World germs: mode, frames, clocks, queued edits, accounts, audit error.
                Skip(image,ref at,4+8);
                var clocks=U32(image,ref at);Skip(image,ref at,(long)clocks*GermClockBytes);
                var edits=U32(image,ref at);Skip(image,ref at,(long)edits*GermEditBytes);
                var accounts=U32(image,ref at);Skip(image,ref at,(long)accounts*GermAccountBytes);
                Skip(image,ref at,8);
            }
            if(version>=11)
            {
                var held=U32(image,ref at);var heldAt=at;Skip(image,ref at,held);
                if(held<12 || held>16*1024*1024 || !image.Slice(heldAt,8).SequenceEqual(new byte[]{77,65,80,82,69,67,48,49}))
                    throw new InvalidDataException("Invalid owner precision inventory framing.");
            }
            if(version==15)
            {
                var stride=U32(image,ref at);
                if(stride!=4 && stride!=8 && stride!=16)throw new InvalidDataException("Invalid fluid update interval.");
            }
            if(version>=14)
            {
                Skip(image,ref at,16); // committed and accepted activity sequence
                _=Boolean(image,ref at);if(Boolean(image,ref at))_=Boolean(image,ref at);
                var elapsed=U32(image,ref at);Skip(image,ref at,(long)elapsed*8);
                var packets=U32(image,ref at);
                if(packets>1024)throw new InvalidDataException("Invalid pending activity frame count.");
                for(var k=0U;k<packets;++k)SkipActivityPacket(image,ref at);
                if(Boolean(image,ref at))SkipActivityPacket(image,ref at);
                var touches=U32(image,ref at);Skip(image,ref at,(long)touches*4);
            }
            var lengthAt=at;Skip(image,ref at,8);
            var physical=BinaryPrimitives.ReadUInt64LittleEndian(image.Slice(lengthAt,8));
            if(physical<20 || physical!=(ulong)(image.Length-at-DigestBytes))
                throw new InvalidDataException("Colony checkpoint physical image length differs.");
            length=(int)physical;
            if(!image.Slice(at,8).SequenceEqual(PhysicalMagic)) throw new InvalidDataException("Missing physical checkpoint signature.");
            return at;
        }

        private static int LedgerOffset(ReadOnlySpan<byte> image,out uint version,out uint materials,out int materialTable)
        {
            if (image.Length < 12 || !image.Slice(0,8).SequenceEqual(OwnerMagic))
                throw new InvalidDataException("Missing colony checkpoint framing.");
            version=BinaryPrimitives.ReadUInt32LittleEndian(image.Slice(8,4));
            var at=12;
            // Wrapper13 encloses a supported base wrapper whose queue keeps
            // callback-owned requests: base version, request count, then the
            // base layout unchanged. Metadata reports the base framing.
            if(version==13)
            {
                if(image.Length<20) throw new InvalidDataException("Truncated colony checkpoint framing.");
                version=BinaryPrimitives.ReadUInt32LittleEndian(image.Slice(12,4));
                var requests=BinaryPrimitives.ReadUInt32LittleEndian(image.Slice(16,4));
                if(version<8 || version>15 || version==13 || requests==0 || requests>1u<<20) throw new InvalidDataException("Invalid callback-owned request framing.");
                at=20;
            }
            // Wrapper12 selects the conservative owner boundary law and keeps
            // wrapper11's complete framing, including its precision block.
            else if(version<6 || version>15) throw new InvalidDataException("Unsupported colony checkpoint metadata version.");
            var configAt=at;
            Skip(image,ref at,ConfigBytes);
            // A sampled owner starts directly with MAOniColonyConfig. Only
            // the callback wrapper has a base version and request count first.
            if(version==15 && (U32(image,ref configAt)!=ConfigBytes || U32(image,ref configAt)!=1))
                throw new InvalidDataException("Invalid sampled colony configuration header.");
            materials=U32(image,ref at);materialTable=at;
            Skip(image,ref at,(long)materials*168);
            var cells=U32(image,ref at);Skip(image,ref at,cells);
            var blocking=U32(image,ref at);Skip(image,ref at,blocking);
            var reservoir=U32(image,ref at);Skip(image,ref at,(long)reservoir*32);
            return at;
        }
        private static int CountersOffset(ReadOnlySpan<byte> image,out uint version)
        {
            var at=LedgerOffset(image,out version,out var materials,out _);
            // Native long-double accounts are encoded as two binary64 terms.
            Skip(image,ref at,(version>=7?6L*materials+8:5L*materials+5)*16);
            if(version>=7) Skip(image,ref at,16); // trace counters
            return at;
        }
        // Actual admitted material, independent of unrelated source emissions.
        // Both binary64 terms retain the native canonical long-double account.
        internal static (double High,double Low) InjectedMass(ReadOnlySpan<byte> image,int elementHash)
        {
            var ledger=LedgerOffset(image,out _,out var materials,out var table);
            for(var k=0U;k<materials;++k)
                if(BinaryPrimitives.ReadInt32LittleEndian(image.Slice(checked(table+(int)k*168+8),4))==elementHash)
                {
                    // The runtime catalogue sorts by native index; saved input
                    // records retain their caller order.
                    var native=BinaryPrimitives.ReadUInt32LittleEndian(image.Slice(checked(table+(int)k*168+12),4));var ordinal=0U;
                    for(var j=0U;j<materials;++j)
                        if(BinaryPrimitives.ReadUInt32LittleEndian(image.Slice(checked(table+(int)j*168+12),4))<native)++ordinal;
                    var at=ledger;Skip(image,ref at,((long)materials+ordinal)*16);var value=at;Skip(image,ref at,16);
                    return (BitConverter.Int64BitsToDouble(BinaryPrimitives.ReadInt64LittleEndian(image.Slice(value,8))),
                        BitConverter.Int64BitsToDouble(BinaryPrimitives.ReadInt64LittleEndian(image.Slice(value+8,8))));
                }
            throw new InvalidDataException("The injected material is absent from the colony catalogue.");
        }
        private static uint U32(ReadOnlySpan<byte> image,ref int at)
        {var offset=at;Skip(image,ref at,4);return BinaryPrimitives.ReadUInt32LittleEndian(image.Slice(offset,4));}
        private static bool Boolean(ReadOnlySpan<byte> image,ref int at)
        {var offset=at;Skip(image,ref at,1);if(image[offset]>1)throw new InvalidDataException("Invalid activity policy flag.");return image[offset]!=0;}
        private static void SkipActivityPacket(ReadOnlySpan<byte> image,ref int at)
        {
            Skip(image,ref at,16);var actors=U32(image,ref at);Skip(image,ref at,(long)actors*4);
            var touches=U32(image,ref at);Skip(image,ref at,(long)touches*4);Skip(image,ref at,5*8);
        }
        private static void Skip(ReadOnlySpan<byte> image,ref int at,long bytes)
        {
            if(bytes<0 || bytes>image.Length-at) throw new InvalidDataException("Truncated colony checkpoint metadata.");
            at+=checked((int)bytes);
        }
    }
}
