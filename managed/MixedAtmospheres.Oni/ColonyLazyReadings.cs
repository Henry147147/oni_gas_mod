using System;
using System.Collections;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using System.Threading;
using MixedAtmospheres.Core;

namespace MixedAtmospheres.Oni
{
    // Completed owner readings kept as the compact native arrays they arrive
    // in (docs/colony-owner.md#presentation-cost). A cell's heavy reading and
    // presentation objects are built only when a reader asks for that cell, so
    // a completed frame costs one array copy instead of tens of thousands of
    // objects, which is what kept the garbage collector busy.
    //
    // A buffer belongs to the published frame that holds it. It is recycled
    // only after RecycleAfterPublications newer frames replaced it and at
    // least RecycleAfterSeconds have passed: readers hold a frame for at most
    // a Unity frame (the status display for its 0.2 s refresh), and a save
    // barrier can publish several frames inside one Unity frame, so the count
    // alone would not keep a buffer for a reader that took it earlier in that
    // frame. No reader can see a buffer rewritten under it. Each buffer
    // carries a lease number and a reader that finds it changed treats the
    // cell as absent and counts the event (StaleReads) instead of reading
    // another frame's values.
    internal sealed class ColonyReadingBuffer
    {
        internal OniNativeColony.Reading[] Readings = Array.Empty<OniNativeColony.Reading>();
        internal OniNativeColony.Constituent[] Parts = Array.Empty<OniNativeColony.Constituent>();
        internal int Count, PartCount;
        internal ulong Frame;
        internal long Lease;
        internal long ReleasedAt;      // Stopwatch ticks when replaced; 0 while published or being filled
        internal long ReleasedAfter;   // the pool's release count when this one was released
        internal bool Pooled;
        internal bool Sorted;
        // A 20-bit row index shares each slot with a 12-bit generation.
        // Zero is reserved for untouched slots. Clear once on wrap.
        private const int GenerationStep = 1 << 20;
        private int generation;
        private int[] cellIndices = Array.Empty<int>();
        internal bool DirectReady { get; private set; }
        internal int IndexBytes => cellIndices.Length * sizeof(int);
        internal void ResetIndex() { DirectReady = false; Index = null; }

        // Build a direct index while the pooled buffer is still private.
        // The 2^20-cell limit caps it at 4 MiB per buffer. A generation
        // tag rejects stale rows on reuse without clearing every frame.
        internal void PrepareIndex()
        {
            ResetIndex(); Sorted = true;
            if (Count == 0) return;
            var rows = Readings;
            var last = rows[Count - 1].PublicCell;
            var direct = Pooled && ColonyCompactReadings.Enabled && Count >= 256 && last < GenerationStep;
            if (direct)
            {
                if (cellIndices.Length <= last) cellIndices = new int[(last + 16384) & ~16383u];
                generation = unchecked(generation + GenerationStep);
                if (generation == 0)
                {
                    Array.Clear(cellIndices, 0, cellIndices.Length);
                    generation = GenerationStep;
                }
            }
            var stamp = generation;
            var indices = cellIndices;
            uint previous = 0;
            for (var i = 0; i < Count; ++i)
            {
                var cell = rows[i].PublicCell;
                if (cell > last || (i > 0 && cell <= previous)) { Sorted = false; return; }
                if (direct) indices[cell] = i | stamp;
                previous = cell;
            }
            DirectReady = direct;
        }
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal int DirectIndex(int cell)
        {
            var indices = cellIndices;
            if ((uint)cell >= (uint)indices.Length) return -1;
            var index = indices[cell] ^ generation;
            // Mismatched generations leave a high bit set, above Count.
            return (uint)index < (uint)Count ? index : -1;
        }
        internal ColonyCompactReadings.Cache? CompactCache;
        internal Dictionary<int, int>? Index; // otherwise, built once on first lookup
    }

    internal static class ColonyReadingPool
    {
        internal const double RecycleAfterSeconds = .5;
        internal const int RecycleAfterPublications = 3;
        // At speed 3 a frame is published about 15 times a second: about
        // eight buffers are in use or waiting; more are allocated unpooled.
        internal const int MaximumPooled = 16;
        private static long releases;
        // The compact texture slot table every pooled buffer's cache shares
        // (ColonyCompactReadings.Cache): a prime, about 10 MiB of numbers.
        internal const int SharedCompactSlots = 65521;
        private static ColonyCompactReadings.Cache.Slot[]? sharedSlots;
        private static readonly List<ColonyReadingBuffer> buffers = new List<ColonyReadingBuffer>();
        private static long leases;
        internal static long Allocated { get; private set; }
        internal static long StaleReads;

        // A buffer with room for the sizes; the caller fills it before Seal.
        internal static ColonyReadingBuffer Acquire(int readings, int parts)
        {
            var now = Stopwatch.GetTimestamp(); var age = (long)(RecycleAfterSeconds * Stopwatch.Frequency);
            ColonyReadingBuffer? chosen = null;
            lock (buffers)
            {
                bool Free(ColonyReadingBuffer b) => b.ReleasedAt != 0 && now - b.ReleasedAt >= age && releases - b.ReleasedAfter >= RecycleAfterPublications;
                foreach (var b in buffers)
                    if (Free(b) && b.Readings.Length >= readings && b.Parts.Length >= parts) { chosen = b; break; }
                if (chosen == null)
                {
                    // Reuse the oldest free buffer's slot for a larger one rather than growing the pool.
                    foreach (var b in buffers) if (Free(b)) { chosen = b; break; }
                    if (chosen != null) { chosen.Readings = new OniNativeColony.Reading[readings + readings / 4 + 16]; chosen.Parts = new OniNativeColony.Constituent[parts + parts / 4 + 16]; ++Allocated; }
                }
                if (chosen == null)
                {
                    chosen = new ColonyReadingBuffer
                    {
                        Readings = new OniNativeColony.Reading[readings + readings / 4 + 16], Parts = new OniNativeColony.Constituent[parts + parts / 4 + 16],
                        Pooled = buffers.Count < MaximumPooled
                    };
                    ++Allocated;
                    if (chosen.Pooled) buffers.Add(chosen);
                }
                if(ColonyCompactReadings.Enabled && chosen.Pooled && chosen.CompactCache==null)
                    chosen.CompactCache=new ColonyCompactReadings.Cache(sharedSlots??=new ColonyCompactReadings.Cache.Slot[SharedCompactSlots]);
                chosen.ReleasedAt = 0; chosen.Lease = ++leases; chosen.CompactCache?.Activate(chosen.Lease); chosen.ResetIndex(); chosen.Count = chosen.PartCount = 0;
            }
            return chosen;
        }

        // The buffer is not published (or has been replaced): it may be reused
        // once newer frames replaced it and the grace period passed.
        internal static void Release(ColonyReadingBuffer? buffer)
        {
            if (buffer == null) return;
            lock (buffers) { buffer.ReleasedAt = Stopwatch.GetTimestamp(); buffer.ReleasedAfter = ++releases; }
        }
        internal static int Pooled { get { lock (buffers) return buffers.Count; } }

        // Live compact slots: the shared table, once a pooled cache uses it.
        internal static long CompactSlots { get { lock(buffers)return sharedSlots?.Length??0; } }
        internal static void RetireCompactModels() {lock(buffers)foreach(var buffer in buffers)buffer.CompactCache?.RetireModel();}
        internal static void Reset() { lock (buffers) {foreach(var buffer in buffers)buffer.CompactCache?.RetireModel();buffers.Clear();sharedSlots=null;} ColonyTextureBands.Reset(); }
    }

    // The readings of one completed frame, built on demand per cell.
    internal sealed class ColonyLazyReadings : ILazyReadings
    {
        private readonly ColonyReadingBuffer buffer;
        private readonly long lease;
        private readonly ColonyPresentation.Table table;
        private readonly long revision;
        private readonly Action<int, string> rejected;
        internal ColonyLazyReadings(ColonyReadingBuffer buffer, ColonyPresentation.Table table, long revision, Action<int, string> rejected)
        { this.buffer = buffer; lease = buffer.Lease; this.table = table; this.revision = revision; this.rejected = rejected; Count = buffer.Count; }

        public int Count { get; }
        public IReadOnlyDictionary<int, MixturePresentation> Describe(MixturePresentationModel model) => new ColonyLazyPresentations(this, model);
        internal bool Current => Volatile.Read(ref buffer.Lease) == lease;

        private static int Bisect(OniNativeColony.Reading[] readings, int count, uint cell)
        {
            int low = 0, high = count;
            while (low < high)
            {
                var mid = (low + high) >> 1;
                if (readings[mid].PublicCell < cell) low = mid + 1; else high = mid;
            }
            return low < count && readings[low].PublicCell == cell ? low : -1;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private int IndexOf(int cell)
        {
            if (buffer.DirectReady)
            {
                var indexOfCell = buffer.DirectIndex(cell);
                return Current ? indexOfCell : -1;
            }
            return buffer.Sorted ? Bisect(buffer.Readings, buffer.Count, (uint)cell) : UnsortedIndex(cell);
        }

        private int UnsortedIndex(int cell)
        {
            var index = buffer.Index;
            if (index == null)
            {
                var readings = buffer.Readings;
                index = new Dictionary<int, int>(buffer.Count);
                for (var i = 0; i < buffer.Count; ++i) index[(int)readings[i].PublicCell] = i;
                buffer.Index = index;
            }
            return index.TryGetValue(cell, out var found) ? found : -1;
        }

        public bool TryGetValue(int key, out MixtureThermodynamicReading value) => TryCreate(key, out value, out _);

        // exists: the frame holds a reading for the cell (false: the cell is absent, not rejected).
        internal bool TryCreate(int key, out MixtureThermodynamicReading value, out bool exists)
        {
            value = null!; exists = false;
            if (!Current) { Interlocked.Increment(ref ColonyReadingPool.StaleReads); return false; }
            var i = IndexOf(key);
            if (i < 0) return false;
            exists = true;
            try { value = ColonyPresentation.Create(table, buffer.Readings[i], revision); }
            catch (ArgumentException error) { rejected(key, error.Message); return false; }
            // The buffer was recycled while this reading was built.
            if (!Current) { Interlocked.Increment(ref ColonyReadingPool.StaleReads); value = null!; return false; }
            return true;
        }
        internal bool PrepareTextureScalars(int width,int x0,int y0,int x1,int y1,out int count)
        {count=0;return Current&&ColonyCompactReadings.Prepare(buffer,lease,width,x0,y0,x1,y1,table.Ids.Length,out count)&&Current;}
        internal bool TrySampleTexture(int key,MixturePresentationModel model,double x,double y,out MixtureTextureScalars value)
        {
            value=default;if(!Current)return false;
            var i=IndexOf(key);if(i<0 || buffer.Readings[i].Constituents>Math.Min(table.Ids.Length,ColonyCompactReadings.MaximumCompactConstituents))return false;
            var constructorRejected=false;
            try{value=ColonyCompactReadings.SampleCached(buffer,table,i,lease,revision,model,x,y,out constructorRejected);}
            catch(ArgumentException) when(constructorRejected){return false;} // existing full path owns rejection/cache diagnostics
            if(!Current){value=default;return false;}return true;
        }
        public bool ContainsKey(int key) => Current && IndexOf(key) >= 0;
        public MixtureThermodynamicReading this[int key] => TryGetValue(key, out var value) ? value : throw new KeyNotFoundException();
        public IEnumerable<int> Keys { get { for (var i = 0; i < Count; ++i) yield return (int)buffer.Readings[i].PublicCell; } }
        public IEnumerable<MixtureThermodynamicReading> Values { get { foreach (var pair in this) yield return pair.Value; } }
        public IEnumerator<KeyValuePair<int, MixtureThermodynamicReading>> GetEnumerator()
        {
            for (var i = 0; i < Count; ++i)
            {
                var cell = (int)buffer.Readings[i].PublicCell;
                if (TryGetValue(cell, out var reading)) yield return new KeyValuePair<int, MixtureThermodynamicReading>(cell, reading);
            }
        }
        IEnumerator IEnumerable.GetEnumerator() => GetEnumerator();
    }

    // Presentations of those readings, described on first use and kept for the
    // frame (readers ask for the same visible cells every Unity frame).
    internal sealed class ColonyLazyPresentations : IReadOnlyDictionary<int, MixturePresentation>, ICompactTextureSource
    {
        private readonly ColonyLazyReadings readings;
        private readonly MixturePresentationModel model;
        private readonly ConcurrentDictionary<int, MixturePresentation?> cache = new ConcurrentDictionary<int, MixturePresentation?>();
        internal ColonyLazyPresentations(ColonyLazyReadings readings, MixturePresentationModel model) { this.readings = readings; this.model = model; }

        public bool PrepareTextureScalars(int width,int x0,int y0,int x1,int y1,out int count)=>readings.PrepareTextureScalars(width,x0,y0,x1,y1,out count);
        public bool TrySampleTexture(int key,double x,double y,out MixtureTextureScalars value)=>readings.TrySampleTexture(key,model,x,y,out value);
        public int Count => readings.Count;
        public bool TryGetValue(int key, out MixturePresentation value)
        {
            if (cache.TryGetValue(key, out var hit)) { value = hit!; return hit != null; }
            if (!readings.TryCreate(key, out var reading, out var exists)) { if (exists && readings.Current) cache[key] = null; value = null!; return false; }
            ColonyFrameLog.CountCell();
            var described = model.Describe(reading);
            if (readings.Current) cache[key] = described;
            value = described; return true;
        }
        public bool ContainsKey(int key) => TryGetValue(key, out _);
        public MixturePresentation this[int key] => TryGetValue(key, out var value) ? value : throw new KeyNotFoundException();
        public IEnumerable<int> Keys => readings.Keys;
        public IEnumerable<MixturePresentation> Values { get { foreach (var pair in this) yield return pair.Value; } }
        public IEnumerator<KeyValuePair<int, MixturePresentation>> GetEnumerator()
        {
            foreach (var cell in readings.Keys)
                if (TryGetValue(cell, out var value)) yield return new KeyValuePair<int, MixturePresentation>(cell, value);
        }
        IEnumerator IEnumerable.GetEnumerator() => GetEnumerator();
    }
}
