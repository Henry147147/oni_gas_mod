# Finish Mixed Atmospheres as a feature-complete ONI overhaul

Accepted execution plan, recorded 2026-10-14. Work proceeds in dependency order;
an implemented helper or standalone test does not satisfy an in-game exit gate.
Each milestone is a separate reviewable change. Regular pulls, commits and
pushes to `main` are authorized by the user. Public release and Workshop upload
still require separate authorization.

Amendments:

- **Memory and performance, user decision 2026-12-26.** There is no
  2 GiB RAM target. More memory is acceptable when it improves performance.
  Report peak memory alongside timings. Keep snapshot retention bounded and
  monitor the publication queue for growth.

- **Newer game builds that change nothing the mod uses, user decision
  2026-11-26:** "please also make the mod not fail on update if nothing
  the mod touches is changed. work on this ASAP and prioritize it over the
  new features." A game build newer than the newest one a package supports
  is accepted when every managed dependency is unchanged once the build
  number is read as a placeholder in both the contract and the game, and
  the game's `SimDLL` is a verified image, or equal to one apart from the
  constant `AppVersion::GetRevision` returns and the Authenticode signature.
  Any other difference keeps the mod off, and the notice says that a Mixed
  Atmospheres update is needed and names what changed. Older builds and
  builds between two supported ones stay refused by their number. The
  verified-only rule of earlier versions is replaced for newer builds
  ([tolerated newer builds](game-update-resilience.md#tolerated-newer-builds)).
  The rule applies to Unity's player; on Moono a newer build is refused
  with the update notice (1.15.0 merge, see
  [Moono](game-update-resilience.md#moono-and-newer-builds)).

- **Moono, user request 2026-11-26:** the user asked to "add support for
  https://github.com/tigin-backwards/oni-moono#setup, you will likely have
  to double the testing to cover with and without moono", as version 1.15.0.
  The admission rule is the working session's design for it (the user can
  tighten it). On Moono the game's identity is its files: the SHA-256 of
  `Assembly-CSharp.dll` and `Assembly-CSharp-firstpass.dll` must be the
  contract's, and the contract is read by member keys, since Moono's loader
  renumbers the mod's metadata. With the files matching, a game method whose
  code Moono rewrote at load is accepted and counted in Player.log; every
  other property of game types must match. Moono's own Unity is checked for
  presence and signature only. Patches of Moono's tweaks are reported like
  other mods' and never refuse. Every refusal and the verified line name
  the Moono release. On Unity's player the token check stays the authority,
  and its control proves the key path entry by entry on every package
  ([Moono](game-update-resilience.md#moono)).

- **Running beside other mods' patches, user request 2026-11-26:** the user
  asked to "get my mod working with the other mod: Rephysicalized ... ensure
  they can both run and load at the same time". Rephysicalized patches 16
  game methods the mod uses, so the request needs the decision 1.13.6 left
  open. The rule adopted is the general one recommended then, for every mod
  and not for Rephysicalized by name (the working session's reading of the
  request; the user can narrow it). When the only contract difference on a supported build
  is another mod's Harmony patch mark on verified game code (each such
  method is one Harmony reports as patched, and its form without the mark
  equals the contract byte for byte), the build is verified and the mod
  starts, whatever the order of the mod list. Player.log names every such
  method and the mods that patched it; the main menu shows no notice. Any
  other difference still refuses the build, also when it comes together
  with patch marks
  ([other mods](game-update-resilience.md#other-mods)). The "other mods
  changed game code" refusal is removed. Version 1.14.0.

- **Ledger bound of the Windows runner, user decision 2026-11-25:** the
  Windows (Proton) runner accepts a colony whose lifetime mass and energy
  ledger figures are at most 1e-8; it asked 1e-12. The figures are the
  largest relative difference a colony has ever seen between what it holds
  and what its ledger books, they are saved with the colony, and the owner
  itself stops a colony at 1e-8 mass and 1e-6 energy. The user's colony
  stood at 2.76e-12 from Cycle 70 on, so the runner reported every later
  save as failed although it loaded, ran and saved without an error
  ([1.13.8](playtest-1.13.8.md#found-while-testing-the-ledger-figure-of-a-long-colony)).
  The acceptance suite's cycle runs already used the owner's own bounds;
  the in-game scenarios keep their own 1e-12 checks on their short test
  colonies. The user also asked for no study of what ONI's own simulation
  conserves.

- **Gas source energy option, compensated by default, user decision
  2026-11-09:** one colony setting offers all three ways for gas from
  machines, vents, pumps, duplicants and sublimating tiles to carry energy:
  internal energy (0.1.2 and earlier: cold spots at strong sources, warm spots
  at pumps), real physics (flow enthalpy: filling a sealed room heats it) and
  compensated, the default (enthalpy at the cell with the same energy
  returned across its room, so neither spots nor heating). It is saved in the
  colony settings record, changes during play and keeps solver arithmetic
  unchanged under internal energy
  ([MAC_GAME_KERNEL.md](../native/MAC_GAME_KERNEL.md#source-energy),
  [settings](settings.md)). The playtest candidate stays version 0.1.2.

- **Space vent speed, user decision 2026-11-17.** Use 3 m/s by default for
  profile 12 gas entering cells exposed to space. A room vented through a
  single opening depressurizes more slowly. The game supplies the current
  exposure when loading an existing colony and as the player builds or digs.
  [Gas at cells space empties](../native/MAC_GAME_KERNEL.md#gas-at-cells-space-empties)

- **Profile 12 thin-gas heating (option C), user decision 2026-11-07:** keep
  the 1 g / 10 ms drag and keep thin gas near the temperature of the gas it
  touches, so a thin front can no longer heat itself step by step (the
  Spaced Out! acceptance fault, 1e9 K on a 1e-12 kg hydrogen trace). Each
  flow interval limits the work heating of a thin cell to its hottest
  neighbour's temperature (the excess heats its heaviest neighbour) and then
  lets it exchange heat with its gas neighbours at the drag's rate
  ([MAC_GAME_KERNEL.md](../native/MAC_GAME_KERNEL.md#thin-gas-heating-profile-12-2026-11-07)).
  Mass and energy stay exact. It changes profile 12 / checkpoint 32 in place,
  so existing beta colonies get it (old saves are not a consideration before
  release, 2026-11-05).

- **Large-colony speed research and exact integration, user decisions
  2026-11-06/07:** construct a 32-duplicant industrial base and retain the
  existing multi-asteroid colony as a separate stress case. One cycle from
  the prepared large state is sufficient; a start-to-finish playthrough is
  not required. This supersedes the earlier "No large end-game benchmark"
  restriction for this research. Investigate game/solver concurrency and
  numerical tradeoffs, report accuracy, speed and memory, and integrate
  verified exact wins into `main` for the user's Windows rebuild/playtest.
  Publish aggregate findings at <https://finding.hilberto.com> with no login
  and update them as research progresses. This authorizes the research page,
  not a public mod release or Workshop upload. Numerical defaults and fixed
  gates remain unchanged unless the user chooses a measured tradeoff.

- **Beta release at 1×, 3× stays the goal, user decisions 2026-11-06:**
  - **A beta release needs sustained 1×:** a beta for wider playtesting
    ships once the game sustains at least 1× (actual game seconds per wall
    second, smooth input) on the representative full colonies. 3× remains
    the speed goal that work keeps pursuing; it no longer blocks the beta.
  - **No large end-game benchmark:** speed is measured on the existing
    full-colony saves (`full-colony-base-v1`, `full-colony-spacedout-v1`)
    and the other prepared saves, not on a new late-game colony, so testing
    stays fast.
  - Every other release gate and bound is unchanged. Public release and
    Workshop upload still need the user's separate authorization, and the
    licence is still the user's choice.

- **User decisions 2026-11-05 toward the 3x gate:**
  - **Overlapped (post-ahead) pacing adopted:** the game may post the next
    tick while the owner computes the current one, so the game's readers see
    owner state one frame (0.2 s of game time) later, at a fixed,
    deterministic lag. This supersedes the 2026-11-02 choice to keep the
    serial pacing.
  - **Microgram byproduct debris is batched:** the tiny freeze/phase-change
    debris ONI would spawn as thousands of separate items is combined, by the
    best measured method, instead of spawned one by one.
  - **Existing saves are not a consideration before the Steam release:**
    while prototyping, a change need not keep colonies saved by earlier
    builds loading or behaving as they did; benchmark and frozen saves may be
    rebuilt on the current profile. Checks pinned to a frozen save stay fixed
    until that save is deliberately rebuilt.
  - **Prototype the native frame alongside the owner:** ONI's own per-tick
    cell update runs concurrently with the owner frame, reading the last
    completed owner state; measured and proposed before adoption.

- **Profile 12 thin-gas drag adopted, user decision 2026-11-05:** new
  colonies create game profile 12 (physical checkpoint 32), profile 11 plus
  an implicit [drag on thin gas](../native/MAC_GAME_KERNEL.md#thin-gas-drag-profile-12--checkpoint-32):
  faces lighter than 1 g feel a drag with a 10 ms time constant that grows as
  the gas thins, so traces seep into vacuum instead of racing across it at
  hundreds of m/s. Mass and energy stay exact; denser gas is untouched. The
  user chose the mild setting (1 g, 10 ms) of the measured options. Saved
  colonies keep their profile.

- **Comet exhaust in sky-connected vacuum sinks at once, user decision
  2026-11-04:** in the game activity profiles (9-12), a comet's exhaust that
  lands in a vacuum cell (not a Space cell) joined through vacuum to open sky
  is booked straight to the space sink instead of first expanding across the
  surface vacuum; exhaust in gas or in vacuum sealed from the sky is injected
  as before. Only the input routing of comet exhaust changes; older profiles
  and checkpoint bytes are unchanged. See
  [colony owner](colony-owner.md) ("Open sky") and
  [performance acceptance](performance-acceptance.md#long-colony-headroom-2026-11-04).

- **Storage beyond reservoirs stays vanilla, with mass and energy
  bookkeeping, user decision 2026-11-04:**
  - The user chose ONI's own storage behaviour for everything beyond the reservoirs: buildings,
    recipes, converters, carried bottles, mopping and demolition. The mod doesn't own those
    contents or take their heat and germs over.
  - Every transfer between the owner's cells and ONI storage must still be booked in the
    owner's mass and energy ledgers, so the world's account closes. Each such crossing counts:
    consumers, emitters, pumps, bottles, mopping, emptiers, demolition drops and phase products.
  - The exact owned-storage writer (schema 5/6) is no longer a release requirement. It stays
    development-only and off by default.
  - Mixed pipes and the reservoir controls are unchanged.
  - This replaces the open owned-storage scope question in the persistence amendment below.

- **Persistence continuation gate read as owner replay, delegated decision
  2026-11-03:** ONI does not repeat itself from one save: two cold loads of
  the same save diverge at frame 44 once duplicants move with real-time
  rendering, so the game cannot supply identical future inputs. The
  persistence gate's "identical future inputs" continuation check is met by
  replaying the saved owner with the inputs the uninterrupted game recorded
  (`tools/colony_continuation.py --replay`). It must match byte for byte after
  cold and menu loads on actual base and Spaced Out! saves, with every load
  restoring the saved owner and pipe images exactly. Codex's record-6 runtime
  continuation was cut, never on `main`, and its section tag 6 / `MACGRT01` is
  retired. See [continuation evidence](colony-owner.md#continuation-evidence).
  Exact owned storage beyond reservoirs (91 buildings, 74 recipes, 32
  converters, carried bottles, mopping and demolition) is a feature-scope
  question and stays the user's.

- **Rejected-attempts bound split by criterion, delegated decision
  2026-11-03:** the acceptance suite's `zero_rejected_attempts` was set when the
  frozen save ran on game profile 5, where a rejection meant a failed step.
  Under profiles 9-12 the game kernel's rejected attempts are pressure
  refinements, and a cell's net swept volume above 0.4 cell is ordinary
  adaptive time stepping. The zero bound now applies to the failure criteria
  only: `zero_failed_pressure_attempts` requires the pressure-solve failure,
  unconverged-pressure and negative or non-finite-pressure counts each to be 0
  (a package that cannot report them fails). The swept-volume refinement count
  is recorded, not checked. The owner reports the four counts as
  `RejectionCriteria` in `colony-owner.json` (diagnostic only; no arithmetic or
  checkpoint byte changes). See [performance-acceptance.md](performance-acceptance.md#rejected-attempts-of-the-game-kernel-2026-11-03).

- **Profile 11 convective adjustment adopted, delegated decision 2026-11-03:**
  new colonies create game profile 11 (physical checkpoint 31), profile 10
  plus a [sub-grid convective adjustment](../native/MAC_GAME_KERNEL.md#convective-adjustment-profile-11--checkpoint-31):
  buoyantly unstable gas layers (lighter gas below denser gas) overturn by an
  exact, energy-conserving exchange at the free-convection speed, which the
  discrete solver cannot do on its own when columns are identical. The
  `phase` scenario passes with its check and inputs unchanged; ONI-rate
  gas-to-gas heat exchange was not needed. Saved colonies keep their profile.

- **Pre-flow open-sky sink adopted for profile 10, delegated decision
  2026-11-02; extended to profile 9, delegated decision 2026-11-03.** Due
  Space cells are also emptied before flow (booked to the space-sink ledger)
  in every game activity profile (9 and 10), so comet exhaust in open sky no
  longer expands across the vacuum each frame and saved grown colonies do not
  collapse. Profile-9 space-cell arithmetic changes; older profiles are
  unchanged.
  See [performance acceptance](performance-acceptance.md#grown-colony-slowdown-2026-11-02).

- **Profile 10 adopted, delegated decision 2026-11-02:** new colonies create
  game profile 10 (physical checkpoint 30), profile 9 plus the
  [layered vertical remap](../native/MAC_GAME_KERNEL.md#suspended-liquid-and-the-layered-vertical-remap):
  a cell holding gas and liquid sends gas first through its top face and
  liquid first through its bottom face, so liquid is no longer carried up by
  gas and left hanging in the air. This removes an unphysical defect under the
  user's "feel real" test and passes the unchanged `freeze-melt` and
  `airflow` gates. Saved colonies keep their saved profile. The `phase`
  scenario's check and inputs stay unchanged; it now fails (its pass relied on
  that mist) and is diagnosed separately. Speed is re-measured for the 3× gate.

- **Review decisions, 2026-11-02 (the user confirmed 3× and delegated the
  rest to Claude's judgment):**
  1. *3× is the release gate.* The user confirmed the amendment below: the
     1× floor is superseded by sustained actual 3×.
  2. *Breathing gate: per-breather production criterion approved.* The
     whole-world B3 check that net gaseous CO₂ rises within the 8 s window
     cannot pass with vanilla breathing: duplicants hold CO₂ until a 0.02 kg
     puff (about 16 g held at the check) and ten Space-zone removal sites
     dominate the global delta (−0.91 kg). The criterion becomes the
     [breathing-gate proposal](../artifacts/release-ready-2026-10-30/breathing-gate-proposal-v1/PROPOSAL.md):
     each source duplicant produced CO₂ (held change plus scoped puffs).
     Stages, inputs, duration and the breath and oxygen-extraction checks are
     unchanged; the global delta stays a reported diagnostic. Native
     deposition stays the job of the `breath-particle` diagnostic, whose
     bound is tightened back to the arena (it no longer accepts the whole
     colony's trace loss).
  3. *Freeze/melt observable proposal rejected.* The late >380 kg liquid
     check at frame 42 is what bounds refreezing (480 kg total, so at most
     100 kg may be ice); 111.7 kg refroze. Observing the bound at any frame
     would turn a sustained-melt check into a peak-melt check. The gate stays
     as fixed and failing until the energy audit shows whether the refreeze
     is physically correct; no fusion heat or rate tuning to fit it.
  4. *Retained pacing credit kept.* Credit is capped at 0.4 game seconds,
     repaid at most 1/60 s per call (at most twice the chosen speed, briefly)
     and never admits more time than ONI offered. It is execution pacing, not
     physics, so it does not conflict with "readers never disagree".
  5. *Feature cuts for speed* stay the user's choice per item (amendment
     below); options must be measured and presented with gameplay effect.
  6. *Licence, public release and Workshop upload* remain the user's.

- **3× release speed, 2026-10-28 (latest user request):** target sustained
  actual 3 game seconds per wall-clock second with smooth input on the user's
  Windows PC in representative base-game and Spaced Out! colonies. Continue
  implementation and Linux verification while Windows playtesting is pending.
  Measure elapsed game/owner clocks against monotonic wall time; the speed
  button, `Time.timeScale` and pacing estimate alone are not acceptance.
  Existing fixed physics gates, active-cell performance bounds, disturbance
  recovery bounds and other release requirements remain unchanged. See the
  [optimization and Linux-first work](performance-acceptance.md#requested-3-release-goal-2026-10-28).

- **Real time and boil-only phase change, 2026-10-28 (earlier user decisions):**
  1. *Real time blocks release.* The user's 0.85× Windows playtest with
     stuttering mouse and UI was not acceptable. Before release the game must
     sustain at least 1× on the user's PC in representative base-game and
     Spaced Out! colonies, with smooth input, camera and menus while the
     solver works. The fixed performance targets below are unchanged.
  2. *Features may be removed for speed.* Unlike the playtest plan's earlier
     rule, speed is now a reason to cut or simplify features, by the user's
     choice: each option is measured and presented with its gameplay effect
     and speed gain, and the user decides.
  3. *Boil-only phase change.* A new colony setting, on by default: a liquid
     turns to vapour only when it boils at the cell's total gas pressure
     (pressure-dependent, so water still boils in vacuum), and vapour below
     that boiling point condenses as in ONI. The air holds no equilibrium
     humidity. Off restores the earlier evaporation into unsaturated gas.
     The user then confirmed that every vapour keeps following total gas
     pressure, so minor gases in strongly compressed mixtures may condense
     (for example chlorine in Terra's hot ~19 bar hydrogen pocket).
  4. *Speed choices.* Adopt momentum-carrying interface sharpening and
     layering (it corrects a defect that produced ~1,000 m/s faces and
     spurious cooling) and a 1 mg floor below which cells and inflows do
     not limit the net-volume interval bound, as a new game profile. For
     speed the user gives up two things: regions untouched by any actor or
     input pause until something touches them (no catch-up when woken), and
     remote regions without actors advance in 1 s steps. Liquid-surface
     sharpening, liquid stiffness and the trace threshold stay as they are.

- **Windows digging regression, 2026-10-28 (requested fix):** investigate and
  correct the temperature fluctuations in the user's recording and uploaded
  colony. Implementation: game profile6 / physical checkpoint24 replaces
  profile5 for new colonies, bounding pressure intervals before transport and
  advancing disconnected fluid regions independently. Earlier numerical
  profiles remain in the standalone reader for regression checks; ordinary
  mod loading refuses those R&D saves and directs the player to start a new
  colony, consistent with the decision below that old saves need not survive.
  This supersedes the profile5 new-colony default below. All fixed physics,
  performance and release bounds remain unchanged.

- **Gameplay and settings direction, 2026-10-27 (latest user decisions):**
  Remove the mod's nitrogen content and nitrogen-air option. Saves using the
  removed nitrogen catalogue are refused with an explanation; no load-only
  nitrogen content is retained. Older R&D saves need not be preserved. Make carbon dioxide breathing limits optional
  and disabled by default, with a setting the player can change. Oxygen
  requirements still apply. Put solver presets and technical controls under
  clearly labelled Advanced settings, and make the ordinary settings page
  focus on gameplay and presentation. Update player documentation accordingly.
  This replaces the earlier nitrogen-air and Hard mode directions below.

- **First Steam release scope, 2026-10-27 (user decisions):**
  1. *Packs.* The first public release supports the base game and Spaced
     Out!. Frosty, Bionic, Prehistoric and Aquatic follow in a later update;
     their content is not installed here. A colony with any of those packs
     active keeps ONI's own simulation, with a player-visible notice, and the
     mod never takes it over. Release acceptance applies to the supported
     content: the compatibility matrix covers the base-game and Spaced Out!
     selections on both operating systems plus the refusal of the others;
     long-run regressions and progression starts cover base game and Spaced
     Out!. Every other release requirement, gate and bound is unchanged.
  2. *Licence.* Chosen later by the user; it blocks only publication.
  3. *Work.* Everything continues on `main`; all project work lives in this
     repository folder (older clones and agent folders are in `archive/`).
  4. *Starting air (historical; nitrogen portions superseded by the latest amendment).*
     Nitrogen air is a new-colony option, off by default; the built-in Hard
     mode preset turns it on. It replaces each generated oxygen or polluted
     oxygen cell with air of the same mass and temperature at 25% O2 by
     moles, the rest nitrogen. When the ten-cycle life-support bridge shows an
     oxygen shortfall, the mod places an oxylite reserve beside the printing
     pod on both nitrogen-air and vanilla-air starts and says what it added. A
     CO2-headroom shortfall is reported in the start notice only. Easy-mode
     breathing on vanilla air remains the default.
     The user subsequently confirmed **Keep connected pocket**: count only gas
     connected to the printing pod, even though ordinary starts then receive
     about 1,740 kg of oxylite (about 1,795 kg with nitrogen air). Nitrogen-air
     cells beside the reserve can briefly exceed Hard mode's 35% oxygen ceiling;
     the reserve and the breathing bounds stay as specified.

- **Spaced Out! playtest, 2026-10-27 (user decision):** the user's Windows
  install uses Spaced Out!, so its full support is now required for the next
  usable private playtest. Prioritize multi-asteroid ownership, rocket
  interiors and transport, and complete cluster save/load. A base-game-only
  package or an inactive-DLC control does not meet this requirement. Retain
  ordinary platform ownership checks and the existing physics bounds.

- **CPU concurrency, 2026-10-26 (user decisions, updated):** expose the colony
  solver's worker count in mod settings, defaulting to the number of physical
  cores. An explicit count can use SMT threads; the twelve-worker cap stays
  removed. This supersedes the earlier two-logical-CPU reservation. The Terra
  measurements remain recorded; preserve thread-independent results, the
  supported worker range and the grid block limit.

- **Stored-fluid heat residual, 2026-10-26 (user decision):** the measured
  **-0.70290390179257045 J** closed-storage energy residual after the queued
  projection-credit repair is **non-consequential** and no longer an acceptance
  blocker. Retain its measured value and original operand-bound diagnostic;
  acceptance is by this explicit decision, without claiming a proved cause
  or exact numerical closure. This does not complete the remaining storage
  lifecycle, cold-rebind or active-continuation work, or change F4's criteria.

- **Windows playtest and settings, 2026-10-25 (user decisions):**
  1. *Windows now.* The user plays the first private playtest on their own
     Windows PC, so Windows x64 joins Linux as a supported target now. The
     Windows build is validated here with WindowsPlayer runs under Proton;
     Windows OS behaviour is confirmed by the user's playtest.
  2. *Settings.* An in-game settings screen with built-in profiles and the
     player's own presets exposes every supported setting, impactful and
     minor, and works alongside Ony's Mod Manager. Only the current game
     profile can be selected; older solvers and profiles are never
     selectable, so they carry no support obligation. Old saves still load
     with the profile they recorded.
  3. *Speed.* Performance work continues while the user playtests,
     preserving gameplay behaviour and the rules above.
  4. *README.* The README opens with a player-facing introduction that uses
     real gameplay screenshots and short clips; all existing information is
     kept below it.

- **First private playtest, 2026-10-25 (user decisions):**
  1. *Default profile.* New colonies use game profile 5 (core23, heat
     mixing 8) now, with mixed pipes and their saves on, without any
     environment variable or development file. The F3 levelling-time and F4
     conduction floor results stay open and continue. Old saves keep the
     profile and pipe mode they recorded.
  2. *Playtest gate.* The first private Linux playtest needs those defaults,
     the gameplay scenario checks passing on them, every base-game starting
     asteroid loading, the prepared colony's ten-cycle run with autosaves
     (every duplicant alive, no owner fault, closed ledgers) and an install
     package with instructions. Exact owned storage (schema 5) with its heat
     and biology controls, byte-exact continuation after load and the
     remaining floor proofs continue as open work; they do not block it.
- **Floor truth and heat mixing, 2026-10-24 (user decisions):** for the
  [base-game floor](base-game-floor.md):
  1. *Timing truth.* The strict resolved reference cannot advance F1–F5 at
     practical cost. A timing metric passes when the game profile's error is
     no larger than vanilla's for every truth in a documented, physically
     justified range. Where that range does not decide the comparison, an
     independent standard resolved solver (second-order Godunov Euler for
     gas, incompressible VOF for liquids, 8× and 16×) is that metric's truth.
  2. *Depth truth.* F3/F5 depths are judged against the nominal depth minus
     the saturated vapour mass in the vacuum headspace, from the catalogue
     at the final temperature. Evaporation into vacuum stays.
  3. *Heat mixing.* The new game profile saves gas heat mixing 8: moving gas
     mixes its temperature faster, conserving energy.
  Setups, metrics and all other bounds are unchanged; old saves keep their
  profile.
- **Playtest default profile, 2026-10-24 (user decision):** for the private
  Linux playtest, the game profile becomes the default for new colonies once
  it passes the base-game floor (F1–F5 no worse than vanilla) and the
  ten-cycle run. Terra at 2× fast speed is measured and reported, and speed
  work continues, but it does not block the playtest default. The release
  targets are unchanged.
- **Game kernel, 2026-10-23 (user decision):** the saved game profile gets a
  third numerical kernel, specified and decided in
  [game-kernel-spec.md](game-kernel-spec.md): semi-implicit all-speed
  pressure with every cell's own physical pressure and no resolved
  acoustics, liquids at catalogue density with a saved reduced stiffness, a
  tunable vacuum front cap, fault-only 1e-12 audits with entropy as a
  diagnostic, cell-local saturation boiling, a new checkpoint version and
  profile family without migration, and acceptance by the base-game floor,
  Terra60 at fast speed and the ten-cycle run. The reference oracle, the
  production kernel, the physics gates and old saves are unchanged.
- **Base-game accuracy floor, 2026-10-22 (user decision):** for the game's
  saved solver profile only, replace the "within 0.1 K and 1% of resolved
  references" bound, the prohibition on a production `balanced` configuration,
  and the ordering that leaves low-Mach treatment until last with the measured
  [base-game floor](base-game-floor.md). Numerical detail may be reduced while
  retaining per-cell gas/miscible-liquid composition, momentum and inertia.
  Constituent traces below a per-cell threshold of at most 1 mg may enter a
  named trace sink; book their mass, energy and momentum, and report totals.
  Choose the smallest threshold that clears the captured trace faults.
  Physical pressure, pressure-dependent boiling/latent heat, sharp liquid
  interfaces and acoustic detail require separate scratch-only measurements
  and a user adoption decision; do not remove momentum. Persist each tradeoff
  in a new game profile/checkpoint version; old saves retain their profile.
  Unchanged: physics-gate inputs, grids, bounds and settings; the reference
  oracle; determinism; checkpoint rules and exact save continuation; never
  adapting physics to momentary wall-clock load; and selecting the least
  approximate configuration that passes performance acceptance. The target is
  a new Terra colony sustaining 2× for at least 60 frames under the whole CPU
  lock, with closed ledgers and no faults or fallbacks. If vanilla cannot hold
  2× in the same harness, its measured rate becomes the target. Stop numerical
  degradation when the target is met; still measure all four feature variants.
- **Validation platforms, 2026-10-20 (user decision):** continue development
  and acceptance on Linux. Defer Proton, Wine and Windows validation to the
  user until the Linux mod is complete. Earlier measurements remain evidence
  for their measured revisions; they do not certify later Windows builds.
- **Unresolved subcell void, 2026-10-20 (user decision):** authorize an
  explicit opt-in that lets gas-containing material occupy the cell's remaining
  void when its occupied volume is at most 16 binary64 epsilons of grid volume.
  Retain all constituent masses, primary U and remainders, momentum and passive
  quantities; count events and audit the entropy increase. This changes exact
  subcell geometry, rather than rounding away a transfer. Persist the selection
  in a new checkpoint version; existing worlds keep their policy. Accuracy gate
  inputs and bounds remain unchanged.
- **Architecture, 2026-10-16:** implement the full overhaul through
  [native SimDLL hooks](native-backend-integration.md), retaining verified native
  nonfluid services. Observer and takeover work are the next engineering steps;
  they do not replace the remaining milestones.
- **Execution, 2026-10-16:** implement and verify the full feature set in real
  games before optimizing it. Slow simulation is acceptable for this stage.
  Retain conservation, thermodynamics and numerical acceptance requirements;
  runtime/performance targets must not prevent functional integration. The
  small Linux colony remains the first integration step, followed by the full
  Windows/Linux and DLC scope below.
- **Playtest, 2026-10-17:** investigate conservative performance changes and
  explicit fidelity tradeoffs now, alongside functional integration. Preserve
  the original reference/release criteria, constituent and energy accounts,
  breathing assessment and truthful presentation. [Playtesting readiness](playtesting-readiness.md)
  distinguishes implemented shortcuts, benchmark-only approximations and
  remaining colony blockers.
- **Solver, 2026-10-18 (user decision):** `MacClosedWorld` (`native/src/mac_*.cpp`)
  is the production colony fluid solver. ONI's native SimDLL fluid simulation is
  what the mod replaces and must not be used as the solver.
- **Real-time completion, 2026-10-18 (user decision):** complete the physical
  timestep and optimize the existing model before broad gameplay activation.
  The acceptance colony has 250,000 active fluid cells across all asteroids,
  32 duplicants and sustained 1× speed on the Ryzen 5900X. Brief disturbance
  slowdowns are acceptable. Functional and real-time gates must pass together;
  this supersedes the earlier permission to accept slow first-playable colonies.
  Keep the reference defaults; the repeatedly rejected benchmark `balanced`
  configuration must not become the production default. The first implementation
  slice and its remaining blockers are recorded in
  [production timestep progress](production-timestep-progress.md).
- **Solver contracts, 2026-10-18 (user decision):** relax the per-stage
  numerical contracts to interval-level conservation audits, so the substep
  kernel can be replaced for performance
  ([scaling analysis](solver-scaling-analysis.md)). The production contract is
  in [MAC_SOLVER.md](../native/MAC_SOLVER.md#numerical-contracts). The current
  strict implementation stays buildable and tested as the validation reference.
  Physical model, selectors, conservation of every constituent and energy,
  determinism, checkpoints and the accuracy tolerances below are unchanged.
- **Calm-region steps, 2026-10-18 (user decision):** accept larger
  calm-region steps with local subcycling, one of milestone B's ordered
  approximations, for the production kernel. Fluxes stay shared between
  differently stepped regions, so conservation holds by construction. Accuracy
  is still judged against resolved references with the tolerances below.
- **Kernel consolidation, 2026-10-19 (user decision):** consolidate on the
  production kernel (`MacExecutionPolicy::production`, `native/MAC_KERNEL.md`).
  Port the interval kernel's multigrid preconditioner and saved-data reviewers
  into it, persist the kernel selection in checkpoints so saves continue
  exactly, then retire the interval kernel. The reference implementation stays
  as the validation oracle.
- **Below-range transfers, 2026-10-19 (user decision):** a positive transfer
  too small to store in binary64 may round, with every such rounding counted
  in the interval audit, instead of rejecting the step. This removes the
  trace-front faults of diffusion and transport in large rooms.
- **Gravity reconciliation entropy, 2026-10-19 (user decision):** authorize
  the reversible gravity reconciliation credit implemented in `3fbccfb`.
  Subtract its concavity bound `Σ(dU/T_pre)` from the interval entropy change
  and include its `128 ε Σ(|dU|/T_pre)` rounding allowance. The remaining
  entropy change must pass the original gate; conservation and all other
  contracts remain unchanged. The precise contract is in
  [MAC_SOLVER.md](../native/MAC_SOLVER.md#numerical-contracts).
- **Translation-test exception, 2026-10-19 (user decision):** explicitly
  authorize the specific `80780e3` amendment to the mist translation test: the
  limit changes from `5e-4` to `1e-3` and required improvement from 10x to 5x,
  covering the measured MinGW result `0.00056857018401606358`. This exception
  does not authorize changing other gate inputs or bounds.
- **Playtest scope, 2026-10-19 (user decision):** the first ten-cycle playtest
  covers the base game and Spaced Out!. The gameplay packs follow later.
- **Workflow, 2026-10-19 (user decision):** one Codex session works milestone
  by milestone in the execution order below and stops at each milestone exit
  with an evidence report for review. Windows evidence comes from
  WindowsPlayer under Proton for now; actual Windows OS runs remain open.
- **Physics-gate ownership, 2026-10-19 (user decision):** Claude works
  milestone B's physics gates (strong flow, vacuum front, free surfaces,
  multiple liquids, phase change, and defining the gravity and multiphase gates)
  and pushes to `main` from its own clone. Codex continues calm-region stepping,
  performance and in-game production adoption. The later ownership amendment
  assigns persistent primary-U and volume rounding remainders to Codex: cover
  every U write in both kernels, include the remainders in energy audits,
  and persist them in a new checkpoint version and owner save framing. This
  includes the gravity writes in `80780e3`; reference-only monotone modes in
  `c817680` must also retain them.
- **Separation core pressure, 2026-10-19 (user decision):** the strong-flow
  separation case's central pressure criterion is re-baselined against a
  classical method. Textbook Godunov and MUSCL-Hancock schemes with exact
  Riemann fluxes miss the original "within half the exact cell average" bound
  by about 5–26× at N256, so central pressure may now be no worse than a fully
  specified binary64 MUSCL-Hancock reference on the same grid
  ([criteria](../native/MAC_STRONG_FLOW.md#acceptance-criteria)). Every other
  strong-flow criterion, input and bound is unchanged, including central
  density within half its exact cell average.
- **Gravity and multiphase gates, 2026-10-19 (user decision):** the eight
  [gates below](#gravity-and-multiphase-gates) define milestone B's gravity
  and multiphase exit. Gates whose physics is not built yet (two liquids,
  phase change, vacuum) are recorded as open, and the exit stays open until
  they pass. Claude builds vacuum, multiple immiscible liquids, phase change
  and the strong-flow fixes. The gravity reconciliation entropy credit
  ([kernel](../native/MAC_KERNEL.md#gravity-reconciliation-entropy)) stays.
  The dam break compares with the data under the standard 0.175 time-origin
  shift.
- **Strong-flow separation reference, 2026-10-19 (user decision):** separation
  keeps its staggered start, whose centre face starts at rest and so holds a
  one-cell slab at rest. It is judged against a fully specified fine-grid
  MUSCL-Hancock reference of that same start, not against the textbook
  near-vacuum core. A 16× finer solve of the slab start itself misses the
  original velocity and central bounds, and the central-density bound is
  ill-conditioned in a ~3e-4 kg/m³ core
  ([criteria](../native/MAC_STRONG_FLOW.md#acceptance-criteria)).
- **Vacuum front measure, 2026-10-19 (user decision):** gate V measures the front
  with 0.1% of the gas mass beyond it, plus an absolute bound that no gas lies more
  than one cell ahead of the exact front. The last gas-bearing cell cannot converge
  at N512 for any grid method: a pure Lagrangian solver is 48% short there, since the
  mass beyond a point falls like (distance)^6 near the edge
  ([vacuum](../native/MAC_VACUUM.md#gate-v-vacuum-front)).
- **Boiling model, 2026-10-19 (user decision):** liquid/vapour phase change uses a
  pressure-dependent saturation point derived from the EOS (Clausius–Clapeyron),
  not ONI's fixed boiling point: water in vacuum or a thin atmosphere boils at
  room temperature ([phase change](../native/MAC_PHASE_CHANGE.md)).
- **Cold gas in the EOS, 2026-10-19 (user decision):** the reference EOS represents
  cold gas whose chemical energy offset dominates its sensible energy, judging the
  stored energy against its own binary64 precision
  ([vacuum](../native/MAC_VACUUM.md#void-phase)).
- **Sharp-interface boiling, 2026-10-20 (user decision):** boiling at a liquid
  surface is converted at a sharp interface in the production kernel. The
  interface is held at T_sat during conduction, the evaporation rate comes from the
  interface heat balance, and the new vapour volume enters the pressure solve. A
  fixed-volume equilibrium relaxation is used only away from interfaces
  ([phase change](../native/MAC_PHASE_CHANGE.md#sharp-interfaces)). Shock-heat
  regularization no longer crosses gas/liquid interfaces.
- **Ownership, 2026-10-20 (user decision):** Codex development stopped. Claude owns
  every remaining milestone, continuing to feature completeness on `main`.
- **Base-game playtest, 2026-10-20 (user decision):** the current work is the
  [base-game playtest plan](playtest-plan.md): the full base game on one
  asteroid, playable on Linux, done by one worker through one plan. It
  supersedes the 2026-10-19 playtest scope (base game and Spaced Out!), the
  2026-10-19 milestone-by-milestone workflow and the ownership amendment above,
  and comes before the execution order below. The real-time completion gate does
  not block this playtest; it still blocks release, with unchanged targets.
  Spaced Out!, the gameplay packs and the Windows port follow.
- **Balance, 2026-10-20 (user decision):** keep ONI's rates, power and recipes.
  Each difference from physical energy balance is booked to a named balance
  ledger; the user rebalances later.
- **Breathing, 2026-10-20 (user decision):** the playtest uses easy mode (defaults
  in [F](#f-player-facing-systems-and-progression)) on vanilla world generation.
- **Liquids, 2026-10-20 (user decision):** liquids mix like gases, and liquid
  pipes and filters work like gas ones. Liquids that do not mix in reality keep
  separate phases. Dissolved gases are removed from the project.
- **Evidence, 2026-10-20 (user decision):** keep evidence light, as defined in the
  [playtest plan](playtest-plan.md#evidence).

After the base-game playtest plan, the execution order is: production physics and active-cell scaling;
materials, generation and whole-world ownership; transactional life support;
remaining gameplay adapters; progression and presentation; durable colony saves
and Windows/Linux distribution. The milestone labels below retain their earlier
cross-references and feature scope.

## Target

The existing code is a tested foundation, not a nearly finished playable mod.
The first public release targets Windows and Linux, new colonies in the base
game and Spaced Out!, and all official gameplay packs (Frosty, Bionic,
Prehistoric, Aquatic), with cosmetic compatibility. It includes bulk pressure,
buoyancy, viscosity, mixing, immiscible separation, heat transfer, phase changes,
configurable breathing,
suitable starting resources, and complete progression through endgame.

Microscopic droplets, capillary effects, detailed solution chemistry,
environmental fires and explosions are excluded. Fictional materials require
documented, conservation-consistent approximations.

## Source control

All work is reconciled on the single `main` branch (2026-10-18); there are no
parallel development branches to track. The repository excludes private game
contracts, saves, inspection artifacts, builds, licensed binaries, decompiled
implementations, credentials and generated packages. Original sources, tools,
tests, documentation and CI are committed; milestones use separate commits.

## A. Integrate natively, complete coverage and prove simulation ownership

Create a machine-readable inventory of every material, fluid producer,
consumer, conversion, storage system and relevant callback across all DLC
configurations. Each entry identifies its owner, adapter and acceptance test.

The custom engine owns fluids; ONI retains supported nonfluid services.

- Stage and validate all new-colony world blobs before changing any of them.
- Establish exact-build Windows/Linux profiles; prove forwarding hooks, native
  phase order and worker barriers in isolated runs.
- Import authoritative fluid state and retain scalar compatibility projections;
  the earlier vacuum-shadow importer remains a historical control.
- Replace native fluid readers/writers and route pressure/liquid flow,
  transitions, sublimation, emitters, melting buildings, chunks and backwalls.
- Route fluid mutations and callbacks through the custom engine.
- Publish owned, coherent snapshots for rendering, navigation, pressure queries
  and game logic.
- Advance once per game frame regardless of asteroid-region count.
- Stage custom changes before native operations; publish only completed frames.
- Retry custom candidates before irreversible native work; fault and reload
  after ambiguous native effects rather than claiming unsupported rollback.

Exit: a disposable colony has visible custom mixtures, working native
solids/buildings, correct callbacks and no native fluid ownership on both OSes.
Trace execution and audit readers/writers; projected fluid identities are
allowed and zero-fluid scans alone are insufficient. Every unresolved native
fluid source blocks this milestone.

Status: the [coverage inventory](ownership-coverage.md) exists (3,074 entries,
all unimplemented). Exact-build hooks and a bounded
[sealed native domain](sealed-native-domain.md) run in real Linux and Windows
games; whole-colony ownership is open. See [implementation status](implementation-status.md).

## B. Complete production timestep

Replace the runtime gas-only reference world with a coupled multiphase world.
Keep isolated components as validation references, without mistaking their tests
for evidence of a complete solver.

- Staggered finite-volume transport, implicit pressure/energy coupling and
  conservative momentum transport.
- Preserve every constituent, including traces, through all transfers.
- Explicit liquid volume fractions and interfaces; miscible composition;
  separate immiscible phase identities and interface geometry.
- Gravity, viscosity, diffusion, conduction, vacuum expansion, displacement and
  pressure-driven flow.
- Phase transitions coupled to occupied volume and latent heat.
- Reject invalid timesteps and retry smaller steps without partial changes.

Reference: <https://arxiv.org/abs/1612.08866>. All-Mach pressure methods do not
provide multiphase behavior without additional implementation and validation.

Exit: strong-flow, vacuum, gravity and multiphase numerical gates pass before
broad gameplay integration, with measured active-cell scaling and a credible
path to the real-time budget. Optimize arithmetic, layout, repeated EOS work,
workspaces, diagnostics and parallel independent work before reducing fidelity.
Use pressure-implicit compressible stepping. If approximation remains necessary,
evaluate less frequent conservative slow processes, locally simpler conservative
reconstruction, larger calm-region steps with local subcycling, and only then
calm-region low-Mach treatment. Preserve shared fluxes, tile inventories and
liquid geometry; persist physical settings and continuation history. Never adapt
physics to momentary wall-clock load.

### Gravity and multiphase gates

Each gate is a standalone executable that prints its verdict. Passing gates
also run as CTest regressions; open gates report `OPEN` until their physics
exists. Liquids are water and air at 101,325 Pa and 300 K unless stated, with
g = 9.81 m/s², the production kernel and the default settings; M1–M3 select
sharp interfaces (material selector 3). Conservation means each species and
passive exact to the interval audit, and liquid volume exact. Commands,
measurements and diagnoses are in [MAC_GATES.md](../native/MAC_GATES.md).
Status: all eight gates pass (2026-10-20); M5 passes with sharp-interface
boiling.

| Gate | Setup | Pass criteria |
| --- | --- | --- |
| G1 hydrostatic gas column | N2 at 300 K, 100 m column in a closed box; 64, 128 and 256 cells; starts from the solver's own discrete hydrostatic state | Over 1,000 intervals of 0.1 s: max \|u\| ≤ 1e-9 m/s, pressure drift ≤ 1e-12 relative. Profile within 1e-6 of the analytic exponential at 64 cells, second-order convergence (successive error ratios ≤ 0.3) |
| G2 gravitational species separation | CO2 and N2 50/50 by mole, 300 K, 1 m column, 64 cells, accelerated diffusion (multiplier 1000) | After at least 10 diffusion times, each partial pressure follows p0·exp(−M g z / RT) within 1% of its exponent (over 1 m the law itself changes pressures by under 2e-4); species exact |
| M1 still water | 1 × 1 m tank, 32 × 32 cells, water 0.5 m deep under air | After 10 s: max \|u\| ≤ 1e-8 m/s, surface drift ≤ 1e-9 m, no liquid more than one cell above the surface; conservation |
| M2 dam break | Martin & Moyce column, width a = 0.05715 m, height 2a, in a 5a-long tank under air; 16, 32 and 64 cells across a; to T = t√(2g/a) = 3 | Finest grid: front Z = x/a within 10% of the published data, compared at simulated T = T_data − 0.175 (≥ 0.5); two finest grids within 3% of each other; interface band (cells 1–99% full, measured across the interface) at most 3 cells wide; liquid volume exact |
| M3 standing wave | Water 0.5 m deep, wavelength 1 m, amplitude 1 mm, periodic; 32, 64 and 128 cells per wavelength | Finest grid: period within 1% of ω² = g k tanh(k h), converging; amplitude change within ±2% per period (loss at most 2%, no growth beyond 2%) |
| M4 two liquids (Rayleigh–Taylor) | Immiscible 1000 and 800 kg/m³ liquids, no surface tension, width 0.1 m, perturbation 1e-4 of the width; 64 cells per wavelength | Growth rate within 10% of √(A g k) while the amplitude is below 5% of the width. Stable (light over heavy) case at rest within 1e-8 m/s. Passes with sharp two-liquid interfaces |
| M5 phase change (Stefan vapour film) | Water and steam at 1 atm, wall at T_sat + 10 K, started from the exact solution at t0 | Interface x(t) = 2λ√(α t) within 2% over [t0, 10 t0] on the finest grid, converging; mass and energy including latent heat exact. Passes with [sharp-interface boiling](../native/MAC_PHASE_CHANGE.md#sharp-interfaces) |
| V vacuum front (absolute bound added) | Existing [gas/vacuum gate](../native/GAS_VACUUM.md) inputs | The front with 0.1% of the gas mass beyond it within 5% of its exact travel at N512, and its displacement over the last 0.2t within 10% of exact; both errors decreasing over N128, N256 and N512. No gas more than one cell ahead of the exact front. Passes with the [void phase](../native/MAC_VACUUM.md#void-phase) (reference path) |

M2 data are Martin & Moyce (1952), *Phil. Trans. R. Soc. A* 244, 312–324,
for the 2a-tall column (T, Z): (0.41, 1.11), (0.84, 1.23), (1.19, 1.44),
(1.43, 1.67), (1.63, 1.89), (1.82, 2.11), (1.97, 2.33), (2.20, 2.56),
(2.32, 2.78), (2.50, 3.00), (2.64, 3.22), (2.82, 3.44), (2.96, 3.67), as
digitised in Lethe's dam-break validation. The experiment's front lags its
gate release, so it is compared with the simulation 0.175 earlier in T, the
time-origin shift of Lethe's validation (user decision, 2026-10-19).

Additional error against resolved references must stay within 0.1 K and 1% for
pressure, oxygen partial pressure and transported constituents. Pressure-wave
error uses disturbance amplitude. Refine when uncertainty could alter a
breathing, contamination, phase or damage decision. Select the least approximate
configuration that passes performance acceptance.

Status: `MacClosedWorld` is the production solver and already runs in game in
the bounded domain. Its prerequisite native groups and saved reviews pass on
Windows, Linux and Linux ASan/UBSan. With
[compressive pressure work](../native/MAC_PRESSURE.md#coupled-compressive-pressure-work-mode-3), Sod and
collision refinement pass, but the original
[strong-flow separation case](../native/MAC_STRONG_FLOW.md) still fails the
finest-grid velocity bound and the central density/pressure bounds. The
[curved-nodal diagnostic](../native/MAC_STRONG_FLOW.md#curved-deformation-pressure-and-remap-convention) localizes a
pressure/remap source-velocity convention mismatch, reproduced on Windows and
Linux. A [conservative one-dimensional conversion](../native/MAC_NODAL_CONVERSION.md)
now passes the interior curved-point oracle; general 2-D conversion and strong-flow
accuracy remain open. The [vacuum front gate](../native/MAC_VACUUM.md#gate-v-vacuum-front)
passes with the opt-in void phase on the reference path. Optional modes that did not
pass remain opt-in experiments; original inputs and acceptance bounds are unchanged.
The exit above is open.

## C. Materials and thermodynamics

Versioned definitions cover every supported material and phase, including
density, heat capacity, viscosity, conductivity, phase behavior, chemical
energy and documented validity ranges. Fictional substances have explicit
compositions or surrogates. Audit conversions for material balance, required
work and heat; account separately for external and nuclear sources.

Liquids mix like gases; liquids that do not mix in reality keep separate
phases. Gas and liquid exchange mass only by phase change.

Exit: no supported material or conversion silently uses an unaccounted vanilla
transformation.

## D. First playable development colony

Connect the solver to an actual small colony with mixed air, water, duplicants
and basic machines. Support breathing, bulk pumping, selective separation,
ventilation, CO2 removal, fluid-solid heat exchange, construction displacement,
and save/reload.

The first playable gate also requires the shared mixture presentation described
in [mixture presentation](mixture-presentation.md):

- Normal world colours and a subtle, continuous 4-by-4-cell composition pattern;
  colour-only mode and persisted contrast controls, defaulting to 0.04.
- Cell hover, selected-cell details and owned pipe/reservoir/storage/bottle/suit/
  vent inventories showing the same completed revision. Show gas mole
  percentages, temperature, gas density and total gas pressure; expanded details
  show every constituent's mass and partial pressure, with liquid rows identified
  separately.
- Hovering a tile must list **every non-trace gas in that tile**, each with its
  gas mole percentage, directly in the tooltip without selecting the tile or
  opening details. No top-N cap or short mixture name may hide a non-trace gas.
  Use the shared trace classification (default: below 1% of gas moles); retain
  the original percentages without renormalizing after traces are omitted.
  Hazardous trace warnings remain mandatory. Expanded details retain all traces.
  Verify actual Windows and Linux mouse hover on a tile with at least four
  non-trace gases plus benign and hazardous traces, including a gas at the trace
  threshold, and compare the full tooltip against the same completed snapshot.
- Composition, gas-pressure, oxygen-partial-pressure and breathability overlays
  with legends. Explain every configured breathing failure and retain harmful
  traces even when their visual contribution is imperceptible. Native packet
  fallbacks must remain labelled and must never be inferred to be mixtures.
- Actual Windows **and** Linux Unity screenshots for normal rendering, hover,
  full details, each overlay, owned/native container distinctions and the
  colour-only/contrast controls. Exercise ordinary air, thin air, excessive O2,
  CO2 fraction/pressure failures, trace contaminants and gas/liquid coexistence.
  Record source revision, build, settings and fixture/owned-state status beside
  the images; synthetic images and IL checks do not satisfy this gate.
- Presentation performance evidence on both operating systems for 100,000 gas
  cells: initial capture, mostly unchanged and entirely changed revisions,
  repeated sampling/colour allocation counts, and actual game frame times with
  overlays on/off. Repeated worker sampling and colour lookup must allocate
  zero after publication. At sustained 1x there must be no growing publication
  backlog or retained history; cold and entirely changed frames must fit the
  measured publication budget. Report p50/p95 game costs and peak memory.
  This supplements the separate production-solver performance gate.

Exit: duplicants survive and operate for ten cycles with conservation
diagnostics, and the presentation, screenshot and performance criteria above
pass on Windows and Linux. This does not authorize public release.

Status: the four-gas tile-hover check passes as a display fixture (native ONI
physics) on Windows and Linux
([procedure](mixture-presentation.md#tile-hover-acceptance-procedure)),
including the exact trace cutoff, hazardous-trace warning and 125% UI scale.
Windows also binds hover,
selected details and GPU rendering to completed native physical frames in the
bounded domain ([rendering](native-fluid-rendering.md)). Hover against
authoritative production colony state, the 100,000-cell presentation
performance evidence and the ten-cycle colony remain open; see
[playtesting readiness](playtesting-readiness.md).

## E. Every fluid-related gameplay system

Shared transactions reserve inputs, output capacity, power and heat transfers
before consumption. Preserve familiar building purposes with corrected mass
and energy accounting. Blocked output consumes neither input nor work.

- Pumps, filters, fans, vents, valves, bridges, reservoirs, pipes and sensors.
- Generators, electrolysis, refineries, cooling/heating and all conversions.
- Metabolism, excretion, suits, masks, bionic oxygen storage and intake.
- Plants, critters, aquatic ecosystems and all DLC biological conversions.
- Geysers, offgassing, bottles, debris, bubbles, falling liquids, rockets and
  inter-asteroid transport.
- Fluid-related disease, radiation, light absorption, flooding, swimming and
  pressure damage.

Exit: every inventory entry has an implemented adapter and passing in-game test.

## F. Player-facing systems and progression

Keep vanilla generated oxygen and polluted oxygen; no nitrogen content or air
conversion. Calculate a ten-cycle oxygen reserve for the starting population,
placing an oxylite shortfall beside the printing pod. Provide early ventilation, scrubbing
and pressure regulation, mixture overlays, constituent grams, partial
pressures, liquid fractions and breathing failure
explanations. Add sensors, research, recipes, descriptions and configuration
UI. Use actual liquid geometry for swimming, submersion and atmospheric access.

Defaults: at least 15% O2 and 15 kPa O2 partial pressure; CO2 limits off. The
optional CO2 limits are 0.5% and 500 Pa. Gameplay exposes the live switch;
Advanced holds solver presets, technical controls and numeric thresholds.

Exit: representative starts from every pack reach sustainable life support and
endgame without developer intervention.

## G. Persistence and compatibility

Save inventories, geometry, momentum, pipes, storage, pending
transfers, settings and material-model versions. Store native/custom state in
one atomic versioned container at the same completed frame. Integrate manual
saves, autosaves, resume, previews and cloud/local handling. A mixture save
must not silently load as vanilla without the mod. Validate all worlds before
publishing. Clearly reject unsupported builds, simulation mods and save
versions. Preserve vanilla colonies; do not offer automatic conversion.

Exit: reload, restart, cross-platform transfer and interrupted saves preserve
the complete colony.

## Shared interfaces

Provide a versioned native ABI and managed wrappers for:

| Interface | Responsibility |
| --- | --- |
| SimulationWorld | Coupled simulation, placement and frame advancement |
| FluidInventory | Phase/constituent mass, energy, momentum, disease |
| FluidTransaction | Atomic transfers, reactions, reservations, work and heat |
| FrameSnapshot / SimulationEvent | Coherent immutable state, lifetimes, callbacks |
| MaterialCatalog | Stable identities, properties, reactions, versions |
| Colony save container | Native/custom state from one completed frame |

Rendering projections are never authoritative for composition or pressure.

## Release acceptance

- Physics: hydrostatic stability, buoyant plumes, gas diffusion, vacuum
  expansion, shocks, liquid settling, miscibility, displacement, phase changes.
- Conservation: 10,000-step closed systems, relative constituent mass drift
  <= 1e-8 and energy drift <= 1e-6; separate trace checks and source/sink ledgers.
- Gameplay: complete producers/consumers, blocked outputs, depletion,
  demolition, melting, disease, aquatic behavior, suits, bionics and rockets.
- Compatibility: startup, generation, save/load for all 32 gameplay DLC
  combinations on both OSes; cosmetic compatibility separately.
- Persistence: same-platform deterministic continuation, bounded cross-platform
  numerical differences, corruption rejection, safe behavior without the mod.
- Performance: <= 25 ms per 0.1 simulated seconds for 100,000 active cells on
  Ryzen 5900X; at 250,000 active cells and 32 duplicants, p95 solver-plus-adapter
  cost <= 62.5 ms per 0.1 simulated seconds, sustained 1× and at least 30 FPS in
  normal play. Include evolving gas, mixed phases, machines and entirely changed
  presentation frames; uniform equilibrium cannot certify active-cell acceptance.
  Measure additional memory. Keep snapshot retention bounded and prevent
  publication backlog growth. Worker sampling and colour lookup allocate zero after
  publication. Fault-free 10,000-cell decompression and 1,000-cell flooding/phase
  events must recover to sustained 1× within 30 wall-clock seconds.
- Long runs: 100-cycle regression colonies for each pack and both modes;
  1,000-cycle all-content colonies on both OSes with autosaves and
  inter-asteroid transfers.
- Packaging: reproducible mod-owned-only artifacts, installation and
  compatibility docs, updated Steam Community description.

Create the release package only after every gate passes. Workshop publication
is a separate action.
