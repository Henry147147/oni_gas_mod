using System;
using System.Collections.Generic;

namespace MixedAtmospheres.Oni
{
    // The arithmetic of an owner-aware gas intake for another mod's component
    // (OtherModCompat.Rephysicalized.cs): how much a cell's constituent may
    // give, how much room is left while requests are in flight, and what the
    // owner's receipts settle. Pure, so tools/DistributionTests controls it.
    internal sealed class IntakeLedger
    {
        // Requested and not yet answered by a consumed-mass receipt (kg).
        internal float InFlight { get; private set; }
        internal int Pending => pending.Count;
        internal double Requested, Credited, Returned;
        internal int Expired;
        private readonly LinkedList<Reservation> pending = new LinkedList<Reservation>();

        // The game pools its callback data. Keep the queue node with that
        // data until the receipt arrives, even if we free the room earlier.
        internal class Reservation
        {
            internal readonly LinkedListNode<Reservation> Node;
            internal double SentAt;
            internal float Amount;

            internal Reservation() => Node = new LinkedListNode<Reservation>(this);
        }

        // Room in the component's storage: its capacity less what it holds
        // and what is on its way.
        internal static float Room(float capacity, float stored, float inFlight) => Math.Max(0f, capacity - stored - Math.Max(0f, inFlight));

        // A constituent's mass as a binary32 that never exceeds it.
        internal static float RoundDown(double mass)
        {
            if (!(mass > 0)) return 0f;
            var value = (float)mass;
            if (value > mass) value = BitConverter.Int32BitsToSingle(BitConverter.SingleToInt32Bits(value) - 1);
            return value > 0 ? value : 0f;
        }

        // What one constituent may give: the rest of this tick's rate, the
        // constituent (rounded down) and the room, whichever is least.
        internal static float Take(double constituent, float remaining, float room)
        {
            var take = Math.Min(remaining, Math.Min(RoundDown(constituent), room));
            return take > 0 ? take : 0f;
        }

        internal void Request(Reservation request, float amount, double now)
        {
            pending.AddLast(request.Node);
            request.SentAt = now;
            request.Amount = amount;
            InFlight += amount;
            Requested += amount;
        }

        private void Release(Reservation request)
        {
            pending.Remove(request.Node);
            InFlight = Pending == 0 ? 0f : Math.Max(0f, InFlight - request.Amount);
        }

        // A late receipt still carries gas. Once its room was released,
        // return that gas to the cell without touching a newer request.
        internal bool Settle(Reservation request, float got, bool canStore)
        {
            var reserved = request.Node.List == pending;
            if (reserved) Release(request);
            var credit = reserved && canStore;
            if (got > 0) { if (credit) Credited += got; else Returned += got; }
            return credit;
        }

        // Requests are sent in simulation time order. A steady stream of
        // new requests must not extend the life of a lost one.
        internal bool Expire(double now, double after)
        {
            var expired = false;
            while (pending.First is { } first && now - first.Value.SentAt >= after)
            {
                Release(first.Value);
                ++Expired;
                expired = true;
            }
            return expired;
        }
    }
}
