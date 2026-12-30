using System;
using System.IO;
using System.Linq;
using Newtonsoft.Json;

namespace MixedAtmospheres.Oni
{
    // Shared with the pure configuration checks, which do not load the Unity
    // arena builder. These are the fixed floor identities, not new scenarios.
    internal static class FloorArenaIds
    {
        internal static readonly string[] All = { "f1", "f2", "f3", "f4", "f5" };
    }

    // Explicit private development request read from colony-validation.json.
    // Parsing and the limits that need no live game state stay engine-free so
    // the same rules can be tested without Unity or a native simulator.
    internal sealed class ColonyValidationConfiguration
    {
        public string Mode = "snapshot-copy";
        public string LoadSavePath = "";
        public bool AutoStartNewColony = false;
        public bool ReuseGeneratedWorld = false;
        public bool IdleReservoirLeaseOnly = false;
        public string PrivateFileProtocolAssemblySha256 = "";
        public bool PrivateOwnedLoadRejection = false;
        public bool QuitWhenComplete = false;
        public bool QuitFromMainMenu = false;
        public bool SaveOnComplete = false;
        // colony-owner with SaveOnComplete: save halfway and again at the end to the same file.
        public bool OverwriteSave = false;
        // colony-owner-load: hand the save to ONI's own loader, as a game without the mod would.
        public bool VanillaLoad = false;
        // Exercise the actual import dialog on a disposable ONI save.
        public string VanillaChoice = "";
        public bool SaveBeforeResume = false;
        public bool VerifySaveIoRecovery = false;
        public bool VerifyNaturalAutosave = false;
        public bool VerifyPersistentActors = false;
        public bool VerifyLiveBreathing = false;
        public bool VerifyTransientParticles = false;
        public bool SubnormalCarbonParticle = false;
        public bool ReloadInProcess = false;
        public int CompletedFrames = 30;
        public int TimeoutSeconds = 600;
        public string Seed = "147147";
        // A starting cluster layout ("clusters/<name>"); empty keeps the game's default (Terra).
        public string Cluster = "";
        // Pinned story-trait and mixing codes (the 4th and 5th fields of the
        // world coordinate, e.g. "V9" and "0"); empty keeps the game's
        // per-launch random story traits. With the fixed seed and cluster this
        // generates the same world every run, for timing comparisons.
        public string StoryTraits = "";
        public string Mixing = "";
        // -1 keeps the existing discovery controls; 0..31 asserts exact content
        // before world generation/load. It never overrides Steam entitlements.
        public int DlcMask = -1;
        public string ColonyName = "MA Visual Test";
        // One fixed comparison arena of docs/base-game-floor.md (f1..f5), under
        // the colony owner or, in mode colony-vanilla, ONI's own simulation.
        public string Floor = "";
        // Omitted keeps the loaded game's speed. An explicit 1 selects normal.
        public int? Speed = null;
        // In-game system checks (ColonyScenarios), including fixture reloads.
        public string Scenario = "";
        // Ten ONI cycles are about 30,000 native frames of 0.2 s. A long run is
        // a separate explicit request with its own limits and bounded evidence,
        // never a silent widening of the short fixture controls above.
        public bool LongRun = false;
        // Explicit release/floor windows retain the short and ten-cycle ceilings.
        public bool ReleaseRun = false;
        public int TelemetryIntervalFrames = ColonyValidationLimits.DefaultTelemetryIntervalFrames;
    }

    internal static class ColonyValidationLimits
    {
        internal const int MaximumConfigurationCharacters = 8192;
        internal const int MinimumFrames = 1, MaximumFrames = 10000, MaximumLongRunFrames = 100000;
        internal const int MinimumTimeoutSeconds = 30, MaximumTimeoutSeconds = 7200, MaximumLongRunTimeoutSeconds = 48 * 3600;
        internal const int MaximumReleaseRunFrames = 3100000, MaximumReleaseRunTimeoutSeconds = 14 * 24 * 3600;
        internal const int DefaultTelemetryIntervalFrames = 300, MinimumTelemetryIntervalFrames = 10, MaximumTelemetryIntervalFrames = 10000;
        // Scenarios that also run under ONI's own simulation (colony-vanilla), as their reference.
        internal static readonly string[] VanillaScenarios = { "spaced-out-reactor-meltdown", "natural-sublimation", "vent-duty", "message-edges", "germ-cleaner", "rephysicalized", "every-rocket-building", "every-living-1", "every-living-2", "every-living-3", "every-building", "every-building-1", "every-building-2", "every-building-3", "every-building-4" };
        internal static readonly string[] Scenarios = { "activity-lifecycle", "spaced-out-worlds", "spaced-out-rocket", "spaced-out-rocket-ports", "spaced-out-input-flush", "spaced-out-rocket-retire", "spaced-out-warp-ports", "spaced-out-rocket-flight", "spaced-out-cargo-gas", "spaced-out-cargo-liquid", "spaced-out-rocket-abandon", "spaced-out-critters", "spaced-out-plants", "spaced-out-radiation", "spaced-out-hep", "spaced-out-reactor", "spaced-out-reactor-meltdown", "spaced-out-engine-exhaust", "spaced-out-sublimation-station", "spaced-out-centrifuge", "spaced-out-sludge-press", "spaced-out-landers", "spaced-out-poi-harvest", "spaced-out-rail-gun", "spaced-out-comets-geysers", "spaced-out-vacuum-pocket", "spaced-out-intakes", "spaced-out-dehydrator", "dlc-fluid-readers", "terrain", "heat", "phase", "freeze-melt", "deoxidizer", "playtest-ui", "playtest-diffusers", "playtest-pump-vent", "pipes",
            "door", "storage-options", "sublimation", "natural-sublimation", "falling", "terrain-order", "breathing", "breath-particle", "airflow", "flood-pocket", "flood-co2-corner", "liquid-settling", "pool-step", "sealed-drain", "side-opening", "face-forces", "shown-liquid", "electrolysis", "vent-overpressure", "space-heater",
            "bottle-emptier", "gas-generator", "building-emitter", "message-edges", "germ-cleaner", "rephysicalized", "every-rocket-building", "every-living-1", "every-living-2", "every-living-3", "every-building", "every-building-1", "every-building-2", "every-building-3", "every-building-4", "germs", "puft", "plant", "wheezewort", "wild-wheezewort", "wheezewort-removal", "frosty-alveo-vera", "prehistoric-megafrond", "life-support", "mask-station", "polymer-press", "oxyfern", "debris-heat", "building-melt", "byproduct-merge", "geyser", "rocket-exhaust", "meteor", "sensor", "share-persistence", "phase-sensors", "breathing-matrix", "ranch-cycle", "breath-recovery", "filter-retarget", "ranch", "share-sensors", "liquid-lock", "critter-air", "starting-air", "filter", "mixed-pipes", "mixed-pipe-filter", "mixed-pipe-boundary", "mixed-pipe-output", "mixed-pipe-teardown", "mixed-pipe-disconnected-save", "mixed-pipe-valves", "mixed-pipe-gas-vents", "mixed-pipe-biology", "mixed-pipe-all-germs", "mixed-pipe-save-guard", "mixed-pipe-pumps", "mixed-pipe-thermal", "mixed-pipe-cold", "sandbox-heat-mixture", "mixed-pipe-trace-contact", "windows-contact", "mixed-pipe-machines", "mixed-pipe-colony", "mixed-pipe-heat-machines", "mixed-conduction-panel", "mixed-pipe-retire", "mixed-pipe-readers", "mixed-pipe-owned-storage", "mixed-storage-transfer-heat", "mixed-storage-heat", "owned-storage-retirement", "owned-storage-active-outlet", "owned-storage-drained-save", "owned-storage-retired-save", "owned-storage-readers", "owned-storage-biology", "pipe-schedule", "pipe-body-rounding", "pipe-small-heat-save", "mixed-pipe-catalogue", "pacu", "liquid-pump", "pipe-throughput", "reservoir-mix", "vent-duty", "world-germs", "germ-oracle", "skimmer", "terrarium", "deodorizer", "rust-deoxidizer", "coal-generator", "oil-refinery", "electrolyzer-blocked", "hazards", "germ-exposure", "suit", "pitcher-pump", "storage-ledger", "fault-containment", "base", "full-colony-base", "full-colony-spacedout" };
        internal static readonly string[] Modes =
        {
            "snapshot-copy", "native-observer", "native-import-domain", "native-liquid-import-domain", "native-domain",
            "native-solid-heat-domain", "native-mixed-domain", "native-mixed-heat-domain", "native-viscous-domain",
            "native-liquid-domain", "native-liquid-transfer-domain", "native-heat-domain", "native-liquid-heat-domain",
            "native-transfer-domain", "native-radius-domain", "native-rectangular-domain", "native-actor-domain",
            "native-liquid-actor-domain", "native-pressure-read-domain", "native-liquid-pressure-read-domain",
            "native-breathing-read-domain", "native-carbon-particle-domain", "native-carbon-domain", "native-conduction-domain",
            "native-gravity-domain", "native-liquid-gravity-domain", "native-checkpoint-domain", "native-paired-checkpoint-domain",
            "native-save-domain", "native-load-domain", "presentation", "tile-hover", "coupled-presentation", "load-rejection",
            "native-configured-domain", "native-configured-water-domain", "native-configured-vacuum-domain", "colony-owner", "colony-owner-load",
            "colony-vanilla", "colony-owner-inactive"
        };
        // Scenes whose retained evidence was audited as bounded per frame.
        // Fixture variants keep their short, exact windows; saved-colony replay
        // keeps one journal per frame and single-save evidence, so it is not
        // admitted until those are streamed. Configured rooms keep per-cell
        // state only and their natural autosaves use the paired configured save.
        internal static readonly string[] LongRunModes =
            { "snapshot-copy", "native-observer", "native-domain", "native-liquid-domain", "native-mixed-domain",
              "native-configured-domain", "native-configured-water-domain", "native-configured-vacuum-domain", "colony-owner", "colony-owner-load",
              "colony-vanilla" };

        internal static ColonyValidationConfiguration Parse(string text)
        {
            if (text == null) throw new ArgumentNullException(nameof(text));
            if (text.Length > MaximumConfigurationCharacters) throw new InvalidDataException("Colony validation configuration is too large.");
            var configuration = JsonConvert.DeserializeObject<ColonyValidationConfiguration>(text, new JsonSerializerSettings
            { TypeNameHandling = TypeNameHandling.None, MissingMemberHandling = MissingMemberHandling.Error })
                ?? throw new InvalidDataException("Missing colony validation configuration.");
            Validate(configuration);
            return configuration;
        }

        internal static void Validate(ColonyValidationConfiguration configuration)
        {
            if (configuration == null) throw new ArgumentNullException(nameof(configuration));
            if (configuration.DlcMask < -1 || configuration.DlcMask > 31)
                throw new InvalidDataException("DlcMask requires -1 (unspecified) or 0..31.");
            var longRun = configuration.LongRun;
            var releaseRun = configuration.ReleaseRun;
            if (releaseRun && (!longRun ||
                configuration.Mode != "colony-owner" && configuration.Mode != "colony-owner-load" && configuration.Mode != "colony-vanilla" ||
                configuration.DlcMask != 0 && configuration.DlcMask != 1 || !string.IsNullOrEmpty(configuration.Scenario)))
                throw new InvalidDataException("ReleaseRun requires LongRun, a supported colony/floor mode, DlcMask 0 or 1 and no scenarios.");
            var maximumFrames = releaseRun ? MaximumReleaseRunFrames : MaximumLongRunFrames;
            var maximumTimeout = releaseRun ? MaximumReleaseRunTimeoutSeconds : MaximumLongRunTimeoutSeconds;
            if (configuration.Mode == null || !Modes.Contains(configuration.Mode, StringComparer.Ordinal) ||
                configuration.CompletedFrames < MinimumFrames || configuration.CompletedFrames > maximumFrames ||
                configuration.TimeoutSeconds < MinimumTimeoutSeconds || configuration.TimeoutSeconds > maximumTimeout)
                throw new InvalidDataException("Unsupported colony validation mode or limits.");
            if (configuration.Mode == "colony-vanilla" ? (configuration.Floor.Length != 0) == (configuration.Scenario.Length != 0) :
                    configuration.Floor.Length != 0 && configuration.Mode != "colony-owner" ||
                configuration.Floor.Length != 0 && (Array.IndexOf(FloorArenaIds.All, configuration.Floor) < 0 || configuration.Scenario.Length != 0))
                throw new InvalidDataException("colony-vanilla runs one floor arena (f1..f5) or one vanilla-capable scenario; colony-owner may run one arena instead of scenarios.");
            static bool Code(string value) => value != null && value.Length <= 16 && value.All(c => c >= '0' && c <= '9' || c >= 'A' && c <= 'Z');
            if (!Code(configuration.StoryTraits) || !Code(configuration.Mixing) ||
                (configuration.StoryTraits.Length != 0 || configuration.Mixing.Length != 0) &&
                configuration.Mode != "colony-owner" && configuration.Mode != "colony-vanilla")
                throw new InvalidDataException("StoryTraits and Mixing are world-coordinate codes (0-9, A-Z) for a new colony-owner or colony-vanilla world.");
            if (configuration.Speed < 1 || configuration.Speed > 3)
                throw new InvalidDataException("Speed is 1 (normal), 2 (fast) or 3 (ultra).");
            if (!longRun && configuration.SaveBeforeResume && (configuration.Mode != "native-load-domain" && configuration.Mode != "colony-owner-load" || configuration.VanillaLoad))
                throw new InvalidDataException("SaveBeforeResume requires native-load-domain or a mod-owned colony-owner-load.");
            if (configuration.VanillaLoad && configuration.Mode != "colony-owner-load")
                throw new InvalidDataException("VanillaLoad needs the colony-owner-load mode.");
            if (configuration.VanillaChoice != "" &&
                (configuration.VanillaChoice != "enable" && configuration.VanillaChoice != "keep" ||
                 configuration.Mode != "colony-owner-load" || configuration.VanillaLoad || configuration.ReloadInProcess ||
                 configuration.SaveBeforeResume || configuration.OverwriteSave || configuration.Scenario != "" || longRun))
                throw new InvalidDataException("VanillaChoice needs a standalone colony-owner-load of an ONI save and either enable or keep.");
            if (configuration.OverwriteSave && (configuration.Mode != "colony-owner" && configuration.Mode != "colony-owner-load" || !configuration.SaveOnComplete))
                throw new InvalidDataException("OverwriteSave needs an owner colony and SaveOnComplete.");
            var validScenarioMode = configuration.Mode == "colony-owner" || configuration.Mode == "colony-vanilla" ||
                configuration.Mode == "colony-owner-load" &&
                (configuration.Scenario == "mixed-pipe-disconnected-save" || configuration.Scenario == "share-persistence");
            if (!string.IsNullOrEmpty(configuration.Scenario) &&
                (!validScenarioMode || configuration.Scenario.Split(',').Any(name => !Scenarios.Contains(name, StringComparer.Ordinal)) ||
                 configuration.Mode == "colony-vanilla" && !VanillaScenarios.Contains(configuration.Scenario, StringComparer.Ordinal)))
                throw new InvalidDataException("Unsupported scenario for this colony validation mode. Choose from: " + string.Join(", ", Scenarios) + ".");
            if (!longRun && (configuration.CompletedFrames > MaximumFrames || configuration.TimeoutSeconds > MaximumTimeoutSeconds))
                throw new InvalidDataException("More than " + MaximumFrames + " frames or " + MaximumTimeoutSeconds +
                    " seconds requires the explicit LongRun opt-in.");
            if (configuration.TelemetryIntervalFrames < MinimumTelemetryIntervalFrames || configuration.TelemetryIntervalFrames > MaximumTelemetryIntervalFrames)
                throw new InvalidDataException("Development telemetry requires " + MinimumTelemetryIntervalFrames + ".." +
                    MaximumTelemetryIntervalFrames + " native frames per line.");
            if (!longRun && configuration.TelemetryIntervalFrames != DefaultTelemetryIntervalFrames)
                throw new InvalidDataException("A development telemetry interval requires the explicit LongRun opt-in.");
            if (!longRun) return;
            if (!LongRunModes.Contains(configuration.Mode, StringComparer.Ordinal))
                throw new InvalidDataException("Long runs admit only " + string.Join(", ", LongRunModes) +
                    "; fixture and saved-colony replay scenes retain short exact evidence windows.");
            if (configuration.SaveOnComplete || configuration.SaveBeforeResume || configuration.VerifySaveIoRecovery ||
                configuration.VerifyNaturalAutosave || configuration.VerifyPersistentActors || configuration.VerifyLiveBreathing ||
                configuration.VerifyTransientParticles || configuration.SubnormalCarbonParticle || configuration.ReloadInProcess ||
                configuration.IdleReservoirLeaseOnly || configuration.PrivateOwnedLoadRejection ||
                // A colony-owner long run may start from a prepared save (the ten-cycle run).
                (!string.IsNullOrEmpty(configuration.LoadSavePath) && configuration.Mode != "colony-owner-load") ||
                !string.IsNullOrEmpty(configuration.PrivateFileProtocolAssemblySha256))
                throw new InvalidDataException("Long runs exclude fixed-window save, reload, actor, breathing and particle controls; " +
                    "natural autosaves still use the ordinary paired save path.");
        }
    }
}
