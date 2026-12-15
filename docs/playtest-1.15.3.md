# Mixed Atmospheres 1.15.3 performance candidate

The November 22 colony contains hundreds of independent rooms. On a
four-core CPU, 1.15.2 often assigned three workers to one region and left a
single worker to finish all the other rooms. In a 300-tick replay at current
defaults, that region averaged 29 ms but the whole set took 55 ms.

## What changed

- The [region scheduler](../native/MAC_GAME_KERNEL.md#bounded-regional-worker-scheduling)
  estimates the total time needed by the rooms sharing workers, including
  those too small to use several workers. It can now give them a spare
  worker or return a region to that queue. Some work inside each region is
  serial. Assuming that doubling its workers halves its time made the
  industrial colony slower, so the scheduler discounts extra workers inside
  a region when comparing it with the queue.
- A region with its own workers runs on one worker for timing every 64
  active intervals, up from 16. This reduces occasional slow ticks but
  means the scheduler can take longer to notice a workload change. New
  regions still start with two serial samples.
- Empty cells of the same species count already shared a zero vector.
  The table that holds those vectors now owns them directly, so copying
  cells across cores no longer updates one shared reference count.
  Writing to a cell still gives it its own storage.
- Each region copies faces by row using its own wall mask. This avoids
  dividing to find each face's row and looking up membership on the whole
  world grid. The two lists of cell offsets reserve their full length
  before filling.

Solver arithmetic, physics settings, fluid update frequency and checkpoint
bytes are unchanged. No player configuration change is needed.

## How to reproduce

Compare the native Release benchmark at `9588e09` (1.15.2) and the candidate
on the Linux Ryzen 9 5900X. Limit both the process and the worker count.
The following example uses four distinct physical cores. For twelve, use
CPUs 12–23 and `--workers 12`. Only the owner simulation is timed. The
game thread, graphics and the player's CPU are outside this measurement.

```sh
tools/run_locked.sh high taskset -c 12-15 build-production/ma_colony_benchmark \
  --owner-replay local/perf/nov22-session/{owner,inputs.txt,diseases.bin} \
  --frames 300 --warmup 20 --workers 4 \
  --set flow_parts=1 --set trace_sink_threshold_kg=1e-6
```

The capture already has the current pressure tolerance. The two overrides
apply the other defaults introduced in 1.13.2 to both versions after the
first tick. The saved-settings comparison leaves both overrides out.

## Linux replay results

Milliseconds per tick. The first 20 of 300 ticks are warmup. The second
twelve-core pair used the same replay window. The four-core run limits the
same processor to four cores, so it measures worker scaling and cannot
predict the clock speed or memory bandwidth of an older PC.

| Cores | 1.15.2 mean | 1.15.3 mean | Reduction | 1.15.2 p95 | 1.15.3 p95 |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 4 | 96.00 | 82.32 | 14.2% | 131.41 | 111.77 |
| 12 | 64.74 | 60.71 | 6.2% | 84.59 | 75.04 |
| 12 repeat | 64.81 | 61.05 | 5.8% | 83.17 | 78.21 |

All six runs end at owner fingerprint `d3253b7832e9bcae`. At four cores
the regions' elapsed time fell from 55.2 to 41.5 ms. At twelve, rebuilding
cell inventories fell from 4.6 to 3.1 ms and the regions from 30.7 to
28.5 ms. Using the harness's 25 ms estimate of the rest of a tick, the
first pair of twelve-core results corresponds to 2.23× and 2.33×. Sustained
3× would need 41.7 ms for this part of the tick and remains open.

Two other four-core checks preserved the final fingerprints.

- With the November 22 colony's older settings, 100 ticks including 20
  warmup, mean time fell from 174.7 to 123.3 ms. On the generated
  `late-base` case, 100 ticks including 50 warmup, it fell from 68.0 to
  56.3 ms.
- The 32-duplicant industrial colony was slower over 100 ticks (31.5 to
  33.9 ms). Two runs each over 300 ticks in candidate, baseline, baseline,
  candidate order took 33.7, 32.5, 33.9 and 32.3 ms respectively. There
  is no clear improvement on this save.

At two cores the scheduler already shares all the work. A 120-tick check
of the November 22 colony with current defaults was essentially unchanged
at 107.0 and 106.8 ms.

Local evidence is in `artifacts/performance/dec15-*`. The 300-tick pairs
use `long-base`, `final`, `repeat-base` and `repeat-new`. The shorter
checks use `save4-base`, `save4-final`, `final-base` and `final-new`.
The four industrial runs use `industrial-{new,base}-{1,2}`.

## Verification

The clean Linux builds produced the same non-timing results on all 64
registered `ma_mac_*` commands. The comparison tool flagged one command,
`mac_production_kernel_oracle`. Comparing its full output identified only
`ref_ms` and `prod_ms` changes in ten scenes. All 96 native Linux tests
passed, including new checks for the shared queue, an enclosed sleeping
room and concurrent zero-vector copies after the creating thread exits.

## Windows game under Proton

The Windows player on Proton 10.0-4b ran the two release folders on
ONI 766861. The original November 22 Spaced Out! save matches the input
journal's source hash. Both versions restored its older settings, including
two flow parts and a trace threshold of 1e-11 kg. These measurements
include the game and use different settings from the default replay above.

Each run loaded the original save, requested speed 3 and completed 600
ticks. The first 150 included the startup pause. No warmed window reported
a pause or dropped submission or publication samples. The rate is total
game seconds divided by total wall seconds for the remaining 450 ticks.
FPS is the mean of the three reported window rates.

| Order | Package | Game rate | Simulation ms/tick | Whole interval ms/tick | FPS |
| ---: | --- | ---: | ---: | ---: | ---: |
| 1 | 1.15.2 | 1.141× | 129.8 | 175.2 | 51.7 |
| 2 | 1.15.3 | 1.180× | 126.0 | 169.4 | 48.7 |
| 3 | 1.15.3 | 1.203× | 122.1 | 166.3 | 48.0 |
| 4 | 1.15.2 | 1.083× | 138.5 | 184.6 | 50.7 |

Across both pairs the game advanced 7.2% faster (1.111× to 1.191×).
Mean simulation time fell from 134.2 to 124.0 ms per tick. The flow stage
accounted for almost all of the difference, falling from 112.0 to 101.9 ms.
Mean frame rate fell from 51.2 to 48.3 FPS. Both packages ran at 1920×1080
with V-Sync on and had a frame longer than two seconds in each run.
These short tests cannot establish the speed on the player's Windows PC
or sustained speed over a full cycle.

Run each version separately with the private client in the
[loopback-only environment](steam-offline-playtesting.md#network-isolation).
Use each release directory for `PACKAGE` and a fresh `OUTPUT`.

```sh
tools/game_slot.sh whole python3 tools/oni_proton_headless.py \
  --proton build-proton-official10/proton-10.0-4b --package "$PACKAGE" \
  --gpu-display :99 --mode colony-owner-load --dlc-mask 1 \
  --load-save artifacts/v1.13.5/activity/saves/nov22.sav \
  --frames 600 --speed 3 --timeout 1200 --output "$OUTPUT"
```

## Windows replay under Wine

The Windows benchmark ran 120 ticks of the same journal at current
defaults, excluding the first 20. Against the cached pre-change benchmark,
mean simulation time fell from 156.8 to 144.7 ms on four cores and from
114.1 to 111.1 ms on twelve. All four ended at `f0263a16747585bd`. The
cached executable's exact revision is unverified, so use the comparisons
of the release packages above for the in-game gain. The replay results
are in `artifacts/performance/dec15-wine-{before,after}`.

## Release package

The manual-install ZIP and unpacked folder for `aa99a8e` are in
`artifacts/v1.15.3/aa99a8e/`, beside the change note, checksum, Workshop
dry run and the four `proton-{nov22,repeat}-*` logs. The ZIP SHA-256 is
`6f377b370af78d23589ed9f276749ac3401bd4ec1602b3b6bfaafe5fcd9f4b66`.
All 63 manifest entries matched the archive. The package covers 744825,
763796, 764025, 764961, 766087 and 766861 on Linux and Windows x64.
The Ubuntu 22.04 build in `build-linux-ubuntu2204-aa99a8e` passed all 96
tests and requires at most glibc 2.34. Windows passed 97 tests under Wine.
The Workshop dry run verified the upload archive without publishing it.

## Patch checks and open issues

All eight patch steps passed across separate runs. The build checks,
Linux and Moono batches 1 and 13, and the Windows meteor save and reload
passed in `patch-v1`. The offline tests lacked a .NET reference pack in
the isolated environment. The host run `offline-confirm` passed the managed tests,
the Python suite (644 tests, four skipped) and all 12 colony checks.
`patch-verified.json` beside the ZIP points to the original results in
`artifacts/acceptance/aa99a8e/runs/`. The full release tier remains open.

Two results on the 32-duplicant industrial replay remain unexplained.

- On the first host rerun, `offline-repeat`, the benchmark wrote the expected
  final fingerprint `6324390684e93265` and then crashed in `free`. All 15
  additional optimized Linux replays exited normally with that fingerprint.
- The first AddressSanitizer and UndefinedBehaviorSanitizer run completed
  without a diagnostic but produced `cf70922ca49f6798`. Two repeats with
  the same binary, one run of the baseline and a ThreadSanitizer run
  matched the reference without diagnostics.

The older Windows executable and both candidate runs under Wine agreed
on `6e7b7a6b77ea1a53` for this replay. The Linux and Windows fingerprints
differ, so the comparison is within each platform. The `industrial-*`
records beside the package cover these checks. To repeat the Linux check,
run the following from the checkout with a fresh output directory.

```sh
tools/run_locked.sh high python3 tools/colony_speed.py --regression \
  --build build-production --case replay-industrial-32 --output "$OUTPUT"
```

Keep this candidate in private testing while investigating the crash and
state mismatch. The next useful check is the same replay on a second host
with a debugger attached to capture a backtrace if the crash recurs.
