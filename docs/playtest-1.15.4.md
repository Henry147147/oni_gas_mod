# Mixed Atmospheres 1.15.4

The 1.15.4 hotfix at `783b93a` uses the four native libraries from the
live 1.15.2 package at `5ac041b`. The 1.15.3 performance work stays
in private testing. Solver arithmetic, save format and colony settings are
unchanged. Existing excess gas and heat remain in the colony.

## Conduction Panel

The game uses a 10 kg liquid pipe. A mixed packet can be slightly heavier
than the amount shown to the player. Taking only the displayed mass left
a tiny remainder, and a full outlet could still accept a tiny delivery.
When ONI rounded the panel body temperature it could debit more heat than
the remaining liquid carried. The panel now uses the [whole-packet
rule](mixed-pipes.md#throughput) and limits the energy message for both
sides of the exchange.

On Linux ONI 766861 with Rephysicalized loaded first, evaporation below
boiling on and gas source energy set to Real physics, the original code
failed in `ColonyPipeSpecialEdges.Conductive` at −82 K on a 350 K trace
of 99% water and 1% polluted water through an 80 K panel. The fixed
panel returned the trace at 80.000005 K with zero pipe energy residual.
A 2 kg packet filled the remaining space in an 8 kg outlet without
leaving liquid in the inlet. A full outlet kept the next packet upstream.

## Wheezewort

A wild plant in a new room with oxygen and carbon dioxide returned the
gas it consumed even before this fix. [Reloading during an exhale](colony-owner.md#wheezewort-exhalations)
could lose the plant's record of which gas it had already sent, while the
save retained both the stored gas and the queued exhale. The fix restores
the tag when the queued emission is bound to the live plant.

The November 19 Spaced Out! test colony has 14 pending Wheezewort
emissions on load. The largest is 0.17 kg. In a prior Windows game run
under Proton, seven plants had pending emissions over 10 kg by the first
autosave. Rephysicalized was absent. Comparing the same input at owner
frame 101524 and the manual saves at frame 101826 gives these changes
in the cumulative ledger for all sources in the colony.

| Gas injected, kg | Before | 1.15.4 |
| --- | ---: | ---: |
| Oxygen | 3414.504 | 143.953 |
| Carbon dioxide | 1231.216 | 115.090 |

The earlier run is in `artifacts/acceptance/b2e03e4/runs/patch-verified-02/windows-meteor-reload`.
The fixed replay is in `artifacts/v1.15.4/proton-meteor`. Its current-build
managed and Windows native libraries match the release. The comparison
uses the injected mass counter for each species, counting both terms
of each saved ledger value. It measures total injections, including gas
recirculated by machines. Neither the reporter's save nor their crash
stack was available.

## Verification

The release packager verified both platforms for 744825, 763796, 764025,
764961, 766087 and 766861. All 63 manifest entries matched the manual ZIP
and the native and third-party directories matched 1.15.2. Local evidence
is under `artifacts/v1.15.4/`, including `game-before`, `game-after`
and the package at `783b93a/`.

Windows under Proton loaded the original colony twice, including a trip
through the menu. All 14 saved callbacks rebound, none were dropped, and
the restored owner image reencoded exactly. In the second autosave at
frame 101776 all 14 pending exhalations were below 0.17 kg. The older
run at the same frame still had a pending exhalation above 11 kg.

The Linux release folder passed both scenarios with Rephysicalized
(Workshop file published December 1, loaded first), including a second
attempt to exhale before the first receipt. Only 0.125 kg of oxygen
entered the room and no gas remained in storage. The game saved at
frame 233. See `linux-release/result.json`. The host build passed all
96 native tests and the managed suites. The full release tier and
the six-build in-game matrix were not repeated for this hotfix.

The Windows build step passed 97 native tests under Wine. The Python
suite ran 644 tests with four Windows-only skips. These build checks
used the development tree. The packaged game runs above used the
previously released native libraries.

Steam published [1.15.4](https://steamcommunity.com/sharedfiles/filedetails/?id=3842047795)
on December 20 at 17:56:20 UTC. Both the uploader and a separate status
check downloaded the public file and verified it against the release
folder. The upload record is in `783b93a/workshop-upload/record.json`.
