# Regression coverage after 1.16.5

Revision `d5ef0ac` passed the 32-step patch run and the 207-step release run
on ONI 766861. These are development results. The [Workshop release](playtest-1.16.5.md)
remains `4e12264`. The one player-facing change here corrects a displayed
percentage. Solver arithmetic, save formats and existing gate inputs and bounds
are unchanged.

## What the audit found

| Priority | Gap | Failure the test now detects |
| --- | --- | --- |
| High | A successful save or a green report from an earlier session could stand in for restored gameplay. | Configure three sensors, save, then verify their settings and change their actual outputs on two loads. Repair a disconnected pipe with its original mixture on both loads. |
| High | Testing a fresh sensor or a single ranch atmosphere misses transitions. | Check crossed thresholds, selection changes, vacuum, refill, and regrowth interrupted and restarted by dilution. |
| High | An empty tile can look like correctly rejected air. A duplicant's initial breath can vary by skill. | Verify every recipe, test the oxygen actually offered, then move each of three live duplicants through all three rooms. |
| High | A filter can send the wrong species when its selection changes while full. Repeated partial moves can lose small quantities. | Block each outlet and both together, retarget, and audit the inventory at every port. Reconcile each transfer against an independent integer balance. |
| High | Valid save round trips can miss short reads, interrupted writes and reads that consume the next record. | Cut a record at every byte, change the framing and geometry, and read two records plus an unrelated marker from a chunked stream. |
| Medium | A trace can be present while the majority share rounds to exactly one. | Check the detail row, tooltip, full composition and hover for each phase and compare to pure controls. |
| Medium | Five regressions had individual game commands but ran in no release batch. | Run them on Linux and Moono and fail the plan test if a new scenario silently joins the exception list. |

## Real game coverage

The [scenario index](colony-owner.md#scenarios) lists the surrounding controls.
The following numbers count assertions per player, with each load counted separately.

| Batch | Scenario | Checks | What changes during play |
| --- | --- | ---: | --- |
| b16 | `share-persistence` | 6 | Copy settings between liquid sensors and edit the original. Check Hydrogen, Water and Brine, fractional thresholds, comparison direction and output ports. |
| b16 | `phase-sensors` | 24 | Place eight sensors in sealed samples. Cross the element mass threshold while CO₂ remains below 0.1% by moles. Test empty, unconfigured and absent selections, then exact equality at 100% and 0%. |
| b16 | `breathing-matrix` | 24 | Verify eight recipes before checking oxygen fraction and partial pressure, mixed clean and polluted oxygen, combined toxins, two independent CO₂ limits and recovery after changing settings. |
| b16 | `ranch-cycle` | 16 | Shear regular and Glossy Dreckos. Check the growth state just above and below half hydrogen on wet and dry perches. Independently measure scale growth, pause and resumption in a larger pen. |
| b16 | `breath-recovery` | 13 | Rotate three duplicants through CO₂, water and mixed clean and polluted oxygen. Verify the head cell and measure breath loss and recovery without resetting breath between rooms. |
| b16-reload | `share-persistence` | 2 × 10 | Find the saved sensor row by its layout. Verify settings and live signals, change the mixture and require all three ports to switch. |
| b17 | `filter-retarget` | 34 | Retarget gas and liquid filters with the old selection trapped. Open each outlet independently. Check the input, outputs, receivers and closed accounts. |
| x53-reload | `mixed-pipe-disconnected-save` | 2 × 5 | Confirm a broken pipe retains 3 kg water and 7 kg polluted water. Check the removed pipe, repair the broken one, then recheck contents and accounts. |

The two runs of each saved fixture use a cold process and a second load after
returning to the main menu. The harness records the source hash and frame. It
checks both loaded frames, distinct live sessions, the restored image hashes
and each required assertion. A new owner must run the scenario again.
[Negative controls](../tools/tests/test_fixture_reloads.py) change the save,
remove checks one by one, duplicate reports, substitute stale sessions and
simulate an incomplete or unhealthy reload.

The small perches can trigger the game's Miserable mood penalty. A correct
atmosphere alone then gives zero scale growth. The open pen checks actual scale
production. Likewise, the new breath test waits for the initial transition to
settle before measuring loss. The existing [suit and submerged checks](playtest-1.16.5.md#windows-suit-check)
still use their original limits. They passed here. Their sensitivity to the
Swimming skill remains.

Release batches x55–x57 add 29 checks on each Linux player. They cover removal
of a Wheezewort during exhalation, a small hot mixture entering a cold radiant
pipe, the sandbox temperature brush, Alveo Vera with Frosty alone and Megafrond
with Prehistoric alone. The Linux batch list now includes 160 of 163 registered
scenario names. The whole building list runs in four parts, `windows-contact`
has a dedicated Windows step and the separate development-only
[`mixed-storage-heat` diagnostic](mixed-pipes.md) still requires paired traces.
Moono retains its [existing all-germ exclusion](performance-acceptance.md#with-and-without-moono).

## Game-free tests and the display fix

- [Pipe networks](../tools/ColonyConduitTests/PipeNetworkTests.cs) run 8,192
  seeded moves on ten-node networks with 1 kg and 10 kg capacities. The test
  sums serialized floating-point components as integers in units of 2⁻¹⁰⁷⁴.
  It balances each species, energy and each of three germ identities for both
  ends of every transfer. A second network goes through a save and restore
  every 17 operations. Its outgoing parcels and resulting inventories must
  match the uninterrupted network byte for byte.
- [Save boundaries](../tools/ColonyConduitTests/SaveBoundaryTests.cs) exercise
  all 700 incomplete prefixes of the test record, seven read chunk sizes, eight
  invalid lengths, twelve bad dimensions, caller-owned byte arrays and the
  minimum and maximum frame numbers.
- [Inspection](../tools/MixtureInspectionTests/Program.cs) checks 512 known
  recipes at three liquid quantities. Gas mole shares must remain independent
  of liquid mass. A second test varies chlorine and brine independently across
  three layouts and both precision modes. With a positive trace of 10⁻²⁸ kg,
  a rounded ratio could produce a false `100%` label. The display now uses
  the number of positive constituents in that phase to show `<100%`.
  A phase with one constituent still shows `100%`. The original 60,000 reading
  comparisons and 528 extended cases passed.

## Verification and reproduction

The patch run included the native, managed and Python checks and 12 colony
cases. Native suites passed on Linux (96), the Linux package build (96) and
Windows under Wine (97). Python ran 691 tests with four Windows-only skips.
The managed file promotion and snapshot suites also passed their optional
standalone production compilation and native floating-point environment checks
in separate runs. Windows file sharing denial and the four Windows PowerShell
hover-receipt tests still need a Windows host.

| Release player | Steps passed | Scenario runs passed | Gameplay assertions passed |
| --- | ---: | ---: | ---: |
| Linux | 90/90 | 171/171 | 1,025/1,025 |
| Windows under Proton | 23/23 | 55/55 | 406/406 |
| Moono | 94/94 | 170/170 | 1,016/1,016 |
| Total | 207/207 | 396/396 | 2,447/2,447 |

Counts include both sessions for each saved fixture. They exclude the separate
patch run's 798 gameplay assertions. The Linux and Moono ten-cycle tests each
advanced from frame 33 to 30,033, recorded ten autosaves and kept all three
duplicants alive with zero pressure failures, skipped relaxations or simulation
faults. These runs cover one game build. Native Windows gameplay, all possible DLC
combinations, other mod load orders and the opt-in long solver gates are outside
this run.

Use the [isolated Steam setup](steam-offline-playtesting.md#network-isolation)
for the game launches and the [acceptance procedure](performance-acceptance.md#patch-regression)
on a clean pushed revision. The suite invokes the game slot and CPU locks.
The runs here placed each game command inside the loopback-only environment.

```sh
python3 tools/acceptance_suite.py run HEAD --tier patch --platform all --keep-going \
  --scenario share-persistence --scenario filter-retarget \
  --scenario mixed-pipe-disconnected-save --scenario share-sensors \
  --scenario starting-air --scenario wheezewort-removal \
  --scenario frosty-alveo-vera --scenario prehistoric-megafrond
python3 tools/acceptance_suite.py run HEAD --tier release --platform all --keep-going
```

Local evidence is under `artifacts/acceptance/d5ef0ac/runs/` in
`patch-v1/summary.json` and `release-v1/summary.json`. The display failure
and passing controls are in `artifacts/edge-coverage/display-red.log` and
`display-multi.log`. The optional checks are in `fenv.log` and `promotion.log`
there. The earlier revision `7b61c6b` passed 26 patch steps. Its release run
was paused after the first game to add the five missing regressions. All totals
above come from the fresh runs on `d5ef0ac`.
