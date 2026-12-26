# Mixed Atmospheres 1.16.3

[Steam Workshop](https://steamcommunity.com/sharedfiles/filedetails/?id=3842047795)
has served `eee8367` since 2026-12-26 12:34 UTC. The uploader and a
second public download verified every file against the tested folder.
See [Workshop verification](#workshop-verification) for the release results.

Existing Mixed Atmospheres saves use the same checkpoint format (32).
Keep the same
gameplay packs enabled and back up your saves before updating.

## Player reports

- **Evacuating a pool.** In two half-full water cells the old solver
  retained all 10 g of oxygen per cell for 600 ticks with the pump four
  cells above. The pump now collects 9.85 g per cell and the existing
  trace sink accounts for the rest. Only exposed gas over liquid at
  insufficient pressure can expand into an empty cell. The control also
  covers a blocked face, germs, energy and restart.
  [How the pool exchange works](../native/MAC_GAME_KERNEL.md#gas-trapped-at-a-pool-surface-during-evacuation).
- **Chlorine traces.** Joining 0.9 and 0.1 kg can display a full 1 kg
  outlet while leaving a tiny gap in the internal total. Pumps and
  filters used to accept another trace there. A reservoir could also add
  1 kg on top of a trace too small to affect a double sum. The new
  checks stop at capacity and preserve the trace for later delivery.
  The tests reproduced overfill. We have no matching player log or save
  that connects it to the reported crash.
- **Duplicate buttons.** Rebuilding the menu could leave a clickable
  Atmospheres entry with no live callback registration. The old click
  raised `KeyNotFoundException`. Repeated setup now keeps one working
  entry and preserves other mods' controls. The menu checks ran against
  all six supported builds for both platforms.
- **Incomplete install.** A missing or empty native file now identifies
  its path and explains how to force an update. This safeguard runs when
  the mod loads. We could not reproduce a stalled Workshop download.
- **Reading mixtures.** Gas and liquid names are bold and 15% larger on
  hover and on selected tiles. Quantities, warnings and trace rules are
  unchanged. Four Linux hover screenshots covered traces and UI scaling
  through 125%. The [three design options](gas-ui/index.html) are
  examples for feedback.

## Short measurements

The native comparisons below used the November 22 owner capture with
12 workers, 60 frames, 10 warmup frames, one flow part and a 1 mg trace
cutoff. All optimization builds reproduced the pool fix's final owner
fingerprint `76cd3f5a724bd195`. Numbers in each row come from adjacent
runs. The host shared CPU resources with other verification work.
Compare each row separately. Stage times overlap across regions and
cannot be added to estimate frame savings.

| Change | Measurement (ms) | Before | After |
| --- | --- | ---: | ---: |
| Workers fill joined readings and constituents | Median logged join after warmup | 0.75 | 0.45 |
| Compute only the needed liquid volumes | Mean summed interface time | 8.040 | 7.838 |
| Merge sorted liquid identities | Same | 8.988 | 8.884 |
| Register each cell's correction neighbours once | Same | 9.431 | 8.535 |
| Reuse two limiter trials per worker | Same | 8.275 | 7.913 |
| Initialize cell views on their workers | Mean ledger and projection | 4.715 | 4.325 |
| Skip clearing fully overwritten factor entries | Mean summed pressure time | 20.222 | 19.399 |
| Skip the zero-pressure matrix product | Same | 21.956 | 18.942 |

Caching the elimination paths sped up a repeated fixed matrix but cost
extra memory and increased summed pressure time from 22.369 to 24.679 ms
in the colony replay. We discarded it. Caching the forward sweep's
quotient separately changed the median solve by less than 0.001 ms
and was also left out.

Two saved colonies provided 470 and 556 pipe packets. In seven batches
of 50,000 whole-packet transfers, moves to empty pipes went from
128.2 to 23.3 and 133.1 to 22.8 ns. Moves into occupied pipes went
from 4,048.8 to 1,235.4 and 1,322.7 to 251.7 ns. For 13 detail rows
and 22 cached labels, indexing once and using typed layout setters
reduced name reads from 330 to 22. The managed benchmark measured
14.702, 8.422 and 1.672 µs per refresh across the two changes, with
31,914, 5,176 and 3,256 bytes allocated. These isolated .NET measurements
exclude Unity rendering, row formatting and the rest of the game.

## Paired full-colony replay

We reserved both CPU halves and pinned 12 workers to CPUs 12–23 on
the Ryzen 9 5900X. We ran 120 frames, discarded 10 warmup frames and
used the same capture and settings as above. The order was 1.16.2,
pool fix only, candidate, candidate, pool fix only, 1.16.2. Each entry
is the average of two runs, including the two per-run p95 values.

| Native replay (ms) | 1.16.2 | Pool fix only | 1.16.3 |
| --- | ---: | ---: | ---: |
| Mean owner tick | 59.126 | 58.524 | 57.647 |
| Owner p95 | 74.862 | 74.722 | 72.582 |
| Mean wall time per tick | 66.011 | 65.091 | 63.742 |
| Ledger and projection | 3.915 | 3.730 | 3.096 |
| Summed interface | 7.602 | 7.620 | 6.281 |
| Summed pressure | 18.090 | 17.749 | 17.216 |

Mean owner time fell 2.5% against the previous release and 1.5%
against the pool fix alone. End-to-end replay time fell 3.4% against
the release. All four runs with corrected physics ended at
`dcdb1142efa31d4b`. The two previous-release runs ended at
`b7660fa27a2deb65`. This is one window of one colony. It does not
establish a speed limit or sustained 3× in the player.

## Verification

The [two changed regression fingerprints](performance-acceptance.md#pool-evacuation-and-the-1163-reference)
were reviewed with the pool fix alone and then repeated with the
performance changes. Inputs, tolerances and the checkpoint format stayed
fixed. Each clean solver comparison matched all 65 registered outputs.

### Linux game timing

On ONI 766861 with Spaced Out enabled, both shipping packages loaded a
copy of the same November 22 colony and advanced 300 frames at the 3×
button setting. Both CPU halves were reserved, and the player ran on
CPUs 0–11 with vsync enabled. The first 150-frame window includes a
pause. The next 150 frames (210970–211119) ran continuously.

| Unpaused window | 1.16.2 | 1.16.3 |
| --- | ---: | ---: |
| Mean simulation tick | 110.7 ms | 106.1 ms |
| Simulation p95 | 174.1 ms | 168.2 ms |
| Maximum simulation tick | 208.1 ms | 398.4 ms |
| Game seconds per real second | 1.392 | 1.442 |
| Mean real rendering frame | 21.12 ms | 21.30 ms |
| Reported FPS | 47 | 46 |
| Slowest rendering frame | 112 ms | 99 ms |

This single pair measures a 4.2% lower mean simulation time and a
3.4% lower p95. The worst simulation tick got slower. The mean
rendering frame did not improve. The game still spent 18.83 ms per
tick updating data and 4.45 ms copying to the game. Within the owner's
106.1 ms, flow took 86.6 ms. These are remaining costs, and the
measurements establish neither a maximum speed nor sustained 3×.

In two separate runs while other builds occupied the second CPU half,
1.16.2 averaged 194.8 ms at 30 FPS and 1.16.3 averaged 182.5 ms at
29 FPS. These runs had variable CPU contention. An earlier 1.16.2 run
with only the low half reserved averaged 116.3 ms at 45 FPS.

### Package and controls

The package at `f4a1830` passed all 12 game dependency checks across
builds 744825, 763796, 764025, 764961, 766087 and 766861. Both current
managed builds compiled without warnings. The oldest adapter reported
its existing System.Net.Http and System.IO.Compression reference
warnings. Linux production and the Ubuntu 22.04 compatibility build
each passed 96 native tests. The Windows build passed 97 under Wine.
The Python suite passed 674 tests with four skips. The patch run
matched all 12 colony references. On the November 17 storm replay
simulation p95 still reached 380 ms.

The private evidence is in `artifacts/v1.16.3/` and
`artifacts/acceptance/f4a1830/runs/patch-v1/`. The earlier manual ZIP
is archived in `/mnt/data/share/oni/playtest/1.16.3-f4a1830/`. Its SHA-256 is
`ab05b0280540df205f339e00e264775605a3b68bc203296ebb97fb2f2ca7cc2d`.

### In-game checks

The Linux patch batches covered 203 checks in 22 scenarios, including
mixed filters and pumps, heat, throughput and storage. The additional
Windows filter and pump batches under Proton covered 137 checks in ten
scenarios. All passed on 766861.

The Windows release package also ran with all five gameplay packs and
eight companion mods. A first combined test placed a gas pump for the
filter and a liquid pump before the isolated mixed-pump control. That
control checks global pump counts and requests. It saw four pumps
instead of two and eight requests from the earlier pumps during the
disabled interval. Running the mixed-pump control first with the same
package and the same six scenarios passed 67 checks, with no changes
to the assertions. It saved twice, ended at frame 431 and exited with
code 0. This test did not reproduce the exact reported chlorine crash.

The Windows meteor-edge colony restored at frame 101524, saved again,
passed its menu reload and left the original save untouched. Both
Moono batches passed (66 checks). The Linux and Windows run
(`patch-v1`, including the additional pump and filter batches) passed
10 requested steps. The Moono run (`patch-v2`) reused the verified
Linux build and passed all three requested steps. Their union covers
12 distinct steps on the same revision. Each summary reports
`tier_passed=false` because it covers only its selected platforms.
Neither run had a failed or skipped step. The full release tier and
long gates ran later on the final revision.

The Workshop dry run verified the staged folder and prepared the
upload file. This preliminary package stayed private.

## Private gas display follow-up

The [UI tab](settings.md#finding-the-settings) and all three layouts are
in the separate private build at `1bbc1aa`. The ZIPs, checksums and cropped
game screenshots are under `playtest/1.16.3-1bbc1aa` on the private share.
The final release includes this UI.

- Linux ONI 766861 passed all four tile-hover checks, including the exact
  threshold, just below the threshold and 125% UI scale. Chlorine remained
  in warnings when its trace row was hidden. At 125% the selected tile
  showed six gases in A, B and C. The first column layout overlapped on
  short rows. Fixed offsets in em kept the headings aligned with the values.
- Settings passed 626 checks. The 52 inspection and native-description
  cases passed on both platforms at 744825 and 766861. All 252 Linux
  snapshot checks and 66 Python acceptance harness tests passed.
- Formatting a three-gas hover, status and selection together in the managed
  test fixture took a median 7.43 µs for A, 7.35 µs for B and 8.28 µs
  for C across five warm runs of 10,000 iterations. These measurements
  exclude Unity rendering. See `artifacts/gas-ui/bench.log`.
- All 12 API comparisons matched. The oldest assemblies still emitted
  framework reference warnings. The two packages matched all 63 manifest
  hashes and retained the staged native libraries. The Windows installer
  passed in a disposable PowerShell profile on Linux. Windows gameplay and full-colony tests followed on the final package.
  Evidence is in `artifacts/gas-ui/1bbc1aa` and `artifacts/gas-ui/hover3`.

## Workshop verification

The Linux and Windows x64 release at `eee8367` includes all three gas
layouts with C selected by default. The UI tab controls the list length
and trace percentage. The manual ZIP is in
`/mnt/data/share/oni/releases/1.16.3/` and has SHA-256
`db740f7e751c80af5991e67bddb642e85769e7aef9473da53896de2c2f7cfff6`.

All twelve managed dependency checks matched across the six supported
builds. Linux production and the Ubuntu 22.04 compatibility build each
passed 96 native tests. Windows passed 97 under Wine. Both current-build
hook suites passed 28 checks. The Python suite passed 674 with four skips.
The long M2 and M3 grids, full M5 and both Riemann runs passed. M5's
finest grid measured 0.0091167 error and 2.87e-17 mass drift.

The release tier ran every step with no skips. The original result is
**187/188**, with `tier_passed=false` because of the Linux reservoir check
below. Linux passed 81/82 steps, Windows under Proton 20/20 and Moono
86/86. Across 347 scenarios, 1,885 of 1,886 assertions passed. Both
30,000-frame runs kept three duplicants alive, recorded 200 full timing
windows and ten autosaves each, and skipped no relaxations.

The shipping Windows package also passed 67 pump and filter checks with
all five packs, eight other mods and two saves. The storm save passed
the Windows menu reload at the meteor edge. The Workshop upload record is
`artifacts/workshop/20261226T123431Z-1.16.3/record.json`.

### Reservoir reader investigation

The combined Linux batch `linux-x27` passed 25 of 26 checks on its first
run. Two of three repeats passed all 26. In each failure the 4 kg reservoir
held three species and zero germs by the first inspection. The UI matched
that inventory on all 100 reads. The previous Workshop package at
`e510f5d` failed the same check on all three attempts. An additional
Windows/Proton run reproduced it, while the isolated Linux reader passed 5/5.

A diagnostic build recorded all three germ populations at admission
(0.25, 1e-240 and 0.125). The preceding retirement test had enabled
storage biology. Between render frames 25465 and 25471 a biology update
advanced the tick from 36 to 37. The exact death journal accounted for
each population. Both audits closed. Returning the fixture to its prior
mode after draining the store produced 26/26 twice, including a build with
only the cleanup change. The next biology test ran 32 callbacks. These
diagnostics are separate from the 1.16.3 package. The original failed
result, inputs and assertions are unchanged. Evidence is in
`artifacts/v1.16.3/eee8367/x27-evidence.csv` and
`artifacts/v1.16.4/x27/`.

### Colony performance

The four in-game runs used the shipping package on build 766861, requested
3× and retained the saves' two flow parts. Current new games use one.
The table excludes the first 150 frames and incomplete windows. Simulation
times are means of the full windows' tick means and p95s. Frame time is
Unity's mean real time per rendered frame. The November 22 run used CPUs
0–11 with the machine reserved. The other games used the whole machine.

| Colony | Player | Frames | Warm windows | Game speed | Tick mean / p95, ms | Frame, ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| November 22 | Linux | 300 | 1 | 1.314× | 119.6 / 190.7 | 20.58 |
| Industrial v4 | Linux | 2,100 | 13 | 2.959× | 32.68 / 36.09 | 18.01 |
| Spaced Out v3 | Windows/Proton | 900 | 5 | 2.511× | 59.48 / 91.04 | 16.55 |
| November 17 storm | Windows/Proton | 455 | 2 | 1.111× | 155.5 / 321.4 | 8.32 |

All four owners stayed healthy with no skipped relaxations. None sustained
3×. The game-free check covered 16 cases and matched all 12 fixed outcomes.
Five cases had a p95 estimate below 1×. The kernel differed from the
historical baseline, so the fixed-run timing comparison lacks a matched host.
The separate always-active profile 9 stress benchmark measured 257.44 ms per
frame on 100,209 cells and 5,147.48 ms on 250,566 cells. Pressure alone
averaged 3,979.49 ms on the larger case. Peak additional memory there was
2.276 GiB. Memory is a measurement, with no 2 GiB performance target.
The three disturbances recovered after 8.36, 6.99 and 36.49 seconds.
These stress timings miss the historical speed goals.

Private runs are under `artifacts/v1.16.3/eee8367/` and
`artifacts/acceptance/eee8367/runs/release-v2/`.
