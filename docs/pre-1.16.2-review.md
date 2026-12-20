# Mixed-fluid and performance checks ahead of 1.16.2

The game code at `af7af35` and test update at `12638f9` are on `main`.
These development checks used ONI 766861. The latest public build is
[1.15.4](playtest-1.15.4.md).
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
