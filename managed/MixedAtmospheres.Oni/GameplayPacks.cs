using System.Linq;

namespace MixedAtmospheres.Oni
{
    // ONI identifies cosmetic content. ModAdmission checks the remaining
    // active IDs before the owner can start or restore a colony.
    internal static class GameplayPacks
    {
        internal static bool IsCosmetic(string id) =>
            DlcManager.CONTENT_ONLY_DLC_IDS.Contains(id) || (DlcManager.DLC_PACKS.TryGetValue(id, out var info) && info.isCosmetic);

        internal static string[] ActiveUnsupported() => ModAdmission.UnsupportedPacks(DlcManager.GetActiveDLCIds(), IsCosmetic);

        internal static void NoticeAtMainMenu()
        {
            var packs = ActiveUnsupported();
            if (packs.Length == 0) return;
            if (ColonyRuntimeValidation.Settings != null) UnityEngine.Debug.LogWarning("[Mixed Atmospheres] " + ModAdmission.PacksMenuNotice(packs));
            else MenuNotices.Post("Mixed Atmospheres inactive", ModAdmission.PacksMenuNotice(packs));
        }
    }
}
