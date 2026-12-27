# 1.16.4 performance checks

The [updated private package](#frame-times-in-6e8ffdf) is `6e8ffdf`.
The first simulation comparison used the earlier `b19c82f` code and its
predecessors. The [Workshop version](playtest-1.16.3.md#workshop-verification)
is 1.16.3 at `eee8367`. Replays used 8.61% less time per tick on average
and 7.70% less at p95. [In the games](#live-games), three of four colonies
advanced faster at the 3× setting but took longer to render each frame.
The [worker measurements](#worker-count-and-rendering) show the tradeoff
on November 22. No game settings, grids, acceptance bounds, reference
outcomes or checkpoint formats changed.
The storage retirement scenario restores the previous biology mode after
it empties its test inventory. The reader assertions are unchanged.

## What changed

* Pressure factorization and triangular solves split independent subtrees
  across workers. A stable partition builds the permutation. Adjacent
  columns with the same remaining destinations share one traversal.
  The [scheduler proof](../native/MAC_GAME_KERNEL.md) applies to the
  number of serial rows under a job size limit and the rule that jobs
  own all descendants. Each oversized subtree forces its root into the
  serial pass. Maximal subtrees that fit cover every other row. This
  attains the lower bound, although different rows cost different amounts.
* Regional audits reuse cell masses. Sparse inventories reuse consumed
  storage after the audits, transport keeps donor positions and multigrid
  sweeps reuse adjacency with the current weights. Activity checks, face
  edits, germ updates and presentation copy less data or skip repeated work.
* Large snapshots and overlays share work between threads. Exact pipe
  heat calculations take a shorter path for small temperature differences.
  Texture lookup uses a generation tag and row number per cell. The index
  used 1 MiB per buffer on November 22, up to 4 MiB per buffer or 64 MiB
  across 16 pooled buffers. Disabled compact textures skip indexing.
  Memory use is measured without a 2 GiB target.

## Selecting the native build

Linux Release with IPO on a Ryzen 9 5900X. Short controls preceded the
combined replays. The 250,566-row pressure factor alone took 45.04 ms on
one worker and 7.90 ms on twelve with 32,768-row jobs (seven-run medians).
On six multigrid fixtures, setup and 14 applications took 9.3–17.0% less
time with the cached stencil. Reusing face masses cut a moving drain
from 14.98 to 10.57 ms. These changes overlap in a colony.

The first two screens used 576 and 784 replays with the high CPU lock.
A separate sweep tested 17 regional worker and wait settings on three
colonies with five repeats. No consistent winner displaced the current
default. The final comparison reserved the machine and pinned each
executable to CPUs 12–23. Four colonies, each with saved and current
settings, gave eight workloads. Each had twelve blocks of four builds
in rotating and reversed order, measuring frames 16–120.

Each entry below averages eight workload medians. For each block the
reduction is 100 × (old time − new time) / old time. Positive is faster.
Owner time measures a simulation tick. Replay wall time includes the
replay overhead. Neither measures rendering.

| Native code | Mean tick | p95 tick | Mean wall | p95 wall |
| --- | ---: | ---: | ---: | ---: |
| 1.16.3 | 0% | 0% | 0% | 0% |
| Parallel pressure and common changes (`bba8a30`) | 7.07% | 6.97% | 7.05% | 7.24% |
| Plus inventory reuse and multigrid stencil (`cd05e4a`) | **8.50%** | **7.96%** | **8.33%** | **7.98%** |
| Plus cached factor patterns across surface changes | 8.28% | 7.50% | 8.10% | 7.39% |

For the mean tick score, choosing a build independently for each workload
has exactly 4⁸ = 65,536 assignments. Their maximum is the average of the
eight individual maxima, since each term has a separate choice. Exhaustive
enumeration gave the same 8.839%. That leaves 0.339 percentage points over
the selected build on these observations. The separate p95 maximum was
8.450%. The ranking is sensitive to noise. These maxima bound only the
recorded scores, with no bound on new algorithms, different inputs or
future execution times.

## Independent timing runs

Fresh paired processes used the same captures with a later timing window
(frames 151–260). Each workload used 16 randomized pairs, eight in each
order. Owner hashes, mass and energy errors, settings, step counts, retries,
stepped cells and regions and per-frame solver counters matched within
every workload. Allocation of workers can vary with previous timings.

The tick columns give medians of the run means in ms. Reductions use
paired ratios, so they can differ from the ratios of the two medians.
The brackets give simultaneous intervals for the eight median reductions
in mean tick time, using the third and fourteenth ordered observations
of 16 per workload. With independent representative pairs and continuous
differences, each interval misses with probability 274/65,536. The union
bound gives at least 96.65% coverage across eight workloads. Repeated
runs can share host conditions. These intervals cover timing variation on
the chosen captures, and say nothing about untested saves.

| Settings | Colony | 1.16.3 | 1.16.4 | Mean tick reduction [interval], % | p95 reduction | Mean wall reduction |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Saved | November 17 surface | 135.18 | 123.65 | 8.07 [3.74, 12.73] | 5.89% | 7.85% |
| Saved | November 22 | 95.52 | 88.35 | 7.56 [5.47, 9.28] | 6.42% | 7.89% |
| Saved | Spaced Out | 109.37 | 98.31 | 10.46 [8.06, 12.49] | 10.41% | 10.11% |
| Saved | Industrial | 26.71 | 24.37 | 8.63 [7.57, 9.78] | 8.70% | 8.65% |
| Default | November 17 surface | 111.67 | 103.39 | 7.20 [2.53, 9.15] | 4.92% | 7.03% |
| Default | November 22 | 55.70 | 50.42 | 9.60 [8.23, 10.24] | 9.47% | 9.36% |
| Default | Spaced Out | 91.81 | 84.93 | 8.00 [5.34, 9.67] | 8.24% | 7.77% |
| Default | Industrial | 23.26 | 21.10 | 9.35 [8.01, 10.77] | 7.56% | 9.41% |

Mean owner time fell in 128/128 pairs. Across workloads the mean reduction
was 8.61% [6.12, 10.51] and the p95 reduction was 7.70%. Replay wall
time fell 8.51% on the mean and 7.71% at p95. The p95 numbers are point
estimates. To reproduce a pair set with the two native Release builds, use
the following command with the private November 17 surface capture.

```sh
tools/run_locked.sh whole taskset -c 12-23 python3 tools/paired_replay.py \
  "$OLD/ma_colony_benchmark" "$NEW/ma_colony_benchmark" "$OUTPUT" \
  --case playtest-nov17-surface --workers 12 --pairs 16 --frames 260 --warmup 150 --seed 16400
```

Repeat in table order with seeds 16400–16407 and distinct output paths.
Use `nov22-session`, `spacedout-full` and `industrial-32` for the other
captures. Default runs add `--set flow_parts=1 --set trace_sink_threshold_kg=1e-6`.
The Linux tests use captures of gameplay commands, so rendering, Unity
and live game scheduling require separate checks.

## Focused checks

The 65 registered MAC comparisons matched 1.16.3 and the preceding
solver in clean builds. A ThreadSanitizer run covered 68 generated and
four captured pressure systems on 2, 4 and 12 workers. All 216 comparisons
matched the serial factor and solution bytes after rejecting bad pivots.
No races were reported. This covers the factor and solve harness only.

On the November 22 readings, index construction and 43,200 membership
queries took 0.345 ms on Linux Mono and 0.361 ms on Windows Mono under
Wine, down from 0.567 and 0.577 ms with an experimental packed index.
The disabled dense path was 6–7% slower than that experiment, but faster
than the original Linux implementation. Both modes allocated zero bytes
in 20,000 warmed samples. The snapshot tests passed 253 checks. On Linux
Mono the isolated 47-channel snapshot took 0.26 ms with two threads and
1.00–1.01 ms with one. None of these microbenchmarks predicts FPS.

## Verification and stress

On `cd05e4a` all 16 patch steps passed on Linux, Windows under Proton and Moono with
no skips. This included both reservoir batches, mixed pumps, filters,
heat and the Windows meteor save reload. Python passed 678 tests with
four skips. The managed checks passed. Linux and the Ubuntu 22.04 build
each passed 96 native tests, Windows under Wine passed 97 and all twelve
dependency comparisons covered the six supported game builds.
All 16 generated and recorded colony checks completed without faults.
All twelve fixed references matched. Four cases still estimated less than
1× on their p95 frame, including both November 17 replays.

The always-active profile 9 benchmark used the whole machine. The four
steady cases matched the original final view hashes, substeps and retries.
There were no faults or skipped relaxations.

| Steady case | 1.16.3 mean / p95, ms | 1.16.4 mean / p95, ms |
| --- | ---: | ---: |
| 100,209 cells | 257.44 / 265.06 | 209.40 / 216.33 |
| 100k, cap 4000 | 259.66 / 272.53 | 208.88 / 220.32 |
| 100k without hydrogen | 236.78 / 247.72 | 183.10 / 189.59 |
| 250,566 without hydrogen | 5,147.48 / 9,204.23 | 2,758.71 / 4,694.37 |

Mean pressure time on 250,566 cells fell from 3,979.49 to 1,646.89 ms
and additional peak RAM from 2.276 to 2.072 GiB. The mean tick still
takes 2.76 seconds for 0.2 seconds of simulation. This short stress test
has just 12 frames, so its p95 is the maximum. The recovery test measured
7.70 s after decompression, zero after flooding and 2.94 s after boiling
(previously 8.36, 6.99 and 36.49 s). Events advance after 25 consecutive
frames within budget. Boiling therefore began on frame 57 instead of 93,
and that run ended at a different frame with a different final hash.

## Live games

The 1.16.3 and `cd05e4a` packages were verified against their ZIPs before the repeat sets.
These used the same save bytes, game build 766861, original two flow parts,
3× selected, no competing benchmark or game and one launch at a time on
the isolated Steam desktop. November 22 used CPUs 0–11 on Linux. Industrial
used Linux, and Spaced Out and the storm used Windows under Proton. The
latter three used the whole machine.

For each save two more pairs ran in opposite orders (16 launches). Below
are averages of the two runs per build. Each run excludes the first 150
ticks and partial or paused windows. Game speed uses game seconds divided
by wall seconds. Tick and render times average the 150-tick window
statistics. Each p95 column averages window p95s.

| Colony | Ticks per run | Warm windows | Speed, old → new | Tick mean, ms | Tick p95, ms | Render frame, ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| November 22 | 300 | 1 | 1.354× → 1.534× | 115.40 → 101.95 | 186.55 → 156.65 | 20.57 → 23.31 |
| Industrial v4 | 2,100 | 13 | 2.959× → 2.959× | 33.82 → 30.30 | 37.35 → 33.44 | 16.35 → 15.73 |
| Spaced Out v3 | 900 | 5 | 2.467× → 2.689× | 60.66 → 56.12 | 95.98 → 89.52 | 15.43 → 16.46 |
| November 17 storm | 455 | 2 | 1.102× → 1.248× | 156.65 → 138.30 | 396.05 → 321.28 | 8.23 → 8.63 |

All four simulated above 1× on average and none sustained 3×. The three
faster colonies spent longer on render frames. The first separate runs
of 1.16.4 recorded 1.608×, 2.959×, 2.72× and 1.34× respectively. These
small samples vary with gameplay and scheduling, particularly the storm.
The owner, ledger, skipped-relaxation and dropped-sample checks passed.

### Normal speed

The first `--speed 1` request left the November 22 save on speed 2. The
harness incorrectly treated an explicit 1 as an omitted setting. The
speed check rejected this sample. The private runner now treats an
omitted speed as keeping the game's setting, and sets the requested
button for 1, 2 or 3. A first diagnostic package was rejected by the
mod's own installation check because it still carried the old assembly's
contract. Both diagnostics received freshly generated and verified
contracts for their rebuilt adapters. They use identical validation-only
changes on their respective revisions, with the original native binaries.

Eight normal-speed launches in opposite orders confirmed speed button 1
in the logs. November 22 averaged 0.989× on both versions. Render time
fell from 17.72 to 16.84 ms, with tick p95 down from 187.50 to 161.35 ms.
The storm moved from 0.942× to 0.961×, with render time rising from 8.58
to 9.25 ms and tick p95 down from 411.95 to 311.35 ms. This leaves a
normal-speed shortfall on the storm save.

## Worker count and rendering

On the same Linux November 22 run at the 3× setting, every worker count
from one through twelve ran twice on CPUs 0–11. The second pass reversed
the first pass's randomized order. The table gives the average of the
two runs. All 24 met the owner and ledger checks without dropped samples.
One warmed timing window per run limits precision.

| Workers | Game speed | Frame, ms | FPS | Mean tick, ms | Tick p95, ms |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 0.575× | 11.09 | 85.5 | 298.95 | 388.35 |
| 2 | 1.027× | 14.35 | 68.5 | 163.05 | 242.10 |
| 3 | 0.908× | 13.23 | 74.5 | 190.50 | 267.65 |
| 4 | 1.226× | 16.64 | 59.5 | 134.60 | 197.20 |
| 5 | 1.193× | 16.20 | 61.0 | 138.75 | 203.55 |
| 6 | 1.204× | 16.37 | 60.5 | 137.65 | 211.60 |
| 7 | 1.416× | 20.72 | 47.5 | 112.40 | 186.90 |
| 8 | 1.435× | 20.52 | 48.0 | 110.70 | 182.20 |
| 9 | 1.491× | 21.07 | 46.5 | 105.65 | 171.50 |
| 10 | 1.498× | 21.46 | 45.5 | 104.80 | 172.10 |
| 11 | 1.565× | 22.75 | 43.5 | 99.40 | 165.50 |
| 12 | 1.589× | 23.45 | 42.0 | 97.40 | 157.20 |

Twelve workers gave the highest measured game speed and lowest tick p95.
Eight workers are a useful option for smoother rendering on this save.
They averaged about the same FPS as 1.16.3 on automatic, at 1.435×
instead of 1.354×. The control is **Performance → Solver workers**.
Automatic still uses the physical core count. This experiment establishes
the best observed result over the twelve settings on this machine.
It cannot exclude faster implementations or establish a universal optimum.

## Previous private package

After the validation speed fix, `b19c82f` passed 10/10 patch steps with
no skips, including both reservoir batches. The standalone suites and 12
dependency checks passed again. The ZIP matched the staged files and has
SHA-256 `f59ab6dfc5f8ce9defae53213800bb72cc66dc65f0b5421c4c2d209b15a5d961`.
The current-build native libraries match `cd05e4a` byte for byte. The
current-build managed DLLs match the corrected 1.16.4 diagnostic package.
Final-package runs at button 1 on November 22 and the storm passed, at
0.989× and 0.964× respectively, with no dropped samples or skipped relaxations.
The full 188-step [release run](playtest-1.16.3.md#workshop-verification)
was for 1.16.3. This private build has had patch verification.

Local evidence is under `artifacts/v1.16.4/`. The 640 selection and
confirmation timings are in `trials.csv`. Run `python3 artifacts/v1.16.4/verify-ranking.py late`
from the checkout to recheck the retained outputs and all assignments.
The microbenchmarks are under `managed/`, `memory/` and `pool/`.
The in-game runs and stress tests are under `cd05e4a/`, with the final
ZIP and confirmations under `b19c82f/`. The compatibility builds are
`build-linux-ubuntu2204-cd05e4a` and `build-linux-ubuntu2204-b19c82f`.
Patch results are under `artifacts/acceptance/<revision>/runs/patch-v1/`.

## Frame times in 6e8ffdf

The updated private package targets the time spent on the main thread
while the solver runs. On November 22 the instrumented mod took 22.55 ms
on an average tick frame before these changes and 19.57 ms afterwards
(one separate frame-log run each, averaging the last four active 15 s
windows). The time-lapse screenshot still coincided with a roughly
two-second hitch on this save. The measurements below include it.

### Changes and short checks

* The regular performance log records intervals between Unity frames on a
  monotonic wall clock. Each 150-tick window has a sample count, nearest-rank
  p95, p99 and maximum. The fixed buffer holds 16,384 intervals. An overflow
  reports the missed count and suppresses the percentiles. The benchmark
  reader still accepts older logs.
* A 34 s sampling profile of November 22 attributed 6.2% of main-thread
  samples to exact pipe sums, including the harness's audit. Temperature
  only needs the first correctly rounded word of a difference. For a
  proposed nonzero contact the exact sign of the energy remaining after
  the proposed work suffices to accept it. Rejections still get the full
  limit. Neither path discards any stored heat, mass or germs. The
  randomized comparison caught an overflow discrepancy during development.
  Extreme inputs now use the original path.
* On the release-mode contact benchmark the temperature numerator went
  from 130.3 to 25.4 ns and the contact decision from 252.7 to 166.0 ns
  (nine-sample medians, 51,200 operations each). Reproduce with
  `tools/run_locked.sh high env DOTNET_TieredCompilation=0 dotnet run -c Release --project tools/ColonyConduitTests -- --benchmark-contact`.
* With pinned fluid views, a spare snapshot, at least 65,536 cells and
  eight logical CPUs, the independent snapshot copy can run alongside
  the fluid view copy. The main thread joins it before game callbacks.
  Failure drains the worker before the native allocation can go away.
* On a [gas texture reuse](native-fluid-rendering.md#gas-texture-reuse),
  the three unchanged textures skip dispatching their jobs. A November 22
  frame log counted 2,433 reuses and 552 uploads. A separate proof run
  checked 2,048 color, 2,048 opacity and 2,048 hazard outputs with zero
  mismatches. This checks CPU texture writes. Reuse is off in that proof.

Short screens used the same save on Linux with 3× selected, excluding the
first 150 ticks and partial windows. Each row below covers two warmed
windows. These single launches guided selection. They are sensitive to
how much game work each real second contains.

| November 22 screen | FPS | p95 ms | p99 ms | Game speed |
| --- | ---: | ---: | ---: | ---: |
| Reference | 43.66 | 48.36 | 63.33 | 1.524× |
| Copy overlap alone | 41.85 | 48.98 | 64.36 | 1.619× |
| Temperature alone | 42.95 | 48.14 | 61.32 | 1.600× |
| Both pipe changes | 42.56 | 47.55 | 56.39 | 1.684× |
| Both pipe changes and gas reuse | 44.10 | 46.41 | 57.40 | 1.605× |
| Also dispatch small texture jobs serially | 43.11 | 46.53 | 57.08 | 1.566× |

The serial dispatch experiment was dropped. The first reference launch
overlapped a video encoder and was repeated. The reference in the table
is the repeat. The first temperature prototype preceded the overflow fix.
All packaged comparisons below use the corrected code.

### Packaged game comparisons

The reference uses the previous private 1.16.4 code at `b19c82f` plus
only the frame logging from `0df9d8a`. The candidate is the verified ZIP
at `6e8ffdf`. Build 766861, saves, platform, worker selection, speed
button and CPU reservations match the [earlier runs](#live-games).
Every set of four launches reverses the order for its second pair.
Industrial and the storm at 3× each have two such sets. A separate
pair of 1.16.3 launches on each save at 3× measures retained simulation
gains. The Steam build predates interval logging.

Across 36 launches, all 212 warmed windows passed the owner, fixture,
ledger, speed-button, sample and skipped-relaxation checks. There were
170,535 recorded Unity intervals in the two instrumented builds. Each
launch excludes the initial 150 ticks and partial windows. FPS uses
interval count divided by wall time. Simulation speed uses game seconds
divided by wall seconds. Columns average the launch results. Frame
percentiles average the individual window percentiles, with lower being
better. The intervals measure Unity callbacks, including stalls. They
do not measure monitor scanout or input latency.

| Save, button | Ticks/launch | Pairs | FPS before → after | Frame p95 ms | Frame p99 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| November 22, 3× | 750 | 2 | 41.91 → 43.57 | 49.38 → 46.45 | 63.44 → 57.31 |
| Spaced Out v3, 3× | 900 | 2 | 62.08 → 62.92 | 29.86 → 29.20 | 34.14 → 33.25 |
| Industrial v4, 3× | 2,100 | 4 | 68.88 → 62.52 | 23.51 → 24.95 | 26.66 → 27.89 |
| November 17 storm, 3× | 455 | 4 | 121.19 → 116.82 | 16.98 → 17.11 | 20.89 → 21.05 |
| November 17 storm, 1× | 455 | 2 | 108.33 → 109.35 | 15.62 → 15.63 | 19.44 → 18.91 |

| Save, button | Steam 1.16.3 speed | Previous 1.16.4 | Updated 1.16.4 | Tick mean ms, previous → updated | Tick p95 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| November 22, 3× | 1.446× | 1.563× | 1.540× | 97.84 → 99.69 | 159.85 → 161.65 |
| Spaced Out v3, 3× | 2.465× | 2.649× | 2.641× | 57.21 → 57.54 | 90.67 → 89.73 |
| Industrial v4, 3× | 2.959× | 2.959× | 2.959× | 30.43 → 30.23 | 33.66 → 33.58 |
| November 17 storm, 3× | 1.108× | 1.177× | 1.286× | 148.09 → 133.75 | 346.50 → 272.34 |
| November 17 storm, 1× | — | 0.958× | 0.955× | 151.90 → 151.83 | 357.80 → 348.93 |

All three previously faster saves still advance faster than 1.16.3,
by 6.5%, 7.2% and 16.0% respectively. Industrial held the same pace
with 8.6% less mean tick time than 1.16.3. Relative to the earlier
1.16.4, November 22 gave up 1.4% of game speed and Spaced Out 0.3%.
The storm advanced 9.2% faster at 3× while rendering 3.6% fewer frames
per second. At normal speed it still fell short of sustained 1×.
These samples cannot establish a speed guarantee on another save or PC.

### Within-session checks

Industrial varied from 63.82 to 73.14 FPS even among reference launches.
The separate-launch loss of 9.2% merits investigation. To test whether
the changes themselves slowed a similar scene, a private diagnostic
build switched the pipe shortcuts, snapshot overlap and earlier gas
reuse check together in pairs of adjacent 25-tick blocks. The first
175 ticks and unmatched blocks were left out. A second launch reversed
the order in every pair. Each block used all its raw intervals for the
ranks. The table gives the median paired change with the shortcuts on.
Tick throughput uses completed ticks per wall second. Short blocks can
shift work between adjacent samples, especially during the storm.

| 3× save | Pairs | FPS | Frame p95 | Frame p99 | Tick throughput |
| --- | ---: | ---: | ---: | ---: | ---: |
| November 22 | 22 | +6.65% | −6.51% | −5.92% | −0.13% |
| Spaced Out v3 | 28 | +0.47% | −1.78% | −2.69% | +0.11% |
| Industrial v4 | 76 | −0.02% | −0.50% | −1.25% | +0.15% |
| November 17 storm | 10 | +4.56% | −3.53% | −4.56% | −8.26% |

November 22 shows the clearest rendering gain. Industrial split 38/76
on FPS. The within-session test did not reproduce the separate-launch
loss. In four other instrumented Industrial runs, the mod's measured
tick-frame portion averaged 5.57 ms before and 5.34 ms after, while the
average quiet frame varied from 13.26 to 18.00 ms. The source of the
between-launch variation remains unresolved. The storm's short-block
tradeoff ran the other way from the full launches. There is no evidence
of a consistent improvement in both metrics on that save.

### Verification and evidence

The package passed all 18 patch steps with no skips, including Linux,
Windows under Proton, Moono, pipe filter, pump, biology, thermal,
rounding, save and meteor reload checks. The offline suites included
683 Python tests, 96 Linux and 97 Windows native tests, and the managed
harnesses. The separate Ubuntu 22.04 compatibility run passed 96 tests.
All 12 shipping dependency checks passed. The game-free speed run
completed all six generated colonies and ten private captures.

The ZIP matched the staged files. SHA-256 is
`2eecf5692b802d1d9597858ec5806f6390e35c6edc5e360cf6ae7888a9f48acc`.
The two current native libraries per OS are byte-identical to
`b19c82f`, so the [paired native replay results](#selecting-the-native-build)
still describe this solver. The full 1.16.3 release suite was not repeated.

Local evidence is in `artifacts/v1.16.4/6e8ffdf/`, the corresponding
`artifacts/acceptance/6e8ffdf/runs/patch-v1/` and `artifacts/fps164/`.
The compatibility build is `build-linux-ubuntu2204-6e8ffdf`. From the
checkout, run `python3 artifacts/fps164/check-results.py` for the 36 launches,
`python3 artifacts/fps164/crossover.py` for adjacent blocks and
`python3 artifacts/fps164/diag.py` for the separate instrumented breakdowns.
