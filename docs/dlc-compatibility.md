# DLC compatibility controls

The [1.16.2 Workshop release](playtest-1.16.2.md) accepts any combination of
Spaced Out!, Frosty, Bionic, Prehistoric and Aquatic. No DLC is required.
Keep the same gameplay packs enabled when reloading a save.

See the [private 1.16.1 regression checks](playtest-1.16.1.md) for the
follow-up tests of Bionic tank overflow, emergency refills and ordinary
Electrobank explosions.

## Private 1.16.0 playtest

Workshop version 1.15.4 covered the base game and Spaced Out!. The
1.16.0 development build added Frosty, Bionic, Prehistoric and Aquatic.
Existing vanilla colonies continue with ONI's own simulation. The mod
still refuses unknown gameplay packs.

ONI build 766861 was unchanged when Steam installed the four gameplay packs
and two cosmetic packs on December 20. The private Linux and Windows
installations each received the corresponding platform files. ONI and
Steam still check ownership. The harness compares the requested set with
the active content and the save header. It excludes the two cosmetic IDs
from the five gameplay bits and rejects unknown or duplicate IDs.

The Bionic oxygen refill chore now uses the same available oxygen and
species as its search for a breathable tile. On cells outside the mod's
simulation the game still supplies the answer. The `dlc-fluid-readers`
scenario checks the Bionic tank credit and a puffer fish's response to
mixed water and dry ground. The `frosty-alveo-vera` and
`prehistoric-megafrond` scenarios check the wild plants' gas intake.

The [checklist](ownership-coverage.md#gameplay-packs) tracks interactions
that still need tests. The 32 possible gameplay selections have admission
tests. That does not establish startup, world generation and reload for all
32 on each operating system.

### Package and game runs

The private share holds the 1.16.0 Windows installer and manual ZIP in
`playtest/1.16.0-d664abc`. Use one copy. For Windows follow
[installation](windows-validation.md). Confirm `1.16.0-release-test` in
Mods. The installer at `a62381d` copied the complete package into a
disposable profile under PowerShell on Linux. The installed tree matched
the tested one file for file. The package at `d664abc` carries all six
game builds, 744825 through 766861. All 63 files in its manifest matched
the ZIP. The game runs used 766861.

The package keeps the 1.15.4 native libraries on both platforms. An early
Linux run with the private performance build stopped at its initial save
with an invalid activity clock at frame 4 (`linux-31`). With the released
native libraries the same selection saved on Terra and Aquatic. These
are fresh worlds. The cause of that earlier failure is unresolved.

All paths in the table are under `artifacts/v1.16.0`. They refer to the
local result files and logs. The tests checked ONI's active IDs and the
colony's own IDs, with both cosmetic packs installed.

| Player | Gameplay selection | Result |
| --- | --- | --- |
| Windows under Proton | 30, all four packs without Spaced Out! | `proton-packs` generated Terra and saved at frame 189. `proton-load` opened that save in a fresh process, returned to the menu and opened it again. The physical state reencoded exactly. |
| Linux | 31, all five packs | `aquatic-31` generated the Aquatic starting asteroid in a nine-world cluster and saved at frame 189. `aquatic-load` reopened the save twice and reencoded the same physical state. |
| Linux | 6, Frosty and Bionic | `ceres-6` generated Ceres, passed all nine plant and mixture checks and saved at frame 110. |
| Linux | 8, Prehistoric only | `prehistoric-8` generated the Prehistoric asteroid, passed four Megafrond checks and saved at frame 83. |

The new-colony runs passed the selection, world count, owner and pipe
checks in `oni_dlc_matrix.verify_case`. On both reload runs, the save header
matched the selected gameplay packs. The game returned to the main menu
between loads, restored the original frame twice and left the source
file hash unchanged. Ceres and Prehistoric had new-game and save checks
only. The Windows game ran on Linux under Proton. A native Windows run
and the full combination matrix remain open.

The first two starts each passed 14 checks across the three scenarios. Each tested Bionic
refill removed 1.6 kg of oxygen to within 1 mg and credited the tank once
at its storage precision. The puffer fish flopped on the dry floor and swam in a cell
about 40% full of water. On Aquatic, the wild Alveo Vera took 6.3 g of
carbon dioxide and the Megafrond took 144 g of chlorine. The plants'
receipts matched the corresponding room losses and left the oxygen alone.
The Windows start used the single-build probe. Its two managed DLLs and
two native DLLs matched the private package used on reload.

The [headless runners](../tools/ONI_HEADLESS.md) accept `--cluster Ceres`,
`--cluster Prehistoric` and `--cluster Aquatic` with a matching DLC mask.
They verify both the selected layout and the generated home world.

### Automated checks

The development tree passed 96 Linux native tests and all managed suites,
including 253 snapshot, persistence and message checks. The Python suite
ran 650 tests with four Windows-only skips. The Windows build step
(`patch-dlc-windows` at `94ca135`) passed 97 native tests under Wine.
Both platforms matched all 3,051 managed dependencies on ONI 766861.
The full patch and release tiers were not run for this private package.

## Earlier Spaced Out! tests

**Activity/save verification, 2026-10-28:** the frozen r7 profile9/core28
bundle passes all 16 lifecycle checks with ordinary Spaced Out! active across
nine worlds. Pending cold load and paused resave preserve the complete owner
image and actor binding; a second ordinary cold load restores the exact writer
hash. Both loads resume 80 frames without owner or serializer errors. See the
[cohort and limits](region-activity-controls.md#private-linux-evidence-2026-10-28).
The clean `5375843` Windows private package is prepared with the heat optimization,
89/89 Wine CTests and an unchanged 2,585-dependency game contract. Actual Windows
OS, sustained 3× and broader release acceptance remain open.

Previously delivered private Windows candidate: **`bfb1168`**. Ordinary Spaced Out! New Game,
manual saves and fresh-process loading are verified under Proton; the full
release gate remains open. See [install instructions and exact provenance](spaced-out-private-playtest.md).

**Priority on 2026-10-27:** the user's private Windows playtest requires
fully working Spaced Out!, including multiple asteroids, rocket interiors,
transport and cluster persistence. The older `dde2a09` ZIP is unsuitable for that
playtest. Multi-world ownership, mixed rocket ports, actual flight, landed and airborne
retirement, teleporters and mixed gas/liquid cargo now pass targeted game
controls. Ordinary Spaced Out! activation and its immutable package
New Game/save/load controls now pass as recorded in the current guide.
The private Windows candidate is available for the user's DLC playtest; the
broader release gate remains open.

Initial implementation now captures a validated world-ID layout from the live
cluster, separating asteroid and rocket rectangles, rejecting overlapping or
out-of-grid regions, and keeping unallocated cells outside world ownership.
Base-game geometry description uses this same layout. Synthetic controls cover
adjacent worlds, reserved holes, rocket removal, stable ordering and invalid
identities/geometry. Earlier admission used an explicit
development control, `MA_COLONY_SPACED_OUT_CONTROL=1`, which admitted the complete
fixed cluster grid to the existing solver, keeping unallocated cells closed
and refusing any fluid that would be omitted outside registered worlds.
The revision-by-revision development record below retains its original limits;
those historical controls alone do not establish ordinary player readiness.

The normal DLC-enabled WindowsPlayer diagnostic activated `EXPANSION1_ID`
through its usual menu preferences and measured **nine worlds on a 736×304
grid**. The original candidate correctly stayed inactive; that run establishes
installed content and layout, not mod ownership. The development owner needs
its separate game run before activation can be reported as passing.

The Proton runner requires `--spaced-out-control` together with an explicit
Spaced Out! DLC mask for that development run. Ordinary owner runs continue
to strip inherited development environment variables. The explicit control
is recorded as an environment override and cannot certify ordinary DLC
acceptance. The first attempt without that runner opt-in stayed inactive;
it is not an owner-admission result.

The explicit `48f9286` attempt reached the nine-world layout, then failed the
harness's mod-error check during world-germ configuration. Spaced Out!'s inert
radiation disease uses the game's exact idempotent temperature sentinel: all
four bounds and four half-lives are positive infinity. The adapter rejected
that valid registry entry and disabled owner germ evolution for the table.
Validation now admits only that complete sentinel; the existing temperature
calculation already returns an unchanged population. Synthetic controls cover
whole and fractional populations at finite temperatures and reject partial
or NaN sentinels. This repair does not establish cluster ownership or save/load
acceptance; those require a fresh game run.

The development owner also tracks completed rocket-template callbacks. At the
next completed native publication it queues ownership of the new world's
non-solid cells, including vacuum, without importing an existing world's
inventory again. The routing map excludes reserved holes and checks actual
world IDs. Layout controls distinguish additions and removals and reject a
moved or reused live identity. Rocket removal still refuses the experimental
path until complete-mixture evacuation is implemented; no normal DLC activation
or rocket gameplay acceptance is claimed by this addition.

The new `spaced-out-worlds` development scenario constructs a sealed mixture
probe in every actual generated asteroid. It checks both constituent masses
and ownership in each world, excludes a reserved grid cell, changes the active
camera world and returns while requiring the same advancing owner session and
closed mass/energy ledgers. Merely reporting several world containers cannot
pass this control. Rocket and inter-world transport controls remain separate.

The first `c891a53` cluster run establishes running ownership of all nine
asteroids and owner germ evolution: 23 frames, no rejected advances or skipped
relaxations, and maximum relative mass/energy errors of 2.28e-16/1.84e-16.
It does **not** pass the scenario. Sealing the probe in world 8 displaced
0.01749448 kg of its original oxygen into the centre before the source was
added; that probe measured 1.01749448 kg instead of the required 1 kg. The
fixture now clears the sealed centres and verifies exact vacuum before adding
the unchanged 1 kg oxygen/0.5 kg carbon-dioxide source. Its mass bounds, camera
checks and final observation frames are unchanged. Cold/menu controls were
not reached in that failed run.

The `3c697fc` repeat passes the same nine-world control, a source save,
fresh-process load and return through the menu into a second load. It runs
23 owner frames in the source and 32 total frames after each load. Both load
paths exactly reencode the restored owner image (wrapper 12, core 23); the
menu control verifies teardown and a new owner session. Germ evolution stays
in owner mode 1. Across these runs the maximum relative mass/energy errors are
2.19e-16/3.24e-16. This is WindowsPlayer under Proton, not Windows OS evidence.
The managed fixture is `3c697fc`; native DLLs retain their `c891a53` build
provenance, with identical native sources and recorded binary hashes. These
passes do not certify rockets, transport or byte-exact active continuation.

New rocket cells also need the correct open-space sink. A native capability
now replaces selected space flags atomically after waiting for prior owner
work; it changes no inventory or clock and uses the existing saved space mask.
Template preparation clears a reused slot's old mask before sources arrive;
completed publication classifies its space/interior cells before opening them.
Synthetic controls cover atomic refusal, space loss, reuse as an interior,
unchanged time/inventory at the metadata edit and exact cold reencoding.
The `spaced-out-rocket` control builds an actual platform, engine and capsule
through the normal building lifecycle, waits for the new interior's ownership,
and checks added oxygen/carbon dioxide over its sealed cabin. It remains an
unrun control until its game result is recorded.

The first `13e5345` rocket run passes the nine-asteroid checks again, but fails
fixture construction before any interior is created. Direct generic building
placement omitted the rocket's craft/attachment context; native engine and
capsule components then threw during spawn. The fixture now uses the game's
platform/module construction commands, with its instant-build setting restored
immediately, and waits for the actual paired interior door before reading its
world. No rocket pass or save/load result is taken from that failed run.

The corrected `178aab3` construction control passes: world 9 is registered as
the tenth cluster world, all 996 non-solid cells become owned, and its cabin
retains the added 0.25 kg oxygen and 0.125 kg carbon dioxide over the fixed
eight-frame observation. The source saves at frame 48. Cold and menu loads
both reach frame 56, exactly reencode the same restored wrapper-12/core-23
image and retain all ten worlds; the menu path verifies a second owner session.
The maximum relative mass/energy errors across the runs are 5.09e-16/4.00e-16.
These are Proton controls with `178aab3` managed code and identical `13e5345`
native binaries, whose original provenance is retained. They establish rocket
creation and restoration, not flight, removal or cargo transfer.

`spaced-out-rocket-ports` follows that construction control. It connects the
actual gas/liquid ports in both directions, requires their native paired
components to share the same storage, seeds 0.75 kg/0.25 kg of two constituents at each input,
and waits 16 owner frames for ordinary callbacks. It requires both constituents
at the opposite world's output, empty source/storage, closed world ledgers and
the exact pipe/storage boundary audit. It does not call transfer callbacks or
replace the game's rates.

The `76b36f8` control passes all four directions: every opposite output holds
exactly 0.75 kg/0.25 kg, with empty input pipes/shared native stores and an exact
pipe account. The source saves at frame 68 with four occupied pipes holding
4 kg. Cold and menu loads both reach frame 77 and exactly reencode the same
wrapper-12/core-23 owner image; the menu load verifies a new owner session.
Maximum relative mass/energy errors across the runs are 5.52e-16/6.02e-16.
These are Proton controls with `76b36f8` managed code and the unchanged
`13e5345` native binaries, retaining that build provenance. They do not certify
ordinary activation, rocket removal/flight, teleporters or cargo.

Rocket retirement also needs to finish edits queued by the last native frame
before freeing its cells. A new explicit native input boundary applies the
existing ordered edits and precise receipts without consuming a fluid frame.
It runs no flow, reservoir release, phase conversion, trace/space sink or germ
growth. Deferred edits remain visible and cannot be declared settled. Tests
cover every constituent of a mixed extraction, germ edits without growth,
refused heat/retry, durable outcomes, same-frame view/history invalidation and
exact cold reencoding. Its managed caller fences native work and publishes
callbacks through the normal zero-time game step. Ordinary save semantics are
unchanged; this boundary alone does not implement rocket evacuation.

The first `c269a9e` in-game boundary control fails after all nine-world probes
pass. The diagnostic `7f0fb8f` repeat identifies the refusal as the mass ledger's
unbooked-constituent check; cold/menu phases are not run. Recomputing the actual
cells in `aec8dff` does not fix it: the same refusal reports an absent Latex
constituent as 0 kg. The full scan remains as an independent lifecycle audit,
with the existing zero-scale check and mass/energy bounds unchanged.

A standalone reproduction deliberately fills the native caller's x87 register
stack. The original calling-thread execution, and a new worker inheriting that
state, fail; the control passes after using the solver's own worker with a clean
x87 register/tag state at thread entry. Saving rounding/control words alone
does not clear occupied registers. Lifecycle commands now use that same worker,
without advancing the fluid clock, and return command exceptions to their
caller. Standalone coverage includes both fresh and warmed topology/trace
boundaries. A replacement game control is still required; these failed attempts
provide no lifecycle acceptance.

The `31d53b7` replacement passes source/cold/menu on WindowsPlayer under
Proton. Its zero-time boundary holds owner frame 24, native ticket 4524 and
4.8000000715255737 s throughout; the precise extraction returns 0.25 kg oxygen
and 0.125 kg carbon dioxide, and the return leaves 1.125 kg/0.5625 kg in the
sealed source with an exact pipe account. The actual source saves frame 24;
the older harness entry snapshot reports frame 23, which is retained as-is.
Both loads reach frame 32 and exactly reencode the same wrapper-12/core-23
image; the menu path verifies a new session. Maximum relative mass/energy
errors across the runs are 2.73e-16/2.86e-16. The scenario reporter now refreshes
its completed publication after a lifecycle scenario returns. These controls
remain experimental and do not certify ordinary DLC activation or Windows OS.

### Rocket retirement

The development adapter now prepares a complete retirement inventory on the
solver worker before changing ownership. Its bounded transient `MARET001`
handoff carries both phases, actual per-ID germ removals, full-range mechanical
accounts and precision-energy remainders. Owner-held sub-ULP parcels and
reservoirs anchored in the interior also leave; reservoir contents already
outside the CFD ledger are not debited twice. A stale preparation or queued
input refuses commit without changing the source. This introduces no new
persistent checkpoint fields or solver arithmetic.

After commit, the empty cells stay quarantined until the game finishes its
native grid cleanup. Saves defer/refuse during that interval. The adapter
reserves its native identity separately while allowing early unregister to
remove destroyed Unity objects from the game's visible world list. The owner
retains the pending region until evacuation; native grid free remains deferred,
so another capsule cannot reuse its live rectangle. Landed recovery creates
the ordinary per-species chunks; airborne
recovery uses the game's debris stores and travel lifecycle. Retained pipe
spills are included. In-flight carbon-dioxide particles move to the landed
destination, or become native debris items before their old pool entries
retire. Solids, crew and ordinary pickupable recovery retain the game's path.
Unexpected late inventory refuses cleanup rather than abandoning its anchor.

Standalone tests cover stale/invalid/cancelled preparation, hidden liquids,
fractional germs, an actual 1e-240 kg precision parcel, a retained reservoir,
quarantine/save refusal, exact cold restoration and clean slot reuse. Managed
wire tests check both phases, trace/germ/energy preservation, full-range
mechanics, source identity and every byte truncation; installed-game hook tests
pin both recovery destinations and the allocation fence. The new
`spaced-out-rocket-retire` game control dismantles the constructed capsule with
its nonempty mixed ports, checks recovered constituents, rebuilds it in the
same slot and verifies a fresh mixture. That game result is still required;
ordinary DLC support remains disabled.

The first `14ec7b4` retirement game control passes worlds, rocket creation and
all four mixed-port directions, then completes recovery/unregister of world 9.
It fails at owner frame 71, two frames after the retirement boundary, with
`flow: Private entropy diagnostic is nonfinite`; constituent recovery/rebuild
and cold/menu checks are not accepted. This failure blocked that candidate's DLC activation.
The Proton runner has an explicit `--capture-owner-fault` diagnostic to write
the pre-flow owner dump inside that run's private output directory. It marks
an environment override and cannot be mistaken for ordinary acceptance.

The `d89800c` diagnostic repeat fails earlier: native grid cleanup reenters
while complete-mixture recovery is still running, so the adapter correctly
refuses the free at frame 69. No failing flow occurs and no flow dump is
expected from that attempt. The zero-time game publication can dispatch the
game's scheduled callbacks recursively. Cleanup now records the delete request
and runs it from a later Unity `LateUpdate`, after the recovery callback has
returned and outside any unfinished sim step. Duplicate nested requests are
suppressed; saves stay blocked until completion. The original entropy failure
is not waived or yet proven resolved by this ordering repair.

The `a2f963f` repeat avoids the early-free refusal but still fails the next flow
after 71 completed owner frames. Its private pre-flow dump reproduces that
failure offline: every cell passes the initial EOS/entropy scan, then the
advance throws. A smaller retirement regression also advances a warm physical
tick before any cold restore and passes. Recovery/reuse and loads remain
unaccepted while the larger state's failing stage is investigated.

The captured frame-72 failure is now reproduced and fixed offline: a valid
cell carries about 1e-313 kg of gas before trace removal. The diagnostic's
`R*T/partial` overflows although its mass-weighted entropy is finite. An
exceptional logarithmic fallback avoids the ratio; ordinary finite diagnostic
arithmetic, trace thresholds, physical evolution and checkpoint encoding are
unchanged. The same private capture advances from 14.200000211596489 to
14.400000214576721 seconds with the fix. A regression compares the exceptional
result with a wide evaluation and the ordinary path bit for bit. Actual rocket
recovery/reuse and cold/menu restoration still require a new game control.

The entropy repair passes the full build (386 Python tests, eight skipped;
86 native CTests; all managed suites). Clean old/new builds of all 85
`ma_mac_*` executables retain their physical outputs and exit codes; only the
validation timing fields differ. The long Riemann gate remains unrun.

The `1ccbe75` actual source now passes retirement and slot reuse: it recovers
1 kg oxygen, 0.375 kg carbon dioxide, 0.75 kg water and 0.25 kg polluted water,
closes the removed cells and reuses the same world-9 rectangle. The new cabin
contains none of the former CO2/liquids and retains its new 0.125/0.0625 kg gas
source. The source ends at frame 87 with relative mass/energy errors
2.37e-16/5.56e-16. Fresh-process and menu loads reach frame 96 and reencode the
same wrapper12/core23 image exactly (`8608173e…f4db3`). The menu path verifies
teardown, the actual main menu and a second load into a new owner session. These are
WindowsPlayer/Proton development controls, not ordinary activation or Windows OS
acceptance.

### Inter-asteroid teleporter ports

The `spaced-out-warp-ports` control discovers the actual generated sender and
receiver pairs with the game's normal world-generation tags. It completes
their activation work, connects each endpoint's own gas and liquid pipes,
then seeds 0.75/0.25 kg mixtures. Ordinary callbacks must move both identities
in both directions, empty each input/shared store, and keep the owner and pipe
accounts closed. No transfer callback is invoked manually. The scenario builds
against the installed SDK; its actual game/save/load checks remain unrun.

The `8d49e53` game attempt reaches a healthy owner but fails discovery at
frame 54: only one spawned sender is found, and the game warns of missing
partners. No fluid transfer or load pass is taken from it. The repeat records
the actual generated hardware and runs the teleporter scenario independently
of the destructive central-cell ownership probes, retaining both-direction
requirements and the declared mixtures/windows/bounds.

The independent `b19998e` attempt confirms all four generated endpoint records
in worlds0/2, then exposes a physical heat fault at owner frame 2. Its `9dcb158`
diagnostic repeat captures the same failure. Offline initial EOS checks pass,
but conduction leaves negative thermal energy in two roughly1e-11 kg gas
pockets. A converged global relative residual of about 0.001 J overwhelms their
few microjoules of heat; the conservative face reconstruction reveals it.

The repair refines the same implicit heat equation from its local residual
only when the first conservative update has nonpositive thermal energy. Each
face still carries one shared flux; the original solve and all corrections
share each component's saved iteration cap and unchanged tolerances. No
energy is clamped or created. One correction advances the exact private
capture from 0.40000000596 to 0.60000000894 seconds. A separate synthetic
24x16 control has 61 invalid cells under the old solve; the repair leaves all
temperatures in the initial range, closes energy to 1.93e-18 relative, matches
workers 1/12 and refuses an insufficient total iteration budget atomically.
The ordinary finite heat path and checkpoint format remain unchanged. Clean
`1ccbe75`/`6c91161` builds retain every comparable `ma_mac_*` physical output
and exit code across 85 executables; only validation timings differ, and the
long Riemann gate remains unrun. The fresh Windows build passes the kernel
regression under Wine. Its actual teleporter run passes the former heat fault,
then reaches the hardware check at frame 31 with a healthy owner.

That run finds only the starting world's active endpoints. All four generation
records exist in worlds0/2; the linked asteroid is still undiscovered, so its
material endpoints have not spawned. The fixture now discovers those actual
worlds through `WorldContainer.SetDiscovered(false)` before requesting normal
spawns, as arrival would. It keeps their generated positions, both directions
and all physical inputs/bounds. The installed Windows SDK build passes; the
replacement game result remains required.

The corrected `dc39f60` teleporter source passes all 11 checks at frame 23:
both gas and liquid routes in each direction between worlds0/2 deliver the
full 0.75/0.25 kg mixture and drain their actual input/shared stores. Pipe
accounts are exact. Cold and menu loads reach frame 32 and reencode the same
wrapper12/core23 image (`39b4d723…c3f0da`), with verified teardown/new session.
Maximum relative mass/energy errors across the controls are 3.80e-16/2.81e-16.
Native DLLs retain `6c91161` provenance; all are Proton development controls.
Full CI at `dc39f60` passes 386 Python tests (eight skipped),86 native CTests
and every managed suite.

### Rocket flight

`spaced-out-rocket-flight` fuels the constructed CO2 engine and selects a valid
adjacent space hex. It issues the normal launch command with the same temporary
instant-build fixture switch used for construction, then restores that switch
before game updates. The actual engine animation, fuel use and world-parent
changes must reach `InFlight`; the advancing cabin must retain both gases and
closed world/pipe accounts at the destination. It does not certify preflight
crew or obstruction checks. The scenario compiles against both installed SDKs;
its game and in-flight save/load checks remain unrun.

The `2b291d5` actual flight source passes all four checks and saves at owner
frame 170. The native craft reaches a different hex in `InFlight`; its cabin
keeps 0.25 kg oxygen and 0.125 kg carbon dioxide to rounding, with exact pipe
accounts. Maximum relative mass/energy errors are 6.84e-16/1.06e-15. The
fresh-process and menu loads of that airborne source both reach frame 178 and
reencode the same owner image (`74a69fba…cccfd53`). The menu path verifies
teardown and a new owner session. This proves saved-owner restoration, not
byte-exact active flight continuation. Native DLLs retain their exact
`1ccbe75` provenance; these are Proton controls.

### Cargo and airborne recovery controls

`spaced-out-cargo-gas` and `spaced-out-cargo-liquid` add real small cargo bays
and connected powered modular launch-pad stations. The ordinary unloader
filter initially accepts nothing. After the native loader/distributor places
the declared 0.75/0.25 kg mixture in the actual bay, the control opens that
filter and requires both constituents at the output, no duplicate input or
storage inventory and closed accounts. Empty bays are removed through normal
module deconstruction so both phases fit the same small engine. No cargo or
pipe simulation callback is invoked manually.

`spaced-out-rocket-abandon` follows actual flight and emits the normal
confirmed self-destruct event. It waits for the game's monitor and recovery
callbacks, then requires every cabin/pipe/native-fuel constituent in actual
debris stores, removed interior ownership and closed accounts. These new
controls compile against both SDKs and are registered in both validation
entry points; their game and persistence checks remain unrun.

The first `6c91161` airborne control retires the physical interior with closed
owner/pipe ledgers and recovers its oxygen and both liquids, but fails CO2
recovery (43.375 versus 83.708335876464844 kg including native fuel). Native
debris spawn also reports a cluster-map exception: the held unregister leaves
a destroyed Unity world in the list read by `FloatyAsteroidAnimation`. IDs are
now reserved independently of that list, and the owner retains its pending
rectangle until cleanup. Pure controls cover concurrent allocation, immutable
reservations, reuse conflicts and eventual release. The native self-destruct
packing code also rounds pickupable unit counts. A narrowly bound replacement
preserves continuous gas/liquid quantities while retaining solid rounding and
all original storage/packing operations; unknown bodies refuse the patch.
Both SDK builds and binding controls pass. Actual airborne recovery remains
unaccepted until the replacement run passes the unchanged quantity bounds.

The first cargo process is interrupted by a restart of the shared hardware
display. Its same-package repeat reaches the checks but exposes fixture
placement errors: a tile gap breaks the station chain, the unloader extends
outside its cleared room, and the second power helper is buried. Setup now
uses the actual prefab footprint offsets and the real station site's power
coordinates. Mixture inputs, readiness limits,16-frame observations and
quantity bounds are unchanged. Cargo gameplay/save/load remains unaccepted.

### Spaced Out! fluid systems

The `spaced-out-*` scenarios of [colony-owner.md](colony-owner.md#scenarios) run the
DLC's fluid-touching systems through the game's own mechanisms in a real
Spaced Out! colony (Linux, the private Steam install, `--dlc-mask 1`, harness
run ids in `artifacts/` of the `so-scenarios` worktree), each with the owner's
mass and energy ledgers closed (relative errors at most 3e-16 / 3e-16). The
home asteroid is 160 cells wide with the printing pod at x 72, so one game
holds about 80 cells of arenas to its right; `Arena` now refuses one that
leaves the asteroid (earlier results taken beyond the edge were discarded).

| Scenario | Result (run, bundle revision) |
| --- | --- |
| `spaced-out-radiation` | PASS (`sf-a1`, profile 11, `ee28999`; profile 10: `sf-p6`). The lamp fills owned cells with 428-643 rads (none behind it), the sensor switches, uranium is burnt, no fluid mass changes. **Bug found and fixed:** germs in irradiated owned cells did not die (ONI's native simulation takes radiation x kill rate germs a tick: measured 1000 slimelung germs at 91.7 rads fall by 229, see the legacy-mode run `run-e1`). The owner now does the same inside its tick; the owner reproduces the game's decay to 0.6 germs a step, control cells keep their ordinary rule and the germ accounts close. |
| `spaced-out-hep` | PASS (`sf-a1`, profile 11, `ee28999`; profile 10: `sf-p6`). Two radbolts meeting in owned oxygen leave their summed payload (0.1994 kg) as hot fallout that condenses to nuclear waste; the oxygen is intact and the path holds radiation sickness. A bolt striking a solid wall adds its fallout to the solid cell, which ONI's own simulation handles (nothing reaches the owner), recorded not asserted. |
| `spaced-out-reactor` | PASS (`sf-a1`, profile 11, `ee28999`; profile 10: `sf-p6`). 110 kg of coolant arrives through the conduit, the reactor radiates 6000-11700 rads in range, its over-hot coolant vents (110 kg water and steam reach the owner) and dumped spent-fuel waste (147.6 kg nuclear waste) reaches it. |
| `spaced-out-reactor-meltdown` | PASS (`ph-m7`, profile 11 with the quiescence gate: 84.4 % back, mass 5.5e-16, energy 7.5e-17; `sf-a7`, profile 11, `ee28999`; profile 10: `sf-s1`). Fuel forced past 3000 K: the reactor runs its meltdown to `dead`. The scenario now balances the whole site (owned fluid, native solid tiles, loose items, reactor storage, pipe; the granite floor excluded) from the moment the storage empties: 84-88% of the melted mass (storage plus the game's 10 kg bonus) comes back (about 102-111 kg of liquid nuclear waste, 15-21 kg of corium debris and tiles) and nothing leaves afterwards. ONI's own simulation (`--mode colony-vanilla`, `sf-s2`, `sf-r2`) returns only 49-53%: the rest is the game's design, see below. Ledgers closed (mass 1.6e-16, energy 8.7e-17). |
| `spaced-out-engine-exhaust` | PASS (`sf-a2`, profile 11, `ee28999`; profile 10: `sf-p1`). The CO2, sugar, hydrogen, kerosene, small kerosene, steam and biodiesel cluster engines each exhaust 224 kg (carbon dioxide or steam) into their own sealed vacuum compartment from the game's `RocketEngineCluster.DoBurn`, ledgers closed. |
| `spaced-out-rail-gun` | PASS (`ph-m6`, profile 11 with the quiescence gate; `sf-a4`, profile 11, `ee28999`; profile 10: `sf-p3`). The rail gun's secondary gas and liquid ports take 0.375/0.125 kg and 0.75/0.25 kg mixtures into its storage (a sealed fixture has no sky or destination, so its consumers are set to always consume); a payload opener releases a payload's gas and liquid through its secondary output ports (0.5 kg gas, 1 kg liquid in its pipes), exact pipe accounts. |
| `spaced-out-sublimation-station` | PASS (`sf-a1`, profile 11, `ee28999`; profile 10: `sf-p6`). Toxic sand becomes 6.6 kg of polluted oxygen in the owner; a nuclear waste chunk (400 K, as it must be above 340 K) sublimates 6.9 kg of liquid waste into it. |
| `spaced-out-centrifuge` | PASS (`sf-a1`, profile 11, `ee28999`; profile 10: `sf-p6`). Ore is separated; the 8 kg of molten uranium leaves through the liquid pipe and vent, freezes in the owner's air to 8.0 kg of depleted-uranium debris (its game freeze target). |
| `spaced-out-sludge-press` | PASS (`sf-a3`, profile 11, `ee28999`; profile 10: `sf-p2`). The scenario completes the duplicant's work; mud gives 90 kg water, toxic mud 50 kg polluted water through the press's pipe into the owner. A fabricator drops stored material no queued order needs, so orders are queued before the ingredients. |
| `spaced-out-intakes` | PASS (`sf-a3`, profile 11, `ee28999`; profile 10: `sf-p2`). A mixed gas pipe feeds the enclosed telescope and lead suit locker (0.75 kg oxygen each; the 0.5 kg carbon dioxide is dumped into the owner), a mixed liquid pipe feeds the decontamination shower (0.75 kg water kept; its 0.25 kg polluted water dropped to the owner), pipe accounts exact. |
| `spaced-out-dehydrator` | PASS (`sf-a3`, profile 11, `ee28999`; profile 10: `sf-p2`). A food dehydrator's 6 kg byproduct water, dropped as when emptied, reaches the owner. |
| `spaced-out-vacuum-pocket` | PASS (`sf-a6`, profile 11, `ee28999`; profile 10: `sf-p7`; also `sf-m1`). The 30 x 10 vacuum arena is placed where closing its border displaces natural hydrogen (13 cells within two cells of it at 81,122, the pocket of the original fault) and the owner runs on with the hydrogen conserved and ledgers closed (7e-18 / 1.8e-17), after the 5a4155d fix. |
| `spaced-out-landers` | PASS (`sf-a3`, profile 11, `ee28999`; profile 10: `sf-p2`). The scout lander lands and both it and the landing pod emit carbon dioxide into the owner on the way (8.1 and 4.1 kg). The lander's gas and liquid cargo is not a game mechanism (its storage drops ordinary items) and is not tested. |
| `spaced-out-poi-harvest` | PASS (`ph-m6`, profile 11 with the quiescence gate; `sf-a4`, profile 11, `ee28999`; profile 10: `sf-p3`). Oxygen, carbon dioxide, water and polluted water extracted from a space hex inventory arrive in real gas and liquid cargo bays with exact quantities and exact pipe accounts. The collector's in-flight timing is not run (the extraction call is the game's own). |
| `spaced-out-comets-geysers` | PASS (`ph-m8`, profile 11 with the quiescence gate; `sf-a5`, profile 11, `ee28999`; profile 10: `sf-p4`). Oxylite, snowball and nuclear-waste comets land, molten aluminium, tungsten and niobium geysers erupt into owned oxygen (+174, +6.4 and +5086 kg), ledgers closed. |
| `spaced-out-critters` | PASS (`run-b1`, bundle `4ae7ccf` + scenario source of `db284e4`). A Beeta put in carbon dioxide sleeps after 5 s of exposure and its element consumer takes 1.9 kg from the owner (the consumed-mass events equal the loss). A gas Staterpillar absorbs the arena's carbon dioxide into its storage through the game's `GasAndLiquidConsumerMonitor` mass-consume path and its connector (built and enabled by the creature's own `SpawnConnectorBuilding`/`EnableConnector`) pushes it through a pipe to a vent (2 kg in the pipe at the peak); a liquid Staterpillar does the same with a pool's water (up to 30 kg stored, 17.8 kg in the pipe). Owner, pipe, creature and vent hold every kilogram again once the creatures are quiet (16.08 -> 16.08 kg carbon dioxide, 2970 -> 2970 kg water). **Bug found and fixed:** see below. |
| `spaced-out-plants` | PASS (`run-b1`, same bundle). Eight Spaced Out! plants (swamp harvest, worm, super worm, filter, cylindrica, wine cups, critter trap, toe) read normal pressure and a safe atmosphere in owned oxygen, a wrong atmosphere in hydrogen and, the seven pressure-sensitive ones, low pressure in thin oxygen; the filter plant's element consumer takes 0.147 kg of oxygen from the owner (88 consumed-mass events) and a digesting critter trap plant vents 0.72 kg of hydrogen into it. |

Run ids `sf-*` are `artifacts/so/run-*` of the `so-followups` worktree (Linux, the
private Steam install, `--dlc-mask 1`). Rows give the latest run first: **game
profile 11** (the new-colony default, `61a2aa8`; pinned world `--story-traits V9
--mixing 0`, bundle `ee28999`, runs `sf-a*`) and, after "profile 10", the earlier
run on profile 10 and the `5a4155d` solver (bundle `7e4cb03`, or `7e4cb03` less the
reactor-meltdown check for `sf-p*`; `sf-s1`, `sf-s2`, `sf-t1`, `sf-t2` are exactly
`7e4cb03`). All 25 pass on profile 10; on profile 11 all pass, the launch chain once the convective quiescence gate is in, and all 25 pass again with the gate (`ph-*`, see below).

The earlier cluster scenarios, rerun in the same way (they chain, and the cargo
and airborne-recovery controls need different predecessors, so three games):

| Scenarios (one game each) | Result (run, bundle revision) |
| --- | --- |
| `spaced-out-worlds`, `-rocket`, `-cargo-gas`, `-cargo-liquid` | PASS (`sf-a8`, profile 11, `ee28999`; profile 10: `sf-t1`) |
| `spaced-out-worlds`, `-rocket`, `-rocket-ports`, `-rocket-flight`, `-rocket-abandon` | PASS (`sf-a9`, profile 11, `ee28999`; profile 10: `sf-t2`) |
| `spaced-out-worlds`, `-rocket`, `-rocket-ports`, `-input-flush`, `-rocket-retire`, `-warp-ports` | PASS (`sf-h1`, profile 11; they also pass inside `sf-a10`; profile 10: `sf-p5`) |
| the same, then `-rocket-flight` (one game) | PASS (`ph-g1`, profile 11 with the quiescence gate: 212 frames, mass 5.4e-15, energy 8.7e-15). Before the gate it failed on profile 11 (`sf-a10`, `sf-b1`, `sf-d1`, `sf-e1`, `sf-f1`, `sf-g1`): the owner faulted in the launch, frames 176-187 (see below). PASS on profile 10 (`sf-c1`, `MA_COLONY_KERNEL3_PROFILE10=1`, and `sf-p5`). |

**Fixed (solver, profile 11):** after a retired capsule and an earlier rocket the flight launch faulted with a negative thermal energy in a near-vacuum cell of the launch plume (for example cell 4497 of the 128x42 region: 4.1e-11 kg at 95 K, 1.1e-9 kg after the step). The convective swap moved 1.07e-9 kg of 119 K gas into a cell of 4e-11 kg with its parcel momentum, and the face kinetic-energy debt (-7.1e-5 J, a plume at about 350 m/s) overdrew cells whose total thermal energy was 2.5e-6 J. The convective adjustment stands in for buoyant overturning the resolved flow does not produce, so it now applies only to quiescent cells: a face exchanges nothing when the resolved speed on any face of either cell exceeds its free-convection speed, which also bounds the kinetic debt to about `w^2` per kilogram (see [MAC_GAME_KERNEL.md](../native/MAC_GAME_KERNEL.md#convective-adjustment-profile-11--checkpoint-31)). `mac_game_plume_control.hpp` reproduces the in-game message without the gate and passes with it. With the gate the chain passes (`ph-g1`), as do `-engine-exhaust` (`ph-e1`), `-vacuum-pocket` (`ph-v1`), the ports-to-abandon and cargo chains (`ph-a9`, `ph-a8`), the radiation/HEP/reactor/sublimation/centrifuge game (`ph-m3`) the sludge-press/intakes/dehydrator/landers game (`ph-m5`), reactor-meltdown (`ph-m7`), rail-gun with poi-harvest (`ph-m6`) and comets-geysers (`ph-m8`); `ph-*` are `artifacts/physics/so-*` of the `physics` worktree, same pinned world and flags.

**Reactor meltdown accounting (`sf-s1`, `sf-s2`, `sf-r1`, `sf-r2`, `sf-n1`):** the
melted mass is not lost by the mod. The game's meltdown (`Reactor.MeltdownStates`)
throws about 87 comets of 1 kg each (`NuclearWasteComet`: `massRange` 1,
`explosionMass` 0, `addTileMass` 0, one tile, exhaust element Fallout) and destroys
each body on impact, so a comet's mass is not deposited as such: its impact
makes a tile of corium (0.1-2 kg, read from the cell) and some corium debris, and
its flight leaves fallout exhaust. The stored mass plus the game's 10 kg bonus (about 145 kg)
therefore comes back only in part. Measured over the whole site from the moment
the reactor storage empties (before any comet lands) to the end of the landings:
the mod returns 84-88% (122-129 kg) and the sum is then exactly constant
(five samples equal to 1e-6); ONI's own simulation, the same scenario with the
owner off (new `--mode colony-vanilla --scenario spaced-out-reactor-meltdown`),
returns 49-53% (71-78 kg; its fallout stays a 59-64 kg gas and its hot corium tiles
and items shrink afterwards). The earlier 98 + 14 kg of 147.9 kg was this
design, not an owner loss. Two details of the accounting: a comet can break one
of the arena's granite floor tiles (1 kg to 0.5 kg of debris, as in ONI), so the
floor is excluded; and the 'tiles of 0 kg' printed by the old check is the prefab's
`addTileMass`, not the tile's mass (0.1-2 kg, read from the cell). The scenario now
asserts: every comet has landed, the site gets back at least ONI's own share
(49%) and at most all of it, and nothing leaves after the landings.

**Checks corrected in 1.13.5** (they had stopped passing unnoticed; with
1.13.3's code as well, see [1.13.5](playtest-1.13.5.md#test-harness-repairs)):

- *Nothing leaves after the landings* compared the site's last five mass
  samples to 1e-6. Since natural sublimation (2026-11-09) a corium tile beside
  open gas sublimates into nuclear waste at the element's efficiency of one
  half, the game's own rule, so the site loses half of what such a tile gives
  off: the check failed whenever a comet's tile lay open (2 runs of 3, one of
  them 1.13.3's package). A
  corium tile is now counted at the half its sublimation leaves, and a sample
  may lack the product of the tile mass lost in the four ticks before it (the
  owned cells are read that much later than the native tile). The bound is
  unchanged. A run that met it: tile 9.605893 to 9.525893 kg, the corrected
  sum 538.036976 kg in all five samples, 0.04 kg on its way in one.
- `spaced-out-hep` counted the payload as fallout gas and liquid waste. The
  arena is at 300 K, the waste's freezing point, so the condensed waste
  freezes into loose solid waste within some 90 ticks (0.014 kg of 0.199 kg
  was still liquid at the check). The check counts the frozen waste too; its
  bounds are unchanged.
- `spaced-out-radiation` pairs a kill with the radiation of that frame or
  the one before (overlapped pacing).

These scenarios now run in the release tier
([`LINUX_EXTRA_BATCHES`](performance-acceptance.md#patch-regression)), with
what a chain needs: `spaced-out-rocket-abandon` needs the rocket's port step
before the flight (`spaced-out-rocket,spaced-out-rocket-ports,spaced-out-rocket-flight,spaced-out-rocket-abandon`;
without it the cabin holds two fluids, not the four the check asks for), and
a Spaced Out! start asteroid has room for the arenas of about three
scenarios in one game.

**Fault found, fixed in `5a4155d`:** a 30 x 10 arena carved beside the printing
pod (the first rail-gun run, `run-m1`) closes its border over a natural
hydrogen pocket (seven cells of 0.1128 kg at 319 K); the displaced gas
expands into the still-vacuum interior and the flow solver faults at owner
frame 3: `Private flow EOS cell 89 (29,2 of 30x9): ... [T 0.954 K, P 15.3 Pa,
U -856.8 J, species Hydrogen 0.0019454 kg; domain 1..1e9 K]` (a rarefaction of
light gas into vacuum leaves a cell with negative thermal energy). Large
arenas still slide right past hydrogen pockets; `spaced-out-vacuum-pocket`
reproduces the trigger without sliding and now passes. The EOS fault
message now names the cell's state.

**Critters and plants: what touches fluids.** Read from the game's assemblies:
the Beeta's `ElementConsumer` (carbon dioxide, 0.1 kg/s, radius 3, enabled only
asleep, `storeOnConsume` off), the gas and liquid Staterpillars
(`GasAndLiquidConsumerMonitor` consuming unbreathable gas or any liquid into
their `Storage`, drained by the connector's `ConduitDispenser` into a pipe), the
filter plant's `ElementConsumer` (oxygen, 1/120 kg/s), the critter trap plant's
hydrogen vented with `AddRemoveSubstance`, and the `PressureVulnerable` reading
of every plant (the toe plant dies above 283 K and the cylindrica below 288 K, so
the scenario keeps the toe plant in a 265 K chamber of its own). The Beeta hive,
the divergent beetle and worm eat and make solids only (uranium ore, sulfur,
sucrose, mud); the hive's radiation is `spaced-out-radiation`'s system, and the
Beeta's mining of uranium ore is a solid cell edit with no fluid, which the
owner has passed on to ONI only since 1.13.9
([until then the tile kept its ore](colony-owner.md#element-consumers-and-emitters)). The wild
Staterpillar's connector exists only while it sleeps at night (the idle
`ConduitSleepMonitor` destroys it otherwise), so the scenario spawns it with the
creature's own methods once the creature's monitors have started.

**Bug found by `spaced-out-critters`, fixed.** ONI keeps a version in the top byte
of a callback handle, so a slot reused 128 times has a negative index. The owner
treated every negative callback as "none", so a consume or emit request with
such a handle took (or placed) its mass but produced no receipt: about one
Staterpillar request in fifty lost 0.1 kg of gas or 2 kg of water for good
(intermittent: 6 of 11 runs failed; the trace pairs each request's handle with its
callback and the unanswered ones were exactly the negative handles). Only -1 is
no callback now (receipt settlement, saved callback-owned requests, rebind
check, saved-request description); `oni_colony_tests` has a new control that
fails without the change. Solver arithmetic is unchanged; checkpoint bytes are
unchanged unless a request with a versioned handle is pending at a save (it was
refused at restore before).

Not covered by a scenario of its own: the research-centre converter (consumes
solids only), the wall toilet (needs a duplicant), the cargo-lander's cargo
(not a game mechanism), the cluster-telescope and rocket interior door beyond
the existing rocket controls, and the fluid-touching DLC prefabs that only read published cells.

The 2026-10-26 request covers Spaced Out!, Frosty, Bionic, Prehistoric and
Aquatic: every one of their 32 selections on Linux and Windows x64. This
extends the [base-game playtest](playtest-plan.md); it does not certify the
remaining content adapters or change any accuracy gate.

`tools/oni_dlc_matrix.py plan` prints the 64 OS/content rows, initially
unrun. The mask's fixed bit order is:

| Bit value | Content | Game ID |
| --- | --- | --- |
| 1 | Spaced Out! | `EXPANSION1_ID` |
| 2 | Frosty | `DLC2_ID` |
| 4 | Bionic | `DLC3_ID` |
| 8 | Prehistoric | `DLC4_ID` |
| 16 | Aquatic | `DLC5_ID` |

Mask 0 selects the base game; 31 selects all five. The empty string is the
game's vanilla ID. The text `VANILLA_ID` is invalid.

## Running a selection

The Linux and Proton harnesses accept `--dlc-mask 0..31`. They set all five
ordinary menu preferences in a fresh private profile and enable the test mod
for every content ID. The Windows runner accepts `-ColonyOwner -DlcMask N`;
it preserves unrelated preferences and restores the original file afterwards.
Steam and the game retain their normal ownership checks.

The managed development request records `DlcMask`. Before world generation
or loading, the game compares it with `DlcManager.GetActiveDLCIds()`. A missing
pack, unknown ID or different selection fails the run. The host also checks
the actual runtime and colony content IDs; writing preference flags alone
cannot establish coverage. Existing requests without a mask retain their
previous selection behaviour.

From a frozen checkout and an immutable private package, run one target:

```sh
python3 tools/oni_dlc_matrix.py run --target linux \
  --runner-source /private/frozen-runner --package /private/linux-package \
  --output /private/new-linux-evidence
```

Use `--target windows` on Windows with Python and PowerShell 7, or
`--target proton --proton /private/installed-proton` on Linux. The Proton
route is additional WindowsPlayer evidence; it cannot fill Windows OS rows.
`--masks 0 20` limits a diagnostic run to those selections and cannot pass
full target coverage. On Linux, each individual game goes through
`tools/game_slot.sh low`, releasing the slot between phases.
`--game-slot` can name the same shared wrapper in another home directory;
a missing wrapper refuses the run. Queue time does not consume the inner
game's timeout. Run the outer matrix directly: putting the whole matrix under
one game-slot call would keep the release chain waiting across several games.
Builds and standalone checks use `run-locked.sh high` separately.

For each selection, the runner creates a new colony, saves it, loads that
source in a fresh process, and tests an in-process return through the menu
and second load. Spaced Out! rows require more than one world. Every phase
requires a running `MacClosedWorld`, closed mixed-pipe audits, the expected
content IDs, and successful game-side completion. Loads must reencode the
restored owner image; menu loads must verify teardown and the menu boundary.
Development owner overrides cannot establish ordinary DLC compatibility.
The source save must remain unchanged. Runner/package hashes are checked
before and after each phase. The first rejection stops the matrix and leaves
later rows unrun, preserving the failure and source receipts in `matrix.json`.
Saves, runtime reports and captures stay private.

## Earlier content blocker

Steam installed the missing content on December 20. The following earlier
result shows why enabled preferences alone cannot establish coverage.

The private Linux `dlc-readers-aquatic-r2` run reached the menu and passed
native attachment, then refused before world generation: requested mask 16,
observed active IDs empty. Its fresh KPlayerPrefs retained `DLC5_ID.ENABLED: 1`
and the four disabled flags. Local inspection confirms these are the game's
ordinary preference keys. The Linux installation at the time contained none of
`expansion1_bundle`, `dlc2_bundle`, `dlc3_bundle`, `dlc4_bundle` or `dlc5_bundle`;
the game requires installed content as well as its platform subscription.
The observed failure did not establish the account's ownership status.

## Remaining exits

The first pack reader adapters are in `ColonyDlcFluidReaders`:

- Aquatic habitat checks use the owner's total physical liquid occupancy,
  including liquid under a gas compatibility projection. The game's existing
  caller-supplied substantial-liquid threshold remains the threshold. Its
  swimming and suffocation monitors reach this through
  `Grid.IsSubstantialLiquidUnsafe`; stored creatures keep their original rule.
- Bionic refill scoring counts breathable minority oxygen using the same
  owner breathing rule as the gas provider. It retains the game's sample
  denominator, binary32 addition order, world boundaries and other safety
  flags. Native/unowned samples keep their existing element-tag rule.

The `dlc-fluid-readers` game scenario constructs both hidden-phase cases and
calls the actual refill/habitat methods. With Aquatic selected it also spawns
the pack's puffer fish and checks its own `FlopMonitor` on land and in water. A base-game
query check cannot establish that Aquatic content check. The private Linux
`dlc-readers-base-r3` run passes both query checks on core23/profile5: actual
refill scoring sees the hidden oxygen, and the habitat method sees physical
liquid below a gas projection while retaining its caller's threshold. (Since
the shown-phase decision of 2026-11-23 that cell, two fifths liquid, is shown
as its liquid; from 1.13.5 the check asks for the physical liquid fraction
and the caller's threshold whatever the cell shows.) The
[1.16.0 playtest](#private-1160-playtest) adds the live fish and the
Bionic tank receipt. The [1.16.1 checks](playtest-1.16.1.md) exercise
overflow. Additional aquatic conversions remain separate checks.

The same reader implementation also passes the existing Linux pacu and hazard
controls in `base-liquid-readers-r5`: swimming, scalding, dense-air ear damage
and submerged breath holding. These are base-game regressions, not pack
gameplay acceptance.

Standalone checks pass: 86 Linux Release CTests, 378 Python tests (four
skipped), and 227 managed boundary scenarios. The adapter compiles against
both installed game assemblies; the Windows script passes PowerShell parsing
and refuses execution on Linux. No new DLC game run has been accepted.

The private receipt/reader packages have no portable Linux provenance. An
offline Ubuntu 22.04 build passes all 86 CTests, but its ABI check rejects the
existing solver's `hypot@GLIBC_2.35` import against the declared GLIBC 2.34
ceiling. The current-host diagnostic package is not a portable release.
No ABI pass was recorded and no solver arithmetic was changed to hide this
failure. Native Windows compilation and actual Windows OS runs remain separate
checks; compiling the managed adapter against Windows assemblies proves neither.
(Later: `e7775db` replaced the solver's `hypot@GLIBC_2.35` import; the Ubuntu 22.04 build
now passes its ABI check with requirements of GLIBC 2.34 or lower.)

Ordinary Spaced Out! activation now uses the same cluster layout, capability
checks and lifecycle adapters as the targeted controls. The new ordinary
source/cold/menu and UI checks remain required for its current package. Full
cluster gameplay acceptance remains open. Bionic
oxygen and aquatic ecosystem adapters also remain incomplete. The matrix is a
compatibility check, not proof of every pack's gameplay systems.

The `c942141` cargo repeat fixes the stations' power and placement but still
fails loading and unloading for both phases: each native intake holds its
mixture while its cargo bay stays empty. The 131-frame source has healthy
owner and exact pipe accounts; no save/load phases are accepted from this
failure. The next diagnostic records the pad's actual distributor state,
landed rocket, linked stations and every station storage, retaining the same
source quantities and observation windows. Ordinary activation remains gated.

The `c942141` airborne source passes all five scenarios at frame 191. Its
actual native self-destruct recovers 1 kg oxygen, 83.708335876464844 kg carbon
dioxide (including fuel), 0.75 kg water and 0.25 kg polluted water, within the
unchanged 1e-6 kg bounds. No dead-world map exception occurs and the retired
cells are unowned; maximum relative mass/energy errors are 7.22e-16/1.27e-15.
The landed source passes at frame 84, recovers its four original quantities
and reuses world 9's exact grid slot without inheriting former fluids.
These are source controls; their replacement cold/menu results remain pending.

The `232a7e8` cargo diagnostic confirms a landed rocket, operational pad and
both physically linked stations, with the mixtures held in loader storage.
The fixture selected the cargo filters before `TreeFilterable.OnSpawn`, whose
native validation removes selections absent from discovered categories. The
replacement applies player selections after that lifecycle boundary, before
seeding, and retains all source masses and observation windows. A passing
replacement game control is still required.

Exact stored-fluid heat/biology and nonempty schema5 cold rebinding remain open
in [mixed pipes](mixed-pipes.md). Native receipts remove the former multi-kJ
missing-credit defect across queued thermal proxy resets. The user classified
the measured remaining 0.703 J residual as non-consequential on 2026-10-26;
it no longer blocks acceptance, while its original diagnostic remains recorded.
Native scheduling
capture/restore is wired to a development schema5 control with pristine empty
stores. Its actual Linux cold/menu controls now pass restoration, but the
uninterrupted/restored owner and pipe observations differ on the first resumed
frame; active continuation remains unaccepted. A restored image's
exact reencoding proves restoration only; the matrix explicitly leaves byte-exact **active**
continuation unverified. The [F3 levelling and F4 conduction proofs](base-game-floor.md)
also remain open, with their original grids, metrics and bounds.

The `0b93056` cargo replacement passes both phases at frame 128. Both bays
hold and unload exactly 0.75 kg/0.25 kg through actual linked stations, leaving
empty loaders/bays and exact pipe accounts. Maximum relative mass/energy errors
are 7.00e-16/8.04e-16. The filter selections survive when applied after spawn.
Its cold/menu phases continue separately. Native `6c91161` also passes all 86
Windows cross-build CTests under Wine, in addition to the recorded Linux suite
and clean all-MAC output comparison. Ordinary activation no longer needs the
development environment variable; final package controls use no owner override.
