using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using MixedAtmospheres.Oni;

// Platform and gameplay pack decisions (docs/game-update-resilience.md#refusals). No game files are needed.
static class Program
{
    private static int checks;
    private static void Check(bool ok, string why) { ++checks; if (!ok) throw new Exception(why); }

    private static void Platforms()
    {
        Check(ModAdmission.PlatformRefusal(true, false, Architecture.X64, 8, "Windows") == null, "Windows x64 runs");
        Check(ModAdmission.PlatformRefusal(false, true, Architecture.X64, 8, "Linux") == null, "Linux x64 runs");
        var mac = ModAdmission.PlatformRefusal(false, false, Architecture.Arm64, 8, "Darwin 24.1.0");
        Check(mac != null && mac.Contains("64-bit Windows and 64-bit Linux") && mac.Contains("Darwin") && mac.Contains("arm64"), "macOS refused by name: " + mac);
        Check(ModAdmission.PlatformRefusal(false, false, Architecture.X64, 8, "Darwin 23.0") != null, "Intel macOS refused");
        Check(ModAdmission.PlatformRefusal(true, false, Architecture.X86, 4, "Windows")?.Contains("Windows (x86)") == true, "32-bit Windows refused");
        Check(ModAdmission.PlatformRefusal(false, true, Architecture.Arm64, 8, "Linux") != null, "ARM Linux refused");
        Check(ModAdmission.PlatformRefusal(true, false, Architecture.X64, 4, "Windows") != null, "32-bit pointers refused");
        Check(ModAdmission.PlatformRefusal(false, false, Architecture.X64, 8, " ")!.Contains("this operating system"), "unnamed OS described");
    }

    private static void Packs()
    {
        static bool Cosmetic(string id) => id == "COSMETIC1_ID" || id == "COSMETIC2_ID";
        Check(ModAdmission.UnsupportedPacks(null, Cosmetic).Length == 0, "no packs");
        var packs = new[] { "EXPANSION1_ID", "DLC2_ID", "DLC3_ID", "DLC4_ID", "DLC5_ID" };
        for (var mask = 0; mask < 32; ++mask)
        {
            var selected = packs.Where((id, bit) => (mask & (1 << bit)) != 0).ToArray();
            Check(ModAdmission.UnsupportedPacks(selected, Cosmetic).Length == 0, "gameplay mask " + mask);
            var active = selected.Concat(new[] { "", "COSMETIC1_ID", "COSMETIC2_ID" });
            Check(ModAdmission.UnsupportedPacks(active, Cosmetic).Length == 0, "cosmetics with mask " + mask);
            var unsupported = ModAdmission.UnsupportedPacks(active.Concat(new[] { "DLC7_ID", "DLC6_ID", "DLC7_ID" }), Cosmetic);
            Check(unsupported.SequenceEqual(new[] { "DLC6_ID", "DLC7_ID" }), "only unknown packs, sorted and distinct");
        }
        var one = ModAdmission.PacksMenuNotice(new[] { "DLC6_ID" });
        Check(one.Contains("does not support DLC6_ID") && one.Contains("turn that pack off"), one);
        var many = ModAdmission.PacksMenuNotice(new[] { "DLC6_ID", "DLC7_ID" });
        Check(many.Contains("DLC6_ID and DLC7_ID") && many.Contains("turn those packs off"), many);
        var colony = ModAdmission.PacksColonyNotice(new[] { "DLC6_ID" });
        Check(colony.Contains("keeps ONI's own gases and liquids") && colony.Contains("DLC6_ID"), colony);
        var load = ModAdmission.PacksLoadRefusal(new[] { "DLC6_ID", "DLC7_ID" });
        Check(load.Contains("DLC6_ID and DLC7_ID") && load.Contains("has not been changed"), load);
    }

    private static void PartialUpdates()
    {
        var root = Directory.CreateTempSubdirectory("ma-update-");
        try
        {
            foreach (var windows in new[] { false, true })
            {
                var folder = windows ? "native/win-x64/" : "native/linux-x64/";
                var solver = folder + (windows ? "mixed_atmospheres.dll" : "libmixed_atmospheres.so");
                var backend = folder + (windows ? "mixed_atmospheres_oni.dll" : "libmixed_atmospheres_oni.so");
                var adapter = root.CreateSubdirectory(windows ? "Workshop mod" : "Workshop mod/archived_versions/744825");
                string Missing() => NativeLibraryBootstrap.IncompleteNativeFile(adapter.FullName, windows) ?? "";
                void Write(string name, string content = "data") => File.WriteAllText(Path.Combine(adapter.FullName, name), content);
                Check(Missing() == solver, "missing native directory");
                adapter.CreateSubdirectory(folder);
                Write(solver, "");
                Check(Missing() == solver, "empty solver");
                Write(solver);
                Check(Missing() == backend, "release package missing backend");
                var refusal = ModAdmission.Installation(Missing() + " is missing or empty");
                Check(refusal.Notice.Contains(backend) && refusal.Notice.Contains("Force Update") &&
                    refusal.LoadRefusal.Contains("The save has not been changed."), refusal.Notice);
                Write("colony-validation.json");
                Check(Missing() == backend, "test request cannot turn a partial release into a probe");
                Write("development.json");
                Check(Missing() == "", "standalone development probe");
                Write("native-backend-observation.json");
                Check(Missing() == backend, "probe requesting backend");
                Write(backend, "");
                Check(Missing() == backend, "empty backend");
                File.Delete(Path.Combine(adapter.FullName, "development.json"));
                Write(backend);
                Check(Missing() == "", "repaired update, no restart state cached");
            }
        }
        finally { root.Delete(true); }
    }

    private static void Duplicates()
    {
        var keepWorkshop = ModAdmission.DuplicateNotice("/m/Dev/MixedAtmospheres.IntegrationProbe", "Dev", "/m/Steam/123", "Steam");
        Check(keepWorkshop.Contains("delete or disable the copy in\n  /m/Dev/MixedAtmospheres.IntegrationProbe\nand keep\n  /m/Steam/123"), keepWorkshop);
        var keepRunning = ModAdmission.DuplicateNotice("/m/Steam/123", "Steam", "/m/Dev/MixedAtmospheres.IntegrationProbe", "Dev");
        Check(keepRunning.Contains("delete or disable the copy in\n  /m/Dev/MixedAtmospheres.IntegrationProbe\nand keep\n  /m/Steam/123"), keepRunning);
        var two = ModAdmission.DuplicateNotice("/m/Dev/A", "Dev", "/m/Local/B", "Local");
        Check(two.Contains("copy in\n  /m/Local/B\nand keep\n  /m/Dev/A") && two.Contains("(Dev, running)") && two.Contains("(Local, not loaded)"), two);
    }

    // Why the mod stays off before patching anything: one text per cause
    // (docs/game-update-resilience.md#refusals). Only a build the mod has no
    // adapter for may say that an update is needed.
    private static void GameRefusals()
    {
        const string Updates = "Mixed Atmospheres update";
        var newer = ModAdmission.UnsupportedBuild("1.15.0", 770001, 764025);
        Check(newer.Notice.Contains("Mixed Atmospheres 1.15.0 does not support this version of Oxygen Not Included") && newer.Notice.Contains("the game is build 770001") &&
            newer.Notice.Contains("for build 764025") && newer.Notice.Contains(Updates) && newer.Notice.Contains("has not changed the game"), newer.Notice);
        Check(newer.LoadRefusal.Contains("(build 770001)") && newer.LoadRefusal.Contains("Install a Mixed Atmospheres update") &&
            newer.LoadRefusal.Contains("The save has not been changed."), newer.LoadRefusal);
        var older = ModAdmission.UnsupportedBuild("1.15.0", 700000, 744825);
        Check(older.Notice.Contains("Update Oxygen Not Included") && !older.Notice.Contains(Updates) && older.LoadRefusal.Contains("Update Oxygen Not Included, then load"), older.Notice);
        Check(ModAdmission.UnsupportedBuild("1.15.0", 0, 764025).Notice.Contains("an unknown build"), "unreadable build number");

        // Another mod's patch alone is no refusal (docs/game-update-resilience.md#other-mods): Player.log
        // counts the patched methods after the verified line and lists one per line.
        Check(ModAdmission.OtherModPatchesLog(Array.Empty<string>()) == "", "no other mods, nothing added");
        var one = ModAdmission.OtherModPatchesLog(new[] { "SaveLoader.Save <- Fast Track (Harmony: FastTrack)" });
        Check(one == " One game method the mod uses carries another mod's Harmony patch; their code is verified and the mod runs beside the patches:\n" +
            "  SaveLoader.Save <- Fast Track (Harmony: FastTrack)", one);
        var many = ModAdmission.OtherModPatchesLog(new[] { "Db.Initialize <- Rephysicalized (Harmony: Rephysicalized)", "MainMenu.OnSpawn <- A, B (Harmony: a, b)" });
        Check(many.StartsWith(" 2 game methods the mod uses carry other mods' Harmony patches;", StringComparison.Ordinal) &&
            many.EndsWith(":\n  Db.Initialize <- Rephysicalized (Harmony: Rephysicalized)\n  MainMenu.OnSpawn <- A, B (Harmony: a, b)", StringComparison.Ordinal), many);

        var files = ModAdmission.GameFiles(764025, new[]
        {
            "changed static SaveLoader::LoadHeader(System.String,SaveGame/Header&)SaveGame/GameInfo", "missing property SaveGame/Header::buildVersion:System.UInt32[]",
            "changed patch target Game::Save(System.IO.BinaryWriter)System.Void", "changed named KCompactedVector<!0>::GetData", "patched by another mod: named SaveLoader::Save",
        });
        Check(files.Notice.Contains("reports a version the mod supports (build 764025), but 5 parts of its code differ") &&
            files.Notice.Contains("  - SaveLoader.LoadHeader\n  - SaveGame.Header.buildVersion (missing)\n  - Game.Save\n  - and 2 more (listed in Player.log)") &&
            files.Notice.Contains("The game is not out of date") && files.Notice.Contains("Verify integrity of game files") && files.Notice.Contains("disabling other mods") &&
            files.Notice.Contains("github.com/Henry147147/oni_gas_mod/issues") && !files.Notice.Contains(Updates), files.Notice);
        Check(files.Details.Count == 5 && files.Details[0].Contains("SaveGame/Header&"), "the log keeps the full form");
        var native = ModAdmission.GameFiles(764025, new[] { "the game's native simulator (SimDLL): unsupported image" });
        Check(native.Notice.Contains("one part of its code differs") && native.Notice.Contains("  - the game's native simulator (SimDLL): unsupported image"), native.Notice);
        Check(ModAdmission.ShortPart("changed named KCompactedVector<!0>::GetData") == "KCompactedVector<!0>.GetData" &&
            ModAdmission.ShortPart("new patch target static Sim::Step()System.Void") == "Sim.Step (new)" && ModAdmission.ShortPart("changed named Game::*") == "Game.*" &&
            ModAdmission.ShortPart("this is no member") == "this is no member", "short names");

        var installation = ModAdmission.Installation("the game contract is missing");
        Check(installation.Notice.Contains("its own files are incomplete or come from two versions (the game contract is missing)") && installation.Notice.Contains("The game is not out of date") &&
            installation.Notice.Contains("Unsubscribe from the mod and subscribe again") && installation.LoadRefusal.Contains("Reinstall Mixed Atmospheres, then load"), installation.Notice);
        var failed = ModAdmission.CheckFailed("boom");
        Check(failed.Notice.Contains("its check of the game failed: boom") && failed.Notice.Contains("try disabling other mods") && failed.Notice.Contains("Player.log") &&
            !failed.Notice.Contains(Updates), failed.Notice);
        var start = ModAdmission.StartFailure("boom");
        Check(start.Contains("could not start and has removed all of its changes, so the game runs as normal: boom") && start.Contains("try disabling other mods") &&
            start.Contains("github.com/Henry147147/oni_gas_mod/issues"), start);
        foreach (var refusal in new[] { newer, older, files, native, installation, failed })
            Check(refusal.Kind.Length != 0 && refusal.Details.Count != 0 && refusal.Notice.Contains("can be loaded again once") &&
                refusal.LoadRefusal.StartsWith("This colony uses Mixed Atmospheres, which is not active ", StringComparison.Ordinal), "complete refusal: " + refusal.Kind);
        MoonoRefusals();
    }

    // On Moono every refusal says so (docs/game-update-resilience.md#moono).
    private static void MoonoRefusals()
    {
        ModAdmission.Host = " on Moono v2026.11.20.01";
        try
        {
            var files = ModAdmission.GameFiles(764025, new[] { "changed game file Assembly-CSharp.dll (SHA-256 aa, build 764025 has bb)" });
            Check(files.Notice.StartsWith("Mixed Atmospheres is not active on Moono v2026.11.20.01. Your game reports a version the mod supports (build 764025)", StringComparison.Ordinal) &&
                files.Notice.Contains("  - changed game file Assembly-CSharp.dll") && files.Details[0] == "running on Moono v2026.11.20.01" &&
                files.LoadRefusal.Contains("supported build 764025 on Moono v2026.11.20.01, so it was not loaded"), files.Notice + "\n" + files.LoadRefusal);
            var moono = ModAdmission.MoonoDiffers(764025, new[] { "missing static UnityEngine.Time::get_captureDeltaTime()System.Single (gone)", "changed UnityEngine.KeyCode" });
            Check(moono.Notice.StartsWith("Mixed Atmospheres is not active on Moono v2026.11.20.01. The game's files are those of build 764025, which the mod supports, but 2 parts the mod uses differ under this Moono release:", StringComparison.Ordinal) &&
                moono.Notice.Contains("  - UnityEngine.Time.get_captureDeltaTime (missing)") && moono.Notice.Contains("start the game without Moono") &&
                moono.Notice.Contains("github.com/Henry147147/oni_gas_mod/issues") && !moono.Notice.Contains("Verify integrity"), moono.Notice);
            Check(moono.LoadRefusal.StartsWith("This colony uses Mixed Atmospheres, which is not active on Moono v2026.11.20.01 (this Moono release", StringComparison.Ordinal) &&
                moono.Details.Count == 3 && moono.Details[0] == "running on Moono v2026.11.20.01; the game's files match build 764025", moono.LoadRefusal);
            foreach (var refusal in new[] { ModAdmission.UnsupportedBuild("1.15.0", 770001, 764025), ModAdmission.Installation("x"), ModAdmission.CheckFailed("x") })
                Check(refusal.Notice.Contains("on Moono v2026.11.20.01") && refusal.LoadRefusal.Contains("on Moono v2026.11.20.01") &&
                    refusal.Details.Any(d => d.Contains("on Moono v2026.11.20.01")), "Moono in every refusal: " + refusal.Kind);
            Check(ModAdmission.StartFailure("boom").StartsWith("Mixed Atmospheres could not start on Moono v2026.11.20.01 and has removed", StringComparison.Ordinal), "start failure on Moono");
        }
        finally { ModAdmission.Host = ""; }
        Check(!ModAdmission.GameFiles(764025, new[] { "x" }).Notice.Contains("Moono"), "no Moono wording on Unity's player");

        // Background save: a save with "<save>.writing" beside it is read only once that is gone.
        var present = new HashSet<string> { "/s/Colony.sav" };
        var sleeps = 0;
        Check(PendingSaveWrite.Wait("/s/Other.sav", out var none, 1000, present.Contains, _ => ++sleeps) && none == 0 && sleeps == 0, "no pending write, no wait");
        Check(PendingSaveWrite.Wait("/s/Colony.sav", out _, 10_000, path => { if (sleeps == 3) present.Clear(); return present.Contains(path); }, _ => ++sleeps) && sleeps == 3,
            "waits until the write is moved over the save");
        present.Add("/s/Colony.sav");
        Check(!PendingSaveWrite.Wait("/s/Colony.sav", out _, 0, present.Contains, _ => { }), "a write that never finishes refuses after the bound");
        var folder = Directory.CreateTempSubdirectory("ma-pending-");
        try
        {
            var save = Path.Combine(folder.FullName, "Colony.sav");
            File.WriteAllBytes(save, new byte[] { 1 });
            Check(!PendingSaveWrite.Writing(save), "no .writing file, no write in flight");
            File.WriteAllBytes(save + PendingSaveWrite.Suffix, new byte[] { 1 });
            Check(PendingSaveWrite.Writing(save), "a .writing file beside the save is a write in flight");
        }
        finally { folder.Delete(true); }
        var unfinished = ModAdmission.UnfinishedSaveRefusal("/s/Colony.sav");
        Check(unfinished.Contains("still being written (Colony.sav.writing is beside it)") && unfinished.Contains("The save has not been changed.") &&
            unfinished.Contains("load the colony again"), unfinished);
    }

    // A colony saved with other gases and liquids than the game's (ColonyCatalogueDifference,
    // ModAdmission.CatalogueLoadRefusal): what differs, in names, and what to do.
    private static OniNativeColony.Material Element(int hash, uint index, string id, uint phase = 1, double heat = 1000) => new OniNativeColony.Material
    {
        Size = 168, Version = 1, ElementHash = hash, NativeIndex = index, Phase = phase, MolarMassKgPerMol = 0.032, SpecificHeatJPerKgK = heat,
        ConductivityWPerMK = 0.02, LowTemperatureK = 50, HighTemperatureK = 500, LowTarget = hash + 1, HighTarget = hash + 2, Id = id,
    };

    private static void Catalogues()
    {
        var saved = new[] { Element(1, 0, "Oxygen"), Element(2, 1, "Water", 2), Element(3, 2, "Steam"), Element(4, 3, "Milk", 2) };
        Check(ColonyCatalogueDifference.Decode(ColonyCatalogueDifference.Encode(saved), saved.Length).SequenceEqual(saved), "records round-trip through their bytes");
        Check(ColonyCatalogueDifference.Hash(saved).SequenceEqual(ColonyCatalogueDifference.Hash(ColonyCatalogueDifference.Decode(ColonyCatalogueDifference.Encode(saved), 4))), "hash of decoded records");
        Check(ColonyCatalogueDifference.Compare(saved, saved).Empty, "the same catalogue has no difference");
        string? Names(int hash) => hash switch { 2 => "<link=\"WATER\">Water</link>", 4 => "<link=\"MILK\">Brackene</link>", 9 => "<link=\"MOLTENSILICONRP\">Moltten Silicon</link>", 10 => "Silicon Gas", _ => null };
        // A mod that adds two fluids and changes one, appended after the base elements.
        var milk = saved[3]; milk.HighTarget = 99;
        var current = new[] { saved[0], saved[1], saved[2], milk, Element(9, 4, "MoltenSiliconRP", 2), Element(10, 5, "SiliconGasRP") };
        var added = ColonyCatalogueDifference.Compare(saved, current);
        var (newNames, gone, changed) = added.PlayerNames(Names);
        Check(newNames.SequenceEqual(new[] { "Moltten Silicon", "Silicon Gas" }) && gone.Length == 0 && changed.SequenceEqual(new[] { "Brackene" }) && !added.OrderOnly, "added and changed: " + string.Join(",", newNames.Concat(changed)));
        var log = added.Log(Names);
        Check(log.StartsWith("2 added, 0 removed, 1 changed (0 only in their place in the element list); saved with 4 gases and liquids, the game has 6:", StringComparison.Ordinal) &&
            log.Contains("\n  added Moltten Silicon (MoltenSiliconRP)") && log.Contains("\n  changed Brackene (Milk): transition targets"), log);
        // The other way: the colony was saved with the mod; the game has neither its fluids nor its edit.
        var removed = ColonyCatalogueDifference.Compare(current, saved);
        var (_, missing, _) = removed.PlayerNames(hash => hash == 9 || hash == 10 ? null : Names(hash));
        Check(missing.SequenceEqual(new[] { "MoltenSiliconRP", "SiliconGasRP" }) && removed.Changed.Count == 1, "a saved-only element is named by its saved ID");
        // Another element earlier in the list moves every later one: only the order is worth telling.
        var moved = saved.Select(m => { m.NativeIndex += 1; return m; }).ToArray();
        var order = ColonyCatalogueDifference.Compare(saved, moved);
        Check(order.OrderOnly && order.PlayerNames(Names).Changed.Length == 0 && order.Log(Names).Contains("changed Water: index only"), "index-only difference");
        var both = ColonyCatalogueDifference.Compare(saved, current.Select((m, k) => { if (m.ElementHash == 1) { m.NativeIndex = 7; m.SpecificHeatJPerKgK = 1005; } return m; }).ToArray());
        Check(both.Log(Names).Contains("\n  changed Oxygen: heat capacity, index") && !both.OrderOnly && both.PlayerNames(Names).Changed.Contains("Oxygen"), both.Log(Names));
        Check(ColonyCatalogueDifference.Plain("<link=\"OXYGEN\"><b>Oxygen</b></link> ") == "Oxygen", "markup is stripped");

        const string Lead = "This colony's gases and liquids differ from this game's, so it was not loaded. The save has not been changed.\n\n";
        const string Remedy = "Usually a mod that adds or changes elements was turned on or off since the colony was saved. " +
            "Load the colony with the mods it was saved with, or start a new colony with the mods you have now.";
        var text = ModAdmission.CatalogueLoadRefusal(newNames, gone, changed, false);
        Check(text == Lead + "New in this game: Moltten Silicon and Silicon Gas.\nChanged: Brackene.\n\n" + Remedy, text);
        Check(!text.Contains("build"), "the Mixed Atmospheres build is not named as the cause");
        var many = ModAdmission.CatalogueLoadRefusal(Array.Empty<string>(), new[] { "A", "B", "C", "D", "E", "F" }, new[] { "W", "X", "Y", "Z" }, false);
        Check(many.Contains("Missing from this game: A, B, C and 3 more.\nChanged: W, X, Y and Z.\n\n"), many);
        Check(ModAdmission.CatalogueLoadRefusal(new string[0], new string[0], new string[0], true) == Lead + "The order of the game's elements changed.\n\n" + Remedy, "order only");
        Check(ModAdmission.CatalogueLoadRefusal(null, null, null, false) == Lead + Remedy, "unreadable saved table: what to do only");
    }

    // Rephysicalized's oxygen intake under the owner (IntakeLedger): never more than a constituent
    // holds, the room counts what is in flight, and receipts settle it.
    private static void Intakes()
    {
        Check(IntakeLedger.RoundDown(0.1) <= 0.1 && IntakeLedger.RoundDown(0.1) > 0.0999999, "rounded down: " + IntakeLedger.RoundDown(0.1).ToString("R"));
        Check((double)IntakeLedger.RoundDown(1.0 / 3) <= 1.0 / 3 && IntakeLedger.RoundDown(0.25) == 0.25f, "exact values stay");
        Check(IntakeLedger.RoundDown(0) == 0 && IntakeLedger.RoundDown(-1) == 0 && IntakeLedger.RoundDown(double.NaN) == 0 && IntakeLedger.RoundDown(1e-60) == 0, "nothing to give");
        Check(IntakeLedger.Take(0.6, 0.04f, 1f) == 0.04f && IntakeLedger.Take(0.02, 0.04f, 1f) == IntakeLedger.RoundDown(0.02) && IntakeLedger.Take(0.6, 0.04f, 0.01f) == 0.01f, "least of rate, constituent and room");
        Check(IntakeLedger.Take(0.6, 0f, 1f) == 0 && IntakeLedger.Take(0.6, 0.04f, -1f) == 0, "no negative take");
        Check(IntakeLedger.Room(1f, 0.3f, 0.5f) == 1f - 0.3f - 0.5f && IntakeLedger.Room(1f, 0.8f, 0.5f) == 0 && IntakeLedger.Room(1f, 0.3f, -2f) == 0.7f, "room");
        var ledger = new IntakeLedger();
        var a = new IntakeLedger.Reservation();
        var b = new IntakeLedger.Reservation();
        ledger.Request(a, 0.04f, 10); ledger.Request(b, 0.02f, 10.2);
        Check(ledger.Pending == 2 && Math.Abs(ledger.InFlight - 0.06f) < 1e-7, "two requests in flight");
        Check(ledger.Settle(a, 0.035f, true), "credit the actual receipt");
        Check(ledger.Pending == 1 && Math.Abs(ledger.InFlight - 0.02f) < 1e-7 && Math.Abs(ledger.Credited - 0.035f) < 1e-9, "a receipt settles its request, not more");
        Check(!ledger.Settle(b, 0.02f, false), "a missing storage returns the gas");
        Check(ledger.Pending == 0 && ledger.InFlight == 0 && Math.Abs(ledger.Returned - 0.02f) < 1e-9 && Math.Abs(ledger.Requested - 0.06f) < 1e-7, "the last receipt clears the flight; a gone consumer's gas is returned");

        ledger.Request(a, 0.04f, 20);
        Check(!ledger.Expire(24, 5) && ledger.Expire(25.5, 5) && ledger.InFlight == 0 && ledger.Pending == 0 && ledger.Expired == 1, "an unanswered request frees its room");
        ledger.Request(b, 0.03f, 26);
        var credited = ledger.Credited;
        Check(!ledger.Settle(a, 0.04f, true) && ledger.Credited == credited && Math.Abs(ledger.Returned - 0.06f) < 1e-7, "return a late delivery to its cell");
        Check(ledger.Pending == 1 && ledger.InFlight == 0.03f && ledger.Settle(b, 0.03f, true), "the newer reservation survives a late receipt");

        ledger.Request(a, 0.04f, 30);
        for (var second = 31; second <= 45; ++second)
        {
            ledger.Request(b, 0.01f, second);
            Check(ledger.Expire(second, 5) == (second == 35), "only the dropped request reaches five seconds");
            Check(ledger.Settle(b, 0.01f, true), "out-of-order receipt during continuous traffic");
            Check(ledger.Pending == (second < 35 ? 1 : 0), "newer traffic cannot keep the old request alive");
        }
        Check(ledger.InFlight == 0 && ledger.Expired == 2 && !ledger.Settle(a, 0, true), "an empty late receipt leaves the ledger clear");

        ledger.Request(a, 0.02f, 46); ledger.Request(b, 0.02f, 46);
        Check(ledger.Expire(51, 5) && ledger.Expired == 4 && ledger.Pending == 0 && ledger.InFlight == 0, "expire every request due together");
    }

    private static bool Refused(Action parse, string why)
    {
        try { parse(); } catch (NotSupportedException error) { Check(error.Message.Contains(why), "refusal names its reason: " + error.Message); return true; }
        return false;
    }

    // A minimal SIMSAVE v15 native section (3x3 cells) for synthetic envelopes.
    private static byte[] NativeSection()
    {
        var native = new byte[29 + 36 * 9];
        System.Text.Encoding.ASCII.GetBytes("SIMSAVE\0").CopyTo(native, 0);
        BitConverter.GetBytes(15).CopyTo(native, 8); BitConverter.GetBytes(3).CopyTo(native, 12); BitConverter.GetBytes(3).CopyTo(native, 16);
        return native;
    }

    // A game newer than the build this copy was checked against
    // (docs/game-update-resilience.md#tolerated-newer-builds).
    private static void NewerBuilds()
    {
        // Who checks a newer build at all: the package root only, and only a newer build.
        Check(ModAdmission.ChecksNewerBuild(764961, 764025, true), "the root checks a newer build");
        Check(!ModAdmission.ChecksNewerBuild(764025, 764025, true), "the contract's own build is checked exactly");
        Check(!ModAdmission.ChecksNewerBuild(763900, 764025, true), "an older build stays refused by its number");
        Check(!ModAdmission.ChecksNewerBuild(763900, 763796, false), "an in-between build, loaded from archived_versions, stays refused");
        Check(!ModAdmission.ChecksNewerBuild(764961, 0, true) && !ModAdmission.ChecksNewerBuild(0, 764025, true), "unknown numbers stay refused");
        var root = Path.Combine(Path.GetTempPath(), "mods", "Steam", "3842047795");
        Check(ModAdmission.AtPackageRoot(root) && ModAdmission.AtPackageRoot(root + Path.DirectorySeparatorChar), "the package root");
        Check(!ModAdmission.AtPackageRoot(Path.Combine(root, "archived_versions", "763796")) &&
              !ModAdmission.AtPackageRoot(Path.Combine(root, "Archived_Versions", "744825") + Path.DirectorySeparatorChar), "an archived adapter");

        // The build-number reading: whole numbers only, every occurrence, exact.
        const string Mark = "<B>";
        Check(ModAdmission.MaskBuild("U57-764025-S", 764025, Mark) == "U57-<B>-S", "a version string");
        Check(ModAdmission.MaskBuild("764025 and 764025", 764025, Mark) == "<B> and <B>", "every occurrence");
        Check(ModAdmission.MaskBuild("1764025 7640250 76402", 764025, Mark) == "1764025 7640250 76402", "digits around it are another number");
        Check(ModAdmission.MaskBuild("x764025y", 764025, Mark) == "x<B>y", "letters around it");
        Check(ModAdmission.MaskBuild("764025", 764961, Mark) == "764025", "another build is not masked");
        Check(ModAdmission.MaskBuild("764025", 0, Mark) == "764025", "no build, no mask");
        Check(ModAdmission.MaskBuild("a\"764025\"b", 764025, Mark, part => part.Replace("\"", "\\\"")) == "a\\\"<B>\\\"b", "pieces are escaped, the mark is not");
        // The reading of the contract's build equals the running game's only when nothing else differs.
        Check(ModAdmission.MaskBuild("ldc.i4 764025; save v7.39", 764025, Mark) == ModAdmission.MaskBuild("ldc.i4 764961; save v7.39", 764961, Mark), "only the number differs");
        Check(ModAdmission.MaskBuild("ldc.i4 764025; save v7.39", 764025, Mark) != ModAdmission.MaskBuild("ldc.i4 764961; save v7.40", 764961, Mark), "anything else still differs");
        Check(ModAdmission.MaskBuild("764025 764025", 764025, Mark) != ModAdmission.MaskBuild("764961 764025", 764961, Mark), "the old number left in place still differs");

        // Refused: the notice says an update of the mod is needed and names what changed.
        var changed = ModAdmission.NewerBuildChanged("1.13.10", 764961, 764025, new[]
        {
            "changed patch target SelectToolHoverTextCard::UpdateHoverElements(System.Collections.Generic.List`1<KSelectable>)System.Void",
        });
        Check(changed.Kind == "unsupported game build" && changed.Notice.Contains("Mixed Atmospheres 1.13.10 does not support this version of Oxygen Not Included (the game is build 764961; this copy of the mod is for build 764025)") &&
            changed.Notice.Contains("The game update changed one part of the game the mod uses:\n  - SelectToolHoverTextCard.UpdateHoverElements\n") &&
            changed.Notice.Contains("An update of Mixed Atmospheres is needed") && changed.Notice.Contains("has not changed the game") &&
            !changed.Notice.Contains("verify") && !changed.Notice.Contains("disabling other mods"), changed.Notice);
        Check(changed.LoadRefusal.Contains("(build 764961)") && changed.LoadRefusal.Contains("Install a Mixed Atmospheres update"), changed.LoadRefusal);
        Check(changed.Details[0] == "the game is build 764961, newer than build 764025 this version was checked against; changed: SelectToolHoverTextCard.UpdateHoverElements" &&
            changed.Details[1].StartsWith("changed patch target SelectToolHoverTextCard::UpdateHoverElements(", StringComparison.Ordinal), string.Join(" | ", changed.Details));
        var several = ModAdmission.NewerBuildChanged("1.13.10", 770000, 764025, new[]
        {
            "changed patch target Game::Save(System.IO.BinaryWriter)System.Void", "missing named Game::Load", "changed static Sim::Step()System.Void",
            "new patch target static Sim::Load()System.Void", "the game's native simulator (SimDLL): this SimDLL (identity 0123456789abcdef) is not a verified image",
        });
        Check(several.Notice.Contains("changed 5 parts of the game the mod uses:\n  - Game.Save\n  - Game.Load (missing)\n  - Sim.Step\n  - and 2 more (listed in Player.log)"), several.Notice);
        var native = ModAdmission.NewerBuildChanged("1.13.10", 770000, 764025, new[] { "the game's native simulator (SimDLL): this SimDLL (identity 0123456789abcdef) is not a verified image" });
        Check(native.Notice.Contains("one part of the game the mod uses:\n  - the game's native simulator (SimDLL)"), native.Notice);

        // Every combination of the newer-build rule with other mods' patch marks (ModAdmission.AdmitDifferences).
        const string PatchMark = "patched by another mod: named SaveLoader::Save", Mark2 = "patched by another mod: patch target static LoadScreen::DoLoad(System.String)System.Void";
        const string Real = "changed patch target SelectToolHoverTextCard::UpdateHoverElements(System.Collections.Generic.List`1<KSelectable>)System.Void";
        var marks = new HashSet<string>(new[] { PatchMark, Mark2 }, StringComparer.Ordinal);
        // Newer build, only build-number differences (forgiven, so not differences) and patch marks: admitted.
        Check(ModAdmission.AdmitDifferences("1.15.0", 764961, 764025, new[] { PatchMark, Mark2 }, marks) == null, "newer build, build number and patch marks: admitted");
        Check(ModAdmission.AdmitDifferences("1.15.0", 764961, 764025, Array.Empty<string>(), marks) == null, "newer build, build number only: admitted");
        // Newer build with a real change: refused with the update notice naming it, also beside patch marks.
        var real = ModAdmission.AdmitDifferences("1.15.0", 764961, 764025, new[] { PatchMark, Real, Mark2 }, marks)!;
        Check(real != null && real.Kind == "unsupported game build" && real.Notice.Contains("The game update changed one part of the game the mod uses:\n  - SelectToolHoverTextCard.UpdateHoverElements\n") &&
            !real.Notice.Contains("SaveLoader") && real.Details.Contains(PatchMark) && real.Details.Contains(Real), real?.Notice ?? "admitted");
        Check(ModAdmission.AdmitDifferences("1.15.0", 764961, 764025, new[] { Real }, marks)!.Notice.Contains("An update of Mixed Atmospheres is needed"), "newer build, a real change alone");
        // Known build with patch marks: admitted as on main; with a real change beside them: the game-files refusal over every difference.
        Check(ModAdmission.AdmitDifferences("1.15.0", 764025, 0, new[] { PatchMark, Mark2 }, marks) == null, "known build, patch marks only: admitted");
        Check(ModAdmission.AdmitDifferences("1.15.0", 764025, 0, Array.Empty<string>(), marks) == null, "known build, nothing differs");
        var files = ModAdmission.AdmitDifferences("1.15.0", 764025, 0, new[] { PatchMark, Real }, marks)!;
        Check(files.Kind == "the game's code differs from the supported build" && files.Notice.Contains("2 parts of its code differ") && !files.Notice.Contains("update of Mixed Atmospheres"), files.Notice);

        // Accepted: one Player.log entry naming both builds and every forgiven entry.
        var log = ModAdmission.ToleratedBuildLog(764961, 764025, 3020, new[] { "named KleiVersion::ChangeList", "patch target Game::Save(System.IO.BinaryWriter)System.Void" }, 512.4);
        Check(log == "Game build 764961 is newer than the build this version was checked against (764025); every part of the game the mod uses is unchanged " +
            "(3020 managed dependencies checked in 512 ms); 2 entries differ only by the build number:\n  named KleiVersion::ChangeList\n  patch target Game::Save(System.IO.BinaryWriter)System.Void", log);
        Check(ModAdmission.ToleratedBuildLog(764961, 764025, 1, new[] { "x" }, 1).Contains("; 1 entry differs only by the build number:\n  x"), "singular");
    }

    private static void SyntheticEnvelopes()
    {
        var catalog = Enumerable.Repeat((byte)7, 32).ToArray();
        byte[] Saved(int build) => ColonySaveEnvelope.Create(build, 3, 42, catalog, NativeSection(), new byte[] { 1, 2, 3 }).CopyEncodedData();
        var first = ColonySaveEnvelope.FirstSupportedBuild;
        var native = NativeSection();
        Check(ColonySaveEnvelope.IsNativeSave(native), "a complete ONI save can be imported");
        Check(!ColonySaveEnvelope.IsNativeSave(native.AsSpan(0, 8)) && !ColonySaveEnvelope.IsNativeSave(native.AsSpan(0, native.Length - 1)),
            "an incomplete native section cannot be imported");
        var mixed = Saved(first);
        Check(!ColonySaveEnvelope.IsNativeSave(mixed), "a mixture save must restore its owner");
        mixed[0] ^= 1;
        Check(!ColonySaveEnvelope.IsNativeSave(mixed), "a damaged mixture header cannot trigger import");
        native[8] = 16;
        Check(!ColonySaveEnvelope.IsNativeSave(native), "an unknown native version stays with ONI");
        native[8] = 15;
        BitConverter.GetBytes(int.MaxValue).CopyTo(native, 12);
        Check(!ColonySaveEnvelope.IsNativeSave(native), "invalid native dimensions cannot be imported");
        // Saved at 744825, loaded by 744825 and by a later verified build.
        Check(ColonySaveEnvelope.Parse(Saved(first), first, first, 3, catalog).OniBuild == first, "same build loads");
        Check(ColonySaveEnvelope.Parse(Saved(first), first, first + 1, 3, catalog).OniBuild == first, "a later verified build loads a 744825 save");
        Check(ColonySaveEnvelope.Parse(Saved(first + 1), first, first + 1, 3, catalog).OniBuild == first + 1, "a later build loads its own save");
        Check(Refused(() => ColonySaveEnvelope.Parse(Saved(first + 2), first, first + 1, 3, catalog), "newer game build (744827)"), "a newer save is refused");
        Check(Refused(() => ColonySaveEnvelope.Parse(Saved(first - 1), first, first + 1, 3, catalog), "744824"), "an earlier unsupported save is refused");
        Check(Refused(() => ColonySaveEnvelope.Parse(Saved(first), first, first + 1, 3, Enumerable.Repeat((byte)8, 32).ToArray()), "save migration"), "a changed catalogue is refused");
        // Model 4 (0.1.4, molecular oxygen, hydrogen and chlorine) refuses earlier colonies and says what to do.
        Check(Refused(() => ColonySaveEnvelope.Parse(Saved(first), first, first + 1, 4, catalog), "earlier Mixed Atmospheres material model"), "an earlier material model is refused");
        Check(Refused(() => ColonySaveEnvelope.Parse(Saved(first), first, first + 1, 4, catalog), "Start a new colony"), "the refusal says to start a new colony");
        Check(Refused(() => ColonySaveEnvelope.Parse(Saved(first), first, first + 1, 2, catalog), "newer Mixed Atmospheres material model"), "a newer material model is refused");
        // The single-build form keeps its exact meaning for development paths.
        Check(Refused(() => ColonySaveEnvelope.Parse(Saved(first), first + 1, 3, catalog), "game build 744825"), "exact-build parsing is unchanged");
    }

    // Real envelopes from private colony saves (skipped where absent): every prepared
    // base-game save in local/saves and a bfb1168 Spaced Out! manual save. The envelope
    // (framing, build, catalogue) is independent of whether the content is still accepted.
    private static int RealEnvelopes()
    {
        var root = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "../../../../.."));
        var saves = (Environment.GetEnvironmentVariable("MA_TEST_MIXTURE_SAVES") ?? "").Split(Path.PathSeparator, StringSplitOptions.RemoveEmptyEntries).ToList();
        if (saves.Count == 0)
        {
            if (Directory.Exists(Path.Combine(root, "local/saves"))) saves.AddRange(Directory.GetFiles(Path.Combine(root, "local/saves"), "*.sav").OrderBy(p => p));
            saves.Add(Path.Combine(root, "../../archive/oni-agents/claude-team/spacedout-ordinary-bfb1168/artifacts/spacedout-ordinary-classic-manual-save-cold/input-colony.sav"));
        }
        var checkedSaves = 0;
        foreach (var path in saves.Where(File.Exists))
        {
            var bytes = File.ReadAllBytes(path);
            var sim = ColonySaveReadback.SimSection(bytes);
            Check(sim != null && ColonySaveEnvelope.HasMagic(sim), "real save holds a Mixed Atmospheres envelope: " + path);
            // What Moono's background save leaves in the file before its write lands: the
            // header and directory, no body (PendingSaveWrite). A whole save is not that.
            Check(!ColonySaveReadback.HeaderOnly(bytes), "a complete save is not header-only: " + path);
            var bodyStart = SavedDirectoryInspector.InspectPrefix(SavedImage.CopyFrom(bytes), 16 + BitConverter.ToInt32(bytes, 4), new SavedInspectionLimits()).Range.End;
            Check(ColonySaveReadback.HeaderOnly(bytes.AsSpan(0, bodyStart).ToArray()), "the header and directory alone read as header-only: " + path);
            Check(ColonySaveReadback.SimSection(bytes.AsSpan(0, bodyStart).ToArray()) == null && !ColonySaveReadback.HeaderOnly(bytes.AsSpan(0, bodyStart - 1).ToArray()),
                "the header alone reads as header-only, and no shorter prefix does: " + path);
            var build = BitConverter.ToInt32(sim!, 12); var model = BitConverter.ToInt32(sim!, 16);
            var catalog = sim!.AsSpan(28, 32).ToArray();
            // The envelope records the build that wrote it: 744825 in the prepared saves, a later supported build in a player's.
            Check(build >= ColonySaveEnvelope.FirstSupportedBuild, "a real save records a supported build: " + build);
            Check(ColonySaveEnvelope.Parse(sim, build, model, catalog).EncodedLength == sim!.Length, "the real envelope parses unchanged");
            var later = ColonySaveEnvelope.Parse(sim, ColonySaveEnvelope.FirstSupportedBuild, build + 1, model, catalog);
            Check(later.OniBuild == build && later.CopyEncodedData().AsSpan().SequenceEqual(sim!), "a later verified build accepts the real envelope byte for byte");
            // The owner image holds the records the envelope's catalogue hash was taken over.
            var saved = ColonyCatalogueDifference.Saved(ColonySavePayload.Decode(later.CustomData).Owner);
            Check(saved.Length > 0 && ColonyCatalogueDifference.Hash(saved).AsSpan().SequenceEqual(catalog), "the saved material records hash to the envelope's catalogue: " + path);
            Check(ColonyCatalogueDifference.Compare(saved, saved).Empty, "a real catalogue against itself");
            if (Environment.GetEnvironmentVariable("MA_TEST_PRINT_CATALOGUE") == "1") PrintRephysicalized(path, saved);
            var other = (byte[])catalog.Clone(); other[0] ^= 1;
            Check(Refused(() => ColonySaveEnvelope.Parse(sim, ColonySaveEnvelope.FirstSupportedBuild, build + 1, model, other), "save migration"), "a changed catalogue refuses the real envelope");
            Check(Refused(() => ColonySaveEnvelope.Parse(sim, ColonySaveEnvelope.FirstSupportedBuild, build - 1, model, catalog), "newer game build"), "an older running build refuses it");
            ++checkedSaves;
        }
        return checkedSaves;
    }

    // The refusals a real colony would get with Rephysicalized turned on or off (its two fluids
    // appended, Brackene's boiling target changed as its ElementalPatches do); printed for review only.
    private static void PrintRephysicalized(string path, OniNativeColony.Material[] saved)
    {
        var next = saved.Max(m => m.NativeIndex) + 1;
        var current = saved.Select(m => { if (m.Id == "Milk") m.HighTarget ^= 1; return m; })
            .Concat(new[] { Element(-1, next, "MoltenSiliconRP", 2), Element(-2, next + 1, "SiliconGasRP") }).ToArray();
        string? Name(int hash) => hash == -1 ? "<link=\"MOLTENSILICONRP\">Moltten Silicon</link>" : hash == -2 ? "<link=\"SILICONGASRP\">Silicon Gas</link>" :
            saved.FirstOrDefault(m => m.ElementHash == hash).Id == "Milk" ? "Brackene" : null;
        foreach (var (title, from, to, names) in new[] { ("added", saved, current, (Func<int, string?>)Name), ("removed", current, saved, h => h < 0 ? null : Name(h)) })
        {
            var difference = ColonyCatalogueDifference.Compare(from, to);
            var (a, r, c) = difference.PlayerNames(names);
            Console.WriteLine($"--- {Path.GetFileName(path)}, Rephysicalized {title}\nlog: {difference.Log(names)}\nplayer:\n{ModAdmission.CatalogueLoadRefusal(a, r, c, difference.OrderOnly)}");
        }
    }

    // The content decision the game makes at load (ColonyOwnerPersistence.ValidateCurrentContent), engine-free.
    private static string? Refusal(byte[] sim)
    {
        try
        {
            var envelope = ColonySaveEnvelope.Parse(sim, ColonySaveEnvelope.FirstSupportedBuild, BitConverter.ToInt32(sim, 12), BitConverter.ToInt32(sim, 16), sim.AsSpan(28, 32).ToArray());
            var owner = ColonySavePayload.Decode(envelope.CustomData).Owner;
            ColonyCheckpointMetadata.RefuseRemovedNitrogen(owner); ColonyCheckpointMetadata.RefuseUnboundedPressure(owner); ColonyCheckpointMetadata.RefuseExperimentalActivity(owner);
            return null;
        }
        catch (Exception error) { return error.Message; }
    }

    // Prepared base-game saves in local/saves (skipped where absent). Those made before the nitrogen
    // removal (2026-10-27, docs/completion-plan.md amendments) have a valid envelope but their content is
    // refused with an explanation. The profile-10 and profile-11 frozen saves (base-defaults-p10-v1 and -p11-v1) hold accepted
    // content under material model 3, which this build (model 4, molecular masses, 0.1.4) refuses at the envelope with what to
    // do; the model-4 frozen save base-defaults-p12-v1 must be accepted by both.
    private static int PreparedContent()
    {
        var root = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "../../../../.."));
        var directory = Path.Combine(root, "local/saves");
        if (!Directory.Exists(directory)) return 0;
        var count = 0;
        foreach (var path in Directory.GetFiles(directory, "*.sav").OrderBy(p => p))
        {
            var name = Path.GetFileNameWithoutExtension(path);
            var sim = ColonySaveReadback.SimSection(File.ReadAllBytes(path));
            if (sim == null || !ColonySaveEnvelope.HasMagic(sim)) continue;
            var refusal = Refusal(sim);
            var model = BitConverter.ToInt32(sim, 16);
            string? Running() { try { ColonySaveEnvelope.Parse(sim, ColonySaveEnvelope.FirstSupportedBuild, BitConverter.ToInt32(sim, 12), ColonySaveEnvelope.CurrentMaterialModel, sim.AsSpan(28, 32).ToArray()); return null; } catch (Exception error) { return error.Message; } }
            if (name == "base-defaults-p10-v1" || name == "base-defaults-p11-v1")
            {
                Check(refusal == null && model == 3, "an earlier frozen save holds accepted content under model 3: " + refusal);
                var running = Running();
                Check(running != null && running.Contains("earlier Mixed Atmospheres material model") && running.Contains("Start a new colony"),
                    "this build refuses a model-3 frozen save with what to do: " + running);
            }
            else if (name == "base-defaults-p12-v1")
                Check(refusal == null && model == ColonySaveEnvelope.CurrentMaterialModel && Running() == null, "the current frozen save is accepted: " + refusal);
            else if (name.StartsWith("base-core21-") || name.StartsWith("base-defaults-p5-") || name.StartsWith("base-floor-") ||
                     name.StartsWith("base-package-") || name.StartsWith("base-trace-"))
                Check(refusal != null && refusal.Contains("removed nitrogen content") && refusal.Contains("Start a new colony"),
                    "a pre-nitrogen-removal save is refused with an explanation: " + name);
            else continue;
            ++count;
        }
        return count;
    }

    private static int Main()
    {
        Platforms(); Packs(); PartialUpdates(); Duplicates(); GameRefusals(); NewerBuilds(); Catalogues(); Intakes(); SyntheticEnvelopes();
        var real = RealEnvelopes();
        var content = PreparedContent();
        Console.WriteLine(content == 0 ? "Prepared base saves: none available, skipped." : $"Prepared base saves: {content} content decisions pinned.");
        Console.WriteLine(real == 0 ? "Real mixture saves: none available, skipped." : $"Real mixture saves: {real} envelopes accepted across builds.");
        Console.WriteLine($"Distribution refusal controls passed ({checks} checks).");
        return 0;
    }
}
