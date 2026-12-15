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

Other checks with four cores and unchanged final fingerprints:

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
