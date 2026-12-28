# Mixed Atmospheres 1.16.5

The [Steam Workshop](https://steamcommunity.com/sharedfiles/filedetails/?id=3842047795)
serves `4e12264`. The [verified update](#workshop-verification) replaces
[1.16.3](playtest-1.16.3.md#workshop-verification) and includes the
[1.16.4 performance work](playtest-1.16.4.md). Existing colonies keep
checkpoint format 32. Back up your save and keep the same packs enabled.

## Ranching and automation

Aim a little above **50% hydrogen by moles** in the tiles where Dreckos
climb. The share varies with height. Oxygen can make up the rest so
Mealwood and Bristle Blossom can grow if their other needs are met.
Both regular and Glossy Dreckos regrow scales at or above 50%.

Under **Automation**, each Share Sensor unlocks with its corresponding
Element Sensor. Select the building, choose the element and set **Above**
or **Below** and a percentage. Gas uses mole share. Liquid uses mass
share among liquids. Hover over a mixed liquid or select the tile to
see its composition separately from how full the tile is.

## Reproduction and regression tests

The [four gameplay scenarios](colony-owner.md#scenarios) run in ONI.
The first three are in batch `b7`, and the two DLC critters are in `x54`.

- **`ranch`**. Scale growth used the single element displayed by the grid.
  Oxygen outweighs hydrogen at equal mole counts. Before the fix a sheared
  Glossy Drecko at 50.8318% hydrogen gained no scales while both crops grew.
  The Linux package test saw scales regrow at 54.12% for a Drecko and
  53.31% for a Glossy Drecko while both plants gained maturity in the same
  lit room. Adding oxygen brought both below 45% hydrogen and growth stopped.
- **`share-sensors`**. ONI excluded the mod's sensor from the logic element
  picker and its threshold label lacked a string key. The old screen showed
  `Current MISSING` and no selectable row. The test selects both buildings,
  clicks Hydrogen and Water through the game's picker callbacks, checks
  labels, research, Copy Settings and automation ports, then dilutes the
  mixtures. Hydrogen falls from 40% to 20%. Water rises from 30% to 50%.
  The initial hover reads 30% water and 70% brine at 8.82% liquid fill.
- **`liquid-lock`**. A submerged passage between oxygen and hydrogen at
  equal pressure passed before and after the fix. In 100 frames, 0 kg
  crossed the seal. A water lock holds about 10 kPa per tile of water
  height. Use an airlock against vacuum. The [pressure limit](starting-air.md)
  and fluid solver are unchanged.
- **`critter-air`**. A Beeta missed CO₂ above a shallow film displayed
  as water. A Parrotfish rejected 2.451 kg of oxygen where the grid displayed
  CO₂ and accepted 1.470 kg where the grid displayed oxygen. The Beeta now
  detects the gas above the film. The fish checks the actual oxygen mass
  against its existing 2 kg minimum. All three cases failed before the fix.

## Verification

The packaged mod passed all 25 new checks on both Linux and the Windows
player under Proton with all five packs enabled on ONI 766861. Both saves
loaded again in fresh processes and after a return to the main menu.
The package also passed all 12 dependency comparisons and all 12 save,
load and menu reload checks across builds 744825, 763796, 764025, 764961,
766087 and 766861. Windows gameplay used Proton throughout.

Native tests passed on Linux (96), Ubuntu 22.04 (96) and Windows under
Wine (97). The managed suites passed, including 60,000 reading comparisons
and 528 extended cases with the original references. The Python suite
ran 683 tests with four skips. All 12 colony checks passed.

The patch run added `ranch`, `share-sensors`, `liquid-lock`, `critter-air`
and `starting-air` on top of the default batches and passed 15/15 steps.
The full release run finished **189/190** with no skips. Its recorded
result remains `tier_passed=false`.

| Player | Steps passed | Scenarios passed | Assertions passed |
| --- | ---: | ---: | ---: |
| Linux | 83/83 | 156/156 | 849/849 |
| Windows under Proton | 19/20 | 46/47 | 268/269 |
| Moono | 87/87 | 155/155 | 840/840 |

The Linux and Moono ten-cycle runs each completed 30,033 frames with ten
autosaves, no simulation fault and no skipped relaxations.

### Windows suit check

In `windows-b3` the unsuited duplicant ended the 40-tick CO₂ exposure
with 96.7 breath. The check requires less than 95. The game reported
zero oxygen. The suited duplicant retained 100 breath and used 0.8 kg
from its tank. Three unchanged repeats passed with 94.7 for the unsuited
duplicant. The repeats have separate records.

The original colony's second duplicant had the Swimming skill. A private
diagnostic loaded a copy of that starting save and moved all three
duplicants into the same natural CO₂ pocket with breath set to 100,
just before the breathing update. The swimmer's maximum was 200. During
the transition to holding breath, only the swimmer gained two points.
All three then lost 0.9091 points per second. After 40 ticks the swimmer
had 96.7273 and both others had 94.7273. This reproduces the failure
without a suit or any oxygen supply. The fixed cutoff assumes the test
starts at full breath. The submerged check in `hazards` makes the same
assumption. No gate inputs or bounds changed.

## Workshop verification

Steam published 1.16.5 on 2026-12-28 at 12:23:18 UTC. The uploader and
a separate `python3 tools/workshop.py status --package` download both
matched the tested folder file for file. The Workshop ZIP is 48,563,910
bytes with SHA-256
`c4ed95defcb67d3a9875bc047857bbc17ccb5fbda80fdd1989f715d8f0b91449`.
The upload record is in `artifacts/workshop/20261228T122252Z-1.16.5/`.

## Package and evidence

The private share has `releases/1.16.5/MixedAtmospheres-1.16.5.zip`,
the unpacked folder, change note and checksum. The staged copy matched
the tested files and passed ZIP integrity verification. ZIP SHA-256
is `ab4a343341f93a2476fc9b326a913dee8457dd151cff11243eaabbad2f668a67`.

The initial failures are in `artifacts/v1.16.5/{red,dlc-red}`. The
package, reload matrix, `capacity-trace2`, Workshop dry run and
`release-evidence.json` are in `artifacts/v1.16.5/4e12264/`. The original
summaries and repeats are in `artifacts/acceptance/4e12264/runs/` under
`patch-v1`, `release-v1` and `suit-repeat1` through `suit-repeat3`.
