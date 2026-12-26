using System;

namespace MixedAtmospheres.Oni
{
    internal static class PipeContactWork
    {
        // ONI tests the clamped contact work before it rounds the carrier
        // endpoint difference into the message. Near this cutoff the two
        // values can differ, even on whether the wire energy is zero.
        internal static float BodyMessageKilojoules(float clampedWork, float carrierBefore, float carrierAfter, float carrierCapacity)
        {
            if (Math.Abs(clampedWork) <= 1e-6f) return 0f;
            return (carrierBefore - carrierAfter) * carrierCapacity;
        }

        // Two binary32 factors need at most 48 bits. Both terms of
        // 1000 = 1024 - 24 fit exactly in binary64 (24 = 3 * 8 adds at
        // most two bits). The difference can need a second word.
        private static PipeAmount Energy(float capacity,float temperature)
        {
            var product=(double)capacity*temperature;
            return new PipeAmount(product*1024).Minus(new PipeAmount(product*24));
        }
        // A native binary32 kilojoule quantity in exact joules.
        internal static PipeAmount Kilojoules(float kilojoules)
        {
            if(float.IsNaN(kilojoules)||float.IsInfinity(kilojoules))throw new ArgumentOutOfRangeException(nameof(kilojoules));
            // One binary32 factor times 125 * 8 needs at most 31 bits.
            return new PipeAmount((double)kilojoules*1000);
        }
        internal static bool CanTransfer(PipeAmount toBody, PipeAmount limit)
        {
            var sign = toBody.Sign;
            return sign == 0 || (sign == limit.Sign && toBody.Minus(limit).Sign != sign);
        }

        // The thermal carrier has only the displayed element's specific heat.
        // Compute the mass that gives that carrier the mixture's capacity.
        internal static float ThermalMass(PipeAmount limit, float fluid, float body, float specificHeat)
        {
            var delta = (double)fluid - body;
            if (delta == 0 || limit.Sign != Math.Sign(delta)) return 0;
            return (float)(limit.Value / (delta * 1000 * specificHeat));
        }
        // The conduction panel rounds its *body* temperature first. One
        // temperature step on the metal can cost more than a trace packet's
        // entire sensible heat. Limit the message itself so both participants
        // see the same work, rounded toward zero if the bound falls between floats.
        internal static float PanelKilojoules(float requested, PipeAmount limitJoules)
        {
            var sign = limitJoules.Sign;
            if (requested == 0 || Math.Sign(requested) != sign) return 0;
            if (Kilojoules(requested).Minus(limitJoules).Sign != sign) return requested;
            var limited = (float)(limitJoules.Value / 1000);
            if (Kilojoules(limited).Minus(limitJoules).Sign == sign)
                limited = BitConverter.Int32BitsToSingle(BitConverter.SingleToInt32Bits(limited) - 1);
            return limited;
        }
        internal static PipeAmount IntoFluid(float bodyCapacityKilojoules,float bodyBefore,float bodyAfter)
        {
            if(!(bodyCapacityKilojoules>0)||float.IsInfinity(bodyCapacityKilojoules)||
                !(bodyBefore>0)||float.IsInfinity(bodyBefore)||!(bodyAfter>0)||float.IsInfinity(bodyAfter))
                throw new ArgumentOutOfRangeException("Invalid registered body contact state.");
            // A step of at most a quarter of the smaller endpoint needs at
            // most 22 significant bits in that endpoint's binary32 spacing.
            // The capacity uses up to 24 more and 1000 = 125 * 8 adds seven.
            // The product therefore fits exactly in binary64 (53 bits).
            var delta=(double)bodyBefore-bodyAfter;
            if(Math.Abs(delta)<=.25*Math.Min(bodyBefore,bodyAfter))
                return new PipeAmount(delta*bodyCapacityKilojoules*1000);
            return Energy(bodyCapacityKilojoules,bodyBefore).Minus(Energy(bodyCapacityKilojoules,bodyAfter));
        }
    }
}
