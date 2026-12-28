# Implementation status

**Face forces, 1.13.0 (2026-11-23):** another mod can drive the fluid on a
cell face with a fan curve through the public class
`MixedAtmospheres.Oni.Interop.FaceForces` ([interface and contract](face-forces.md),
[kernel](../native/MAC_GAME_KERNEL.md#face-forces-1130)). The force's impulse
and work are booked as external inputs, nothing is saved, and without a handle
every solver output is unchanged. Game-free controls cover the kernel, the
owner's handles and journal replay; the `face-forces` game scenario drives a
face through the class and, with the fan mod installed, a real Wall Fan.

**Release-candidate evaluation, 2026-10-30:** [the report](release-candidate-2026-10-30.md)
records public Steam 24423041 / ONI 744825 compatibility, all 15 frozen gameplay
batches (62/65 scenarios pass), nine asteroid stability runs and affected
current-code checks. `0af5dfe` removes a redundant first-EOS allocation with
all 88 MAC outputs/exits and replay bytes unchanged. `3601ff5` prevents
withdrawal before initial thermal registration; live DLC testing still finds
later native heat arriving after drain, so exact storage remains incomplete.
`602b324` corrects the guard for insulated carriers without active contacts.
Full affected managed/Python/contract suites pass. The 90-test Linux,
Windows/Wine and Ubuntu 22.04 native results apply to the unchanged native
code by source/library hashes. Actual 900-frame speeds are 2.948404× base /
2.134842× DLC; a longer normal-reserve base run slows severely. The candidate
is not release-ready, and actual Windows OS checks remain pending.

**Region activity integration, 2026-10-28:** new colonies select game
profile9/core28 with owner wrapper14 (flags29). Activity tiers are the default;
Always simulate is available for new colonies, and supported older profiles
retain their saved behavior. The owner records activity clocks, actor census
and pending frame inputs across saves; passive solid conduction alone does not
wake a region. Native and engine-free controls cover region cadence, lifecycle,
frame ordering, pending save/load, selective postprocessing and census geometry.
A final integration build passed 89 Linux Release CTests, 89 Windows x64/Wine
CTests, 439 Python tests and the managed/game-contract suites. Focused owner
and regional-scheduler controls passed ASan/UBSan; the complete instrumented
game-kernel target retains a reproduced pre-existing zero-add control failure.
The base-game lifecycle cohort passes 16 checks. Pending cold load, paused
resave and a second cold file readback preserve the saved actor binding and
claim the queued packet once. The same source/cold-resave/file-readback cohort
also passes with Spaced Out! active across nine worlds and 79 species. Windows
OS checks remain pending. Fresh Linux Terra reaches
about 2.80× warmed owner/game progress, with three GCs in a clean 15 s window.
Actual 3× and release acceptance remain open. See [activity controls](region-activity-controls.md) and
[performance acceptance](performance-acceptance.md).

**Exact native optimization, 2026-10-28:** uniquely held germ edits stage only
touched passive vectors; complete replay bytes remain equal and native owner
means fall 15–20% in two captured windows. All 89 Linux/Windows-under-Wine tests,
87 short MAC output comparisons and managed/Python suites pass. Two longer Linux
runs still reach only about 2.6× warmed speed; actual 3× remains open.

**Texture allocation reduction, 2026-10-28:** bounded numeric texture caching
retains original rich/fallback behavior and passes 569,496 controls in each
standard default/opt-out process. A private Linux comparison halves clean-window
GC frames and reaches 2.667× warmed speed; Windows OS and sustained 3× remain open.
The 2026-10-29 DLC follow-up identifies unnecessary modulo-collision rejection
and now admits bounded conflicting indices as cache misses under the existing
slot locks and complete keys. Same-binary private DLC runs reach
1.906→1.948× with lower heap-growth estimates, and 6,144 actual CPU texture
destination comparisons match the rich path. This is not GPU readback or
representative 3× acceptance.

**Idle receipt delivery, 2026-10-29:** the default-on pump drains only a
successfully published, sequence-fenced byproduct prefix during idle Unity
frames. It preserves normal callback delivery, settlement, pause/load guards
and the original publication budget. Actual-body controls, real game-Mono ABI,
Windows adapter contract and the full managed/Python suites pass. Bounded
pacing credit is also integrated with 2 s retention, at most `1f/30f` repayment
and the original argument cap and busy guards. Permanent pure and actual
game-Mono patch-order/opt-out controls pass. The private
combined pump/pacing experiment reaches about 3× in a starting base-game colony
but only 1.955× in nine-world Spaced Out!. Real save/readback, pending-packet,
Lead merge/survival and precise-pipe custody controls pass; broader performance
and Windows OS acceptance remain open. See [scope](performance-acceptance.md#idle-frame-byproducts-and-combined-pacing-2026-10-29).

**Held native snapshots, 2026-10-29:** explicit immutable mass snapshots avoid
copying unchanged regional vectors while preserving owned deep copies and
retained mutable references. Tagged storage reduces the verified x64 material
cell from 104 to 96 bytes. The selected representation improves captured DLC
mean/p95, reaches 2.090× in a private real DLC probe versus 1.948× with the
previous native code, and retains nominal 2.997× base-game progress. These
ordered comparisons have varying runtime workloads and do not establish
representative 3×. Fresh Linux and Windows-under-Wine suites pass 90 tests,
with 342 permanent storage controls, sanitizer checks and all managed/Python
checks. Successful checkpoint bytes and solver arithmetic are unchanged;
positive-zero assignment now preserves prior contents if interning fails.

**Temperature regression, 2026-10-28:** controlled digging in the user's
uploaded colony reproduced large gas overfill and temperature swings.
Profile6 / core24 checks pressure intervals before transport and advances
disconnected regions independently. The same twelve-dig WindowsPlayer/Proton
control now keeps the observed cell at 32.3–34.6°C rather than falling below
−78°C. Fresh Fast-preset generation/digging, all 89 native tests on each
platform route, clean preservation of legacy MAC outputs, completed-frame32
writing and ordinary cold/menu loading pass. Focused pressure/region controls
also pass AddressSanitizer/UBSan. The clean `59cce0f` private Windows ZIP is packaged;
performance remains below the release target. Earlier pressure-profile R&D saves are refused with new-colony
instructions. See [the solver record](../native/MAC_GAME_KERNEL.md#pressure-intervals-after-digging).

**Latest R&D update, 2026-10-27:** nitrogen removed; older saves need not be
preserved. CO₂ breathing limits default off and can be changed during play.
Settings open on Gameplay, with solver presets and technical controls under
Advanced. Current verification is recorded in [settings](settings.md#verification-2026-10-27).
The dated release evidence below predates this direction.

Release engineering now includes gated schema6 native-port state, exact
nonempty reservoir rebinding and verified zero-capacity projection retirement
through native heat ABI2. Focused Linux cleanup and cold/menu controls pass;
byte-exact full-colony continuation and broader storage lifecycle coverage
remain required. See [current work](feature-completion-status.md) and
[saved pipe framing](mixed-pipes.md#saved-framing).
The drained-store control now preserves identical history through eight source,
eight cold and eight menu frames on Linux and WindowsPlayer/Proton. Native
conduit message completion replaces the former temperature-equality save
heuristic; full world/pipe continuation remains open.
Gated schema7 now retains completed histories after empty reservoir demolition;
Linux and WindowsPlayer/Proton each pass eight checks and retain identical
source/cold/menu histories without a live host. Nonempty teardown and containers remain open.


The [current private Windows candidate](spaced-out-private-playtest.md) lists
its exact archive, hashes and tested native/managed scope. Current Linux
activity/save cohorts pass. Windows OS speed, smooth input and broader release
acceptance remain open.

Spaced Out! update, 2026-10-27: ordinary new colonies now use the cluster
owner without a development opt-in. Targeted controls pass multi-asteroid
ownership, rocket creation and mixed ports, actual flight, landed and airborne
retirement, slot reuse, teleporters and gas/liquid cargo. Current-package
ordinary New Game and save/load controls pass; Windows OS still needs
the user's PC. See [DLC evidence](dlc-compatibility.md).

## Base-game playtest ([plan](playtest-plan.md))

Current repairs and the work beyond private playtesting are tracked in
[feature completion work](feature-completion-status.md).

Current state on 2026-10-28. [Private-playtest acceptance](private-playtest-release.md) remains open. New colonies use profile9/core28 with boil-only phase change, activity tiers, mixed pipes and pipe saves (flags29); the choice of Always simulate is saved for a new colony. The integrated base-game and Spaced Out! activity/pending-save cohorts pass on Linux; the broader scenario matrix and Windows OS behavior need validation. One line per system; details in the linked pages.

| System | State |
| --- | --- |
| [Material catalogue](material-catalogue.md) | Every game gas and liquid becomes a species from game values read at runtime plus cited reference data; liquid/vapour pairs boil by pressure from the game's boiling point. |
| [Colony owner](colony-owner.md) | A normal base-game colony starts one whole-asteroid owner (Terra: 30,915 open cells, 78 materials). It publishes cells and routes emission, consumption and heat with closed ledgers. The final current-profile nine-asteroid sweep and prepared ten-cycle run are pending. |
| [Region activity](region-activity-controls.md) | The owner selects active, remote and paused regions from actors, inputs and body contacts, preserving clocks and frame delivery in core28/wrapper14. Linux base-game and Spaced Out! census/pending-save cohorts pass; actual sustained 3× and Windows OS acceptance remain open. |
| [Import settle](colony-owner.md#import) | Liquid bodies flood their basins to one hydrostatic level, gas regions reach one pressure layered by density (no mixing); liquid that cannot fit goes to a booked reservoir (Terra: 656 t) that seeps back as its pocket gains room; supersaturated vapour condenses, and a liquid beside vacuum starts under its saturated vapour. |
| [Terrain](colony-owner.md#terrain) | Dig and tile building open and close cells with booked refill and displacement; ONI's replacement replaces a cell's fluid; airlocks close by displacement and open by digging; [airflow tiles](colony-owner.md#airflow-tiles) close their faces to liquid; falling sand lands as a tile; melting and freezing open and close cells (in game: `terrain`, `door`, `airflow`, `falling`, `freeze-melt`, `building-melt`, `meteor`). |
| [Pacing](colony-owner.md#pacing) | The owner steps on its own thread with predictive step control; the game clock slows to the owner's rate and holds before a tick the owner has not finished. The mixture presentation keeps each completed frame's readings as a compact pooled copy and builds a cell's reading when a reader asks for it, so it no longer allocates tens of MB per owner frame (the cause of once-a-second garbage-collection stalls in the first Windows playtest); a publication spends at most 2 ms on receipts and leaves further solid byproducts for the next one ([main-thread smoothness](colony-owner.md#main-thread-smoothness)). Between frames the game waits only for the end-of-frame projection (about 30 ms) and a Unity frame. |
| [Saves](colony-owner.md#saves) | Mixed-pipe saves are on by default. Ordinary saves and cold/menu restoration pass bounded controls, including saved non-default settings in WindowsPlayer. Natural autosaves and long-run acceptance remain pending. Exact owned-storage schema6 is no longer a release requirement (user decision 2026-11-04): storage beyond the reservoirs stays ONI's own and its crossings with the owner are booked ([storage crossings](colony-owner.md#storage-crossings)); the writer stays development-only and off by default. Byte-exact active continuation remains a public-release requirement whose scope awaits the user. Owner continuation under identical inputs passes on actual base and Spaced Out! saves, cold and menu; a loaded game cannot regenerate identical inputs ([evidence](colony-owner.md#continuation-evidence)). Older R&D saves need not be preserved. |
| Readers | Pressure and easy-mode breathing read the owner; ONI's element cache follows the owner's cells (a cell the owner leaves is announced back); the [mixture renderer, hover, overlays and status panel](colony-owner.md#presentation) show the owner's mixtures; duplicants' breath status explains why the air fails (in game: `suit`). |
| [Settings](settings.md) | Gameplay includes the live CO₂ switch and the saved Region simulation choice for new colonies; Display & keys and Advanced contain preferences, solver presets and technical controls. Earlier evidence: WindowsPlayer UI create/save/reset/load and cold restoration of Precise + Strict settings pass. A loaded colony's solver, evaporation, region and breathing settings change that colony from its next frame and its next save (2026-11-08); the worker preference applies during play and defaults to physical cores. |
| [Liquids](colony-owner.md#liquids) | Liquids of one miscibility group mix in one phase; other liquids keep sharp interfaces and settle by density (standalone controls). |
| [Phase change](colony-owner.md#phase-change) | Liquid/vapour pairs evaporate and condense toward saturation (1 s relaxation) at fixed U, with no liquid above a pair's critical temperature; new colonies default to the [boil-only rule](../native/MAC_PHASE_CHANGE.md#boil-only-rule) (no evaporation below the pressure-dependent boiling point, ONI-like condensation, core25); native freezing and melting open and close cells; [conversions](colony-owner.md#conversions) change identity with booked transfers and debris byproducts (standalone controls); solid byproducts and hidden-liquid freezes reach the game in [batches](colony-owner.md#byproduct-batches) per cell and element (1 g or 10 s; 2026-11-05). |
| [Element consumers and emitters](colony-owner.md#element-consumers-and-emitters) | The owner holds every consumer and emitter registration (ONI's native simulation keeps none) and runs them: consumers by element or the whole gas/liquid mixture (a consumer naming an element takes only it), emitters with their blocked callbacks (in game: `wheezewort`, `life-support`, `mask-station`, `oxyfern`, `puft`, `breathing`). |
| [Germs](colony-owner.md#germs) | The owner evolves disease identities by the game's world rules (diffusion, then growth/death by medium and temperature; mixtures weight constituent rules by mass); activity tiers apply this work on the region's selected cadence. Births/deaths are booked and audited, and clocks, queued edits and accounts are saved. Earlier in-game `germ-oracle` predicts 778/778 native single-cell steps and `world-germs` evolves two identities in one cell with closed accounts; current integrated game checks remain pending. Pipe biology passes separately ([mixed pipes](mixed-pipes.md)); old saves keep the legacy shadow mode. |
| [Machines](colony-owner.md#machines) | Mixed pipes, saves, pumps, vents, filters, valves, bridges and machine ports are on by default. Linux/Windows selected mixed-pipe controls pass; the final complete gameplay sweep is in progress. Recipes consume their own elements, preserve other constituents and book balance energy. A blocked electrolyzer consumes no water or power. |
| [Sensors](colony-owner.md#sensors) | Element sensors read the mixture (element above 0.1% of its phase); germ sensors count every identity; pressure sensors read the owner (in game: `sensor`, `plant`). |
| [Native bodies](colony-owner.md#native-bodies) | Native tiles, buildings, items and pipes exchange booked heat/mass through the shadow. Windows conduit contact replay matches 1,032 actual carrier results bit for bit with zero residual; biology dispatch uses verified platform-specific method signatures. Falling solids preserve minority constituents and all germ identities in native controls. |
| Speed | Windows mimalloc/ARM math reduced an earlier same-dump offline Wine kernel mean from 226 to126ms (Linux122ms). This excludes game publication and does not measure Windows OS speed. Player.log reports owner/stage times and game/real pace; performance work continues after playtest readiness. |
| Other mods | Other mods' Harmony patches on verified game methods are accepted ([how](game-update-resilience.md#other-mods)); Rephysicalized runs beside the mod in either order, its oxygen intake reads the owner's mixture (scenario `rephysicalized`, 1.14.0, [how](colony-owner.md#other-mods-rephysicalized)); a colony whose elements changed is refused with what differs; other mods' own pipe components are served on owned pipes ([how](mixed-pipes.md#other-mods-pipe-components)). Moono (1.15.0): admitted by the game's files and the contract's member keys, tested on Linux only ([how](game-update-resilience.md#moono)). |
| [Accuracy floor](base-game-floor.md) | Profile5 keeps the accepted game approximation and fixed conservation audits. The remaining floor proofs, including F3 levelling time and F4 conduction, are deferred for the first private playtest under the 2026-10-25 amendment. Physics gate inputs and bounds are unchanged. |
| Open | Final same-bundle65-scenario gameplay sweep, nine base-game asteroids, prepared ten-cycle survival with natural autosaves, final WindowsPlayer cycle/reload/quit checks and immutable install package. Byte-exact active continuation remains later work under the user amendment; exact owned-storage heat/biology is dropped as a requirement (2026-11-04, [storage crossings](colony-owner.md#storage-crossings)). |

## Earlier development record

Current state on 2026-10-19. This is a private development milestone: the
overhaul is incomplete and no first-playable or release gate has passed. The
accepted [completion plan](completion-plan.md) is the execution target and
[playtesting readiness](playtesting-readiness.md) tracks the five gates to an
ordinary playtest. Each row below says what exists, where it is verified and
what is open; the linked document owns the contract and reproduction steps.

The production architecture is [native SimDLL hooks](native-backend-integration.md)
(accepted 2026-10-16). The production colony fluid solver is `MacClosedWorld`
(`native/src/mac_*.cpp`), decided by the user on 2026-10-18. ONI's native fluid
simulation is what the mod replaces; it is never used as the solver. Today
`MacClosedWorld` runs only in a bounded development room, and the surrounding
colony keeps native ONI physics.

The [real-time timestep implementation](production-timestep-progress.md) adds
checked IPO, exact arithmetic fast paths, fused pressure thermodynamics,
deferred full-frame audits and disconnected/hydrostatic equilibrium controls.
The next slice retains full-range vertical gravity work and potential flux, with
10,000-step and checkpoint controls. [Persistent primary U](../native/MAC_PRIMARY_REMAINDERS.md)
now retains a normal or flagged-range rounding correction across every MAC stage,
energy accounts and physical version-10 checkpoints. Phase conversion also
observes carried U at its changed temperature, retaining the original entropy
allowance and converted masses. The zero-correction writers
for versions 2/3/5/6/7/8/9 keep their bytes. The unchanged standalone production
water-heat control passes (+3.81470e-6 J against 0.00594585 J after 123 frames).
Release, ASan/UBSan and Ubuntu 22.04 each pass 69 CTests. ThreadSanitizer,
MinGW/Wine, saved data and cross-platform continuation controls pass; two baseline
physics-reader failures remain open. Thermal diagnostic ABI 2 exposes certified
idle intervals without counting them as physical stages. Release/Ubuntu each pass
69 CTests; affected ASan/UBSan, ThreadSanitizer and MinGW/Wine suites pass, along
with 198 snapshot scenarios, 301 Python tests (four skips) and fifteen isolated
Linux domain controls. U-enabled LinuxPlayer and WindowsPlayer/Proton water-heat
source/save and fresh-process reload pass, including paused frame-zero saving and
120 exact continued frames. Actual Windows OS runs and the remaining current-package
game cohort are pending. Volume
remainders remain open. An opt-in ideal-gas constitutive volume component now
retains the returned high/low volume through continued work calls; 80 responses
pass 1,251 independent saved checks and reject eight corruptions. All 71 Release
CTests, six affected ASan/UBSan, five ThreadSanitizer and six MinGW/Wine suites
pass, with identical scientific records. All 81 preceding MAC scientific outputs
and the U-era wave SHA are unchanged. Owner/remap integration, liquid/mixed
volumes and volume checkpoint persistence remain pending. These controls do not close the physics gate.
Sparse transport accumulation now allocates full-range accounts only for present
constituents and incoming donors, removing the former 16-million-slot product cap.
A 4,097-species/4,096-cell EOS parcel control passes; primary inventories and
reconstruction fields remain dense ([transport contract](../native/MAC_TRANSPORT.md#sparse-constituent-workspace)).
Compact normal accumulators preserve the original full-range expansion component
for component while reducing their object size from 128 to 72 bytes; all 38
comparable saved MAC captures remain byte-identical. The strong-flow failure remains.
The [large-grid exact-sum follow-up](production-timestep-progress.md#large-grid-exact-sum-capacity)
also removes the 4,096-component accounting limit without dropping terms. A
250,000-cell wave completes one 0.01-second step and exact checkpoint restoration,
but takes about 30 seconds; the sustained real-time gate remains open.
A [pressure-increment restart](../native/MAC_PRESSURE_INCREMENTS.md) now resolves
previously stalled larger implicit steps at the original geometry and accounting
bounds. Actual U/K/G, coupled liquids and checkpoint continuation pass bounded
controls. The larger-step wave accuracy comparison still fails; defaults remain
unchanged.
The heat stage also reuses validated EOS readings with explicit per-pair updates;
72 replay stages and the 27-test Linux suite pass, with the heat/compression saved
outputs unchanged. Coupled pressure now retains full incoming motion and sweeps,
checking actual per-cell work and exposing updates unresolved across high U and
its persisted correction. Physics and real-time colony acceptance remain open.
The coupled constitutive callback now reuses completed isentropic queries; its
saved work/pressure/owner/range outputs remain exact, and the Linux suite has 29
passing tests. This reduces solver cost without changing a physical selector.
The latest paired 256-cell wave takes about 436 ms with exact baseline continuation,
but a 4,096-cell wave still takes about 6.63 seconds per 0.1 simulated seconds and a
250,000-cell sample timed out at 45 seconds. The accepted 250,000-cell/32-duplicant
real-time target and every first-playable gate remain open.

Conservative [gas diffusion](../native/MAC_DIFFUSION.md) is merged into main as
formulation 2. It supplies species-specific exchange with carried enthalpy,
physical and accelerated modes, completed-frame configuration and versioned
checkpoints (`MACCLS01` version 5 for reference; version 6 for production
midpoint, or 7/8 with opt-in two-moment pressure).
Historical selector-1 version-4/5 images explicitly reject after retirement.

The Maxwell–Stefan driving force includes pressure diffusion, in a symmetric
positive-semidefinite discrete form, so its first-order entropy production
cannot be negative. Faces touching empty cells carry no flux. Correlations
outside their validated ranges are extrapolated, combined with the cell's
Knudsen limit and counted.

These pass:

- binary analytical controls (1.1e-5 of the perturbation);
- independent Maxwell–Stefan ordinary-air comparisons (at most 0.0407%
  mixing-time model error);
- the review's opposing-gradient, empty-cell and 200–600 K, 1e-9 Pa–500 kPa
  controls in both modes;
- Linux address and undefined-behaviour sanitizers.

On 2026-10-18 the native Linux game ran with the default physical mode (ONI
744825, Ubuntu 22.04 compatibility libraries, private display). The six-cell
mixed-air scene and the 7×5 configured gas room each took a paired save. A
fresh-process load resumed each one exactly for 120 frames. The configured
water room, where diffusion is off, matched its earlier 2,562 substeps with no
rejected attempt.

Two known limits remain:

- The retained reference diffusion path rejects a locally introduced gas front
  once positive arrivals leave binary64 range. Production now uses counted
  shared-transfer rounding. Primal advection products also have counted error
  ledgers; game adoption remains open.
- Diffused traces beside a strong pressure jump reach an existing flow-solver
  rejection.

The Windows 9950X benchmark of formulation 1 measured 5.06 ms p95 for certified
uniform inventories and 188.32 ms for active mixing per 0.1 simulated seconds
at 250,000 cells. On a shared Linux host, formulation 2's times overlap
formulation 1's. Active diffusion misses its proposed 6.25 ms allocation; this
is not the required Ryzen 5900X colony/adapter benchmark. The Windows evidence
predates formulation 2: six-cell physical/100× runs, a diffusion-enabled save
and restore, and 120-frame replay. See the
[validation record](gas-diffusion-validation.json).

An opt-in [1-D nodal momentum/kinetic conversion](../native/MAC_NODAL_CONVERSION.md)
now passes the original curved-deformation point oracle with independently checked
work and inventories. It preserves full-range momentum, carries conversion work
with material, and restores exactly from checkpoints. It has not passed strong-flow
acceptance or supplied the general 2-D conversion; production defaults are unchanged.

## Verification scopes

| Term | Meaning |
| --- | --- |
| Linux Unity | Native Linux ONI 744825 (LinuxPlayer) through [`tools/oni_headless.py`](../tools/ONI_HEADLESS.md) |
| Windows | Windows OS with MSVC-built libraries through `tools/run_colony_validation.ps1` ([Windows validation](windows-validation.md)) |
| WindowsPlayer/Proton | The Windows player under official Proton 10 on Linux; real WindowsPlayer execution, not Windows OS evidence |
| Native harness | The licensed SimDLL in an isolated console process ([NativeShadowProbe](../tools/NativeShadowProbe/README.md)), natively or under Wine; no Unity |
| Standalone | CTest, managed and Python suites; no game process |

"Bounded" means the six-cell (3×2) sealed development room of the
[sealed native domain](sealed-native-domain.md) unless stated otherwise. Unit
tests never count as in-game acceptance.

## Game integration and ownership

| Area | Exists and verified | Open |
| --- | --- | --- |
| [Native hook backend](native-backend-integration.md) | Exact-build ONI 744825 profiles for Windows x64 and Linux x86-64 with code fingerprints and assembly/SimDLL hashes checked at load. The opt-in forwarding observer preserves native physics; actual Unity colony forwarding passes on Windows and Linux, plus isolated native comparisons on both | Complete native reader/writer coverage; production takeover |
| [Linux trampoline storage](native-platform-numerics.md#linux-trampoline-storage) | Hooks use verified zero padding in the game's executable page, with bounded capacity and exact byte/permission restoration on teardown | New profiles for any other game build |
| [Sealed native domain](sealed-native-domain.md) | `MacClosedWorld` behind `ma_oni_domain_*` advances once per positive native worker frame inside ONI's schedule. One rectangle of 2–16 cells per side, five species (N2, O2, He, H2O, CO2), seven fixed scenarios (0–6). Mixed-air and compressed-water scenes pass in Linux Unity, Windows and WindowsPlayer/Proton with calibrated GPU checks; gas/liquid coexistence passes in Linux Unity and WindowsPlayer/Proton | Starts only from a development `colony-validation.json`; one owner. The separate configured vacuum/partial-water scene passes Linux rest, vent, Grid/GPU publication, save and exact fresh-process/menu reload; the 8,401-frame long continuation passes with user-authorized invincibility in the unowned colony |
| [Configured domain](native-configured-domain.md) | Scenario 7: explicit physics settings, static insulating interior solids with per-cell hook suppression, rectangles up to 256 per side within 4,096 cells. Native groups pass on Linux, sanitizers and Windows binaries under Wine. A managed adapter and 7×5 gas/water rooms with interior solids pass in Linux Unity (2026-10-18), including [paired saves](native-configured-domain.md#saves-and-reloads), fresh-process loads, natural autosaves and an 8,401-frame long run; the gas save and load also pass under Proton | Actual Windows runs, occupied rooms, fluid/solid heat at interior faces, changing solids; a 64×64 frame takes about 48 s |
| [Initial inventory admission](native-domain-physics.md#initial-inventory-admission) | The room starts from a completed native `GameDataUpdate`, admitting every native gas/water tuple before flow fencing. Linux Unity and WindowsPlayer/Proton pass source, save and exact reload | General world/geometry import, declared reference EOS only |
| Whole-world import | The earlier Windows run staged nine worlds/50,368 fluid cells and rejected compressed-liquid placement. A Linux base-game retry stages 19,614 cells read-only. Native per-cell probes with the void flag admit all 7,370 mapped metadata-free inputs, removing 173 internal-void rejections | No whole-world activation: 256×384 exceeds the configured-owner geometry limit; 12,138 cells use eleven unmapped materials and 106 mapped cells have unsupported metadata. Original native payloads remain unchanged ([configured domain](native-configured-domain.md)) |
| [Coverage inventory](ownership-coverage.md) | 3,074 entries (materials, native messages/imports/hooks, channels, call sites, systems, prefabs, converters, recipes), each with owner, adapter and acceptance test; validated by the normal build | All entries are `unimplemented`; `gate` exits nonzero until acceptance is complete |
| [Inspected native boundary](interop-contract.md) | Message IDs, unmanaged layouts, phase order and static callers of build 744825; earlier vacuum-shadow experiments are historical controls | Independent reader/writer proof on both OSes |

## Transactions at the owner boundary

All of these run inside the bounded owner on the native worker clock, commit
atomically with receipts and deliver original game callbacks once.

| Area | Exists and verified | Open |
| --- | --- | --- |
| [Gas and water point transfers](sealed-native-domain.md#gas-point-sources-and-game-callbacks) | Injection and selective consumption carry energy, momentum and gravity potential; filled water carries compression energy. Linux Unity passes gas and water; Windows passes the CO2 and gravity transfer scenes; the native harness passes on Linux and Wine | Windows Unity water point transfers; device power/input reservations |
| [Registered point actors](sealed-native-domain.md#registered-gas-actors) | Real `ElementConsumer`/`ElementEmitter` registrations with rate changes, blocked callbacks and removal; owned batches commit atomically while unrelated native batches keep their route. Linux Unity and Windows pass gas and water scenes | Spatial/bulk actors, production devices |
| [Radius consumption](native-domain-transactions.md#radius-consumption) | Radius-three breathing requests allocate breadth-first over connected owned cells with one aggregate binary32 callback. LinuxPlayer and WindowsPlayer sources and local/cross-player reloads pass | Suit/tube providers |
| [Rectangular consumption](native-domain-transactions.md#rectangular-consumption) | Width/height footprints reserve before dispatch; mixed-owner requests reject. Linux native controls pass | Unity source/save/reload controls; pumps and pipes |
| [Additive cell-mass edits](native-domain-transactions.md#additive-cell-mass-edits) | Real `CO2Manager` breath particles deposit into the owner. Linux Unity and WindowsPlayer/Proton pass | Complete metabolism |
| [Breathing reader](native-domain-readers.md#breathing-selection) and [live breathing](native-domain-transactions.md#live-duplicant-breathing) | Duplicant breathing reads completed mixture oxygen under the configured policy (Linux Unity and WindowsPlayer/Proton). One real duplicant breathes in the room, passing two Linux Unity reload sessions | Every duplicant and critter; WindowsPlayer live-breathing reloads; conserved metabolism |
| [Pressure reader](native-domain-readers.md#physical-pressure) | `Grid.Pressure` and its five game callers read physical pressure for owned cells. Linux Unity and WindowsPlayer/Proton pass | Mechanical forces and device pressure semantics |
| Heat edits and [body heat](native-domain-physics.md#native-object-heat) | Game heating messages commit conserved external heat (Linux Unity, Windows). Element-chunk contacts couple duplicants and items to full-EOS cells; Linux Unity and WindowsPlayer/Proton sources and local/cross-player reloads pass | Building heat |
| [Solid-cell heat](native-domain-physics.md#native-solid-cell-heat) | Registered solid faces exchange represented heat through the exact-build temperature hook. Exported temperatures now use a matching completed-frame lease. Linux Unity and WindowsPlayer/Proton source/save and fresh-process reloads pass, including 120 exact resumed frames each | Whole-colony/changing-solid heat and actual Windows OS/MSVC acceptance of the publication repair |
| [Binary32 wire values](native-platform-numerics.md#binary32-wire-values) and [arithmetic scope](native-platform-numerics.md#solver-arithmetic-scope) | Integer-built binary32 decoding preserves subnormal parcels under the game's DAZ/FTZ; `ArithmeticScope` sets the solver's floating-point environment on each executing thread and restores the caller's afterwards | — |

## Physics in the in-game owner

| Area | Exists and verified | Open |
| --- | --- | --- |
| [Gas/liquid coexistence](native-domain-physics.md#occupied-gasliquid-cells) | Gas and liquid constituents share a cell with actual EOS partial volumes, one mechanical pressure and one stored U. Linux Unity and WindowsPlayer/Proton pass source and reload | Liquid interface rendering, free surfaces, phase change |
| [Internal conduction](sealed-native-domain.md#internal-fluid-conduction), [mixed-cell conduction](native-domain-physics.md#mixed-cell-conduction), [stored-energy rounding](../native/MAC_HEAT.md#physical-conduction-and-stored-energy-rounding) | Backward-Euler thermal network with closed energy and entropy checks; mixed cells use the full EOS. Linux Unity, Windows and WindowsPlayer/Proton pass | Variable properties, fluid/solid exchange inside owner, strict cross-player agreement |
| Gravity: [gas](sealed-native-domain.md#gravity-and-carried-potential-energy), [filled water](native-domain-physics.md#filled-liquid-gravity) | Body work and carried potential in the U+K+G account. Linux Unity and Windows pass, including main-menu reloads. Standalone full-range gravity, hydrostatic and stratified refinement controls pass | Persistent volume remainders, general hydrostatic certification, free surfaces; native adapter scalar projection limits and new carried-U game evidence |
| [Viscosity](native-domain-physics.md#physical-viscosity) | Constant Newtonian shear/bulk surrogates, free-slip walls. Linux Unity and WindowsPlayer/Proton pass source and local/cross-player reloads | Material laws, no-slip and interface geometry |
| [Exact equilibrium](playtesting-readiness.md#implemented-exact-equilibrium) | Certified whole-owner shortcut with no tolerance; MSVC and GNU pass | Sleeping regions inside an active colony |

## Persistence

| Area | Exists and verified | Open |
| --- | --- | --- |
| [Physical checkpoints](../native/MAC_CHECKPOINT.md) and paired colony saves | Lossless physical images predict the next worker frame byte for byte. Paired native/physical capture at one worker barrier through the ordinary `SaveLoader.Save` entry; fresh-process load restores the exact image, autosaves paused at frame zero and matches 120 frames. Linux Unity, Windows and WindowsPlayer/Proton pass | Loading outside the development restore mode; load menu; overwrite save |
| [Live actors](native-domain-persistence.md#durable-point-actors), [in-flight CO2](native-domain-persistence.md#in-flight-co2-particles), [accepted inputs](native-domain-transactions.md#accepted-frame-inputs-and-completed-images) | Saved consumers/emitters keep identity, timing and blocked state; in-flight particles and per-frame input journals make continuation exact. Linux Unity and WindowsPlayer/Proton pass, including cross-player loads | Actor saves on Windows OS; durable pending outbox (saves with pending commands are declined) |
| [Natural day autosave](native-domain-persistence.md#natural-day-autosaves), [menu reload](native-domain-persistence.md#same-process-main-menu-reload), [reader rebinding](native-domain-readers.md#restored-reader-checks) | Scheduled autosaves and same-process return through the main menu resume exactly. Linux Unity, Windows (menu reload) and WindowsPlayer/Proton pass | Asteroid switching with a native domain |
| [Spaced Out! load](native-domain-persistence.md#spaced-out-saves) and [orbital references](native-domain-persistence.md#orbital-reference-admission) | Nine-world source saves and reloads on WindowsPlayer/Proton and native Linux; missing orbital objects reject before advancing | General managed-reference integrity, missing-object recovery |
| Cross-platform continuation | Gas checkpoints agree within 6.74e-12 relative and gas/liquid coexistence within 1.92e-9 | **Water fails** the 1e-8 bound ([arithmetic scope](native-platform-numerics.md#solver-arithmetic-scope)) |
| [Save failures](sealed-native-domain.md#save-failure-recovery-and-native-metadata) | Declined and denied-write saves release resources and restore selection through ONI's error UI (Linux Unity). Windows Save As creation and reload pass | Windows coverage of the failure UI; interrupted-save durability; rejection of mixture saves loaded without the mod |

## Rendering and presentation

| Area | Exists and verified | Open |
| --- | --- | --- |
| Status panel, overlays and shortcuts ([rendering](native-fluid-rendering.md)) | Panel, outline, four overlays and Shift shortcuts in Linux Unity, Windows and WindowsPlayer/Proton | Outline can cross a hover card; panel samples the hovered cell, not the selection |
| [Native fluid rendering](native-fluid-rendering.md), [GPU readback](native-domain-readers.md#gpu-texture-readback) | ONI's shaders draw owned cells from completed presentation; calibrated GPU byte checks bind colour, opacity and hazard to the physical frame. Linux and Windows scenes pass | Other liquids, free surfaces, sustained performance |
| [Mixture presentation](mixture-presentation.md), [containers](container-inventories.md) | Read-only model: mole-weighted colours, trace inspection, breathing assessment, owned container bindings. Fixture gates pass in Linux Unity (2026-10-16) and Windows ([2026-10-17](windows-validation.md#windows-game-checks-2026-10-17)) | Binding to production colony state and containers |
| [Complete tile hover](mixture-presentation.md#tile-hover-acceptance-procedure) | Hover lists every non-trace gas with its mole percentage and keeps hazardous-trace warnings, including the exact cutoff and 125% UI scale; passes as display fixtures on both OSes and bound to completed native frames on Windows | Production four-gas hover in an owned colony |
| [Starting air and gameplay settings](starting-air.md) | Vanilla generated oxygen, ten-cycle oxylite shortfall reserve, Gas and Liquid Share Sensors. [Drecko scale growth](playtest-1.16.5.md#ranching-and-automation) uses local hydrogen mole share. Nitrogen content and Hard mode preset removed. CO₂ breathing limits default off, can change during play and save per colony. Solver presets and technical controls are under Advanced | Representative sustained starts and endgame by human playtest |

## Solver development (milestone B)

The [production kernel](../native/MAC_KERNEL.md) implements the in-game
physical selectors with interval audits and deterministic workers. Its geometric
[multigrid](../native/MAC_MULTIGRID.md) uses the production pool, with exact
geometry/pressure-active mask keys and fresh coefficients. Selection 2 persists
in checkpoint version 6, including ordinary restore/advance, saved
preconditioning and diffusion. Execution options contain no numerical override.
The old interval solver, owner cache and admission bridge are removed.
Selector-1 owners and version-4/5 selector-1 images explicitly reject as retired;
supported reference images retain their bytes and continuation.

The seven original saved-review scenes now run through production. The reader
retains the strict endpoint inventory, impulse, U+K and entropy bounds, plus
checks of production stage magnitudes and below-range operand counts: 105,985
checks and seven rejected corruptions on Linux and MinGW/Wine. They include
10,000 closed steps, 81 species/82 passives and periodic/disconnected multigrid.
The review exposed wall-reaction cancellation; pressure components now gather
before the common timestep/area product, preserving the small net reaction.
Material-temperature/caloric uncertainty refines through the strict reference,
while exact static states can keep their certificate. Changed geometry/schema,
heat/mass edits, source lifetime, concurrent owners and atomic range fallback
are covered. The strict reference remains the validation oracle.

Production [diffusion](../native/MAC_DIFFUSION.md#counted-transfer-rounding)
now rounds a below-range face transfer once before either endpoint gathers it.
Accepted projection counts and full-range error magnitudes are checked against
half a storage quantum each. Shared antisymmetric transfers preserve the original
128-epsilon inventory/energy bounds. Tiny ternary candidates retry instead of
repairing a cell's total mass; normal-range refinement preserves the consumed
attempt budget. The exact-fraction saved reader and default row/continuation
controls pass. All four direct/composed 8,192-cell physical/100× cases complete 400 frames,
with the original aggregate helium bound and zero measured bulk temperature,
pressure, oxygen-partial-pressure and major-constituent changes. Their saved
reader passes 131,154 checks/three corruptions; default quantum/row controls
pass 2,690 checks/six corruptions on all instrumented/Windows-target routes.
Post-rounding front saves continue exactly in fresh Linux/Wine processes.
Primal advection now counts accepted below-range parcel products and audits
their exact errors against one half-quantum each, without changing parcel values
or endpoint bounds. The saved exact-fraction reader passes 50,825 checks and
rejects seven altered captures. An 8,192-cell wave carrying helium and a passive
trace completes 160 intervals: 44,420 rounded products, helium in 7,028 cells,
and the original aggregate inventory bound. A 33,389-cell control retains exact
one/twelve-worker state and ledger results, ordinary checkpoint continuation
and budget rollback. Pressure momentum additions now have counted half-ulp
charges inside the original interval bound. Midpoint and both moment methods
preserve one/twelve-worker fields, accepted ledgers, rollback and checkpoint
continuation; six endpoint/continuation images and refinement counters match
`3fbccfb`. Their saved reader passes 10,974 checks/eighteen corruptions on
Release, ASan/UBSan, ThreadSanitizer and MinGW/Wine. Pressure
products and other transient momentum/energy rounding ledgers remain open.
[Constituent/passive storage rounding](../native/MAC_INVENTORY_ROUNDING.md)
now covers retained outgoing subtractions and incoming gathers without changing
stored values or the original interval bound: 126 of 160 independently derived
writes are inexact. The saved reviewer passes 2,368 checks and rejects fourteen
altered captures. Four affected suites each pass ASan/UBSan, ThreadSanitizer
and MinGW/Wine with matching scientific records. Reconstruction trial ledgers
are published only after admission. Primary U retains its separate persisted
correction and audited writes; ordinary products and other transient rounding
ledgers remain open. Flagged sweeps retain their range through parcel formation, and dual
J/K products use canonical momentum when a derived velocity or kinetic factor
underflows. The former large-inertia fault now advances in one attempt and
matches the strict reference, including a representable tracer arrival.
Signed x/y, zero/one/two-quantum arrivals, twelve-worker/cache/continuation and
shared-budget refinement controls pass; their saved exact-fraction reader
passes 1,318 checks and rejects ten altered captures on Release, ASan/UBSan,
ThreadSanitizer and MinGW/Wine. A cross-block tracer uses the same shared transfer with one/twelve workers.
Normal sweeps divided by very large material volumes now retain their full
share until parcel formation. The range controls preserve the reference
arrival and zero/one/two-quantum transfers. Accepted primal writes blocked by
storage resolution are counted for species, passives and U (36/37 in six cells;
200,335 in the 33,389-cell controls), without changing the conservation bound.
Step f now selects production for new native owners and every live frame,
with twelve requested workers. Accepted physical heat/work diagnostics are
published without rejected-attempt leakage. Supported reference saves retain
idle bytes; the first live frame migrates to version 6 and journal flag 4
records the request. Historical unflagged replay and stateless continuation
retain the saved kernel. Native transition and publication controls pass.
Managed save framing now admits physical version 6; historical outer payload
bytes remain unchanged. A Linux production gas source saves and reloads in a
fresh process, resaves at paused frame zero and matches 120 continued frames.
The frozen `73abf47` package passes twenty-eight Linux source/save and exact
fresh-process reload pairs, including both configured rooms, and four
WindowsPlayer/Proton pairs (solid heat, gas, water and paired checkpoints).
Every reload verifies a paused frame-zero resave and 120 exact continued frames.
The frozen production water-heat energy failure is resolved by persisted U;
the unchanged standalone control passes (+3.81470e-6 J against 0.00594585 J).
Thermal diagnostic ABI 2 now distinguishes certified idle intervals, preserving
an exact physical-stage equation and positive heat/entropy progress. The updated
Linux water-heat source/save passes at frame 122 with zero rejected attempts,
zero projected endpoint residual and maximum relative energy error 7.12279e-20.
Fresh-process reload, paused frame-zero saving and 120 exact continued frames
pass. The matching WindowsPlayer/Proton pair also passes (source frame 121,
zero rejected attempts and endpoint residual, 120 exact continued frames).
The remaining U-enabled game cohort is pending. These bounded runs do not
certify a colony or actual Windows OS execution.

Six historical version-2/3/4/5 images retain every byte of the earlier writer.
Zero-correction checkpoint controls keep their previous bytes. Persisted U
intentionally changes the default reference wave SHA to
`8be4350458bb702b838cb01b2320d51b81d7f40ee1676ac1023bb9a87ea4c87e`.
All 69 working-tree Release CTests pass. Production-kernel,
native-owner and protocol controls pass Debug ASan/UBSan, ThreadSanitizer and
MinGW/Wine; the moment suites use targeted threaded checkpoint modes under
ThreadSanitizer. Post-rebase interface/reconstruction, kernel and owner controls
pass Linux instrumentation. The sharp-interface control now passes MinGW/Wine
with the user-authorized translation amendment and U-inclusive gravity observation;
no other scene input or numerical bound changes. Current U checks pass all 17
selected ThreadSanitizer runs and 34 selected Wine suites, followed by twenty
updated-capture Wine runs. Full ASan/UBSan passes 69 tests. Of 47 standard saved
readers, 45 pass; strong-flow and legacy vacuum entropy-allowance failures also
occur in the baseline. Fresh U-enabled game save/reload validation remains open.
Against the preceding pressure-ledger build, all 69 MAC executable exits match:
66 outputs are byte-identical, two differ only in timing, and the sharp-interface
output intentionally changes with Claude's geometry fix. The default wave SHA
remains `4d250703f98fd1b00af3a7da505aaac1e7a7aa5405f24644e9b299893e8cf763`.
Fresh-process gas/multigrid and subnormal-tracer continuation agrees exactly between
Linux and Wine in both source directions. The latest production-owner and
pressure-storage-ledger Ubuntu 22.04 snapshot passes 55 CTests; both shared
libraries require at most glibc 2.34. The shared sharp-interface geometry
replaces the `std::hypot` call that made the preceding observer require 2.35.
The builder and supplied-provenance package check enforce 2.34; the packaging
helper tests also run independently. The authorized `3fbccfb` gravity entropy
credit is recorded in the central numerical contract. Production Linux/Proton
game validation remains open.

The current `06e88fd` automatic-multigrid baseline with persisted U fails the
real-time targets: two pinned 21-interval evolving-wave runs measure p95
516–546 ms at 100,000 active cells and 1,388–1,391 ms at 250,000, before
adapters, on the shared Ryzen 9 5900X (sampled loads 2.35–8.69). Every cell
changes, all intervals pass conservation, and paired endpoint checkpoints match
at all four measured sizes (4,096 / 65,536 / 100,000 / 250,000). Workspace is
about 1.6 KiB/cell; standalone peak RSS is 805.6 MiB at 250,000 (3,379 B/cell).
Additional game/adapter memory, colony FPS and the 32-duplicant workload remain
unmeasured. See the
[measured baseline](../native/MAC_KERNEL.md#current-active-cell-baseline) and
[scaling overview](solver-scaling-analysis.md).
The opt-in [two-moment pressure method](../native/MAC_PRESSURE_MOMENTS.md)
passes selected larger-step wave schedules against resolved midpoint references:
16×16 at .004 s and 256×2/512×2 at .1 s retain the original 0.1 K/1% bounds.
Its original real Schur selection persists in version 7; the coupled complex
multigrid implementation persists separately in version 8. Older images retain
their method, bytes and continuation. One/twelve-worker state agrees. The coupled
endpoint reader passes 114,726 checks/fourteen altered captures on Release,
ASan/UBSan and MinGW/Wine, including a new 500×2 wave at .1 s. The threaded
controls also pass ThreadSanitizer. Version-8 images continue exactly in fresh
Linux/Wine processes in both source directions. Composed physical/accelerated
diffusion and a spreading subnormal front pass. The original strong-flow inputs
still fail collision density refinement with the coupled method (0.861766
against 0.85); the unchanged defaults retain their original failure.
The [shared-face time primitive](../native/MAC_TIME_MORTAR.md) now supplies
dyadic local time coordinates and one shared momentum/volume path for both
cells, including flagged range products. Its saved review passes 1,057 checks
and fourteen altered captures on Release, ASan/UBSan, ThreadSanitizer and Wine.
A separate [pressure-window component](../native/MAC_PRESSURE_WINDOWS.md)
streams fine-cell pressure roots through a coarse interval with shared face
fluxes and actual primary U updates. Prescribed 1:4/1:8 synthetic gas controls
pass resolved references and the original energy bound; the mixed 1:8 case
uses 88 physical cell intervals instead of 256 uniform-fine intervals.
Its independent endpoint reader passes 3,307 checks/nineteen altered captures.
Wall/body/empty-cell accounts, rejection, cache and twelve-worker controls pass.
Its cached macro matrix now replaces repeated internal coarse-face integration,
and its macro preconditioner includes the occupied fine region. The 250,000-cell
mixed pressure-only diagnostic needs 16 outer iterations instead of 60. Eight
fixed double-double chains per Krylov dot block retain deterministic output and
reduce paired warm means by 15–27%; current mixed samples measure 1,407–2,031 ms
per .1 s (sampled loads 17.26–21.88). This resets its source
between samples and is not evolving owner acceptance.
It is pressure-only, with normal-range coefficient admission and no saved
selection. An unselected full-flow probe now surrounds it with the production
interval audits and existing macro remap. On the fixed 256x2 wave over one
second, .1 s mixed windows fail at 8.489% of disturbance amplitude; .025 s mixed
windows pass at 0.770%, against reference steps at most .0005 s. The first local
remap fails strict trace accuracy without a reconstruction halo; two extra
stencil layers pass one front comparison (0.330% helium, 0.445% passive), with
most of that small room refined. Over one second the same sharp-front probe
fails at 413.8% maximum local helium error and 4.55% final passive error; the
smooth-composition control passes at 0.139%. A heuristic roundoff-margin probe
passes the sharp front at 0.976%, but its envelope is unproved and unselected.
These probes do not select an owner method. Reference
resolution, automatic calm selection, full local transport/remap, open physics
gates and complete in-game production validation remain open.

`MacClosedWorld` composes EOS pressure work, MAC face-momentum transport,
shared material reconstruction, compression/shock heat, conduction, viscosity
and gravity, with atomic intervals and bounded retries. Its components and
defaults are documented in [the closed owner](../native/MAC_SOLVER.md)
and the linked `native/MAC_*.md` notes.

[Prepared remap admission](../native/MAC_TRANSPORT.md#prepared-admission-and-reusable-candidates)
reuses immutable material transport and candidate buffers without changing the
physical result. The full opt-in strong-flow sequence now completes within its
180-second bound on Linux; its separation accuracy still fails. Measurements and
verification are in [timestep progress](production-timestep-progress.md#prepared-remap-admission).

| Gate | Status |
| --- | --- |
| [Strong-flow Riemann gate](../native/MAC_STRONG_FLOW.md) | Sod and collision pass with [compressive work](../native/MAC_PRESSURE.md#coupled-compressive-pressure-work-mode-3). **Separation fails** the finest-grid velocity bound and the central density/pressure bounds |
| [Curved-nodal diagnostic](../native/MAC_STRONG_FLOW.md#curved-deformation-pressure-and-remap-convention) | Localizes a pressure/remap source-velocity convention mismatch. Opt-in selector 5 passes the interior 1-D oracle with original J/K; general 2-D conversion and strong-flow acceptance remain open |
| [Gas/vacuum front](../native/MAC_VACUUM.md#gate-v-vacuum-front) | Passes with the opt-in [void phase](../native/MAC_VACUUM.md#void-phase) in both kernels. Configured owners admit vacuum and partial liquid; the audited gas opt-in passes Linux rest/front/Grid/GPU/save at frame 121 (mass/energy errors 9.58e-16/7.05e-19), followed by 60 exact frames in both fresh-process and load-menu replays. The 8,401-frame Linux long continuation passes (mass/energy errors 8.90e-15/8.61e-19, two autosaves pass readback), using user-authorized invincibility in the unowned colony; further Windows/Proton/Wine checks are deferred |
| [Gravity and multiphase gates](../native/MAC_GATES.md) | All eight pass standalone, including two liquids and the Stefan boiling film ([sharp-interface boiling](../native/MAC_PHASE_CHANGE.md#sharp-interfaces), production kernel) |
| Free surfaces, phase interfaces, phase transitions in game | Flag 32 selects production sharp interfaces and the void phase; additional flag 64 opts into audited unresolved gas expansion and version-12 saves. Native surface/transfer/heat controls, 207 managed controls and the unchanged 7×5 owner fixture pass: eleven resting frames, 140 vent frames, three closure events, relative mass/energy errors 1.06e-15/7.05e-19 and exact continuation. Linux source scene passes 121 frames, front/Grid/GPU checks and paired save/readback (mass/energy errors 9.58e-16/7.05e-19). Fresh-process and load-menu replays each pass 60 exact frames, including restored readers/GPU publication and identical final checkpoint hashes; the 8,401-frame long continuation passes with user-authorized invincibility in the unowned colony. Further Proton/Wine/Windows checks are deferred. Phase change stays off |

Separate references, excluded from game dispatch: the gas-only `GasWorld`
reference (still behind the public C ABI and `ma_demo`), the
[`FluidWorld` prototype](../native/FLUID_WORLD.md), the
[coupled ABI and colony coordinator](../native/COUPLED_ABI.md) (no game frame
hook), and the [retained material-node](../native/OCCUPIED_STAGGERED.md),
[canonical material](../native/CANONICAL_MATERIAL.md) and
[staggered remap experiments](../native/STAGGERED_EXPERIMENTS.md). The
standalone thermodynamic core provides mixture state, breathing assessment,
reactions, closed-vessel phase helpers and pump/separator process models
([architecture](architecture.md)).

## Managed layer and experiments

| Area | Exists and verified | Open |
| --- | --- | --- |
| Core API and colony state | Accountable injection/extraction, selective transfers, heat, geometry displacement, owned containers with full allocation handles, deterministic checkpoints; standalone on Windows and Linux | Routing of all gameplay actions |
| [Frame commands](fluid-frame-commands.md) and owned snapshots | Unhooked ordered command staging into one transaction with paired publication; native snapshot copies byte-identical in a Windows colony | Production message activation |
| Import staging and element filter | `NativeColonyImport.StageNewColony` and `NativeElementTable.SuppressFluidProduction` ([coverage](ownership-coverage.md)) | Live loader hook; this is historical vacuum-shadow work |
| [Owned reservoir bridge](owned-reservoir-bridge.md) | Explicit native-empty `GasReservoir` ownership with conserved transfers, meter/logic queries, mutation fences and saved-file inspection helpers; Windows Unity | Pipe flow, heat/power, integrated persistence; not connected to the native owner |

## Performance

No active-colony performance gate passes. The release target is **25 ms per
0.1 simulated seconds for 100,000 active cells on a Ryzen 5900X**, with sustained
1× play, bounded memory and no growing publication backlog. Current
`MacClosedWorld` measurements, including the 100,000-cell whole-owner
equilibrium shortcut and the 16×16 pressure-wave cost, are in
[playtesting readiness](playtesting-readiness.md#reproduce-measurements). The
`GasWorld` reference takes about 425 ms for 0.001 s on 100,000 cells and the
[`FluidWorld` prototype](../native/FLUID_WORLD.md) still fails its 25 ms
performance gate; neither is a production solver. Presentation capture costs are in [mixture presentation](mixture-presentation.md).

## Remaining release gates

In dependency order (see the [completion plan](completion-plan.md) for exit
criteria):

1. **Authoritative integration.** Audit and redirect every native mutation,
   snapshot, callback, save and conduit service; prove one owner for every
   simulated quantity in a disposable colony; resolve real generated liquid
   imports without deleting mass or inventing headspace.
2. **Production fluid solver.** Accurate strong flow, vacuum, free surfaces,
   miscible/immiscible liquids, displacement and grid-coupled phase transitions
   in `MacClosedWorld`, preserving mass, momentum, energy and traces.
3. **Thermodynamic catalogue.** Every supported material, with valid-range
   properties and audited machine/biological reactions.
4. **All fluid users.** Pumps, filters, vents, pipes, reservoirs, suits, rockets,
   generators, plants, critters, geysers and fluid-related disease, radiation
   and heat; no silent vanilla conversion.
5. **Playable colony.** Starting oxygen supplies, life support, research,
   presentation bound to authoritative state, Windows/Linux screenshot and
   performance acceptance, and the ten-cycle colony gate.
6. **Persistence and compatibility.** All mixture state; rejection of
   unsupported versions and mods; restart, autosave and multi-asteroid transfer.
7. **Release validation.** Long colonies for every supported pack on both OSes,
   measuring CPU, allocations, memory, conservation and stability.

`tools/package_release.py` assembles the Workshop-shaped release folder and its
deterministic ZIP ([distribution](distribution.md)); nothing has been published.
`tools/package_probe.py` still produces development packages with
`release_ready: false`. The [Steam Community draft](steam-community-draft.bbcode)
is unpublished.
