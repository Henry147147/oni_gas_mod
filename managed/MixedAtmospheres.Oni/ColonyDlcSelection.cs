using System;
using System.IO;
using System.Linq;

namespace MixedAtmospheres.Oni
{
    internal static class ColonyDlcSelection
    {
        // Keep this bit order with tools/oni_dlc.py. Empty is ONI's vanilla ID.
        internal static readonly string[] Ids = { "EXPANSION1_ID", "DLC2_ID", "DLC3_ID", "DLC4_ID", "DLC5_ID" };
        internal static int Mask(string[] identities)
        {
            if (identities == null || identities.Any(id => id == null) || identities.Distinct(StringComparer.Ordinal).Count() != identities.Length)
                throw new InvalidDataException("Missing or repeated active DLC identities.");
            var mask = 0;
            foreach (var id in identities)
            {
                // Cosmetics can be present in the runtime and save independently
                // of the five gameplay bits. Unknown identities still fail verification.
                if (id.Length == 0 || id == "COSMETIC1_ID" || id == "COSMETIC2_ID") continue;
                var bit = Array.IndexOf(Ids, id);
                if (bit < 0) throw new InvalidDataException("Unknown active DLC identity: " + id);
                mask |= 1 << bit;
            }
            return mask;
        }
    }
}
