using System;
using System.Collections.Generic;
using UnityEngine;

namespace MixedAtmospheres.Oni
{
    // One decision per native load. A dialog left over from an earlier
    // session can only change its own request. Never retain a native frame
    // across the dialog or start a simulation inside a UI callback.
    internal sealed class ColonyImportPrompt
    {
        private bool offered;
        internal bool Accepted { get; private set; }
        internal ConfirmDialogScreen? Dialog { get; private set; }

        internal void Offer()
        {
            if (offered || !ColonyOwner.Available || ColonyOwner.Active || SaveLoader.Instance == null ||
                !SaveLoader.Instance.loadedFromSave || Game.Instance == null || !Game.Instance.GameStarted() ||
                GameScreenManager.Instance == null || ScreenPrefabs.Instance == null) return;
            offered = true;
            try
            {
                var packs = GameplayPacks.ActiveUnsupported();
                if (packs.Length != 0)
                {
                    ColonyNotices.Show("Mixed Atmospheres inactive", ModAdmission.PacksColonyNotice(packs));
                    return;
                }
                Dialog = (ConfirmDialogScreen)GameScreenManager.Instance.StartScreen(
                    ScreenPrefabs.Instance.ConfirmDialogScreen.gameObject, GameScreenManager.Instance.ssOverlayCanvas.gameObject);
                Dialog.PopupConfirmDialog(
                    "Enable Mixed Atmospheres for this colony? Gases and liquids will start mixing in the world and in pipes. " +
                    "Resume the game to start. Check your duplicants' air and liquid locks.\n\n" +
                    "Future saves, including autosaves, will need the mod. Keep the original by saving under a new name.",
                    () => Accepted = true, () => Accepted = false,
                    title_text: "MIXED ATMOSPHERES", confirm_text: "Enable", cancel_text: "Keep ONI physics");
                Debug.Log("[Mixed Atmospheres] Offered to import the loaded ONI colony.");
            }
            catch (Exception error)
            {
                Debug.LogWarning("[Mixed Atmospheres] Could not offer colony import. ONI keeps its fluids. " + error.Message);
            }
        }
    }

    // What the player is told (docs/colony-owner.md#activation-and-data-flow):
    // one dialog per distinct problem and session, beside the log line.
    // Validation scenes only log; their reports carry the detail.
    internal static class ColonyNotices
    {
        private static readonly HashSet<string> shown = new HashSet<string>();
        internal static int Shown { get; private set; }
        internal static void Reset() { shown.Clear(); }
        internal static void Show(string title, string message)
        {
            Debug.LogWarning("[Mixed Atmospheres] " + title + ": " + message);
            if (ColonyRuntimeValidation.Settings != null || !shown.Add(title + "\n" + message)) return;
            try
            {
                if (GameScreenManager.Instance == null || ScreenPrefabs.Instance == null) return;
                ((ConfirmDialogScreen)GameScreenManager.Instance.StartScreen(ScreenPrefabs.Instance.ConfirmDialogScreen.gameObject,
                    GameScreenManager.Instance.ssOverlayCanvas.gameObject)).PopupConfirmDialog(message, null, null, title_text: title.ToUpperInvariant());
                ++Shown;
            }
            catch (Exception error) { Debug.LogWarning("[Mixed Atmospheres] The notice could not be shown: " + error.Message); }
        }
    }
}
