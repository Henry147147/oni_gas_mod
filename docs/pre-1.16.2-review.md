# Mixed-fluid and performance checks ahead of 1.16.2

The initial checks used game code at `af7af35` and test update `12638f9`.
The [follow-up](#follow-up-on-transport-and-test-speed) covers `39d6c9e`.
These development checks used ONI 766861 while
[1.15.4](playtest-1.15.4.md) was public. See the [1.16.2 release checks](playtest-1.16.2.md).
The [private 1.16.1 checks](playtest-1.16.1.md) used the public native
libraries. This review exercises the development native backend.

## Temperature edits

The sandbox heat brush replaced each cell with a copy of its displayed
element. Heating a mixture erased the other gas or liquid. The debug
painter uses the same mechanism even when only temperature is selected.
The fix uses each constituent's mass and heat capacity to calculate the
change in energy. ONI still handles the brush limits and acknowledges
the edit. Explicit debug element and mass replacement still works.

The [game scenario](../managed/MixedAtmospheres.Oni/ColonyScenarios.SandboxHeat.cs)
is `sandbox-heat-mixture`. In the first failing run, heating 1 kg of oxygen
mixed with 250 g of carbon dioxide erased the carbon dioxide. Heating
400 kg of water mixed with 4 kg of polluted water erased the polluted
water. The callback was still pending when that run attempted cooling.
The final scenario waits for
the game to acknowledge each stroke. It compares both species before and
after each edit, including an attempted duplicate stroke, a 6 K increase,
a 3 K decrease and a separate 322 K to 1 K cooldown. It checks the energy
change, the mass and energy ledgers and both debug paint modes.

- Base game on Linux passed all ten checks and saved the colony.
- Linux with all five gameplay DLCs passed the eight sandbox checks and
  thirteen DLC checks on nine worlds before the debug painter change.
- The Linux game loaded Rephysicalized first. Evaporation below boiling
  was on and gas source energy was set to Real physics. After the wild
  Wheezewort exhaled, room oxygen changed by less than a milligram and
  carbon dioxide stayed at 480 g. Uprooting and immediate deletion each
  released a pending 125 g exhale once. The panel refused
  to overfill the outlet and cooled the mixed trace to 80.000005 K.
  The gas in the pipe lost 767.404 J and the wall gained the same amount.
  All 28 checks passed and the game saved at frame 406.
- The Linux player loaded the nine-world colony, returned to the menu and
  loaded it again. The harness verified the DLC requirements and restored
  owner state, including a byte-for-byte re-encoding.
- The Windows game under Proton generated nine worlds with all five
  gameplay DLCs. It passed thirteen DLC checks and all ten temperature
  checks and saved at frames 4 and 56. The host verified the saved file
  against the harness digest.

To repeat the combined Linux check, use a fresh output directory and the
[loopback-only game environment](steam-offline-playtesting.md#network-isolation).
The wild plant scenario selects both reported settings before the other
scenarios run.

```sh
tools/game_slot.sh low python3 tools/oni_headless.py run \
  --package "$PACKAGE" --mode colony-owner --dlc-mask 0 --gpu-display :99 \
  --extra-mod-first local/other-mods/src/Rephysicalized --speed 3 \
  --scenario wild-wheezewort,wheezewort-removal,mixed-conduction-panel,mixed-pipe-trace-contact,sandbox-heat-mixture \
  --save-colony --output "$OUTPUT"
```

## Performance

The [speed table](performance-acceptance.md#the-tests) now shows wall time
and the ledger and projection stage separately. The earlier owner timer
stops before preparation of the cell readings used by ONI. Unchanged blocks
now copy readings directly into the final arrays. Changed blocks reserve
space using the last publication. The loop that selects the displayed
fluid also gathers the constituents. The owner test compares views,
readings, constituent data and save bytes across 25 publications with
and without reuse.

Both halves of the Ryzen 9 5900X were reserved for four Linux runs on CPUs
12–23, in baseline, candidate, candidate, baseline order. The input was the
[November 22 capture at current defaults](playtest-1.15.3.md#how-to-reproduce)
with `MA_COLONY_STAGE_LOG=1`, twelve workers and 300 ticks including
20 warmup ticks per run. All four finished at `d3253b7832e9bcae`.
Times are means in milliseconds per tick.

| Run | Simulation before projection | Ledger and projection | Replay wall |
| --- | ---: | ---: | ---: |
| Baseline 1 | 58.431 | 4.567 | 66.290 |
| Candidate 1 | 59.224 | 4.304 | 66.639 |
| Candidate 2 | 58.540 | 4.174 | 65.679 |
| Baseline 2 | 57.947 | 4.499 | 65.906 |

Ledger and projection time fell 6.5% from 4.533 to 4.239 ms. Elapsed time
per tick was effectively flat at 66.098 and 66.159 ms. The simulation
portion averaged 1.2% slower. This comparison does not establish a game
speed improvement. The target of sustained 3× remains open.

Three additional regression cases matched the baseline's final fingerprints.
A game ran alongside part of the candidate timing window, so use those
runs for correctness and for locating expensive work. In the full Spaced
Out! replay a 1,553-cell region averaged 51.1 accepted intervals and
59.6 attempts per tick. Pressure and transport took 39.4 and 33.6 ms
respectively. The next useful experiment is to measure the cost of rejected
attempts separately in that region, then check what work can be reused
when a shorter interval retries from the same starting state. In the
industrial case the slowest region averaged only 2.05 intervals. Keep it
as a separate comparison. No solver arithmetic, settings, gates or
checkpoint format changed.

## Replay and save reliability

The [replay reader](../native/src/oni_colony_journal.hpp) now stores heat
entries in the ordered batch used by the backend. It previously kept a
vector of strings for every edit. The industrial replay's peak resident
memory fell from 1,101,952 KiB to 485,096 and 486,052 KiB in two repeats.
This affects the offline tool. The [replay self-test](../native/tests/oni_colony_replay.cpp)
checks precise values, order, activity flags, branch selection, malformed
rows and transfer payloads.

One optimized run with the compact reader and before the projection change
aborted with `corrupted size vs. prev_size`. The next two runs of that
executable and six runs of the candidate with the allocator cache disabled
and varied memory fill patterns returned `6324390684e93265`. AddressSanitizer
and UndefinedBehaviorSanitizer returned the same result on two 300-tick
runs, including the final code. ThreadSanitizer reported no race in 38-
and 145-tick runs. The optimized and thread-checked 145-tick runs both
finished at `429c498b25c4ee24`.
The [earlier replay failures](playtest-1.15.3.md#patch-checks-and-open-issues)
remain relevant. No cause was established. Repeat on a second host with
a debugger before treating the development native libraries as cleared
for a public release.

The [earlier frame-four save failure](dlc-compatibility.md) did not recur
in the nine-world sandbox checks. If a save rejects an invalid activity
clock again, the diagnostic reports the cell, frame, times, actor and
wall state before returning the error. The validity check is unchanged.

One further code review finding needs a reproduction. A submerged
decomposing body can issue a whole-cell replacement when it pollutes
water. A mixed cell could lose other fluids. Test both the occupied cell
and a neighboring water cell with a trace gas and a second liquid. Any fix
must convert the actual water once and retain the other materials and germs.

## Build verification

- The full Linux build passed 96 native tests and the managed suites,
  including 93 integration tests and 253 snapshot and message checks.
  Of 651 Python tests, 647 passed and four require Windows and PowerShell.
- The installed Linux game contract checked 3,099 dependencies with
  zero differences.
- The Windows patch build passed 97 native tests under Wine and the
  installed-game checks. The acceptance selection was `windows-build`
  only, recorded in `artifacts/acceptance/af7af35/runs/patch-1162/`.
  The full patch and release tiers and a native Windows game run remain
  open.

## Concurrent saves in the test harness

The first sanitizer run of the owner test failed the combined frame and
save-count assertion. A diagnostic repeat (`as-count-17.log`) reproduced
the failure with a healthy owner. All 400 frames completed, but only seven
save attempts ran before the submitter exhausted the queue. The test needs
at least 16. Each save attempt now lets the submitter start up to 20 frames.
The submitter can still race the checkpoint between the worker going idle
and the save taking the locks. The control still restores every image.
It reports the count separately from a failure of the simulation.

After the test-only change at `12638f9`, the owner test passed with
66 snapshots on Linux, 353 under Wine and 31 under AddressSanitizer and
UndefinedBehaviorSanitizer. Twenty more sanitized `--activity-only`
runs passed with 20 to 223 images each.

## Evidence

Local evidence is under `artifacts/performance/dec20-1162/`. The relevant
folders and files are `clock-v7-sandbox`, `base3`, `v7-2`, `v7-menu`,
`real-settings`, `win-31`, `last-industrial`,
`before`, `after`, `paired-*`, `compact-*`, `stress-*`, `asan-*`,
`tsan*`, `as-final-*`, `as-count-*`, `save-fix.log` and `full.log`.
Game saves and private captures stay outside version control.

## Follow-up on transport and test speed

When only one group of faces is active, local transport reads it directly.
Each face uses the kernel's 32-bit index. Single-phase donors skip
the two-phase allocation work. A cell's four sides still contribute in the
same order. The colony backend skips redundant reading lookups and mass
retries and finds germ cells during the opening carrier scan. It retains
the independent final audit. The pipe heat hook reuses the buffers for up
to 4,096 rows. Larger scans still replay every contact and discard their
oversized storage afterwards.

The [hook tests](../tools/ColonyConduitHookTests/PipeContactScratchTests.cs)
exercise 4,098 rows, shared bodies, failed batches, stale finalizers, reset
and failed restoration. The [runner tests](../tools/tests/test_local_build.py)
cover the scheduling and build dependencies. The [comparison tests](../tools/tests/test_compare_mac.py)
reject missing tests, changed arguments, differing output and identical
failures in both builds.

On this host the verification phase of `tools/build.py` took 242.10 s at
`2394ecf` and 109.76 s with the new scheduling, a 54.7% reduction. The two
runs used the same native binaries, updated managed sources and tests,
the same installed game and `CTEST_PARALLEL_LEVEL=8`. Both passed all 96
native tests, ran 658 Python tests with four skips and emitted the same
946 lines beginning with `PASS`. The comparison excludes CMake compilation.
Other work ran on the other CPU half. The new run used more CPU time
(822 versus 752 user seconds) and higher peak memory as measured by
GNU time (1,578,816 versus 1,241,324 KiB).

The [paired comparison](performance-acceptance.md#faster-local-verification)
ran 65 checks from each of two clean Linux builds, including the Python
Maxwell–Stefan wrapper. All matched in 253.02 s. Only the oracle's two
wall times were ignored. Both builds used GCC 15.2, Release without IPO
and `-O3 -g1 -fno-omit-frame-pointer -Wno-error=array-bounds -DNDEBUG`.
The warning exception allowed GCC to compile the old four-entry sort.
The candidate built without that warning. The separate production build
kept IPO and the project's usual warning policy. It passed all 96 native
tests, the managed tests and 658 of 662 Python tests. The four Windows
checks were skipped on Linux.

GCC's incremental LTO cache gave byte-identical executables on this host.
Repeated links of the same game-kernel test fell from 15.01 s to 2.74 s.
After the actual `oni_colony.cpp` edit, linking the colony benchmark took
11.48 s with the cache versus 11.66 s without. The build defaults are
unchanged.

The Linux player repeated the combined check with Rephysicalized and
both reported settings. It also ran `mixed-pipe-cold` and
`mixed-pipe-thermal` immediately before the sandbox test. All 39 checks
passed. The five-gas mixture
lost 48,763.52 J to its cold pipe and the two-gas mixture gained
90,674.75 J from its hot pipe. Both reached their expected equilibrium.
The same game save restored at frame 1,606. The harness verified the
return to the menu, a second load and the re-encoded owner state.

At `39d6c9e` all twelve `tools/colony_speed.py --regression` cases matched
their reference fingerprints and passed the mass and energy checks. These
runs shared the machine with other verification. Use them to identify
expensive cases. In the November 17 replay the slowest region had 15,377
cells and averaged 31.68 attempts for 24.87 accepted intervals per tick.
The corresponding Spaced Out! region had only 1,553 cells and needed 59.58
attempts for 51.10 intervals. Pressure and transport still account for most
of the time in each region. Computing each pressure face product once in
the cached solver gave no consistent improvement and was discarded.

The Windows build passed 97 native tests under Wine, the managed hook
tests and 3,099 contract checks against build 766861. The Windows game
under Proton generated nine worlds with all five gameplay DLCs active.
It passed 35 checks in `dlc-fluid-readers`, `mixed-conduction-panel`,
`mixed-pipe-trace-contact` and `windows-contact`. The pipe test recorded
1,780 timed contacts with zero exclusions, carrier mismatches or
unsettled contacts. The saved file matched the harness digest. A run on
Windows itself remains outstanding.

### Isolated replay timings

The production benchmarks at `2394ecf` and `39d6c9e` ran in baseline,
candidate, candidate, baseline order. Each run reserved both CPU halves
and used CPUs 12–23, twelve workers and `MA_COLONY_STAGE_LOG=1`. The
November 22 case used the same 300 ticks and settings as above. Spaced
Out! used the first 155 ticks of `spacedout-full`, including ten warmup
ticks, and the recorded settings. Times are milliseconds per tick.
Transport is for the single most expensive region. The two cases ended
at `d3253b7832e9bcae` and `6e2c1ab0dfa9ebb9` on every run.

| Capture and run | Ledger and projection | Transport | Mean replay | p95 replay |
| --- | ---: | ---: | ---: | ---: |
| Nov 22 baseline 1 | 4.329 | 3.501 | 66.508 | 79.203 |
| Nov 22 candidate 1 | 3.935 | 3.124 | 65.316 | 81.988 |
| Nov 22 candidate 2 | 3.872 | 3.114 | 65.837 | 79.851 |
| Nov 22 baseline 2 | 4.280 | 3.321 | 66.156 | 80.062 |
| Spaced Out! baseline 1 | 3.322 | 28.847 | 114.343 | 139.961 |
| Spaced Out! candidate 1 | 2.980 | 28.601 | 113.427 | 146.535 |
| Spaced Out! candidate 2 | 3.112 | 29.289 | 115.388 | 147.279 |
| Spaced Out! baseline 2 | 3.374 | 29.879 | 116.546 | 146.661 |

Across the two runs per version, mean replay time fell 1.1% for the
November 22 capture and 0.9% for Spaced Out! Ledger and projection time fell 9.3% and
9.0%. The mean of the runs' p95 times rose 1.6% and 2.5%. These short
runs show a repeatable saving in preparing cell readings. The total tick
improvement is small, and the results do not establish smoother frame
times or sustained 3× play. The comparison does not measure the managed
pipe hook's effect on game speed.

Local logs and results are in `artifacts/performance/dec20-speed/`.
Use `verify-old`, `verify-new`, `full-final`, `mac-compare`, `lto-test`,
`lto-change`, `real-speed`, `real-reload`, `regression`, `paired-*`,
`space-pair-*` and `win-speed`. The Windows build record is under
`artifacts/acceptance/39d6c9e/`. Only the Windows build step of the patch
tier was selected.

## Paused heat and companion mods

A running Polymer Press can leave heat queued until a cell can accept it.
Wheezewort removal and rocket cleanup both settle pending fluid work while
time is stopped. Waiting for every heat edit in the colony can therefore
fail an unrelated removal.

With Rephysicalized and seven other mods on a nine-world colony, the
`rephysicalized,dlc-fluid-readers` batch failed at frame 337 on Linux,
Moono and the Windows game under Proton. The Electrobank check stopped
time with nine heat edits queued under the press. A trace showed the three
pending receipts clearing in the first pass. All nine heat edits remained
through 64 attempts. Running the 13 DLC checks without the press passed.

The native backend now identifies a queue consisting entirely of heat that
it tried and could not place at zero time. The barrier publishes the other
work and checks the callbacks. It can then leave those heat edits for a
later step. A new edit invalidates the check. Rocket retirement still
refuses heat within the retiring region. No new field is saved.
The native Linux and Windows tests verified that a cold restore preserved
two merged 5 J edits, applied exactly 10 J on the next tick and left no
second credit.

The private builds passed all 25 checks in the original failing batch on
all three players. The Linux save loaded cold and again from the main menu,
matched the encoded state and advanced 300 more frames. The original
Wheezewort report had no save. We did not reproduce runaway oxygen, and
the shared code path alone cannot establish the cause of that report.

### Rephysicalized oxygen and load order

Each oxygen request owns its reservation. A later request used to delay
expiry of all older ones. An expired receipt could clear a newer reservation
and credit oxygen twice against the same storage space. The corrected
ledger expires each request independently and returns late deliveries to
their cell. The standalone tests cover out-of-order receipts, continuous
traffic, multiple expirations and a missing consumer.

Two local Rephysicalized builds both identify themselves as 1.0.7. The
newer one defaults to no crop gas buffer. For the dedicated crop check
use `--rephysicalized-breathing-plants` with the staged companion.
The launchers write this option only in the disposable test profile.
All three players passed the 39 original report checks at the newer
defaults. With plant breathing on, they passed all 51 including the
dedicated machinery, pipe and plant checks.

On Proton, **put Mixed Atmospheres above Rephysicalized** in the Mods
menu. Each Rephysicalized build crashed in Harmony during its own
`OnLoad` even when it was the only installed mod. The
[earlier load-order controls](playtest-1.15.0.md#rephysicalized-first-on-the-windows-build)
explain why the Mixed Atmospheres guard must load first. These runs
cannot establish what happens on a native Windows PC.

### Test setup

On compact Spaced Out! home worlds, split the following batches into two
games so the last two rooms fit. Keep all five packs, the same eight
companions and every assertion across the two games. These are additional checks
outside the release plan.

- `wild-wheezewort,wheezewort-removal,mixed-conduction-panel,mixed-pipe-trace-contact,mixed-pipe-cold,mixed-pipe-thermal,sandbox-heat-mixture`
- `rephysicalized,dlc-fluid-readers` with plant breathing enabled

The suit test now finishes spawning the equipment before equipping it.
This removed a duplicate oxygen provider assertion on all three players.
The DLC receipt checker also distinguishes Moono from Linux Unity even
when both report the same platform.

Two other problems depended on scenario order. Both fixes are confined
to the test harness.

- The panel test enables evaporation below boiling and real gas source
  energy. A subsequent storage test inherited these settings and measured
  about 11.945 kg of liquid water after releasing 12 kg. Germ checks also
  failed. Removing all five companion mods gave the same result. Restoring
  the pinned values between scenarios brought the measured liquid back to
  12.000007 kg. All 28 checks passed with the five mods. The release batch
  in its usual order also passed all 47 checks with them.
- A five-scenario colony exposed oxygen refunds during the Bionic tank
  test. In one trace the tank drew 1.6 kg once while two earlier 4 g
  transfers returned to the room. The apparent loss was 1.592 kg.
  With Rephysicalized present, the test settles outstanding work at zero
  time before taking the baseline. Both repeats passed all 39 checks.
  The frame numbers and acceptance limits are unchanged.

The separate Fans companion tried to rotate an animation controller
missing from the Wall Fan tile. A private companion build guarded that
operation and kept the rotation event. Its Linux run passed 23 fan checks
and saved twice. This fix belongs to the companion and is outside the
Mixed Atmospheres package.

### Startup failures

Game package `c7aedc1` passed 185 of 188 steps. Two Moono launches crashed
during .NET garbage collection and a third stalled at the splash screen.
One independent repeat also crashed during collection. In two of the
three dumps neither native mod library was mapped. Both short and full
post-game waits preceded crashes. All missing gameplay checks passed in
separate repeats, including the third building survey. The failed attempts
stay in the original results. The private test host also returned incorrect
bytes from independent memory checks. These results are provisional and
do not establish the cause of each process failure.
