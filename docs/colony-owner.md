# Colony owner

The colony owner is the normal-game path: one `MacClosedWorld` owns every gas
and liquid in the colony, with one species per catalogue material
([material catalogue](material-catalogue.md)). It replaces the bounded
development rooms of the [configured domain](native-configured-domain.md) for
play.

## Activation and data flow

- **Activation.** With the native backend attached, the mod starts the owner on
  a new base-game or Spaced Out! colony at the first completed native frame.
  Existing ONI saves can opt in after loading.
  Base-game colonies have one asteroid; Spaced Out! owns the validated cluster
  grid, including rocket interiors, with unallocated holes closed. It builds the catalogue from
  the game's element table, reads every cell of the asteroid from that frame
  (solids are walls; vacuum in the Space zone is open sky) and calls
  `ma_oni_colony_start` (`native/include/mixed_atmospheres/oni_colony.h`). A
  fluid cell holding an element outside the catalogue keeps native physics.
  The private 1.16.0 build accepts the five [known gameplay
  packs](dlc-compatibility.md) and cosmetics. If an unsupported gameplay
  pack is active, the owner stays off and mixture saves stay unopened.
  See [refusals by version](distribution.md#refusals).
  A package carrying the native backend attaches it by default; no development
  file or environment variable is needed (`native-backend-observation.json`
  may disable it or, when present, adds the development report). In an
  ordinary game only the owner routes native messages; the colony-owner
  scenes use the same routing plus their report counters.
- **Existing ONI saves.** The development build recognizes a complete native
  `SIMSAVE` v15 section and lets ONI load it normally. Once the game starts,
  **Enable** requests an import on the next completed native frame. The
  owner uses the live layout, cell masses, temperatures, germs, existing
  pipe contents and current colony defaults. It skips the starting-air
  reserve. Fluids can redistribute as pressure and temperature settle.
  **Keep ONI physics** leaves the simulation with ONI for that session.
  Opening the file does not rewrite it. Save under a new name to keep an
  unconverted copy. Saves and autosaves after activation require the mod.
  A `MACOLONY` save always follows the [restore path](#saves), even if
  validation fails.
- **Grid size.** The owner uses the asteroid's dimensions in the base game
  and the whole cluster grid in Spaced Out!, including gaps and space for
  rocket interiors. There is no fixed side or area cutoff. ONI must be able
  to address the grid plus its one-cell border with signed 32-bit cell IDs.
  Available memory and the game's length-prefixed save buffer still limit
  very large worlds. The solver and file layout are the same at all sizes.
  Check the dimensions after `[Mixed Atmospheres] Cluster layout` in
  `Player.log`. The world cell count on that line excludes the gaps.
  For example, on build 766861 with all five packs and
  [Expanded Outer Worlds](https://steamcommunity.com/sharedfiles/filedetails/?id=3858509739)
  0.1.8, `SNDST-C-147147-0-V9-B7ASTARF8` places all five replacements in a
  1,462 × 320 grid. Version 1.16.6 refused its width above 1,024.
  The standalone native check `ma_oni_colony_tests --expanded-cluster-only`
  advances and reloads a 65,537 × 17 grid with all cells in the activity
  census. This also crosses the old million-cell solver limit.
- **Notices.** The player is told when the owner does not take a new colony
  (unsupported geometry or gameplay packs, or a failed start) and when the owner faults
  (fluids freeze, saving is refused): one dialog per problem
  (`ColonyNotices.cs`); validation scenes only log.
- **Frames.** Each positive native frame hands its timestep to the owner's
  solver thread after `UpdateData` and returns; the step's result publishes at
  the first data request after it completes. Native pressure, liquid,
  displacement, gas-interaction and post-processing phases are suppressed for
  owned cells, except natural sublimation into them and off-gassing from them,
  which the owner books ([natural sublimation](#natural-sublimation)); native
  solids' transitions and post-processing run natively
  ([native bodies](#native-bodies)). Item contacts with owned cells are
  adiabatic until the heat adapter exists.
- **Publication.** After each data request the mod copies ONI's game data and
  overwrites every owned cell with the owner's projection: the dominant
  constituent of the dominant phase, that phase's mass, temperature. Changed
  identities are announced to ONI's grid caches (`Grid.Element` follows only
  these announcements, so a cell the owner leaves is announced back with
  ONI's element). A cell a solid has just replaced shows the solid at once.
  ONI sees temperatures within 1–9,999 K (a trace's formal temperature can
  lie far outside), and its native code sees a cell under a milligram as
  vacuum. `Grid.Pressure` returns the owner's mechanical pressure. A reading leaves
  out constituents below 1e-300 kg (kernel rounding products that the
  reference EOS cannot evaluate); the cell keeps them. A cell whose reading
  still fails keeps its previous view for the frame.
- **Transactions.** Mass emission, mass consumption (radius), additive cell-mass
  edits and cell heat in the asteroid go to the owner and commit at the start
  of the next native frame, with consumed/emitted callbacks returned through the
  copied game data. Extraction takes up to the requested mass from the open
  cells within the radius, nearest first, in a binary32-exact total; injection
  goes to the cell or the nearest open cell within two. A cell an extraction
  empties to within the total's binary32 quantum gives up all of that
  constituent, and the rest of its phase when that is below the quantum; a cell
  that would keep less than the quantum in all gives that up too. The cell's
  smallest constituents leave first, so no trace is left holding only rounding
  residue of the cell's energy. Taking a wet cell's last gas opens a liquid
  surface. A transfer too small to change its cell in binary64 (a few
  nanograms on a full liquid cell) is dropped with a zero receipt.
- **Heat and terrain edits** a cell cannot take (the reference EOS refuses
  it, as for a liquid trace below binary64's normal range) do not fault the
  owner; the rest of their batch applies. Refused heat goes to an open
  neighbour of its cell, else waits, unbooked and merged per cell, for the
  next frame; a refused terrain edit waits for the next frame.
- **Native bodies** ([below](#native-bodies)): ONI's own heat code and other
  native processes meet a shadow of the owner's cells and their changes are
  booked to the owner; the owner runs element consumers and emitters
  ([below](#element-consumers-and-emitters)).
- **Ledgers.** Every species and U+K+G are reconciled each frame against the
  imported inventory plus every booked flow (injections, extractions, the
  space sink, the trace sink, heat, phase change); drift beyond 1e-8 (mass, relative to the
  species' booked flows, its phase change counted gross) or 1e-6 (energy)
  faults the owner. `MA_COLONY_LEDGER_LOG=1` reports on stderr each frame
  that raises the worst species' mass drift above 1e-12.
  Saves keep the net change of each phase and the worst error seen. When a
  legacy ledger books a tiny negative mass for a species that has disappeared,
  the physical inventory is at least zero. Dividing the magnitude of that
  negative balance by the saved peak error gives a lower bound on the original
  audit scale. The reader uses this information only for liquid/vapour pairs
  and only when the saved totals for evaporation and condensation support it.
- **Open sky.** Whatever reaches a Space cell leaves through the sink, booked.
  The sink empties each due Space cell after flow; with activity tiers
  (profiles 9 and 10) it also empties them before flow, so material placed in
  open sky (comet exhaust, emitters in space) leaves at once instead of first
  expanding across the vacuum for a whole frame (delegated decisions
  2026-11-02/03). Older profiles keep the after-flow sink only;
  `MA_COLONY_SPACE_PRESINK=1` forces the earlier sink there for diagnostics.
  Comet exhaust in sky-connected vacuum sinks at once, user decision
  2026-11-04: in the game activity profiles (9-12), a comet's exhaust parcel
  whose target cell holds no mass, is not a Space cell and is joined through
  vacuum cells (no mass, not solid, not an airflow tile, not edited earlier in
  the frame) to a Space cell is booked as injected and space-sunk at once
  (`L.sunk`, `L.energy_sunk`, `space_sink_kg`); nothing enters the world.
  Exhaust in gas, or in vacuum sealed from the sky, is injected as before.
  The game marks comet exhaust itself: `Comet.Sim33ms` is the only caller of
  `SimMessages.EmitMass` in its own body, and an emission made while it runs
  carries `MA_ONI_COLONY_COMET_EXHAUST` (`ColonyCometExhaust.cs`); other
  emitters are never marked. The connectivity search runs only for marked
  parcels, a bounded flood fill over vacuum (65,536 cells; an unfinished
  search keeps the parcel), and its verdict is shared by every cell it
  visited that frame. Saves hold no flag: a marked parcel still queued at a
  save is saved, and after a load injected, as a plain injection, so
  checkpoint bytes are unchanged. The stage log prints `open-sky exhaust frame
  N: parcels P kg M` for each frame that sinks some.
  Profile 12 targets 3 m/s on gas faces at open sky and on additional cells
  where ONI reports exposure to space. Its exposure map is refreshed at load
  and when exposure changes. Windows input captures include the map for
  game-free replays. The existing sink and native takes account for all
  material leaving through those cells.
- **Trace sink** ([base-game floor](base-game-floor.md)). A colony started with
  `MA_ONI_COLONY_GAME_FLOOR` runs the saved game-floor profile: constituents
  below its threshold (1e-11 kg per cell, the smallest passing tested decade)
  leave through the
  solver's audited trace sink at both ends of the flow's interval and after
  the owner's edits that follow it. Their mass per species, U+K+G and momentum are
  booked as their own ledger term (`trace_sink_kg`, `trace_sink_j` in the
  status), apart from the space sink. The game does not select the profile yet.
- **Starting air** (`ColonyStartingAir.cs`, [starting air](starting-air.md)): before the
  import, the gas connected to the printing pod is counted; once the starting
  duplicants exist, their oxygen use and the colony's breathing rules give the
  cycles of breathable oxygen and carbon dioxide headroom (the
  `StartingAir` report and a log line). An oxygen shortfall over ten cycles
  is placed as oxylite debris beside the pod and named in a start notice.
  Validation scenes place it only with `MA_COLONY_STARTING_RESERVE=1`.
- **Breathing:** by default, at least 15% oxygen by moles and 15 kPa oxygen
  partial pressure; polluted oxygen counts as oxygen. CO₂ limits default off.
  When enabled they apply the saved thresholds (default 0.5% and 500 Pa).
  A breathable cell offers its oxygen of the more abundant kind. The live
  Gameplay switch updates both the duplicant reader and presentation, and is
  saved with the colony. Numeric thresholds and an optional oxygen ceiling are
  chosen under Advanced before starting a colony.


A faulted owner keeps publishing its last frame (fluids freeze), logs the error
and refuses saves. An exception escaping one of the mod's paths inside the
game's per-frame update (receipt settlement, the owner's publication and
messages, owned pipe moves, intakes, heat and germs, vents, sensors and pipe
readers, and as a last net the game's sim step) faults the owner the same way,
once (`ma_oni_colony_fault`, `ColonyFault`): owned pipes freeze with the fluids,
the notice shows, and the exception never reaches the sim step, which would
otherwise stop every later step without telling the player.

## Region activity tiers

New managed colonies request `MA_ONI_COLONY_GAME_ACTIVITY` (flag 16, alongside
`GAME_KERNEL|GAME_SURFACE`), selecting profile12 / physical checkpoint32 (profile11 / checkpoint31 on
2026-11-03, profile10 / checkpoint30 on 2026-11-02, profile9 / checkpoint28 before;
`MA_COLONY_KERNEL3_PROFILE11=1`, `PROFILE10=1` or `PROFILE9=1` selects those).
Native callers that retain flags13 continue to select profile8. Old saved
profiles retain their pipeline and checkpoint bytes. **Always simulate** is a
saved profile9 policy: it runs the profile8 physical pipeline every frame.
No sustained 3× performance claim follows from the tier implementation.

Each positive managed `NewGameFrame` queues its complete actor census and a
one-frame touched-cell union after its actor inputs. Native code allocates a
logical submission sequence and records cuts in the transfer, heat, terrain,
freeze and germ queues. Each native ticket consumes exactly one census and
only that packet's managed prefix, plus its own captured native boundary
inputs. Frames do not coalesce. The sequence is independent of observation
polling, frame timing and logging. Queuing takes only the input lock and does
not wait for the solver or a lifecycle fence.

The adaptive owner accepts exactly `double(0.2f)` per native frame. Its core
maximum timestep may divide that interval into one, two or four steps. A
remote deadline has period 1 s, so this interval contains at most one remote
event per region; the shared policy's aggregate due duration therefore defines
one owner-stage interval. Larger or differently represented adaptive frames
are refused. Always simulate and older profiles retain their previous timestep
contract. This restriction is essential: an arbitrary aggregate of several
remote events does not establish the order of nonlinear owner stages.

External inputs commit first and wake every affected region: accepted fluid
and moving-parcel transfers, terrain/freezes, germ edits, reservoir releases,
precision releases and actual native body/contact heat. Passive solid heat
books the same energy without a wake (`MAOniColonyHeat.reserved=1` on profile9);
zero-time contacts do not count. A contact touch queue that cannot retain more
entries conservatively wakes all cells and saves that fallback as a full touch
list. The native shadow exposes only the terrain prefix of its bound packet,
so later queued closes cannot alter an earlier native frame.

For adaptive frames, germ input edits apply immediately and the due cells
receive their scheduled biological time before flow. Per-cell fractions below
the game's 0.2 s biological tick persist; diffusion and growth touch only due
cells. The core advances with the same planner. Identity conversions, trace
removal, blocking-cell cleanup and the space sink then run only in due cells;
conversion uses each cell's actual due duration. Paused regions can therefore
retain traces, freezing minorities, germs and space inventory until a real
input wakes them. Ledgers still audit all held inventory. A wake, policy change
or idle pause discards held evolution time rather than catching up.

Owner wrapper14 saves logical sequence watermarks, each queued census and its
input cuts, pending policy, lifecycle census/touch union, contact touches and
per-cell biological fractions. From 1.12.2, a reduced fluid update rate uses
wrapper15, which also saves the interval. The completed frame counter sets the
phase of the next fluid step. Callback wrapper13 can enclose either version. On
restore, saved positive packets are exposed as unclaimed. The adapter validates
the exact saved timestep, claims each packet in order, skips its already-saved
actor input generation/census, and resubmits the native frame. A lifecycle
census has zero time, never consumes a positive packet, unions pending touches
and replaces actor presence. It waits behind older positive packets or folds
into the next fresh census. Repeating unchanged zero-time presence is a
metadata no-op. Restored callback-owned requests inside a protected positive
packet remain unresolved through unrelated zero-time flushes. An unresolved
callback in the uncaptured tail refuses flushing until explicitly rebound;
its saved ordinal is never executed as a live callback. Saving still requires
the native-frame fence; a partly captured native frame cannot be saved.

`ma_oni_colony_sample_activity` observes selected cells' actor marks and saved
clocks from one immutable publication. It changes no physics. The focused
`ma_oni_colony_tests --activity-only` control covers the owner pipeline, queue
cuts/claims, cold continuation, policy changes, native-shadow ordering,
passive/contact heat, dormant post stages, remote/idle clocks and Always
simulate's profile8 physical bytes across worker counts.

## Presentation

After each completed owner frame the mod builds one mixture reading per open
owned cell holding material (`ma_oni_colony_readings`: temperature, pressures,
internal energy, occupied and liquid volume, each constituent's mass and
volume) and hands the frame to the mixture presentation runtime. The readings
come from the projection's EOS evaluation on the solver thread; the game
thread only copies them into a pooled buffer (about 0.7 ms on Terra). The
reading and presentation objects of a cell are built when a reader first asks
for that cell (the renderer's visible cells, the hover, the status display), once
per completed frame ([Main-thread smoothness](#main-thread-smoothness)); no
worker builds every cell, so the presentation never holds the game thread and
never skips a completed frame. The gas
renderer, hover, overlays and status display then show the real mixture; each
species uses the game's element id, name and substance colour, and breathing
follows the easy-mode rule. A cell whose reading fails validation keeps the
vanilla projection and is counted (when a reader first asks for it). The cell hover lists every germ identity,
and a duplicant holding its breath or suffocating is told why the air at its
head fails (the hover's breathing warnings, `ColonyBreathingStatus.cs`).

### The shown phase

ONI's grid holds one element a cell, and an owner cell can hold gas and
liquid together, so the projection chooses which of the two the game sees
(`project` and `shows_liquid` in `oni_colony.cpp`). **A cell that holds any
liquid shows its liquid** (user decision 2026-11-23, version 1.13.0): the most
massive liquid as the element and all the cell's liquid as the mass, from the
share of the cell's volume at which the readings report liquid at all, 0.001 %
(about 10 g of water). Below that the liquid is a trace, left out of names and
friendly readings as a trace gas is, and the cell shows its gas. A cell without
gas shows its liquid whatever its share.

**So small a liquid shows only where it rests** (version 1.13.3, the user's
playtest of 2026-11-24: 12 and 24 g of polluted water in the air of a ladder
shaft drew whole liquid tiles). The solver gives a liquid its own fall only
from a thousandth of a cell (`sinking_face` in `layering.hpp`); less than that
is mist, carried in its cell's gas, and a colony's air holds it in thousands
of cells. A liquid below 0.1 % of its cell (about 1 kg of water) therefore
shows only when the cell under it is solid, the grid's floor, behind a closed
face, a tile that holds liquid up (an airflow tile), or at least half liquid
(a pool): a film on a floor, a puddle, the surface of a pool. In mid-air the
cell shows its gas and its gas's mass, and the readings and the hover still
report the liquid. From 0.1 % a liquid shows wherever it is: a stream falling
through air is liquid. `project` decides this after the cells' views are made,
from the cell under each one, for reused views as well; on the November 22
colony 105 of 1,132 such cells are in mid-air.

Until 1.13.0 a cell showed liquid only from half its volume. A puddle under
air, a film on a floor and the top cell of a pool then looked like air, the
hover reported a liquid nobody could see, and the game's own tools could not
find it: the mop tool and a liquid pump's intake look for liquid tiles.

What follows the shown element is what follows it in ONI: the tile's look, the
mop, a liquid pump's intake, off-gassing of a shown polluted water, and every
game rule that asks whether a tile is liquid, with ONI's own thresholds for how
much (a building floods and a duplicant is submerged only in a substantial
liquid). What does not:

- **Breathing.** A duplicant breathes the gas of its cell, whatever the grid
  shows (`TryReadBreathingCell` reads the cell's gas), so a film underfoot or a
  droplet at head height takes no air away.
- **Sensors and machines** read the owner: a gas element sensor finds a gas
  beside a film, a pressure sensor reads the cell's pressure, and outputs and
  intakes are settled against the cell's real contents.
- **The game's readers of the air.** ONI's own components read the grid's
  element and mass, and a room's air must not vanish for them because its
  floor is wet. In a cell that holds gas and less than half a cell of liquid
  (the cells that showed their gas before 1.13.0) the components that mean the
  air read the cell's gas: its leading gas as the element and the mass of all
  its gas (`ColonyAtmosphereReaders.cs`). They are plants (atmosphere, pressure
  and temperature), gas vents, the over-pressure tests of the electrolyzer,
  rust deoxidizer, oil refinery and of emission in general, a gas pump's
  "no gas to pump", element emitters' pressure limit, the space heater, the
  steam turbine's intake, the Ice-E fan, the mask station, a
  building's exhaust heat, food's storage atmosphere, a duplicant's ear,
  temperature and exposure monitors and the critters that breathe or emit gas.
  The rewrite finds each of their reads of `Grid.Element`, `Grid.Mass`,
  `Grid.ElementIdx`, `Grid.IsGas` and `Grid.IsLiquid` in the game's code; the
  methods are part of the [game contract](game-update-resilience.md), so a
  game update that changes one is noticed. Every reader not listed sees what
  the grid shows, as it would see a puddle in ONI: a duplicant's feet get wet
  in a film, and a building standing in one exchanges heat with water.
- **Freezing into a tile.** ONI freezes a shown liquid by turning its cell
  into a solid tile. It may do so only where the liquid fills at least half
  the cell or no gas is beside it, the cells that showed liquid before
  (`allow_native_transition`); a smaller liquid beside gas freezes in the
  owner, into debris ([conversions](#conversions)), so a frozen film never
  walls off a room's tile.

The `shown-liquid` scenario spreads 30 kg of water over a floor under oxygen
and checks the game's grid cell by cell, then stands a one-tile plant and a
gas vent in the film and lets gas out into it; `shown_phase_control` in
`ma_oni_colony_tests` covers a film, a trace, a pool, a gas-free drop and the
freezing rule.

## Native bodies

ONI's tiles, buildings, items (element chunks), pipes and element
consumers/emitters exchange heat and mass with cells inside the native frame.
The next native frame waits for the preceding owner step before applying its
messages. This also covers a frame queued before managed pacing observes that
the owner is busy; its inputs cannot enter the preceding step.
Before each positive frame's `UpdateData` the backend writes the latest
completed owner cells (element, mass and temperature of the projection) into
both native cell arrays, a shadow. This publication also waits for any queued
owner step. Native code then runs unchanged against it,
at vanilla rates, except that conduction between two owned cells stays the
owner's. After `UpdateData` every change native made to an owned cell becomes a
booked owner input for the next step:

- same element and mass, new temperature: heat `m c ΔT` using ONI's projected
  cell capacity. This books the observed shadow work; equality with every
  native body's represented endpoint loss still requires a coupled proof.
  The [closed storage heat control](mixed-pipes.md) misses its strict bound by
  0.703 J after the queued-projection credit repair; the user classified that
  measured residual as non-consequential on 2026-10-26, so it is not a blocker;
- same element, less mass: an extraction at that cell (from a gas cell, of its
  gas mixture by mass; a cell left at no mass gives up all of its gas); more
  mass: an injection at the emitted parcel's temperature;
- another fluid element: the old contents extracted (a gas cell's whole gas),
  the new injected.

- the cell turned solid (native froze it): its liquid leaves (with any traces,
  which would otherwise keep only rounding residue of the cell's energy) and the
  cell closes;
- a native solid cell turned fluid (melted, or sublimated away): the cell opens
  and takes the fluid.

Native state transitions run on an owned cell only when they freeze it (the
target is a solid); fluid targets are the owner's [phase change](#phase-change).
Transitions of native solids run natively; their sublimation into owned cells
is the owner's [natural sublimation](#natural-sublimation). A cell native built
over this frame (a tile) is not written and stays native. The status reports
the booked heat, mass in and out, and the number of changed cells. A shortfall
(native took more than the owner cell still holds after its step) is not yet
reported.

## Element consumers and emitters

ONI's native element consumers (pumps, terrariums, skimmers, scrubbers, plants)
and emitters read and write one element per cell, the owner's projection, so a
carbon dioxide consumer in an oxygen-dominated mixed room would find none. The
owner runs every one (`ColonyActors.cs`) and ONI's native simulation holds
none of them:

- While the owner runs, a registration (`AddElementConsumer`,
  `AddElementEmitter`) stops at the mod, which answers it with its own handle
  through the frame's component-state messages; the actor's rate, modify and
  remove messages stop there too.
- Registrations from before the owner started (a loaded save's buildings, a new
  world's plants) are watched from the game's start, with their native handles.
  At the owner's first frame the mod removes them from the native simulation
  and runs them under those handles.

At each positive native frame each consumer with a positive rate queues
rate × dt as an owner extraction within its radius: its element, or for an
any-gas or any-liquid consumer (pumps) the whole mixture of that phase
(`MA_ONI_COLONY_EXTRACT_GAS`, `_LIQUID`), each cell's share split over its
constituents. An any-gas or any-liquid consumer that names an element (a mask
station's oxygen and polluted-oxygen consumers) takes only that element, since
ONI stores a receipt only of its element and deletes the rest. The receipts
carry the consumer flag and return as ONI's consumed-mass events for the
handle, one per constituent, so a pump's storage holds the mixture it drew. An emitter injects its rate × dt at its cell, unless the cell's dominant
phase already holds the emitter's maximum (kg), and answers its blocked and
unblocked callbacks on each change. ONI states an emitter's mass and germ
count per emission interval, so the rate is the mass over the interval: an
`ElementEmitter` (geysers, plants, most buildings) uses one second, a
`BuildingElementEmitter` 0.2 s. Until 1.13.7 the owner read the mass as a
rate per second whatever the interval, so a Fertilizer Synthesizer gave off
2 g/s of natural gas instead of ONI's 10 g/s.

Each emitter's added mass is booked per element to an external source
ledger named after what stands at its cell (a geyser, a building;
`EmitterSources` in the report).

A single withdrawal (`SimMessages.ConsumeMass`: a Pitcher Pump's bottle, a
duplicant's or a critter's sip) is the owner's as well, wherever its cell
lies inside the owner's rectangle. One exception is ONI's: a withdrawal of a
solid element. A Beeta mines a uranium ore tile this way
(`BeeForageStates.MineTarget`: the tile's own element, radius 1), and the
owner holds no solids. Until 1.13.9 the owner claimed that request too: it
never reached ONI, the Beeta's callback got 0 kg and the tile kept its mass,
where ONI takes 10 kg from the tile (scenario `message-edges`).

<a id="the-emitted-mass-table"></a>
ONI's data of each frame also carries an emitted-mass table: one record per
emitter, at the index in its handle's low 24 bits, with what the emitter put
out in that frame. Most emitters never read it. A `BuildingElementEmitter`
does, every tick, for its emission rate and the daily report (the Fertilizer
Synthesizer's natural gas, the Blastshot Maker's carbon dioxide, the two
buildings that later game builds added), and so does the geothermal vent of
The Frosty Planet Pack. ONI's own table has no record of an emitter the owner
runs, and it is a null address when ONI runs none, as in every loaded
colony: until 1.13.7 that read stopped the game's tick, at every tick, in a
colony with such a building ([the report](playtest-1.13.7.md)). Every
publication now carries the table with a record for each owned emitter: what
it queued since the last publication (element, mass, temperature, germs),
zero in a publication without a positive frame. The table is as long as the
highest owned emitter index needs; the records ONI wrote for emitters it still
runs stay as they are. An emitter the owner took from ONI keeps its native
handle, so the owner gives no emitter of its own an index that one of those
uses (`ColonyActors.NextIndex`).

Left native, a consumer ate the projection's one element. The shadow's other
mass changes ([above](#native-bodies)) are chiefly ONI deleting gas exposed to
space; booked as takes of the projected element, they left the other gases of
Terra's space-exposed pockets as near-empty traces, and frames took 17 to 90 s
by frame 50.

<a id="gas-batches"></a>
### Gas batches

ONI's machines hand over gas in lumps, most of them once a second at one
cell: 0.888 kg of oxygen and 0.112 kg of hydrogen from an electrolyser, a
kilogram into a wheezewort. Put into or taken from that one cell, a lump that
is a large part of the cell's gas is a local shock. The flow stage bounds the
net volume a cell may gain or lose in one interval, so it then steps the
whole connected region at millisecond intervals until the shock has spread:
on the 32-duplicant industrial base a 4,800-cell region ran 5.5 flow
intervals a frame instead of 2 for a handful of such cells, and that region
alone took two thirds of the owner's frame. With the rule below it runs 2,
and the frame falls from 56 to 43 ms
([measurements](performance-acceptance.md#game-free-speed-check-2026-11-16)).

With an activity profile (new colonies) the transfer stage therefore shares
a large gas batch among the cells around it. A batch is large when it is
more than a quarter of the gas of its cell, counted in moles as the pressure
sees it: an electrolyser's 0.112 kg of hydrogen is twice the amount of its
0.888 kg of oxygen.

- **A take** (a gas element or the whole gas mixture, radius at most two)
  that large is taken from the open cells within two (breadth first, never
  through a wall, never from an open-sky cell), each giving the same share of
  what it holds, provided that share is at most a half. The total, its
  binary32 quantum and the receipts are those of the one-cell rule
  (`radial::allocate_spread`).
- **An addition** that large, of a gas that no one is told about (a
  machine's own output: no callback, no pipe job, no germs, not comet
  exhaust), enters the gas cells within two that liquid fills less than half
  of, in proportion to the moles of gas each holds and at its own
  temperature, again provided none gains more than a half.

Everything else keeps the one-cell rule: liquids (a lump is a small part of
a liquid cell), additions that carry germs or answer a pipe, a batch whose
own cell is open sky (it leaves through the sky as before), and thin
surroundings, where a share of a half would not cover the batch. An anonymous zero-radius gas-mixture take that empties its cell also stays
local, even when neighbouring cells contain enough gas to cover the request.
Repeating that deletion on an empty cell takes zero. Mass, energy and germs are
booked parcel by parcel as before; only which cells give or receive changes.
`MA_COLONY_GAS_BATCHES=cell` restores the one-cell rule for comparisons.

Not spread yet, and still a shock where the gas is dense: a gas vent's pipe
packet (it answers a pipe job) and additions that carry germs.

## Natural sublimation

ONI lets a natural tile whose element sublimates (oxylite, polluted dirt and
mud; corium in Spaced Out!) give off its product into the gas or vacuum beside it, and a
liquid that off-gasses (polluted water) give off its product into the gas
above it. Both happen in the native post-processing of the receiving gas or
vacuum cell and of the liquid cell, which the owner suppresses for its cells,
so through private candidate 0.1.1 an exposed oxylite tile never emitted
under the mod (the user's playtest 2026-11-08: "Emitting Oxygen: 0 kg/s"
beside 0.23 kg of gas).
Sublimating debris (`Sublimates`) is a separate, managed path, routed
already ([storage crossings](#storage-crossings)).

The native rule, read from the game's native library and described in our
words; it runs each 0.2 s frame:

- **Tiles.** A gas cell, or a vacuum cell that is not gas-impermeable, takes
  nothing while it holds 1.8 kg or more. Otherwise each of its four
  neighbours, in the order above, right, left, below, that is a solid with a
  product passes its probability (ONI's random generator; 1 for oxylite and
  corium, 0.05 for polluted dirt and mud) and gives up its rate × 0.2 s of
  mass (oxylite 0.08 kg, polluted dirt 0.02 kg, per face and frame).
  Efficiency × that mass (half for oxylite, a fifth for polluted dirt) becomes
  the product at the tile's temperature, carrying the same share of the tile's
  germs; the rest is lost, as in ONI. A product of the cell's own element is
  held to the cap: the take shrinks so that the cell reaches 1.8 kg. A tile
  that would be left with less than one more take converts in place: its cell
  becomes efficiency × its mass of the product. Each take is added to the
  tile's accumulated flow, which the game's cell inspector shows, summed over
  three seconds, as "Emitting <product>".
- **Liquids.** A liquid cell that off-gasses, under a cell of gas or vacuum
  (not gas-impermeable) holding less than 1.8 kg, passes its probability (0.01
  for polluted water) and gives off its fraction of its mass (0.1%, at most
  1 kg; of the cell below's mass when that holds more of the same liquid),
  held to the cap above. Efficiency × that (all of it, for polluted water)
  becomes the product in the cell above at the liquid's temperature, and the
  take is added to the liquid cell's accumulated flow. A cell that would keep
  less than 10 g converts whole in place, with whatever more the deeper cell
  below gives.

The owner applies the rule at the same native callback, the post-processing
of an owned cell (`on_post_process`, `oni_colony.cpp` `sublimate`), on
positive frames:

- A cell shown as gas or vacuum beside a sublimating native tile: the adapter
  calls ONI's own `DoSublimation` on the owner's shadow, so the tile's take,
  its germs, its accumulated flow, the bubbles and a used-up tile's conversion
  stay ONI's own. The call is given a vacuum-state cell definition, so ONI
  never pushes the owner's gas into neighbours to make room for a different
  element (ONI's cells hold one element, the owner's hold mixtures), and the
  cell is shown as the first product's element, so the cap holds as ONI holds
  it for a cell of its product. The shadow cell is then put back exactly, and
  each tile's loss times its efficiency is booked as an owner injection at the
  receiving cell, with the germs the tile gave up. A used-up tile's own cell
  holds its product: the shadow capture opens it and takes the product, as
  for a melted tile. A cell beside a tile whose product is not a catalogue
  fluid is left alone.
- A cell shown as an off-gassing liquid: the adapter applies the liquid rule
  itself (ONI applies it inline), with ONI's generator and seed, as an owner
  extraction of the liquid and an injection of its product; the cell's most
  numerous germ follows in proportion, and the take is added to ONI's
  accumulated flow at the cell. Not reproduced: ONI's bubbles for this case
  (its effect call is not bound) and its displacement of a different gas
  above (the owner's cells hold mixtures).

The cap reads the receiving cell's shadow mass, the owner's whole gas phase
there; a cell shown as liquid takes nothing, as the cell inspector (which
reads the same published grid) says. The products and takes are owner
transfers of the frame's shadow capture (`NativeMassInKg`, `NativeMassOutKg`)
and close in the ledgers with the other native bodies. The rules are the
game's element data, handed over at start and restore (`ColonySublimation.cs`,
`ma_oni_colony_set_sublimation`); nothing is saved, and solver arithmetic and
checkpoint bytes are unchanged. `ma_oni_colony_sublimation_totals` counts a
session's events, takes and products.

Cost: post-processing reads one byte per owned cell, marking the cells beside
a sublimating native tile and the off-gassing liquid cells; one pass over the
owned rectangle every five frames finds them, so a newly exposed tile starts
within a second. On a Terra-sized grid (256 × 384, one thread) the pass takes
0.09 ms and a frame's post-processing 0.1 ms, ONI's own step for 760
receiving cells included (`ma_oni_colony_tests --sublimation-cost`).
`--sublimation-only` checks the rule and the bookings against a model of
ONI's step; the `natural-sublimation` scenario checks it in game, and also runs
under ONI's own simulation (`--mode colony-vanilla`).

Verified 2026-11-09 on the Linux harness (base game, `cf2ecbe`): the scenario
passes under the owner and under ONI's own simulation, and the
Windows-built tests pass under Wine. The oxylite tile follows the same course
in both (198.88 to 193.6 kg from frame 8 to frame 41, the pocket gaining
2.64 kg of oxygen), and the polluted dirt tile gives up 0.40 kg in 20 events
in both. ONI ends with all three pocket cells at 1.8 kg; under the owner the
far cell holds 1.35 kg at the same pressure (279 kPa), about 100 K warmer,
because the owner's gas heats as the pocket is compressed and ONI's does not.
The inspector's rate is ONI's own accumulated flow, which ONI clears every
fifteen copies of its data, zero-time frames included, so under ONI and the
owner alike it shows a fraction of the take (0.1 to 0.6 kg/s here against
0.8 kg/s taken) and often 0 kg/s between frames.

## Germs

ONI's germs are passive quantities of the owner's cells (identity: ONI's
disease index + 1): the solver carries them with the mass through flow,
settling and every transfer. A cell's germs come from the game at import; an
injection brings the germs of its message (emitters, exhaled gas, dumped
pipe contents); an extraction takes the cell's germs in proportion to the mass
it removes and its receipt returns the most numerous one, so a breath or a
pump gets the germs of what it took. Each published frame shows a cell's most
numerous germ to the game; a germ sensor counts all of them.

**Carriers (profile 12, 0.1.6).** A cell that holds gas and liquid keeps two
counts of each germ: those its gas carries and those its liquid carries
([kernel](../native/MAC_GAME_KERNEL.md#carried-passives-profile-12-2026-11-12)).
Water's germs leave with the water and air's with the air: a pump under a
germy pool takes the water's, a breath over it only the air's. Germs arrive
with the phase that brings them and an import gives a cell's germs to the
phase holding most of its mass; a colony saved before 0.1.6 is treated as an
import when it loads. Everything the game and the adapter see (the shown
germ, sensors, receipts, pipe contents) is the sum of the two.

**World evolution** (`oni_world_biology.cpp`, owner mode 1, every new colony
whose game supplied its disease table through `ma_oni_colony_set_diseases`).
Once per native 0.2 s frame the owner applies the game's world rules to every
disease identity of every owned cell, each identity on its own (a cell holds
several; there is no competition between them):

- *Diffusion* first, from the frame's starting counts: between two
  neighbouring cells of the same shown phase an identity moves an eighth of
  the difference in count, scaled by the richer cell's element and truncated
  to whole germs; the richer cell must hold its element's minimum count and
  have held the identity its minimum number of frames.
- With carriers the rules run once for the gas-carried cultures and once for
  the liquid-carried ones. A cell's medium is then its gas (its mass, its
  heaviest gas as the element, its gas constituents) or its liquid, and a
  cell without that phase is closed to that carrier: a pool's germs diffuse
  through the water and never into the air over it, and the air's never into
  the water. Before, a pool cell less than half full was one gas culture
  and its water's germs diffused into the room (the `storage-ledger` arena
  gained 355,000 germs in its air that way). A liquid-carried culture's
  clock is saved under its carried identity.
- *Growth and death* then: the temperature half-life of the disease and the
  element's rule inside, below (an absolute death rate) or above its density
  window. A mixed cell weights each constituent's rule by its mass, like pipe
  biology. A whole-germ culture keeps the game's binary32 count with its
  fractional residue; a culture whose count is not whole (flow splits counts
  by mass) follows the expected population in binary64 until it dies out
  (the pipes' and the stored cultures' expected populations are one binary64
  value too since 1.13.5, [rounded at each step](mixed-pipes.md)).
  A culture left below one germ dies, as the game keeps whole germs.

The frames run in a flat form (`biology::Evolution`): the cultures and the
clocks sit in arrays sorted by (cell, identity), a cell's medium is read once
per call (in parallel on the pool, before the first frame, from the activity
tiers' widest mask) and every sum is taken in the order the plain per-cell
rules take it, so the cultures, clocks, accounts, edits and saved bytes are
bit-identical to those rules. The CTest `oni_biology_equivalence` keeps the
plain map-based rules verbatim and compares every bit on random worlds.

Births, deaths, culled sub-germ cultures, diffused germs and game edits are
booked per identity (`ma_oni_colony_biology`); each stage checks that the
world holds what the accounts expect. Native code sees no germs on owned cells,
so its own world update no longer runs there; disease emitters still act on
the shadow and their germs are booked in, and the game's cell germ edits
(`ModifyDiseaseOnCell`) of owned cells go to the owner
(`ma_oni_colony_queue_germs`). Clocks (mode, residue, frames held), queued edits
and accounts are saved (owner version 10). Saves from before keep the legacy
mode: native code evolves the shown identity on the shadow and the change is
booked to the owner.

**Radiation** (Spaced Out!, `ColonyRadiationGerms`): the game's native
simulation takes radiation × the disease's kill rate germs from every cell each
0.2 s tick (measured in the legacy mode with `spaced-out-radiation`: 1000
slimelung germs, kill rate 2.5, in 91.7 rads fall by 229 a tick; a cell holding
fewer germs than the kill empties). The owner's evolution has no radiation
input, so each published frame the managed side reads the irradiated owned
cells' germs (`ma_oni_colony_read_passives`) and queues, per cell and
identity, a negative edit of radiation × kill rate clamped to the germs held
(the germ accounts book it as edited out and stay exact). The radiation field
is the native simulation's own (`Grid.Radiation`); the owner neither feeds
nor changes it. Solver arithmetic and checkpoint bytes are unchanged; the edits
use the existing durable germ-edit queue.

The world rules are written from the game's measured behaviour. The explicit
oracle control (`MA_COLONY_GERM_ORACLE=1`, scenario `germ-oracle`) keeps a new
colony in the legacy mode and predicts every native step of a sealed
single-cell culture from the same inputs: in game 778 of 778 steps agree
exactly (growth inside the density window, over-density decay, heat death,
extinction below the minimum count).

The read-only `ma_oni_colony_read_passives` ABI reports every passive in selected
cells, including non-disease identities, without reducing them to that legacy
projection. Select 1–4096 sorted, unique public cells. A null-row count query
returns a session/frame/time stamp; use that session/frame for the subsequent
copy. If the publication advances, `BUSY` requires a fresh query. Rows are sorted
by public cell and identity; quantities retain their binary64 bits. Version 1
uses a 32-byte stamp and 24-byte rows, capped at 1,048,576 rows. Invalid input,
stale labels and insufficient output capacity preserve every caller output.
The managed `ColonyWorldPassives` reader validates both calls and returns only
one complete publication. Empty selections are invalid; an empty result for
selected cells is valid.

Owner controls cover offset geometry, minority/tiny/wide quantities, a
non-disease identity, unchanged checkpoint bytes, cold restore, stale labels
and atomic failures. Managed controls cover layout, canonical rows and corrupt
epochs/counts. This adds observation, without enabling biological evolution,
changing the saved profile or establishing actual-game all-germ acceptance.

`MA_COLONY_WORLD_PASSIVE_CONTROL=1` enables a separate live observation control.
Once per completed publication it selects an owned cell (preferring a germ
carrier), reads its full inventory and checks the legacy maximum/count without
choosing a new winner for equal-count ties. Non-disease identities do not compete
for that projection. An advanced publication is retried, rather than compared
against an older view. Reports expose `WorldPassiveComparisons`,
`WorldPassiveRows` and `WorldPassiveBusy`; the control is off during timing runs.
An actual fresh profile3/core21 base run passes 32 observations/32 rows with
zero stale reads, alongside the existing four base checks and an ordinary save.
This verifies live ABI/projection agreement, without accepting full world
minority biology.

<a id="germ-cleaners"></a>
### Germ emitters that remove germs

ONI's native simulation runs every germ emitter (`DiseaseEmitter`). One that
adds germs adds them to ONI's own cells, where the owner finds them. One with
a negative count removes germs: a Sanishell while it cleans the liquid it
stands in (`CrabFreshWaterConfig`, `CreatureDiseaseCleaner`). While the owner
evolves the world's germs, ONI's cells hold none, so that emitter found
nothing to remove and, until 1.13.9, a Sanishell cleaned nothing.

The owner now applies such an emitter itself (`ColonyGermCleaners`), in a
colony whose germs it evolves; a legacy colony's shown germ stands in ONI's
cells, where ONI's own emitter still acts. It reads
the emitter's cell, disease, depth, interval and count from the game's own
messages (which still reach ONI, the keeper of the emitter's handle) and,
once per interval of game time, takes the count from the emitter's cell and
from every open cell of the same world within depth − 1 steps of it: for a
Sanishell (depth 2, 889 germs, one second) its own cell and the four next to
it, 4,445 germs a second. That is what ONI does, measured cell by cell under
its own simulation; a cell's culture ends at zero at least. In scenario
`germ-cleaner` the Sanishell's pool goes from 239,976 to 129,390 germs in
33 s under the owner and from 239,988 to 129,399 under ONI.

## Machines

A converter's output into the world (`ElementConverter`, not stored) is a
reserved transaction (`ColonyMachines.cs`): when no owned cell within two of
the output can take it the converter does not run, so it takes neither its
inputs nor, through its building's idle state, its power. A gas always fits an
open cell, after which ONI's own overpressure limits apply; a liquid needs a
cell within two that is under 98% liquid. A generator's gas exhaust (coal,
natural gas, petroleum, wood) is gated the same way. A wrong element arriving
at a pipe input is stored or dumped as ONI configures it, and dumped into the
building's cell where ONI would destroy it, so nothing is deleted. An addition
nobody is told about (a machine output or dumped item, callback −1) that finds
no open cell within two waits in the reservoir at its cell and seeps back when
there is room, instead of being lost; its germs are not kept.

**Balance ledgers** (`ColonyBalance.cs`). Machines keep ONI's rates. Each
`ElementConverter` conversion and each generator tick books, per building kind,
the energy of what left its storage, what arrived there or went to the owner,
and the electricity drawn (or generated); the difference is that machine's
balance ledger (`BalanceLedgers` in the report). Energies use the catalogue's
caloric model (c·T plus formation offset; c·T for solids). The owner books the
fluids it receives exactly in its own ledgers either way.

## Storage crossings

Storage beyond the reservoirs is ONI's own (user decision 2026-11-04,
[completion plan](completion-plan.md)): buildings, recipes, converters, carried
bottles, mopping and demolition keep vanilla contents, heat and germs. The mod
owns none of them. What it owes is the crossing: every kilogram, joule and germ
that passes between an owned cell and ONI storage or items is booked where it
crosses. All of ONI's fluid-bearing calls end in a few native messages, which the
owner takes (`ModifyCell`, `MassEmission`, `MassConsumption`; the coverage
inventory lists every call site), so each crossing commits as an owner transfer
and lands in the ledgers named below. The exact owned-storage writer (pipe
schemas 5 to 7) is development-only: `MA_COLONY_NATIVE_SCHEDULE_CONTROL=1` is the
only switch, no packaged file sets it and a source test pins that
(`tools/tests/test_owned_storage_development_only.py`).

Ledger names: *injected* and *extracted* are the owner's per-species mass terms
(`InjectedKg`, `ExtractedKg` in the status) with their energy terms
(`energy_in`, `energy_out`, the caloric model: c·T plus formation offset); the
native shadow counts what it saw (`NativeMassInKg`, `NativeMassOutKg`,
`NativeHeatJoules`) and the changes become injected/extracted/heat inputs of the
next step. `ReleasedKg` and the reservoir term hold an addition that found no
room; `ConvertedKg` counts conversions gross.

| Path (ONI code) | Mass | Energy | Germs |
| --- | --- | --- | --- |
| Element consumers: pumps into vanilla storage, scrubbers, mask stations, critter and plant consumers (`MassConsumption`) | extracted; the receipt returns the same binary32 mass as ONI's consumed-mass event | `energy_out`; the item gets the receipt temperature (the cell's) | proportional share leaves; the receipt carries the most numerous identity and its count into ONI's item disease |
| Element emitters, geysers, plants (`MassEmission`) | injected, also per source (`EmitterSources`) | `energy_in` at the emitted temperature | the message's one identity |
| Duplicant and critter breathing (`ConsumeMass`; exhaled gas lands through `ModifyMass`) | extracted at the breath; injected when the exhaled parcel lands (in flight it is ONI's, as particles) | both ends as above | as consumers and emitters |
| Pumps feeding mixed pipes (`ColonyPipePorts`) | extracted, then the pipe's `ToStorage`/`FromStorage` accounts; `StorageBoundary` books pipe side minus what ONI's storage shows | `StorageBoundary` joules | `StorageBoundary` germ identities |
| Canister filler and emptier on a mixed pipe | `ToStorage` / `FromStorage`, `StorageBoundary` | `StorageBoundary` | `StorageBoundary` |
| Gas canister emptier into the world (`BottleEmptier.Emit`, `ModifyCell`) | injected | `energy_in` at the stored temperature | the stored item's disease |
| Liquid emptier, converter liquid outputs (`FallingWater`, `BubbleManager`) | injected when the particle or bubble lands; in flight it is ONI's | as above | the particle's disease |
| Mopping (`Moppable`, `ConsumeMass` radius 1, the shown liquid) | extracted; the receipt makes the chunk | `energy_out`; chunk at the cell's temperature | the chunk's disease from the receipt |
| Bottle filled at the pitcher pump (`WorkSession`, `ConsumeMass` radius 2) | extracted per liquid | as mopping | as mopping |
| Recipes and converters with world outputs (electrolyzer, water sieve, refineries, generators) | injected; stored inputs and outputs are ONI's; a blocked output reserves (`ColonyMachines`) | `energy_in`; the machine's own imbalance in `BalanceLedgers` | the output's disease |
| Demolition (`Storage.DropAll`): gas `Dumpable.Dump`; liquid a chunk | gas injected; the chunk stays ONI's until mopped, released or emptied | gas `energy_in` | gas: the item's disease; chunk: ONI's |
| Liquid chunk released (`SubstanceChunk.OnRelease`) | injected, item destroyed | `energy_in` | the chunk's disease |
| Debris melting (`DoOreMeltTransition`, `DoMelt`) and sublimating (`Sublimates.Emit`) | injected, item destroyed or reduced | `energy_in` at the item's temperature | the item's disease |
| Native tiles melting; items freezing or melting under native heat | shadow: `NativeMassInKg`/`NativeMassOutKg`, then injected/extracted | `NativeHeatJoules` for exchange without mass change | native cell's germ, booked as germ edits |
| Natural tiles sublimating, polluted water off-gassing ([natural sublimation](#natural-sublimation)) | the product injected at the receiving cell (a used-up tile's own cell opens with it); the liquid's take extracted; both in the shadow's `NativeMassInKg`/`NativeMassOutKg` | `energy_in` at the tile's or liquid's temperature | the germs the tile gave up; the liquid's most numerous germ, in proportion |
| Frozen liquid (owner freezes a liquid that fills less than half its cell beside gas) | extracted; the solid joins its cell's [byproduct batch](#byproduct-batches) and the game spawns the batch as debris | `energy_out`; the debris at the batch's mass-weighted temperature | the debris carries the batch's most numerous identity, its parts' counts summed (fixed 2026-11-04; the freeze lost them before) |
| Conversion byproduct (salt from boiling brine) | extracted gross (`ConvertedKg`); the product is injected back; the solid joins its cell's [byproduct batch](#byproduct-batches) and becomes debris | `energy_out` of the converted mass, `energy_in` of the product | the product keeps the germs; the solid carries none |
| Addition with no open cell within two (callback −1) | held in the reservoir (`ReservoirKg`), released later (`ReleasedKg`) | held at its temperature | not kept (open) |

Known limits, all inside ONI's own model: an ONI item holds one disease, so
the other germ identities of a multi-germ parcel and fractions of a germ do not
reach it; a consumer receipt whose target ONI has destroyed before delivery
(a cancelled mop, a dead critter) lands nowhere, as the native simulation also
dropped it; the pitcher pump's stored placeholder chunks are ONI's bookkeeping,
not mass. Mopping reaches a liquid the owner shows to ONI, which since 1.13.0 is any
liquid above a trace ([the shown phase](#the-shown-phase)); until then a puddle under air
was hidden and the mop tool found none there. Addition into
a reservoir loses its germs (see the last row above). The `storage-ledger` scenario drives the mop, pitcher-pump bottle,
demolition, chunk-release and gas-emptier paths and compares the owner's side with
ONI's.

## Sensors

The [Share Sensors](starting-air.md) compare one gas's mole fraction or
one liquid's mass fraction against a percentage. Each counts only its own
phase. Outside the owned asteroid a single element counts as all or none.
Both use the game's logic filter picker, a keyed threshold label and one
logic output. Copy Settings transfers the element, direction and percentage.
The saved gas component also serves the Liquid Share Sensor.
An element sensor (`LogicElementSensor`) on the owned asteroid is true when its
element is present above the trace threshold, 0.1% of the mass of its phase in
the cell (`ColonySensors.cs`, a transpiler on its sampler). Pipe element sensors
read the pipe's packets, which carry one element each as in vanilla. Pressure
sensors read the owner's pressure through `Grid.Pressure`. A germ sensor
(`LogicDiseaseSensor`) counts every disease identity of an owned cell, not only
the one the grid shows.

## Phase change

The production kernel has no phase change, so after each step the owner relaxes
every cell holding a liquid/vapour pair toward saturation at fixed internal
energy and volume (`MacClosedWorld::with_phase_relaxation`, the reference path's
`advance_mac_phase_change`): liquid evaporates while its vapour's partial
pressure is below saturation and vapour condenses while above; a gas-free
liquid boils only beyond 5 K of superheat at its own pressure. Pairs come from
the game's transitions (a liquid whose boiling target condenses back to it) and
boil by pressure from the game's boiling point ([catalogue](material-catalogue.md)).
Mass moving within a pair is booked per species in a conversion ledger; U is
unchanged. A cell moves 1 − exp(−dt / 1 s) of the way to equilibrium per step,
so a superheated pool boils over seconds instead of flashing (Terra's small
liquid carbon dioxide pools under thin gas otherwise collapse the step to 2 ms).

The game kernel (game profile7 for new colonies, profile6 for earlier ones) runs the same relaxation inside
each tick. Its saved rule is boil-only by default
([boil-only rule](../native/MAC_PHASE_CHANGE.md#boil-only-rule)): saturation is
compared with the cell's total gas pressure, so liquids vaporise only by boiling,
vapour below its boiling point condenses as in ONI and the air holds no humidity.
The player's **Evaporation below boiling** setting restores the equilibrium rule
for a new colony.

## Liquids

Liquids of one [miscibility group](material-catalogue.md#miscibility) mix in
one phase; other liquids keep separate phases. After phase change the owner lets
them [settle](../native/MAC_TRANSPORT.md#liquid-settling): oil on water rises
and water sinks, with a 2 s time constant (`SettledKg` counts what moved).

## Conversions

A fluid past one of its game transitions whose target is another fluid outside
its own pair (polluted water boiling to steam, salt water to steam plus salt,
crude oil cracking to petroleum) converts at the cell's temperature, the same
share per step. The source leaves and the product enters as booked transfers,
so the energy difference is booked with them (the game's own transitions keep
the temperature too). A solid byproduct (salt) leaves the owner, gathers in
its cell's [byproduct batch](#byproduct-batches) and the game spawns it as
debris. A conversion too small to change the cell's masses waits.

A liquid below its freezing point freezes natively when it fills at least half
its cell or has no gas beside it (the cell closes, see [native bodies](#native-bodies)
and [the shown phase](#the-shown-phase)). A smaller liquid beside gas (a puddle, a
film, a minority liquid) must not take its cell with it, so it
freezes here: the same share per step leaves the owner and the game spawns it
as debris of its solid at the cell's temperature, through the same batches.

### Byproduct batches

User decision 2026-11-05: the tiny phase-change debris ONI would spawn one item
at a time is combined. In a colony most byproducts are a trickle, not single
events: liquid traces carried with the air into below-freezing cells freeze
there every step. The base full colony (`full-colony-base-v1`, cycle 4) made
about 20 byproducts every 0.2 s tick from 65 cells of cold air (91% ice, 9%
polluted ice, a little dirt from boiling polluted water), 71% of them under
1 mg, each its own receipt and spawn; ONI's spawning took about 3 ms of every
tick ([measurements](performance-acceptance.md#batched-byproduct-debris-2026-11-05)).

The owner now gathers the solid byproducts of each cell and element after it
has booked their extraction (`native/src/oni_byproduct_batches.hpp`) and
releases a batch as one receipt, so one spawn, once it weighs 1 g or has waited
10 s of owner time; a heavier byproduct leaves at once together with what its
cell held. The receipt carries the batch's compensated mass sum, its
mass-weighted temperature (what ONI's own merge of two items of one element
gives) and its most numerous germ identity with the counts of all its parts
summed, so fractions of germs add up instead of being dropped item by item.
Batches leave in cell and element order. A cell that closes (a tile built, a
native freeze) releases its batches first, so its debris still arrives before
the solid.

Batches are delivery state only. The owner's world, ledgers and checkpoint
never contain them: what has frozen has left the owner as before, and solver
arithmetic and checkpoint bytes are unchanged. The [save barrier](#saves)
releases every pending batch into the settled frame's receipts once no positive
frame can still reach the owner, before it publishes
(`ma_oni_colony_release_byproducts`), so a save holds their debris and no batch
(`ByproductBatchesAtSave` in its report); a save or capture that still finds
one refuses. A new or restored session starts with none, and quitting drops them
with the session's unacknowledged receipts. `ma_oni_colony_copy_byproduct_batches`
lists the pending batches as receipts with sequence 0 and the frame of their
latest part, for censuses (the `building-melt` custody count includes them).
`MA_COLONY_BYPRODUCT_BATCH_KG` and `MA_COLONY_BYPRODUCT_BATCH_S` override 1 g
and 10 s for measurements; 0 kg releases every byproduct at once, as before.

Alternatives measured on the same receipt stream: merging each receipt into a
same-element item already in its cell is ONI's own `SpawnResource` path and
still costs about 41 µs a receipt (half the receipts already took it) against
250 µs for a new item, and most trickle cells are in mid-air, where the item
falls away. Leaving the trace liquid in the cell until it is heavy enough
would keep supercooled liquid visible to readers and change the solver's
trajectory. Both were rejected.

## Terrain

Digging (ONI's `Dig`) opens the cell as exact vacuum and refills it from its gas
neighbours: with m such neighbours each gives 1/(m+1) of its gas, so the cell
starts at their pressure. Building a tile (an element replacement with a solid)
leaves the cell to ONI at once (the shadow no longer writes it and native
physics is no longer suppressed there, so the native solid stays as placed);
at its next step the owner displaces the cell's contents equally into its open
neighbours and closes it. A solid gone again before that step (unstable sand
falling at once) cancels the close; the fluid ONI puts back there is its copy of
the owner's, so nothing is injected. A solid placed after its close was queued
and melted within the same native update leaves fluid in a cell the owner then
closes: the shadow reopens such a cell once and takes ONI's fluid (a queued
open marks the wall as opening, so nothing opens or is taken twice);
the normal momentum on its faces becomes heat of the neighbour that carried it.
Native solid transition/postprocess observations also identify a solid that
swaps into owned fluid and melts during the same native update. The displaced
scalar projection is a copy, never an external source or sink: the real mixture
stays with the owner, whose terrain and flow operators move it. Only the solid's
melt is admitted; heat and germ changes following the displaced copy are booked
to its real inventory. Ambiguous endpoint matches produce a visible owner fault.
A cell inside a block closing at once sends its contents to the nearest
open cell through the block (within 16); only a sealed cell's contents go to
the reservoir, as do those of a closing cell whose displacement the reference
EOS refuses (the cell is solid in ONI already; the contents seep back from the
reservoir rather than the close waiting every frame). Replacing a cell with a fluid element (ONI's `ReplaceElement`)
replaces it: the owner removes the cell's fluid, booked as extracted, then
books the placed fluid; replace-and-displace adds the placed fluid instead. Moved material keeps its
U+K+G: each receiving cell gets it at the temperature whose internal energy
matches, after the potential at its height.

The owner ends each frame holding a cell exactly when ONI holds it open, even
when the frame both opened and closed it. ONI applies a frame's messages in its
own order, not the order sent: a dig sent after a replacement with a solid is
applied before it (the `terrain-order` scenario: built over and dug, the cell
ends solid; built over and deconstructed, open). An activity owner's frame
lists the game's edits (every dig of a batched message), then what the native
frame observed in order: the shadow's closes; each cell the game both opened
and closed whose last such edit ONI does not hold, as ONI holds it after its
messages; then the capture's opens, closes and undone closes (a native freeze
closes its cell whatever came before). Each cell's last open or close decides
it, so a solid ONI placed in an owned cell and that fell on in the same update
leaves the cell owned. Serial pacing takes edits whose messages ONI may not
have applied yet, so there the first edit that changes a cell decides it, and
the shadow (a solid in an owned cell) or custody (below) corrects it at the next
frame. Until 2026-11-07 the first edit decided for every owner, which turned a
cell closed and opened in one frame while ONI ended open into a wall ONI holds
as vacuum: native physics is suppressed beside owned cells, so the hole never
filled (the Windows playtest's vacuum cells in breathable rooms;
`ma_oni_colony_tests --terrain-order-only` reproduces it). An activity owner's
ownership marks are set only by the native frame that hands the edits, and
after the step each edited cell has exactly the owner's state.

Custody is the net for any other way to leave such a hole: a wall ONI holds as
vacuum since before the frame's shadow, beside an owned cell, with no open
pending, is opened by the next capture, adopting nothing (no mass or energy
changes; native stderr reports each, the first 64 per session).

Since the 2026-11-08 Windows playtest follow-up, the game supplies actual
registered-world membership after both start and restore, before the first
native shadow, and refreshes it as rocket worlds change. Membership comes
from the registered layout and `Grid.WorldIdx`, independently of the saved
owner's wall mask. This lets an inherited closed-owner/native-vacuum room
cell remain eligible for repair. Inferring every such cell at the first
shadow to be outside every world previously left old saved holes unrepaired.
Actual cluster gaps and retired rocket slots remain excluded; retirement
quarantine remains authoritative. Base-game import uses the same membership
rule, including empty margins. The additive `world_mask_version = 1` API
validates the complete batch before changing anything and rejects abandonment
of an open owner cell outside retirement. It changes no solver arithmetic or
checkpoint layout; membership is reconstructed session metadata. Standalone
callers without game-world metadata retain conservative first-shadow
inference. See [the playtest follow-up](windows-playtest-video-fixes.md).

### Cells outside every world

A wall outside every registered world is ONI's. Since 0.1.9 the capture never
takes fluid that ONI holds in such a wall (`world_mask_version = 2`). ONI
itself puts gas there: a meteor is destroyed only a tenth of the grid beyond
its edge and emits its exhaust at `Grid.PosToCell` of its position until then,
so one that leaves the grid's left edge writes into the last columns of the
row below (the cell index wraps), which in a Spaced Out! cluster belong to no
asteroid. Earlier builds treated that gas like a native solid that had melted
in a closed cell: the owner opened the cell and took the gas. Nothing a player
sees changed, but the next load refused the colony ("World membership cannot
abandon an open owner cell"). The published 0.1.8 did this to the save of the
[playtest of 2026-11-19](playtest-2026-11-19.md): 360 cells with 1,090 kg of
oxygen along one meteor's path, in columns 601 to 635 of a 636-column grid.

A colony saved in that state loads again. The restore reproduces the saved
image first; the membership mask marks each open owner cell outside every
world with 2 instead of refusing it, and the adapter then queues the ordinary
clear and close for those cells. Their gas leaves the owner booked as
extracted, the cells close, and ONI holds them as it does without the mod.
`Player.log` says how many cells and kilograms were released. The refusal
itself now names the number of cells and where they are.

A rocket interior under construction is the one place where the owner must
take fluid from cells that were outside every world a moment earlier. The game
gives the interior's cells their world identity before it places the template,
so the adapter adds them to the membership at that point (without touching the
space-exposure map), and registers the world when the template is complete, as
before.

`ma_oni_colony_tests --terrain-order-only` covers the three rules ("outside
every world"): it fails on the capture of 0.1.8.

## Airflow tiles

ONI marks an airflow tile's cell liquid-impermeable (`SetCellProperties`); the
owner keeps that mark per cell (saved with the colony). New game-kernel owners
record boundary law12. Faces touching liquid close before external edits and
are refreshed before flow. If a moving liquid front would cross a marked
cell's face, the complete trial interval is discarded and repeated from its
original state with that face closed, including a new pressure/work solve.
Condensation inside a marked cell isolates its faces before the next tick's
flow and interface operations. Only accepted flow, conversions and trace
removal are booked; closing momentum is reported as wall impulse. Dry paths
still pass gas.

Under profile 9 the `airflow` scenario's gas check fails because the fill
lifts water from the pool into the air rows left of the tiles (167, 19 and
0.45 kg one frame after the fill) and it never settles, so every marked face
on that side touches liquid and stays closed (the left gas stays 14.4 kg).
Profile 10, the new-colony default since 2026-11-02, keeps that water in the
pool and the check passes; see
[suspended liquid](../native/MAC_GAME_KERNEL.md#suspended-liquid-and-the-layered-vertical-remap).

Wrappers8–11 retain the earlier mask computed once before external edits,
including its moving-front limitation. Both laws expel direct-source liquid
and condensate from marked cells into an open neighbour holding the most
liquid. Mesh tiles pass both phases. The core checkpoint stores game-kernel
face masks; the owner wrapper records which boundary law rebuilds them.

## Pacing

The owner's step runs on its own thread.

### Overlapped pacing

Every activity owner (game profiles 9-12, so every new colony) uses
overlapped pacing (user decision 2026-11-05) unless the development
exact-storage heat control is active:

- **The game posts its next 200 ms tick while the owner still computes the
  previous one.** It holds the tick only until the owner has been *handed*
  the frame it posted last (`ma_oni_colony_awaiting_handoff`). A positive
  native frame still waits, on ONI's native worker, for the owner frame before
  it, writes that frame's cells into ONI's arrays (the shadow) before
  `UpdateData`, and only then hands its own frame to the owner. The owner's
  frames, the inputs each one claims and its checkpoint bytes are therefore
  those of serial pacing. While the posted frame awaits its handoff,
  `Game.SimEveryTick` runs the 1/60 s sub ticks up to the next tick and holds
  there; it also holds a Unity frame too short for a sub tick, whose zero-time
  native frame would make the next `PrepareGameData` wait for the owner
  (`ColonyPacingGate`). The game thread never waits for the owner, and its own
  work (publication, pipes, ONI's sim) runs beside the owner frame instead of
  between owner frames. The tick interval becomes the owner frame plus the
  part of the native frame before the handoff (about 18 ms on the base full
  colony: messages, shadow, `UpdateData`, capture), not owner frame plus
  native frame plus the game thread's work.
- **What the game's readers see: one frame later, at a fixed lag.** At the
  tick that posts native frame T, every game-thread reader sees owner frame
  T-2: exactly the owner state native frame T-1 started from, the cells its
  shadow wrote into ONI's arrays. It is never owner frame T-1, even when that
  frame has already completed, and the same frame is shown at every
  publication until the next positive tick, whatever the owner's timing.
  Serial pacing showed T-1, so readers see owner state 0.2 s of game time
  later. The readers are: the overlay into ONI's cell arrays (`Grid` element,
  mass, temperature and germs, from the cell views), the presentation readings
  (hover, overlays, mixture rendering, breathing status), compositions, germ
  passives (sensors, world germs), activity samples and the status that comes
  with the views (`ColonyOwner.Status`). `ma_oni_colony_status`, current-frame
  samples and checkpoints stay the owner's latest frame (barriers,
  diagnostics), and `ma_oni_colony_copy_pending_receipts` is a census of every
  unacknowledged receipt, never a delivery. The
  receipts arrive with the same frame: consumer and emitter callbacks,
  byproducts and pipe outcomes of owner frame T-2 are delivered at tick T and
  those of later frames are not (`copy_receipts` stops at the first receipt of
  a later frame). All of them read one immutable publication, so no two
  readers ever disagree about a cell.
- **How.** When native hands an activity frame to the solver it records the
  publication that frame starts from, by activity sequence. Each publication
  first calls `ma_oni_colony_show_frame` with the sequence of the positive
  frame the game posted before the current one (`ColonyPostedFrames.Shown`);
  native then serves every game-thread read from that publication. Readers
  only move forward (publication serial numbers).
- **Inputs.** An activity owner claims each frame's inputs when the game posts
  it, so every game input reaches the same owner frame as under serial pacing.
  The game decides them against state one frame older: a consumer may ask for
  more than a cell then holds, and gets what is there (the owner already
  clamps extraction; the receipt says what it got).
- **Message routing.** Which side takes a cell's message (the owner or
  ONI's native cell) must not lag: an edit made now applies two frames after
  the readers' frame. Element replacements and digs no longer consult
  ownership at all; they queue the owner's open, clear or close, which the
  owner resolves against the cell when the edit applies (closing a wall,
  opening an owned cell or clearing a wall changes nothing; a cell opened and
  closed in one frame ends as ONI holds it, [terrain](#terrain)). Additive mass,
  heat and germ edits are routed by the readers' ownership plus every
  ownership change known since: the opens and closes the adapter queued for
  later frames, and those the native frame of the readers' next frame
  captured (solids landing, tiles melting, freezes; `ma_oni_colony_handoff_terrain`)
  (`ColonyRouting`). That is at least as fresh as serial pacing's routing.
  Readers (sensors, machines, the pitcher pump, world germs) use the
  readers' ownership only.
- **Scenarios.** The validation arenas place their fluid one tick after
  their replacements instead of two, so the fill is in the readers' frame by
  scenario frame 4 in both modes, and the building-melt baseline allows the
  owner its two-frame lead; no check or bound changed.
- **Saves.** Inside a save barrier (and the lifecycle barriers that flush
  inputs) the readers follow the latest frame (`ColonySaveBarrier.FollowOwner`),
  so the barrier settles the frame in flight, including a posted frame still
  waiting for its predecessor, and delivers every receipt as before. When the
  barrier ends the readers are pinned at the frame it settled and hold it
  until the frames handed after it catch up (two ticks); they never move back.
  A load of that save starts its readers at the same restored frame and shows
  the same frames, with the same receipts, at the same ticks as the
  uninterrupted game (native `overlapped_pacing_control`).
- **Faults** show at once (the readers then read the faulted publication) and
  never hold the tick.

The game floor arenas, the diagnostic kernels and an owner with exact storage
heat keep serial pacing: the game holds its tick while the owner is busy
(`ma_oni_colony_busy`) and readers see the latest completed frame.

### Serial pacing and the clock

While a step runs under serial pacing,
`Game.SimEveryTick` still runs the 1/60 s sub ticks up
to the next 200 ms tick and holds there. The game clock (`Time.timeScale`)
runs at the player's speed or 95% of the owner's measured rate (game seconds
per second of solving, smoothed), whichever is slower, so play runs in slow
motion rather than stop-go. Pause, the camera and menus use unscaled time and
stay responsive during those pacing holds. When the measured game speed stays
more than 10% below the chosen speed for three measured seconds in a row, the
**Atmospheres** button beside Vitals shows the actual speed in orange
(`Speed 0.62×`) and its tooltip says why (the fluid simulation, when pacing
lowered the clock; otherwise the game's frames); it reads **Atmospheres**
again after a second at 95% or more, or a pause (`ColonyPacing.SlowedDown`,
`StatusPanelMenuButton.cs`). A single long frame, such as a save, is one
measurement and does not trigger it. A native-frame fence also waits for
the preceding owner step before a positive frame applies its messages,
contacts and shadow; it covers frames posted before managed pacing sees the
busy flag, and under overlapped pacing it is how every positive frame meets
its predecessor. It preserves the physical frame order without advancing an
extra step. ONI also posts a zero-time native frame every Unity frame; with activity
tiers the owner has already claimed its frame's inputs at submission, so those
frames no longer wait for the running step (without tiers, or with exact
storage, they still do). Waiting there had blocked the game thread's next
`PrepareGameData` for the whole owner step: input froze, the blocked wall time
did not become game time (frame time is capped), and the game clock only
moved on to the next 200 ms tick afterwards, so slow frames took about twice
the owner time. The solver uses
predictive step control ([MAC_SOLVER.md](../native/MAC_SOLVER.md)).

Bounded pacing credit retains offered time that the original 0.2 s argument
cap or the busy fence could not admit, up to 2 s. Later eligible updates can
repay at most `1f/30f` extra while still respecting the original argument cap,
busy allowance and epsilon. Pause, speed/session changes, saves, readiness
guards and exceptions clear credit as appropriate; a later patch's veto or
intentional truncation is not replayed. This is execution pacing state, not
checkpoint state. `MA_COLONY_PACING_CREDIT=0` restores the original behavior.
Detailed accounting is opt-in with `MA_COLONY_PACING_CREDIT_LOG=1`; faults
always report. The older loss-only observer requires credit disabled because
it cannot attribute repayments correctly.

Idle Unity frames can also drain an already observed byproduct prefix under
a separate 2 ms budget. A successful publication's session/frame/sequence
fence prevents future, callback, job or precise/moving outcomes from crossing
this path. Shared delivery leases and lifecycle/save guards protect custody.
A batch stopped by a fault or lease reset still acknowledges exactly the
debris it spawned while that native session holds it, so a surviving session
never spawns it twice (an ordinary publication settles its processed prefix
the same way; a latched managed fault never delivers again).
`MA_COLONY_BYPRODUCT_PUMP=0` disables it. The original normal-publication
budget and full settlement remain in place. This changes receipt scheduling
relative to Unity; it does not establish identical live-world trajectories.

The output arrays for cell views and composition readings are blittable and
stay pinned only during their synchronous native copy. This avoids Mono's
per-element array marshalling. An in-game control compared 61 view outputs
and 60 reading/constituent outputs byte for byte with the old binding, with
no changed-frame skips. Median view-copy time in the diagnostic runs fell
from 5.479 to 0.617 ms; the other publication work remains.

The matched fast Terra60 pair below uses one immutable native/managed package
(`c625615` native code) and saved profile 18; only the copy-binding benchmark
selector differs. Publication logs, stage logs and the byte control are off.
Both runs complete 60 frames (60 owner samples, 59 observed intervals), with
zero faults or skipped relaxations. Regional flow prohibits reference
fallback in code; the status does not expose a separate fallback counter.

| Output binding | Owner mean / p95 / max ms | Observed mean / p95 / max ms | Maximum relative mass / energy error | Trace sink kg / J |
| --- | ---: | ---: | --- | --- |
| Previous array marshaller | 160.7 / 228.5 / 302.1 | 252.6 / 358.7 / 2832.8 | 2.35e-16 / 4.68e-17 | 5.563e-8 / 0.019187 |
| Pinned arrays | 164.9 / 208.0 / 311.5 | 248.5 / 351.8 / 2845.9 | 2.36e-16 / 4.72e-17 | 5.365e-8 / 0.018930 |

The mean observed improvement is small in this single pair; owner times and
flow rejection counts vary between colonies. For profiling only, frames
10–60 give owner/observed means 159.7/205.2 versus 163.1/202.9 ms, reducing
the approximate gap from 45.5 to 39.9 ms. Full-run means above retain the
initial UI hand-off. The gap still includes native end-of-frame projection,
managed publication, pacing and Unity scheduling. This is an exact copy
optimization; it changes no physics, saved profile or checkpoint bytes, and
does not establish the 2× target or the accuracy floor.

A separate profile-18 diagnostic splits the remaining work. Per owner-frame
interval, pacing update/tick checks take 0.179/0.022 ms and presentation copying
0.447 ms. Native end-of-frame projection averages 8.97 ms (six sampled frames).
Per publication, views/snapshot/overlay/receipts average
0.603/0.860/0.940/0.967 ms over 336 steady calls. Some publication work overlaps
the solver; these costs must not be added directly to the observed spacing.
The clock calculation itself offers little scope for a large speed gain.

The canonical exact-v3 kernel3 bundle has a separate WHOLE-lock GPU99 Terra60
diagnostic at fast speed. All 60 owner samples and 59 intervals are retained;
owner mean/p95/max is 203.095/236.185/260.667 ms, observed spacing
250.900/341.254/766.029 ms. Maximum mass/energy errors are
3.749e-16/6.717e-16, trace sink 1.193e-7 kg / 0.127787 J, with no fault,
rejection or skipped relaxation and verified cleanup. Fallback count is not
exposed. Instrumentation is enabled, so this is not a speed acceptance run.

The 50 observed intervals after frame 10 have an aligned observed-minus-owner
gap of 39.627 ms (p95 106.704, max 167.661). Logs contain 841 publications
across startup/measurement/shutdown; frames 10–59 contain 419, or 8.38 per
owner frame. Their costs are:

| Publication work | Mean ms per publication | Summed ms per owner frame |
| --- | ---: | ---: |
| Native fluid-view copy/status | 0.0589 | 0.493 |
| Managed snapshot capture | 1.0722 | 8.985 |
| Overlay | 0.9395 | 7.873 |
| Receipt handling | 1.0173 | 8.525 |
| Actor publication | 0.00223 | 0.0187 |
| Retirement | 0.01230 | 0.103 |
| Presentation hand-off | 0.08015 | 0.672 |

Native end projection averages 2.183 ms over six sampled frames. Presentation
copying averages 0.621 ms per completed frame; pacing update/tick CPU costs
are 0.181/0.0198 ms. The next submission precedes observation of the previous
completion in 29 of 50 steady cases. These costs overlap; neither the table
sum nor the submission logs alone identify removable critical-path time.
Receipt sub-laps now distinguish copy, dispatch, byproduct creation, event
append, native acknowledgement and managed settlement under the existing
publication flag. They preserve all original callbacks and ordering and are
disabled with that flag in final timing runs.

The user subsequently confirmed a concurrent vLLM GPU workload. A current
observation shows 29,208 MiB held by vLLM on the 32,607 MiB RTX 5090, at 98%
GPU utilization. CPU locks do not isolate that workload; the runs above have
no recorded historical GPU-load trace and remain potentially contended
diagnostics. The successful runs show the NVIDIA renderer and no observed
GPU out-of-memory error. A quiet GPU window is needed for final game-speed
acceptance. This does not explain the separately recorded invalid cluster
argument or absent GPU-display setting, which failed launch configuration.

Fluid-view copies reuse the immutable native publication when its session and
completed frame have not changed. Status still refreshes, including live native
heat/mass exchanges; snapshots, overlays, receipts, actors and presentation run
on every publication. New buffers and restored sessions force a full copy. An
optional older native library retains the complete-copy path. A profile-18
Terra60 control compared 455 publications byte for byte with complete copies:
61 copies and 394 cache hits, with no changed-frame comparisons or mismatches.
There were no faults or skipped relaxations; maximum relative mass/energy errors
were 4.30e-16 / 4.88e-17, and the trace sink held 5.380e-8 kg / 0.019311 J.
This LOW-lock diagnostic establishes copy equivalence, not a frame-time gain.
Native controls also cover unchanged-buffer guards, live exchanges, new frames,
restored sessions and byte-exact checkpoint continuation. No physical arithmetic,
saved profile or checkpoint bytes change.

A diagnostic WHOLE-lock fast Terra60 pair uses the same immutable
native/managed bundle and profile 18, changing only
`MA_COLONY_UNCACHED_VIEWS`. Each run completes 60 frames, with all 60 owner
samples and 59 observed intervals. The observed maxima include startup.
Native stage logging was unintentionally enabled: the old implementation
treated `MA_COLONY_STAGE_LOG=0` as present and therefore active. These numbers
are retained as diagnostics, not instrument-free performance acceptance.

| Fluid views | Owner mean / p95 / max ms | Observed mean / p95 / max ms | Maximum relative mass / energy error | Trace sink kg / J |
| --- | ---: | ---: | --- | --- |
| Complete copy every publication | 173.76 / 303.13 / 346.83 | 261.61 / 372.06 / 2954.43 | 2.42e-16 / 2.78e-17 | 5.264e-8 / 0.018796 |
| Reuse unchanged publication | 173.16 / 321.91 / 426.67 | 266.34 / 448.78 / 3030.38 | 2.36e-16 / 5.17e-17 | 5.414e-8 / 0.019185 |

Both runs have zero faults or skipped relaxations. A separate fallback counter
is unavailable; regional flow prohibits reference fallback. The cached run
makes 61 copies and reuses 694 publications, versus 700 complete copies in the
uncached run. Frames 10–60 give owner/observed means 174.08/211.90 versus
172.44/217.92 ms. This single pair establishes no whole-game speed improvement;
it does not meet the 2× target. Native timing and trajectory vary with the
game's live input history even though the copy operation is exact.

The fixed owner rectangle now also supplies a cached public-cell map, rebuilt
on creation and restore and retired on session reset. This removes repeated
integer division/remainder from publication and initial import. It retains
fresh native snapshots, all terrain and `Grid.Element` checks, identical event
order, receipts, actors and presentation. No solver arithmetic, saved setting
or checkpoint bytes change. `MA_COLONY_UNCACHED_CELL_MAP=1` selects the original
calculation for comparison; `MA_COLONY_CELL_MAP_CONTROL=1` compares every index
and is disabled for timings. Offset/same-count shape/edge/invalid-geometry
controls pass as part of 217 snapshot tests. A real flags5/core20 control checks
55,345,152 indices with no mismatch over40frames, no gaps or faults, closed
ledgers and verified cleanup.

A subsequent WHOLE-lock Terra60 pair uses one immutable package and seed 147147,
changing only that cache bypass. Native instrumentation and index comparisons
are off; managed publication laps are deliberately on. Each run has60owner
samples/59intervals with no gaps, faults, retries or skipped relaxation;
fallback count remains unavailable. Package hashes match before and after.

| Public-cell map | Owner mean / p95 / max ms | Observed mean / p95 / max ms | Mass / energy error | Trace sink kg / J |
| --- | ---: | ---: | --- | --- |
| Original calculation | 204.891 / 226.328 / 262.522 | 250.482 / 361.558 / 765.871 | 6.940e-16 / 7.551e-16 | 1.22055e-7 / 0.1270655 |
| Cached geometry | 198.195 / 219.398 / 248.868 | 244.009 / 300.531 / 786.563 | 3.750e-16 / 7.183e-16 | 1.19237e-7 / 0.1278435 |

In frames 10–59 overlay cost per publication is 0.941660→0.845575ms (10.20%
lower in this pair). Publication counts differ432→379, while snapshot cost
per publication stays 1.04175→1.05300ms and receipts cost 8.585→8.523ms per owner.
One baseline view-copy lap stalls153ms; its cause is not yet attributed.
A separate mapping-only .NET10 six-pair AB/BA control gives 0.262992→0.129417ms
for 98,304cells with identical destinations. The live pair is potentially GPU
contended by vLLM and includes managed instrumentation; its whole-frame means
are diagnostic observations, not an isolated gain or 2× acceptance.

For the unexplained long view-copy laps,
`MA_COLONY_VIEW_TIMING_LOG=1` separately records backend mutex wait and native
copy/status work, with the call/session/frame and copy outcome. It preserves
the post-call floating-point environment and errno. Existing managed
publication laps annotate increases in the process collection count between
stage boundaries; that is a correlation, not a measured GC duration. Native
printing is outside the native elapsed interval but inside the caller's lap.
Both diagnostic flags must be off in final timing runs. Release and backend
controls pass with timing off/on; active-game stall attribution is pending.

The legacy 48-byte receipt output also stays pinned during its synchronous
native copy, avoiding per-element marshalling of the 4096-entry destination.
Receipt selection, ordering, callbacks, precise sidecars and acknowledgement
remain unchanged. An optional control compares the returned prefix with the
previous binding before acknowledgement; newly appended outcomes may increase
the second count without invalidating the first prefix. In a 139-frame
profile-18 evaporation, freeze/melt and door run, 128 nonempty comparisons
covered 4277 receipt entries, plus 64 empty-queue comparisons, with no growth
or byte mismatches. All ten gameplay checks passed, with no faults or skipped
relaxations, maximum mass/energy errors 4.28e-16 / 4.69e-17 and trace sink
1.166e-7 kg / 0.038514 J. This LOW-lock control establishes equivalence;
frame-time measurements use the same package with the control disabled.

The matching WHOLE-lock fast Terra60 pair below changes only
`MA_COLONY_MARSHALLED_RECEIPTS`; view caching is enabled in both. Managed byte
controls and publication logging are disabled, but the same stage-flag mistake
above enabled native diagnostics. These are diagnostic results. Each run
completes 60 frames with all 60 owner
samples and 59 observed intervals. Observed maxima retain startup.

| Receipt binding | Owner mean / p95 / max ms | Observed mean / p95 / max ms | Maximum relative mass / energy error | Trace sink kg / J |
| --- | ---: | ---: | --- | --- |
| Previous array marshaller | 173.09 / 213.08 / 353.96 | 301.70 / 365.46 / 5096.28 | 2.10e-16 / 4.67e-17 | 5.542e-8 / 0.018870 |
| Pinned array | 190.36 / 348.12 / 528.30 | 322.39 / 488.10 / 5218.97 | 3.50e-16 / 4.64e-17 | 5.587e-8 / 0.019620 |

Both runs have zero faults or skipped relaxations; a separate fallback counter
is unavailable. Frames 10–60 give owner/observed means 170.97/212.37 versus
192.06/239.03 ms. This pair establishes no whole-game speed improvement. The
physical work histories also differ: 190 versus 276 rejected flow attempts,
802 versus 844 committed transfers and 378 versus 468 publications. Component
timing or replay of identical inputs is needed to isolate the binding's cost.
Both games exited cleanly with no retained game process; neither establishes
the 2× target or an accuracy-floor pass.

A separate F1 diagnostic isolates empty-queue copy calls within the same
publication. Across 64 byte-control pairs, pinned versus marshalled mean times
are **0.00123 / 0.25140 ms**, p95 **0.0010 / 0.3187 ms**, and maxima
**0.0428 / 0.3796 ms**; medians are **0.00050 / 0.23045 ms**. No nonempty
receipts occurred in that floor run. This supports about **0.250 ms per empty
receipt publication** of component savings, not an end-to-end speedup. These
are LOW-lock diagnostics and retain call warm-up; normal timing runs disable
the byte control and all paired timers.

The replacement WHOLE-lock fast Terra60 series uses one immutable package
with the corrected stage switch, saved profile 18, diagnostic environment
variables removed and zero diagnostic log lines/control counts verified in
each run. A→B changes only view caching; B→C changes only receipt marshalling.
Each completes 60 frames with 60 owner samples and 59 observed intervals.

| Path | Owner mean / p95 / max ms | Observed mean / p95 / max ms | Maximum relative mass / energy error | Trace sink kg / J |
| --- | ---: | ---: | --- | --- |
| A: complete views, old receipts | 167.28 / 202.35 / 315.78 | 269.71 / 339.46 / 3857.64 | 2.60e-16 / 4.66e-17 | 5.566e-8 / 0.019158 |
| B: cached views, old receipts | 169.77 / 222.24 / 342.15 | 261.79 / 331.12 / 3074.75 | 2.13e-16 / 4.64e-17 | 5.383e-8 / 0.019236 |
| C: cached views, pinned receipts | 177.03 / 301.48 / 391.32 | 265.18 / 377.37 / 3035.15 | 4.29e-16 / 2.79e-17 | 5.242e-8 / 0.018566 |

All have zero faults or skipped relaxations and verified process cleanup;
fallback count remains unavailable. The maxima include initial UI hand-off.
Frames 10–60 give observed means 205.57 / 207.58 / 219.26 ms, so these single
runs do not establish an end-to-end gain or meet 2×. CPU locks exclude other
agent builds/tests; a separate process inspection found background CPU service
activity, so these are not exclusive-hardware measurements. Component byte
equivalence and receipt call savings remain separate evidence. The child's
catalogue-wide pipe fixture also verifies 127 receipt entries and 64 empty
queues without mismatch; 74 paired calls average 0.00103 / 0.26837 ms pinned
versus marshalled, including actual nonempty mixed-pipe outcomes.

Submission/completion timing uses independent queued frame identities. ONI can
submit the next tick before publishing the previous completion, so pairing a
completion with the latest submission gives invalid latencies. A focused
control covers that ordering, skipped observations and restored frame numbers.
The diagnostic leaves clock targets, tick admission and physical state unchanged.

With the pinned bindings, a fresh optional profile-19 colony also passes the
evaporation/vapour, freeze/melt, space-heater and gas-generator exhaust
scenarios (201 frames, low CPU lock). No faults or skipped relaxation;
maximum mass/energy errors 7.00e-16 / 4.31e-17 and trace sink
1.624e-7 kg / 0.051353 J. This checks those gameplay windows, not the full
accuracy floor; profile 19 remains an opt-in experiment.

### Performance log

Every owned colony writes a compact summary to Player.log (Windows:
`%USERPROFILE%\AppData\LocalLow\Klei\Oxygen Not Included\Player.log`): one
`perf header` line with the OS, CPU and memory, then one `perf frames` line per
150 owner frames (30 s of game time) with the owner step's mean/p95/max, its
mean stage times (edits, heat, transfers, flow, space sink, ledger and
projection), the real time between completed steps, game seconds per real
second, the clock scale, Unity's frame rate and its slowest frame. The status
reports only the newest step's timing, so when a slow Unity frame sees two steps
finish the earlier one goes unsampled; each line covers its fixed 150 frame
numbers and ends with `samples`, how many of them it timed.
`MA_PERFORMANCE_LOG=0` turns it off.

Each line then ends with `native_ms`: for each phase, mean and maximum
milliseconds per call and the number of calls since the previous line
(`ma_oni_native_timing`, always on; a few clock reads per native frame).
ONI's native frame on its worker: `process` (the whole message pass),
`next_wait` (a positive frame waiting for the owner frame before it),
`write_shadow`, `update_data`, `capture_shadow`, `advance`, `copy_to_game`,
`end_frame`. The tick chain: `post_to_handoff` (the game posting an activity
frame to its native frame handing it to the solver; under overlapped pacing
the game holds its next tick for this), `owner_wake` (that hand-off to the
solver thread taking the frame) and `owner_frame` (the solver thread's whole
frame, including projection and publication, which `owner_ms` excludes). On
Windows the native `MA_COLONY_NATIVE_WAIT_LOG` report goes to a stderr no log
keeps, so these fields are how a slow tick chain on a player's PC is located.
On the Linux harness a new Spaced Out! colony at speed 3 shows
`post_to_handoff` about 13 ms (35 ms at most), `update_data` 8 ms and
`owner_frame` 27 ms, with a 67 ms tick interval.

### Main-thread smoothness

The game's frame rate, camera and menus must not depend on the solver: the game
clock may slow when the solver is behind, but a Unity frame may not wait for it
or for work the solver causes. Findings from the first Windows playtest (a
stuttering camera at 0.85x) and the fixes:

- **Garbage collection was the stutter.** ONI's player uses Unity's
  non-generational, non-incremental collector: every collection stops the game
  and marks the whole heap (about 1 GB, 150-350 ms), and one runs after roughly
  50-100 MB of allocation. The presentation worker built a reading, a
  presentation and several lists and strings for every open owned cell after
  every owner frame (30 MB per frame, 150-300 MB per second at speed 2), so a
  collection stopped the game about once a second. Now a completed frame is
  copied into a pooled array (no per-cell objects) and `ColonyLazyReadings` /
  `ColonyLazyPresentations` build a cell's reading and presentation, with the
  same code and values as before, when a reader asks for it, and keep it for the
  frame. The pool recycles a buffer only after three newer frames replaced it
  and at least half a second has passed (a save barrier can publish several
  frames in one Unity frame); readers hold a frame for at most a Unity frame
  (the status display for one 0.2 s refresh). It keeps at most 16 buffers and
  is emptied when the session ends. A buffer carries a lease number, and a reader that
  finds its buffer reused (never expected; counted in `ColonyReadingPool.StaleReads`)
  treats the cell as absent instead of reading another frame's values. A cell
  that fails validation is now rejected when it is first read rather than when
  the frame is published. `MA_COLONY_PRESENTATION_EAGER=1` restores the eager
  build for comparison.
- **Receipt bursts.** A publication spawned every solid byproduct (salt, debris
  from phase changes) it received; a Terra start produced about 100 per owner
  frame, 8-12 ms of game-object work in one Unity frame. A publication now
  spends at most 2 ms (`MA_COLONY_RECEIPT_BUDGET_MS`, 0 for no limit) before
  it leaves the remaining byproducts, unacknowledged and in order, for the
  next publication. It only stops before a byproduct, never inside a pipe
  outcome; a backlog over 1,500 receipts, zero-time steps (saves, restores,
  startup) and a save barrier deliver everything at once, so saves still hold
  every receipt. Since 2026-11-05 the owner also [batches byproducts](#byproduct-batches)
  per cell and element, so a full colony's trickle of microgram debris reaches
  the game as about 0.6 receipts per tick instead of 20.
- **Visible-cell allocations.** Bounded texture batches now sample cached
  numeric values from the retained immutable frame, avoiding rich cell objects
  for color, opacity and hazard. Unsupported batches (unsorted readings, too
  many constituents) retain the original path; a view with more readings than
  cache slots uses the compact path too (pooled buffers share one 65,521-slot
  table; a slot collision is a miss). Hover and detailed readers retain their
  rich readings. The
  900-frame Linux comparison halves GC-containing frames in three clean
  windows, but late receipt costs remain. See
  [texture measurements](performance-acceptance.md#cached-texture-scalars).
- **Per-frame reflection.** The pacing read the player's speed through a new
  reflection `Traverse` each Unity frame; it uses cached field references.
- **Paused and zero-time data requests.** ONI requests data every Unity frame
  without a sub tick (every paused frame). The game's data copy is made into
  the snapshot the previous hand-over retired (no native allocation; the one
  the game holds is never touched before its successor is handed over); the
  overlay walks the ownership runs of the last full pass while the owner's
  views are unchanged; the actor census of a zero-time frame is skipped when
  no game time passed, no actor was registered, spawned, retired or moved and
  no consumer or emitter changed (it would submit nothing); and the five
  full-map property textures are uploaded again only when a plane's bytes
  changed. The copy itself and the Grid.Element check of every unowned cell
  still run: native data can change on a zero-time frame.
- **The tick frame** (version 1.13.4, [the measurements](playtest-1.13.4.md)).
  A simulation tick's work lands in one Unity frame: ONI's own 200 ms
  updates, and the mod's census, pipe bookkeeping and publication. On a
  large colony that frame was several times as long as the frames between
  ticks, five to ten times a second, which a player sees as a stutter while
  the solver has time to spare. Three parts of it are gone:
  - *The actor census read every actor.* Each tick it read the position and
    footprint of every registered actor from the game. A colony has
    thousands of fixed buildings (every built tile is one) and a few hundred
    actors that can move. Now only the first census reads them all; a later
    one reads the mobile actors (creatures, duplicants, plants, unfinished
    and movable buildings), those registered or spawned since the last
    census, and 128 fixed ones in turn, so every fixed actor is read again
    within some hundred censuses should its footprint ever change without a
    spawn. `ColonyActivityCells` keeps presence as a count per cell, so a
    partial census gives the snapshot a complete one would; the engine-free
    tests compare the two over 400 random rounds, and
    `MA_COLONY_CENSUS_CONTROL=1` (or the activity control) compares every
    census of a game with a complete one and faults on a difference. The census of a paused frame
    in which something changed is cheaper by the same amount.
  - *Pipe bookkeeping recomputed what had not changed.* Heat exchange gives
    every filled pipe a new inventory each tick, and the constructor summed
    its constituents again and `Temperature` recomputed their heat capacity
    and energy offset, in exact arithmetic. An inventory made from another
    with the same constituents now keeps their total, heat capacity and
    offset. Amounts already in canonical form are no longer normalized
    again, a germ count is compared with a density threshold through its
    readout where that decides it, and a germ step computes its result
    once. Every value is the one computed before (the pipe tests compare
    with their independent oracles, bit for bit).
  - *A change of the space-exposed cells waited for the solver.* The native
    call that takes them waits until the owner has finished the step it is
    in, and at a tick that step is often still running: the game thread
    stood still for the rest of it. A changed set now goes to the owner when
    it is idle: at the tick itself when it is, else from the first Unity
    frame that finds it idle, and at the latest five ticks later (waiting
    then as before). Sets made at a start, a restore or a new world layout
    are still sent at once.
  The frame log now times the pipe bookkeeping (`pipes`, part of `mod_ms`)
  and reports the tick frames on their own (`tick_frames`, `tick_frame_ms`,
  `tick_mod_ms`, `quiet_frame_ms`).
- **The tick frame, second part** (version 1.13.5,
  [the measurements](playtest-1.13.5.md)).
  - *Germ counts are one number* (user decision 2026-11-24). A culture's
    expected population was an exact sum that grew by a word with every
    step; a step's result is rounded to the nearest double, with the
    rounding inside the step's booked change ([the rule](mixed-pipes.md)).
  - *The gas map keeps a cell's colour inside a band* (user decision
    2026-11-24; `ColonyTextureBands`,
    [the bands](native-fluid-rendering.md#gas-colour-bands)). Only the map's
    textures read the kept values.
  - *The publication* runs its overlay pass in parts on up to four threads
    (the same writes, events and order), receives the radiation field as an
    array and copies the presentation's readings on a worker beside its
    other parts.
- What remains on the game thread is ONI's own synchronous wait in
  `PrepareGameData` for the native frame (the end-of-frame projection, about
  9 ms and up to about 30 ms, which vanilla ONI also waits for its native
  frame), and on a tick frame, on the November 22 colony on the test host:
  the publication (9 ms: the copy of the game's data, receipts, the copy of
  the views and the overlay), the pipes' heat (6 ms), the gas map's
  textures and the hover (6 ms), the germ steps (3.5 ms) and the census of
  the mobile actors (2 ms); then the remaining allocation of ONI itself and
  of the lazily built cells (a few MB per second).

Measured on the Linux dev machine (Ryzen 9 5900X, RTX 5090, base-game Terra colony
at fast speed, 900 owner frames, the game on cores 0-11 with other agents' jobs
on the sibling threads, so run-to-run spread is large), one package, the old
behaviour selected with `MA_COLONY_PRESENTATION_EAGER=1
MA_COLONY_RECEIPT_BUDGET_MS=0`; medians of the 15 s windows after start-up:

| | Old behaviour | Now |
| --- | ---: | ---: |
| Unity frame ms p50 / p95 / p99 / max | 18.4 / 164 / 344 / 501 | 19.2 / 85 / 179 / 370 |
| Frames over 33 / 100 ms per 1,000 | 205 / 70 | 184 / 39 |
| Garbage collections per window, each | 14 x 305 ms | 5 x 198 ms |
| Allocation per Unity frame | 5.8 MB | 0.63 MB |
| Mod time per frame (`mod_ms`) mean / p95 | 3.6 / 16.3 ms | 2.9 / 15.0 ms |
| Native frame wait (`blocked_ms`) mean / p99 | 1.1 / 33 ms | 1.1 / 40 ms |

Vanilla ONI in the same harness (the small floor arena `f1`) collects about once
per 15 s window, allocating 50-60 KB per frame. The rest of the owner's
allocation is the cells readers build per completed frame (about 600 visible
cells, 2-5 KB each, a few MB per second), so a collection still comes about
every three seconds. The mod time p95 is publication frames (snapshot copy,
overlay, receipts) and collections that fall inside mod code.

Measure with `MA_FRAME_LOG=1` (development only; the Proton runner passes it
with `--measurement-env MA_FRAME_LOG=1`). `ColonyFrameLog` then writes one
`frame-log` line to Player.log every 15 s: Unity frame time mean/p50/p95/p99/max
and counts over 33, 50 and 100 ms; main-thread milliseconds per frame in mod
code (`mod_ms`: publication, receipts and other message handling, pacing), in
blocking native calls (`blocked_ms`: the native frame wait and submit), and the
rest (`other_ms`: ONI, rendering, GC); the same parts averaged per frame
(`views`, `snapshot`, `overlay`, `receipts` are publication laps); garbage
collections, the frames that contained one and their length (`gc_frames`),
managed heap growth per frame, and the slowest frame's parts. Spawned
byproducts are counted per element (`byproduct_Ice N kg M`), as new items or
joined to an item already in their cell (`byproducts_new`, `byproducts_merged`),
and per decade of mass (`byproduct_decades 1e-9:n ...`). Garbage
collections inside mod code count as mod time. `MA_COLONY_WORKERS=N` forces the
solver worker count for sweeps.

## Saves

### Wheezewort exhalations

A Wheezewort keeps the gas it exhales in storage until it receives the
emission callback. The game also keeps a transient element tag that
blocks another exhale and identifies which gas to remove. The game saves
the storage but loses that tag. A save between the request and its
callback could therefore release the same gas again on loading.

From 1.15.4, callback rebinding restores the tag from the element index
in the queued transfer. The callback ordinal links that transfer to its
plant even when anonymous transfers precede it. A failed rebind undoes
the tag change. Existing saves already contain this information. The
repair prevents further duplication and leaves gas already in the world
alone. The `wild-wheezewort` scenario checks the room and the plant in
mixed air and exercises an exhale across the save barrier.

The private 1.16.1 build also handles removal during an exhale. Uprooting
and immediate deletion can both vent the contents of storage before the
plant learns how much gas the room accepted. A pending exhale now settles
at the same simulation time before storage vents. The
`wheezewort-removal` test includes a second portion of oxygen and a
different gas so that dropping the contents cannot pass the check.

Callback identifiers carry a version in the high byte. A valid identifier
can be negative after repeated use of the same slot. Rebinding now treats
only the game's invalid sentinel (`-1`) or a missing registration as absent.

### Native loop record

**Native loop record reserved, 2026-10-27**, immediately after fetching
`f6ed4fe`: MACOLP03 section5 will hold `MACNRC01` schema1, the native game's
loop context needed by its retained nonfluid services. Its canonical 40-byte
record is eight magic bytes, uint32 schema1, int32 native padded width/height
and game-cell count, uint32 RNG state, int32 iteration/displacement directions
(each -1 or +1), uint16 tick count and uint16 reserved zero. The dimensions
must match the live native world; game-cell count is the padded interior area.
No native addresses, handles or process-local ordinals are stored.

The writer stays behind `MA_COLONY_NATIVE_CLOCK_CONTROL=1`, requiring the
existing exact-storage/native-schedule development control. A saved section
selects the same control on load. Capture runs at the completed native frame
barrier. Restore is requested on the main thread and applied on the native
worker in a zero-time frame, after prefab startup messages settle and before
positive time. Ordinary payloads and owner wrapper13/core23 bytes stay
unchanged. This reservation covers loop state only; managed scheduling and
native thermal state require their own continuation work and proofs.

The gated writer now implements this section. Native clock ABI1 exposes a
completed 36-byte typed capture and a queued restore; it retains no native
pointer between hooks. Every input and live geometry is validated before any
field is written. Original message processing completes first; pending writes
refuse positive time and are cleared on shutdown. Zero-time frames do not run
`UpdateData`, so the capture also samples their completed `ProcessNextFrame`
boundary. The main thread fences and verifies the restored fields before
resuming. Ordinary saves omit section5 and retain their prior bytes.

`release-native-clock-source-v2` passes the seven-check drained-reservoir
control. Cold and menu loading in `release-native-clock-load-v2` restore every
saved counter; the independent native trace records both zero-time restores
from tick 0 to saved tick 40 before positive time. All eight complete pipe
images remain byte-identical across source/cold/menu. The owner still first
differs at frame 41: breathing and solid-heat inputs remain different. The
earlier load lacking zero-time capture is retained as a failed control.

WindowsPlayer/Proton also passes all seven checks and cold/menu loading
(`release-native-clock-windows-source` / `windows-load`). Saved and restored
loop fields match, and its eight complete pipe images also match in all three
branches. The runner records `--native-clock-control` as a development
override requiring the exact-storage control. This is not Windows OS evidence.

The Ubuntu 22.04 build also passes this source/cold/menu control on the Linux
development host (`release-native-clock-compatible-source` / `compatible-load`),
with matching loop fields and all eight complete pipe prefixes. Both native
libraries meet glibc2.34, and all 89 container CTests pass. This does not claim
an Ubuntu 22.04 Unity run. Focused native controls verify bounded writes,
original-failure retry, reset, positive-time refusal and 1,000 threaded
handoffs; the observer test executable also passes under ThreadSanitizer.
Linux and Windows/Wine full native suites each pass 89 tests; managed codec,
228 snapshot checks, both platform builds and Python436 (nine skips) pass.

Mixture loading also scopes native load-transition checks to preserve the
saved projection before its owner is active. ONI otherwise condenses six
sampled Rock Gas projections into Magma and adds 1.5 K while loading, using
its fixed transition temperature rather than the owner's pressure-based law.
`ColonyNativeLoadGuard` brackets the verified native load in a `finally` scope.
The native guard validates the saved rectangle, excludes its padded border,
rejects nested/foreign tokens, and restores normal forwarding on scope exit.
It grants no ownership and suppresses no ordinary positive-time update.

The private cell observer (`MA_ONI_RUNTIME_CELLS`, comma-separated public cell
IDs, with the runtime context trace) records raw old/updated element, mass and
temperature fields before/after message processing. Both native vector layouts,
signed-zero bits, short vectors and unchanged inputs have focused controls.
The 180-cell Linux comparison shows no old/updated difference at the source
save boundary. With the guard, all six gas cells retain their exact identity
and temperature; five solid temperatures still change during startup's second
zero-time message frame. Full world continuation therefore remains open.

`release-load-guard-source` passes the seven-check drained-store control;
`release-load-guard-load` passes cold/menu loading and guards 98,304 checks per
load. This is a count of skipped checks, not 98,304 physical phase changes.
WindowsPlayer/Proton passes the same path (`release-load-guard-windows-source`
/ `windows-load`) and preserves all eight complete pipe prefixes. Ordinary
Linux schema4 source/cold/menu checks also pass with experimental scheduling
and clock controls off (`release-load-guard-default-source` / `default-load`).
Ordinary Spaced Out! WindowsPlayer/Proton generation and cold/menu loading
also pass with no owner overrides: nine worlds, both controls off, matching
restored owner images, and 223,744 guarded checks per load
(`release-load-guard-spacedout-source` / `spacedout-load`).
Guard controls cover exact bounds, token lifetime, overflow geometry and
40,000 parallel calls, including the ThreadSanitizer observer executable.
Host Linux, Windows/Wine and Ubuntu 22.04 container builds each pass all
89 native tests. The compatible libraries pass the same seven-check source
control in host Unity; cold/menu loading also passes with matching loop state
and all 24 pipe images (`release-load-guard-compatible-source` /
`compatible-load`). This does not establish Unity execution on Ubuntu 22.04.

Tile recreation was a separate startup overwrite. A private caller trace
identified `SimCellOccupier.OnSpawn` replacing saved solid cells with cached
prefab temperatures. `ColonyLoadedTiles` records native cell state only for
deserialized tiles, then retains each matching cell's exact temperature and
germ identity/count within that tile's startup scope. Material, mass, callback,
displacement and properties follow the original native message. New construction,
foreign messages and unmatched replacements remain unchanged. Nested scopes,
thread isolation, reset generations and exceptional cleanup have focused controls;
an unfinished tile refuses positive time. No checkpoint encoding or solver
arithmetic changes.

The final frozen Linux pair (`release-loaded-tiles-final-source` / `final-load`)
passes seven source checks and cold/menu loading. All 98,304 projected cell
identities, masses and temperatures match before resuming; the paired native
180-cell sample also matches, including the five previously overwritten solids.
All 24 pipe images and eight-frame native loop traces match. Full owner images
still differ on the first resumed frame, with breathing and native heat inputs
remaining open. A deliberately disabled temperature write fails the new regression.
The final WindowsPlayer/Proton bundle also passes ordinary Spaced Out!
source/cold/menu controls with nine worlds, both experimental controls off,
matching restored owner images and 24 saved tile recreation messages preserved
(`release-loaded-tiles-spacedout-source` / `spacedout-load`). Actual Windows
OS testing remains pending. The 89-test Linux native suite, both managed builds,
both games' hook suites, codec and 228 snapshot checks pass.


The private native cell trace now also observes the actual physics endpoints:
phase2 follows owner-shadow installation, phase3 follows native physics before
its inputs are captured. It includes both buffers' properties/insulation and
the five meaningful stability bits; allocator padding is excluded.
`release-native-thermal-context-source` / `thermal-context-load` pass the
unchanged source/cold/menu controls. All 235 selected cells match at physics
entry, but 51 updated temperatures differ afterwards. Cold/menu heat inputs
match each other. Registered thermal context remains under investigation;
this observation is not a continuation pass. Both native suites pass 89 tests,
and the focused observer executable passes AddressSanitizer/UBSan.

`MA_ONI_RUNTIME_ACTORS=1` adds a private `.actors` file to that trace. At
phases 2/3 it records the ordered native chunk and building thermal registries
as raw 44-byte records. Both pinned platform layouts reject truncated vectors;
the observer retains no native pointers and changes no records. Linux and
Windows/Wine native suites each pass 89 tests. The Linux source/cold/menu
control (`release-native-actor-physics-source` / `actor-physics-load`) passes
the existing loading checks, but its first native physics entry has 177 chunk
records in the source and 169 after loading. Managed object positions and
duplicant transfer thickness also differ at this boundary. These observations
identify additional context to investigate; they do not establish which
difference causes the heat mismatch or justify restoring raw native records.

**Reserved 2026-10-27, immediately after fetching `f3d5390`:** owner wrapper
`MACOLN01` version **13** and MACOLP03 section **4** (`MACCBR01`) are assigned
to callback-owned requests in flight at a save ([below](#callback-owned-requests)).
Wrapper 13 encloses an unchanged base wrapper 8–12 and is written only when such
a request is queued; every other save keeps its base wrapper and bytes. Older
builds refuse both. No physical `MACCLS01` version changes.

**Reserved 2026-10-26, immediately after fetching `3cce360`:** owner wrapper
`MACOLN01` version **12** is assigned to the conservative airflow boundary law
for new game-kernel owners. It retains wrapper11's layout, including an empty
precision-inventory block when unused. A liquid crossing discovered during a
trial closes its incident face on the original interval state; the complete
pressure/work solve repeats before any trial output is committed. Wet marked
cells are isolated at tick entry, including after condensation in a merged
interval. Wrappers8–11 retain their existing boundary law and bytes. Core23,
profile5 and its numerical equations remain unchanged. Native controls pass
water blocking, gas passage, merged condensation, M/E/J and new/old cold
continuation. In-game acceptance remains pending.

**Reserved 2026-10-25, immediately after fetching `3391741`:** owner wrapper
`MACOLN01` version **11** is assigned to durable precision-overflow inventory
for passive-free precise gas admissions. Each record preserves its original
source/radius, mass and signed energy corrections, including energy remaining
after mass release. Native-held inventory and actual grid credits must close
together through refusal, release and cold continuation. Legacy reservoir
behaviour and core23/profile5 arithmetic stay unchanged; an unused facility
retains existing wrapper bytes under the older boundary law. The original
WindowsPlayer pump-retirement check and ordinary save/cold continuation pass.

The implemented owner block follows the version-10 germ section (mode zero is
also valid in wrapper11) and precedes the core image length. It is a u32 byte
length followed by `MAPREC01`, u32 record count, then each record's u32 original
public source, public anchor, radius (2), native species index, binary64 mass,
binary64 nominal source temperature, and canonical `MacEnergySum` total U+K+G.
Each sum uses the existing parcel-wire count and mantissa/exponent components.
The block is bounded to 16 MiB and 65,536 records. Wrapper11 is sticky after
first use, including after the inventory empties; older-boundary owners that
never use it retain their existing 8/9/10 writer and bytes. New boundary-law12
owners include this block even when empty. The core remains version23.

Only durable precise, stationary, passive-free gas injections can enter this
inventory, after every legal original-radius destination refuses its mass as
unrepresentable. Admission transfers actual mass and represented energy to
native ownership and books the external ledger once. `MARECP02` describes
transfer to the native owner (grid plus this durable inventory), not necessarily
a changed grid cell. Its passive observation stays unchanged for held admission.
`MAPOUT01` continues to describe actual grid credits only. The existing source
job acknowledgement and committed-outcome save barrier apply unchanged.
Grid readings remain grid
readings; the separate published inventory and checkpoint expose held state.
The owner mass and energy audit includes both. Records of one source, anchor
and species coalesce without rounding a mass (until 2026-11-11 only records of
bit-equal temperature whose masses summed exactly; see "Gathering rests"
above); energy additions retain every expansion term.

**Gathering rests (2026-11-11).** A pipe port keeps the part of a packet its
cell could not represent and offers it again by itself next frame; that rest
(about 1e-16 kg) is refused by every legal cell and admitted here, 8 to 20
times a frame in a piped colony. Entries used to coalesce only when their
temperatures were bit-equal and their masses summed exactly, so almost none
did: one cycle of the 32-duplicant save left 36,000 entries for seven
sources, none ever released, each retried every frame (4 to 6 ms) and copied
with every publication. An admission now joins the entries of its source,
anchor and material whatever their temperature. Mass sums stay exact: a sum
that would round keeps the representable part and passes the rest to the
key's next entry (or a new one), so a key holds a few entries of rapidly
falling size. The entry's energy remains its exact sum and its temperature
only prices a later release, the difference staying in the sum, as after any
partial release. The same 1,500-tick replay adds 148 entries instead of about
20,000; ledgers close as before. Older entries are not merged with each
other. The record format is unchanged.

The transfer batch that carries such a rest no longer fails: the core stops
at the first injection too small to change its cell
(`with_fluid_transfers_until_refused`), the owner handles that edit as when
edits ran one by one (neighbours within the source's radius, then this
inventory) and the batch continues after it. A neighbour the core would
refuse for the same reason is skipped without a call. Frames with a refused
injection used to apply every edit one by one; they now apply the edits
between refusals as batches, which the core does not round identically (a
batch of edits and the same edits one at a time differ in a few bytes of
state, before and after this change), so those frames differ at round-off.

Every owner frame retries the original source's current open-cell radius-two
BFS through the existing moving-parcel law. Actual grid mass and U+K+G credits
debit held inventory without a second external receipt or ledger input. The
stationary law must credit zero momentum apart from its existing wall impulse.
The nominal temperature remains separate from the signed energy balance, so
partial mass release cannot turn a primary-write correction into an extreme
material temperature. Zero-mass signed energy remains durable and retries the
ordinary heat law, accepting only an exact reduction in its magnitude. There
is no epsilon pruning, wider search, invented trace sink or permanent-release
shortcut. Unsupported passives and liquids retain their prior refusal: this
change adds neither a held-culture clock nor a new entropy or heat model.

**Held corrections and trace cells (2026-11-11).** A held parcel whose mass
has gone keeps a signed energy correction, rounding-sized against the cell
it was held for, and releases it as heat into the first nearby cell that
holds mass. In a room opened to space that cell can be a trace: the last
1e-83 kg of a vented cell took 1e-20 J as its whole energy and read 9e59 K
(or, with the other sign, no temperature), and the next reading there
stopped the owner. A correction now goes only into a cell whose energy it
changes by under 2^-20; otherwise it stays held. Ordinary cells take it as
before. `precision_heat_vacuum_control` holds ±1e-20 J beside a cell of
1e-60 kg: nothing is released and the world's bytes are unchanged (1e37 K
before, refused by the EOS).

**Assigned 2026-10-24 by main after a fetch at `3eaccfa`:** owner wrapper
`MACOLN01` version **10** holds world germ evolution ([germs](#germs)): after the
version 9 job list, u32 mode, u64 biology frames, the culture clocks, the queued
germ edits and the per-identity germ accounts. Legacy-mode owners keep writing 8/9.

**Reserved 2026-10-23, immediately after fetching `7e3db57`:** owner wrapper
`MACOLN01` version **9** is assigned to durable explicit-energy/momentum
moving-parcel jobs and their full passive inventories. The parent gameplay
worker owns the additive ABI, owner queue/receipt framing and version-9 codec;
Codex owns conservative solver admission. A physical mixed parcel commits or
refuses as one ordered batch; refusal consumes nothing and leaves the exact
managed reservation available for retry or return. Existing mass/temperature
jobs and version-8 bytes remain unchanged when the new facility is unused.
The explicit native queue now writes wrapper9 after its first admitted moving
job and preserves the canonical request through cold continuation. Completed
outcomes must be settled before saving. Production managed callers and full
mixed-save gameplay acceptance remain gated. Core physical checkpoint versions
are assigned separately.
The checked full-range request/outcome formats and integration boundaries
are specified in [moving-parcels.md](moving-parcels.md).

The read-only `ma_oni_colony_parcel_context_version()` capability 1 and
`ma_oni_colony_copy_parcel_context()` expose the actual coordinate reference
without enabling moving-parcel admission. The 72-byte record contains its
size/version, saved flags, reserved zero, session, public-grid and owner
geometry, cell width/height and saved solver gravity from one immutable
publication. Potential energy is **core-local**: a public cell's centre is
`(public_y - offset_y + 0.5) * cell_height_m`. The managed particle owner must
convert its continuous global pose with that same saved origin and gravity;
no hard-coded 9.81 or second global-height correction is allowed. Invalid or
inactive queries leave the caller's record unchanged. Queries preserve
checkpoint bytes, and a restored session reports the same physical reference
with its new session identity. This provides metadata only; parcel admission,
durability and full liquid ports remain separate acceptance.

**Reserved 2026-10-23, immediately after fetching `81b0021`:** owner wrapper
`MACOLN01` version **8** is assigned to durable mixed-pipe job tokens, queued
full-passive injections/extractions and the accepted-token watermark. This is
an owner adapter format, separate from `MACCLS01` physical versions. Its
native queue/receipt/save controls pass; full managed integration and in-game
mixed-pipe save acceptance are pending. Older versions 6/7 and their recorded
solver profiles remain readable. No colony silently acquires mixed pipe
ownership.

Fixed-floor diagnostics can retain up to 64 immutable completed publications
through `ma_oni_colony_sample_history`, restricted to owners of at most 4096
cells. `ma_oni_colony_sample_frame` reads an exact frame and fails if it was
not retained; the latest selector is `UINT64_MAX`. Its extra heat output is
cumulative accepted external heat from that frame's ledger, including body
exchange. It is separate from live queued-input counters. The history is
disabled in normal games and absent from checkpoints. Floor F1/F2/F3/F5 drain
consecutive frames and check physical 0.2 s intervals; F4's native solid
temperature alignment remains open.

ONI's native section of the save becomes a `MACOLONY` envelope holding the
original native bytes and the colony checkpoint (`MACOLN01` version 8, which
also reads version 6/7 saves: configuration, material records, space and
liquid-blocking masks, reservoir, ledgers including the trace sink's, continuing
counters, the inputs queued for the next step, the `MACCLS01` physical image
and a SHA-256). Inputs in flight at the save keep their queue place. A request
that answers a game callback (a breath, a consumer's draw, an emitter's answered
output) keeps it too: owner wrapper 13 stores it under an ordinal and MACOLP03
section 4 names the persistent actor that answers it (below). Older wrappers
dropped such an extraction and kept such an injection unanswered.

<a id="callback-owned-requests"></a>**Callback-owned requests (wrapper 13, MACCBR01).** A callback index or actor
handle is session-local, so the save names the actor instead: the component
(prefab instance, exact type, ordinal among that type's components) or state
machine instance holding the callback data, plus the callback method
(`ColonyCallbackRequests.cs`, codec `ColonyCallbackRequestImage.cs`). A breath
or other one-shot consumed-mass callback is registered again on the restored
actor; an emitted-mass callback reuses the restored component's own
persistent handle; a consumer's draw goes to the restored element consumer's
new handle. Rebinding happens before positive time: until every restored
request is bound, a positive tick runs as a paused zero-time tick, so actor
registrations can arrive (after 600 such ticks the rest is released). A request
whose actor has no persistent identity is released exactly as an older save
did and counted. Owned element consumers and emitters run in the order of these
identities, so a loaded colony queues them as the uninterrupted one did
whatever order they registered in. A save with no callback-owned request keeps
its base wrapper and bytes. Wrapper 13 is `MACOLN01`, 13, the base wrapper
version (8–12), the request count, then the base layout unchanged; every queued
transfer with a callback or consumer flag must carry the next ordinal. The
native controls (`ma_oni_colony_tests --callback-rebind-only`) prove that a
rebound restored owner reproduces the uninterrupted receipts and owner bytes,
that releasing reproduces the older policy, and that corrupt ordinals refuse.

`MA_COLONY_INPUT_JOURNAL_DIR=<directory>` (diagnostic, default off) writes every
committed owner input batch, in commit order, to `inputs-<session>.txt` with
exact hexadecimal values. `tools/colony_continuation.py --source-inputs/
--loaded-inputs` compares two branches' journals, ignoring native tickets and
callback values, and reports the first frame whose inputs differ; a state may
differ only from that frame on. The journal also writes the game's disease
table (`diseases-<n>.bin`), each durable job's passives or moving payload and
the number of native frames in each owner frame. The handles another mod
drives ([face forces](face-forces.md)) are inputs as well: a `forces` line
lists them ahead of the first frame that uses a changed set, and a replay
installs the set in effect at its checkpoint. A session without such handles
writes no `forces` line.

`ma_oni_colony_replay SAVED.owner JOURNAL DISEASES REFERENCE_PREFIX FRAMES
[--menu]` proves owner continuation under identical inputs: it restores an
actual saved owner image in a fresh process (a cold load) and, with `--menu`,
again after stopping it in the same process (a menu reload), rebinds the
restored callback-owned requests, feeds each restored owner exactly the
uninterrupted branch's journaled inputs, and requires every frame's complete
owner state (ledgers, counters, germ clocks and accounts, held precision
inventory and the physical image; not the next frame's queued inputs) to equal
the uninterrupted branch's `MA_COLONY_CONTINUATION_DUMP` image byte for byte.
The restored queue must be the start of the first resumed frame's inputs. Its
`--self-test` (CTest `oni_colony_replay_self`) journals a synthetic owner with
a breath, a consumer and unanswered and answered injections, saves it with
those requests in flight, and replays it cold and after a menu restore; the
negative control, releasing the in-flight requests as the previous policy
did, must diverge at the first resumed frame.
`tools/colony_continuation.py --replay ma_oni_colony_replay --source-images
DIR --source-journal-dir DIR` runs that replay on a source run's own saved
owner (it must hash to the continuation baseline that every load reencodes)
and reports it as `owner_replay`, separately from the in-game comparison.

<a id="continuation-evidence"></a>**Continuation evidence (2026-11-03).**
Under identical inputs the restored owner continues byte for byte in actual
colonies. The saved owners of `activity-lifecycle` base and Spaced Out!
sources, from both `69e55f8` and `ee28999` (profile 11), each replay cold
and after a menu stop through all eight held frames. In game, a loaded colony
does not receive identical inputs. On `ee28999` the base source saves at
owner frame 34; two cold loads and a menu reload of that save, and a cold
load and a menu reload of the Spaced Out! save, all reencode the saved owner
and pipe images exactly. Each loaded owner first differs at frame 35,
attributed to inputs: a few passive heat exchanges between buildings and
their cells (the printing pod, the scenario's gas filter) that ONI's native
simulation computes from building and chunk temperatures it does not save
exactly. Every other input of that frame is identical, and pipe and particle
images match the uninterrupted branch through all eight held frames.
ONI itself is not reproducible from one save. The two base cold loads agree
on every image and every input through frame 43; at frame 44, once the game
runs freely, their duplicants exhale at different cells. The menu reload's
inputs depart from the cold loads' at frame 36 (base) and frame 56 (Spaced
Out!). Duplicant movement follows real-time render frames, so no saved record
can make a loaded game's own inputs equal the uninterrupted game's.
The earlier plan to also save that game state (MACOLP03 tag 6, `MACGRT01`:
scheduler graphs, chores, state machines, timed events and ONI's native
thermal registries) was abandoned unwritten: fourteen in-game source
captures failed before any load, and no part of it reached main.

The owner steps one frame (with [overlapped pacing](#overlapped-pacing), two)
ahead of what the game has seen, so at a save its last completed frames still
have receipts the game has not received, and a posted frame may still wait for
its predecessor. Inside the barrier the readers follow the latest frame; at
its end they are pinned at the settled frame.
`ColonySaveBarrier` runs at `SaveLoader.Save(string, bool, bool)` entry, before
ONI touches any file: it posts ONI's own zero-time sim step (`UnsafeSim200ms(0)`,
as every paused frame does) and waits until ONI's sim thread has ended that
native frame and every earlier one (observer next-frame/end-frame counters), so
no positive frame is still being handed to the owner. It then waits for the
solver thread and publishes through `StepTheSim(0)` until no receipt is pending,
so every callback, consumer mass and byproduct is dispatched by the game's
normal code before the native section is captured. Once ONI's zero-time
frame has ended (an earlier positive frame may still have reached the owner
during that wait) and before those publications, it releases every pending
[byproduct batch](#byproduct-batches) into the settled frame's receipts, so
the save holds their debris, not the batches.
Zero time submits no owner frame; the capture must find the same frame.
A save requested inside an unfinished `Game.StepTheSim` is deferred through
`Game.StartDelayedSave`. The payload is MACOLP03 when something is in flight
outside the owner image (docs/mixed-pipes.md#saved-framing), otherwise exact
MACOLP01. ONI does not save `CO2Manager` particles, whose mass is in no ledger
until they deposit; the save keeps every active one as a MACO2P01 image and a
load recreates them through the original factory before the manager's first
update or spawn, requiring a byte-identical re-encoding. A colony whose
breathing settings differ from the defaults adds section 3
([settings](settings.md#save-record)); Default colonies write none.

A mixed-pipe colony adds MACOLP03 section 1, the pipe runtime's own
MACPIP01 schema-3 image (docs/mixed-pipes.md#saved-framing), captured after the
owner checkpoint and before ONI serializes conduit contents. A loaded image is
restored right after the owner, once the game has started, and always before
positive time or any conduit update. If the owner or pipe restore fails
(different catalogue or geometry, unknown version, a pipe projection that
differs from ONI's conduit contents), `ColonyLoadRefusal` holds simulation time,
shows "Colony not loaded" with the reason and returns to the main menu; the
colony never continues on ONI's own fluid simulation and the file is unchanged.
The load menu checks a recognized mixture save before leaving the menu and
reports incompatible ONI/material versions, payload sections and owner formats.
Unrecognized files continue through ONI's loader. The refusal harness accepts
only an explicitly expected refusal with a reason and no active owner.

Loading hands the native bytes to ONI's loader and restores the
owner at the first completed frame; a different catalogue or geometry rejects
the save. A game without the mod passes the envelope to its native loader,
which refuses it.

A restore reports the physical profile it actually runs, read from the owner
image (`ColonyCheckpointMetadata.Profile`: `MACCLS01` version and, for cores
20-22, the saved gas heat mixing, liquid law and pressure/heat caps), never
from config flags.
Under validation the restored owner is re-checkpointed immediately and must
reproduce the saved image byte for byte; a same-process menu reload must
restore the same profile and image hash. The fresh core21 base save
(`base-core21-d964`, frame 32; since the 2026-10-27 nitrogen removal this save is refused at load, see
[game-update-resilience.md](game-update-resilience.md#saves-across-builds)) passed a cold load and a menu reload in one
process: both sessions restore core21, law 1, caps 400/800, identical image
hashes and re-encodings, and continue 30 frames each; the source hash is
unchanged.

The optional durable pipe-job API accepts contiguous tokens from 1, with
full sorted passive lists for injections. Repeating a token never queues
another transfer. State queries distinguish future, queued, committed and
fully acknowledged work; committed jobs report the last receipt sequence so
the client can group every constituent before settling its reservation. Pipe
outcomes are hidden until the complete physical frame is committed and
published. A save refuses unacknowledged committed pipe outcomes. Pending
pipe injections and extractions survive a load with their tokens/passives;
callbacks remain transient. Version 8 adds uint64 accepted-token watermark,
uint32 pending-job count and, for each queued job, uint32 saved transfer index,
uint64 token, uint32 passive count and ordered uint64 identity/binary64 quantity
pairs after the frozen-cell list. The existing SHA-256 covers them.

Pump consumers require `ma_oni_colony_actor_batch_version()` capability 1 and
the atomic ordered actor-batch enqueue. A 24-byte descriptor identifies a
transfer index, passive offset/count, reserved zero and uint64 job token.
Descriptors preserve actor order; new job tokens are contiguous and fresh.
Every descriptor, passive payload and transfer is checked before admission.
After allocations succeed, transfers and durable metadata commit under one
input lock, so a worker cannot take ordinary actor A before its intervening
pump job and later actor B are queued. Replaying a batch containing jobs
rejects without duplicating ordinary actors. The single-job idempotent API
and owner 8 persistence rules are unchanged. Controls compare live ordering,
receipts and checkpoints with the existing enqueue sequence, compare cold
continuation under the existing transient-callback policy, reject malformed
or repeated batches without mutation, and race 50 three-request batches
against worker advances without splitting a batch across completed frames.

This adapter addition changes owner-wrapper bytes, not the physical solver
image, its profile or transfer arithmetic. Controls cover fractional/multiple
passives, zero results, token gaps/reuse, partial acknowledgements, old-version
framing and byte-identical queued injection/extraction continuation. Germ
representation remainders in binary64 world cells are exposed through optional
per-edit observations. Full managed accounting and port acceptance remain
pending.

`ma_oni_colony_precise_receipt_version()` reports capability 2; a pipe client
requires it before submitting any job. Durable jobs use **MARECP02**, the
MARECP01 layout plus, after each parcel's passive list, a uint32 observation
count and sorted triples of uint64 identity, binary64 before and binary64 after.
These are the actual source/destination cell counts immediately around that
individual transfer, including zero transfers and multiple jobs touching one
cell. The default-off `MacFluidTransfer.observe_passives` flag records this
metadata without changing arithmetic, batching, state or checkpoint bytes.
Ordinary clients keep MARECP01 and empty observation fields. Native controls
verify identical physical/default parcel results and exact observation of
tiny/huge/fractional same-identity remainders. Rebuild C++ clients after the
trailing public metadata fields change; the game C ABI structs are unchanged.

## Import

`settle_import` (`native/src/oni_colony_import.cpp`) turns the game's
one-element-per-cell inventory into a near-equilibrium owner state. It creates
and deletes no mass; per-species totals of the result plus the reservoir equal
the imported totals.

The game's state is far from physical equilibrium. Liquid cells scatter about
their full-cell mass by a few percent (with water's bulk modulus that is
megapascals of pressure noise), sealed crude-oil pockets hold two to four times
the oil that fits, partly filled liquid cells have no gas in their headspace,
and gas cells beside each other differ in pressure by up to a hundredfold.
Started as is, the solver spends its steps on violent transients; settled, a
whole asteroid starts at rest.

1. **Regions.** Connected open cells. Space cells (vacuum exposed to space) are
   excluded: they stay empty and are the open-sky sink.
2. **Liquid.** Each connected body of one liquid empties into one pool that
   fills its basin from the bottom: the lowest open cells reachable from the
   body first, at one shared level, the top layer at a common fraction. Full
   cells hold their hydrostatic mass for the level, at the region's gas
   pressure (or zero under a sealed ceiling). The region keeps room for its gas
   at no more than ten times its pressure (at least 1 MPa). Liquid that cannot
   fit stays booked to the region in a **reservoir** entry, with its
   temperature; it is never deleted. A region its compressed liquid fills
   completely books its gas to the reservoir too. Kept cells keep their temperatures, shifted
   uniformly so the body's sensible heat is unchanged; flooded cells take the
   body's mean.
3. **Phase equilibrium.** A region's vapour beyond its saturation pressure
   (whole region room, region temperature) condenses into its liquid, laid from
   the region's lowest cells up before levelling. Terra's dense cold chlorine and
   carbon dioxide pockets otherwise rain for minutes after the start. The
   reverse holds where a liquid sits under less gas pressure than its own
   vapour pressure (magma beside a vacuum pocket): it boils in moments, so the
   region starts holding saturated vapour at the liquid's mean temperature.
   Otherwise its first expansion into the void starts the owner with fast thin
   fronts (Terra's magma: 35 substeps a frame). Under gas at higher pressure
   evaporation is slow and stays with the owner.
4. **Gas.** In each region the gas is laid out again at one pressure without
   mixing: ONI keeps one element per cell and its own simulation sorts gases by
   density, while spreading every species through a region would mix a room's
   CO2 into its air (Terra's starting room holds 33 kg of CO2 at its floor,
   12.7 mol% of its gas, which mixed would be unbreathable). Each cell keeps the
   temperature it had (its gas, else its liquid, else the region's mean): the
   game's thermal field matches the rock around it, and one region temperature
   started fast convection in Terra's dense hydrogen pockets. The region's
   pressure makes the moles fit, p = n R / sum(V/T); the layers fill the gas
   room from the bottom, heaviest molar mass first, each cell holding p V/(R T),
   and only cells where two layers meet hold a mixture. A vapour of a liquid/vapour pair holds at most its saturation
   partial pressure in a cell, so its layer spreads over more cells and the next
   layer's gas fills the rest; vapour that still finds no room condenses at the
   bottom and the layout is redone. This also fills headspaces and vacuum
   pockets.
5. Liquid masses depend on the gas pressure above them, so steps 2 and 4 repeat
   three times.

**Starting air:** generated oxygen and polluted oxygen are imported without
nitrogen conversion. The removed nitrogen element registration and starting-air
ABI are no longer shipped. Saves containing that catalogue are refused before
native loading; older R&D saves need not be preserved.

The import ignores the small hydrostatic gradient within gas.

**Control.** `ma_oni_colony_import_tests` (CTest `oni_colony_import_settle`)
settles a made-up world with an overfull pool, a high-pressure pocket, a sealed
overfull oil pocket, a vacuum pocket and open sky, checks conservation, the
reservoir, the level, one pressure per region and the density layering, then
advances the settled state 0.2 s and requires it to stay near rest.

**Measured on Terra (seed 147147, private capture, standalone).** 30,886 open
cells in 1,297 regions; the settle takes about 130 ms, leaves a relative
pressure spread of about 1e-15 within regions and a species mass error of 1e-16, and
books 656 t (sealed crude oil and magma) to reservoirs. The starting room keeps
its CO2 as a floor layer under oxygen. The settled asteroid then takes full
0.05 s production steps after the first frames.

**Reservoir release.** Each owner step, every reservoir entry (import overflow,
or the contents of a cell closed with no open neighbour) seeps back into the
open cell with the least liquid within three cells of its anchor, at most
50 kg/s and only while that cell is under 90% liquid, at the entry's
temperature. A sealed overfull pocket therefore keeps its liquid booked until
digging gives it room, and then yields the game's amount. Released mass is
booked as an injection.

<a id="other-mods-rephysicalized"></a>
## Other mods: Rephysicalized

Another mod's component that reads or changes gases itself, instead of
through the game's consumers and emitters, sees the owner only through the
game's cell readers: `Grid.Element` is a cell's most massive gas and
`Grid.Mass` all its gas. Rephysicalized (Workshop item 3609531831) has such a
component, and 1.14.0 adapts it (user request 2026-11-26: both mods must run
and load together).

- **What it does.** `Rephysicalized.DualGasElementConsumer` is the oxygen
  intake of every fuel burner (coal, petroleum, natural gas, wood and peat
  generators, kiln, smoker, campfire, gas range, ice kettle), of every crop
  (`PlantGasConsumer`, which wilts when its buffer is empty) and, with its
  RealBreathing option, of critters. Every 200 ms it takes, from each cell
  within its radius whose shown element carries its `OxidizerGas` tag (oxygen,
  polluted oxygen), `min(rate x dt, Grid.Mass, room)` without a callback, and
  stores that amount at once.
- **Why it needs adapting.** Under the owner, oxygen in a cell where carbon
  dioxide (or any gas) has more mass was invisible to it: burners stopped and
  crops wilted in air with oxygen to spare. And a cell's `Grid.Mass` is all its
  gas while the owner extracts only oxygen, so the storage got oxygen that
  never left the world whenever the cell held less oxygen than it asked for.
- **What the mod does.** Once every mod is loaded (`Db.Initialize`), the mod
  looks for the type by name (no reference to Rephysicalized's assembly),
  checks the method and each field it uses, and patches the method under a
  Harmony owner of its own, `MixedAtmospheres.OtherMods`, so that the check
  that this mod's owner patched only verified game methods keeps its meaning.
  Player.log says "Other-mod compatibility: Rephysicalized oxygen intake reads
  the owner's mixture"; a version whose form differs is left alone and named
  in one line. While the owner runs, for each owned cell the intake reads the
  cell's composition and asks each oxidizer constituent, most massive first,
  for at most what it holds (rounded down to binary32), from that cell alone
  (radius 0: the amount asked is what that cell's composition justified, and
  an extraction never reaches past it into a cell another request already
  counted), with a consumed-mass callback. The storage is credited what the
  owner's receipt reports, at its temperature and with its germs, a tick
  later. Each request holds its own space for up to 5 s. A late receipt
  returns the gas to its original cell without affecting newer requests.
  The same applies if the consumer or its storage has disappeared.
  Rephysicalized keeps its own logic for cells outside the owner and
  whenever the owner is inactive.
- **What reads the result.** `PlantGasConsumer` reads its buffer every
  second and starves below 20 g, `OxidizerLowStatus` shows a status while the
  buffer is low and Rephysicalized's critter breathing uses its storage. With
  the credit a tick later, a crop or burner that starts with an empty buffer
  can show its low status for one more second; the buffer then fills as
  before.
- **Suffocating critters.** With Rephysicalized's RealBreathing option a
  suffocating critter looks for a cell with oxidizer
  (`AnimalSuffocatingStates.OxidizerCellQuery.HasOxidizer`: the shown element
  is an oxidizer gas with mass). A postfix, installed the same way with its own
  Player.log line, also counts an owned cell whose composition holds any
  oxidizer gas with mass.
- **Not adapted.** Rephysicalized's `EnviromenmentalPreparation` cooks meat,
  fish and eggs in hot carbon dioxide (and other items in liquids): it reads
  the shown element of the item's cell, so under the owner it cooks only where
  carbon dioxide is the most massive gas. No other Rephysicalized component
  decides on the shown element of a gas cell.
- **Control.** `MA_OTHER_MOD_COMPAT=off` (read once, logged) leaves both
  components unadapted, so the scenario can show what the originals do.
- **Its pipe intake.** Rephysicalized replaces the Polymerizer's intake with
  `RephysicalizedConduitConsumer`, which reads and takes from the pipe through
  the game's pipe calls (`ConduitFlow.GetContents`, `RemoveElement`) in a
  conduit updater of its own. The game's own `ConduitConsumer` stays on the
  press beside it. On owned pipes such a call got nothing before
  1.14.0. It is now served the species the cell shows, exactly
  ([other mods' pipe components](mixed-pipes.md#other-mods-pipe-components)).
  The scenario `rephysicalized` checks that it receives petroleum, that
  nothing is refused, and that the press takes what its converter uses
  (0.8 kg/s, within 10 %, over the second half of a 57-tick window).
- **Its elements.** Rephysicalized adds Molten Silicon and Silicon Gas and
  edits other elements, so a colony saved without it is refused while it is
  on, and the other way round, with what differs
  ([saves across builds](game-update-resilience.md#saves-across-builds)).
- **Tests.** The scenario `rephysicalized` (below), in the release tier with
  Rephysicalized loaded first from `local/other-mods/src/Rephysicalized`
  (`python3 tools/workshop.py fetch-mod 3609531831` puts it there; third-party
  mods stay out of git), and the release-tier step `linux-menu-rephysicalized`:
  the main menu with Rephysicalized first, where the mod must start and
  Player.log must name the game methods it runs beside Rephysicalized's
  patches on ([other mods](game-update-resilience.md#other-mods)).
  With a build that defaults to plant breathing off, add
  `--rephysicalized-breathing-plants` to a separate Linux or Proton run
  with Rephysicalized staged. This enables the crop buffer in that
  disposable profile only. Keep a default-settings control. Under Proton,
  load Mixed Atmospheres first. See the [companion tests](pre-1.16.2-review.md#rephysicalized-oxygen-and-load-order).

## Scenarios

`tools/oni_headless.py run --mode colony-owner --scenario NAME` checks one
system in game (`managed/MixedAtmospheres.Oni/ColonyScenarios.cs`). Each
scenario seals an 8 × 6 arena of Unobtanium nine cells right of the printing pod
through the game's own cell messages (its inner walls and floors with the seal),
fills it two frames later, runs some owner
frames and records its checks in `colony-owner.json`; the run fails on a failed
check or an owner fault. Scenario buildings are built instantly and powered by
setting their powered flag (harness only).

The home asteroid of a Spaced Out! colony is 160 cells wide with the printing pod at x 72, so one game holds about 80 cells of arenas to its right: `Arena` refuses one that leaves the asteroid (split long Spaced Out! lists across games; the 78-cell engine-exhaust arena takes a game alone) and no longer slides large arenas past natural hydrogen pockets (the flow solver survives their displaced gas, see [the fixed fault](dlc-compatibility.md#spaced-out-fluid-systems)).

| Scenario | Checks |
| --- | --- |
| `terrain` | Digging a granite column lets gas reach the vacuum beyond it; a built tile closes its cell; both conserve the gas. |
| `heat` | A 450 K granite floor warms the air above it through ONI's own conduction, with the owner's energy ledger closed. |
| `phase` | 330 K water evaporates into the dry 330 K air above it. |
| `freeze-melt` | Ice in warm air melts into an owned cell; water on a 40 K block freezes. |
| `deoxidizer` | An oxygen diffuser's oxygen from stored algae reaches the owner. |
| `pipes` | A gas pump in oxygen and carbon dioxide feeds a pipe to a vent in vacuum: both gases arrive, and owner, pipe and pump keep the gas. |
| `door` | A manual airlock between oxygen and vacuum seals when closed, passes gas when opened and displaces its cells' gas when closed again (a pneumatic door does not block gas in ONI). |
| `sublimation` | Oxylite dropped in thin oxygen releases oxygen into the owner. |
| `natural-sublimation` | An exposed oxylite tile releases oxygen into a three-cell pocket of thin oxygen, which fills to about 1.8 kg and stops, and the cell inspector shows it emitting; an oxylite tile enclosed in rock keeps its mass; a polluted dirt tile releases polluted oxygen; polluted water gives off polluted oxygen at its surface, kilogram for kilogram; the ledgers close ([natural sublimation](#natural-sublimation)). Also runs under `--mode colony-vanilla`, its reference. |
| `falling` | A sand tile placed over gas falls: its cell reopens, it lands and closes a floor cell, and the gas is kept. |
| `terrain-order` | Within one game tick four cells are opened and closed in either order (a replacement with granite and a dig; two replacements, as a tile built and deconstructed): whatever ONI ends with, the owner holds each cell exactly when ONI holds it open (with its gas), and the gas is kept ([terrain](#terrain)). |
| `breathing` | The colony's duplicants keep full breath (above 90), oxygen is taken from the owner (more than 0.1 kg), and every original duplicant produces carbon dioxide: for each, final held CO₂ minus source held CO₂ plus the mass of its own original puffs inside the window is positive ([criterion changed by delegated user decision 2026-11-02](release-candidate-testing.md#breathing-criterion-decision-2026-11-02)). The whole-world net CO₂ change stays reported in the detail, no longer asserted. |
| `airflow` | A column of airflow tiles between water under air and thinner air passes the air but no water. |
| `electrolysis` | An electrolyzer splits stored water into oxygen and hydrogen that reach the owner. |
| `vent-overpressure` | A pump feeds a vent into air above the vent's limit: the vent stays shut and the pipe holds the gas. |
| `space-heater` | A powered space heater warms the arena's air. |
| `bottle-emptier` | A gas canister emptier releases its stored carbon dioxide into the owner, and a bottle emptier's water falls as particles into owned cells. |
| `gas-generator` | A natural gas generator burns stored methane; its carbon dioxide goes through its exhaust pipe and a vent into the owner. |
| `building-emitter` | A Fertilizer Synthesizer runs: its natural gas reaches the owner, the game's data holds [the emitted-mass table](#the-emitted-mass-table) for its handle, and the building reads the rate it emits at (10 g/s). |
| `message-edges` | Unusual forms of the game's messages: a withdrawal from a rectangle (the Pitcher Pump) takes from its rectangle only; a withdrawal from a solid tile (a Beeta mining uranium ore) takes the tile's mass and answers with it, because [a solid element's withdrawal is ONI's](#element-consumers-and-emitters); a dig of the backwall alone leaves the tile in front closed. Also runs under `--mode colony-vanilla`, its reference. |
| `germ-cleaner` | Two pools of water with food poisoning germs behind a wall; a Sanishell with its emitter on cleans the left one: it loses about 9,200 germs a cell in 33 s, the other pool keeps its germs ([germ emitters with a negative count](#germ-cleaners)). Also runs under `--mode colony-vanilla`, its reference. |
| `rephysicalized` | Needs Rephysicalized loaded first (`--extra-mod-first local/other-mods/src/Rephysicalized`); fails at once without it. Four sealed rooms: a Coal Generator in air where carbon dioxide outweighs oxygen in every cell (its oxidizer storage fills, it runs, and the oxygen credited to it is the oxygen its room lost), the same generator in thin air (it stores no oxygen its room did not lose), a wild Mealwood in the mixed air (its gas buffer fills and it does not starve), and a Polymerizer, powered and with its exhaust piped to a vent, fed petroleum from a Liquid Reservoir through a pipe (Rephysicalized's own pipe intake takes it; what the pipe lost is in the press or converted to polypropylene at 1.6 kg per kg). Also runs under ONI's own simulation (`--mode colony-vanilla`) with layered rooms, as the reference ([details](#other-mods-rephysicalized)). |
| `every-building-1` to `-4`, `every-building` | [Every building](#every-building) of the active content in four parts (or one): each built complete in a sealed room, left for 22 ticks, removed; none logs an exception or an error beyond what it logs under ONI's own simulation, the owner runs without a fault and the ledgers close. Under `--mode colony-vanilla` the same run records that baseline. |
| `every-rocket-building` | Spaced Out!: each rocket engine on a launch pad, each other rocket module on an engine and each rocket interior building inside a habitat's interior, with the same checks. |
| `every-living-1` to `-3` | Each critter, plant and geyser of the active content, spawned in the same room for 22 ticks, with the same checks. |
| `germs` | Slimelung released with polluted oxygen spreads with the gas. |
| `puft` | A puft breathes the arena's polluted oxygen out of the owner. |
| `ranch` | Sheared Dreckos and Glossy Dreckos regrow scales above 50% hydrogen by moles while Mealwood and Bristle Blossom gain maturity, then stop after dilution. |
| `ranch-cycle` | Change the hydrogen fraction four times. Observe two morphs on wet and dry perches and measure scale regrowth in an open pen. |
| `share-persistence` | Copy and retarget gas and liquid sensor settings. On both loads, check the restored selections, thresholds and port values, then switch all three outputs by dosing the cells. |
| `phase-sensors` | Compare eight sensors at trace concentrations, in vacuum and after refill, including unconfigured filters and strict equality at 0% and 100%. |
| `breathing-matrix` | Verify the contents of eight sealed air samples. Check oxygen and CO₂ pressure and fraction limits, combined toxins and recovery after changing settings. |
| `breath-recovery` | Rotate three live duplicants through CO₂, water and mixed oxygen. Measure breath loss and recovery for each. |
| `filter-retarget` | Change gas and liquid filter selections under backpressure. Free each outlet independently and audit all five pipe cells per phase. |
| `mixed-pipe-disconnected-save` | Save a broken pipe and a removed neighbour. [Load and repair twice](adversarial-testing.md#real-game-coverage), checking the mixture and closed accounts after each repair. |
| `share-sensors` | Check research and menu entries, select Hydrogen and Water through ONI's side screens, read both output ports, copy settings and change both mixtures. |
| `liquid-lock` | A flooded passage separates hydrogen and oxygen at balanced pressure. |
| `critter-air` | Spaced Out! and Aquatic. A Beeta senses CO₂ over a film. Parrotfish evaluate the oxygen mass above a pool even when another gas dominates. |
| `plant` | A wild mealwood in owned oxygen reads normal pressure and a safe atmosphere; one in thinner air beyond a wall reads low pressure. |
| `wheezewort` | A Wheezewort's gas consumer runs through the owner, and the gas it takes returns to the arena or is held by the plant. |
| `life-support` | The dev life-support building's consumer and emitter run through the owner: carbon dioxide in, oxygen out, and the emitter sees its full cell. |
| `mask-station` | An oxygen mask station fills its storage with the owner's oxygen; the arena loses what the station holds. |
| `polymer-press` | A polymer press works stored petroleum; its steam and carbon dioxide go through its exhaust pipe and a vent into the owner. |
| `oxyfern` | A wild oxyfern's consumer takes the owner's carbon dioxide. |
| `debris-heat` | Hot debris warms the owner's air through the native shadow; the energy ledger stays closed. |
| `building-melt` | A lead ladder melting (the game's melt path) gives its mass to the owner as liquid; its custody count includes pending receipts and byproduct batches. |
| `byproduct-merge` | A phase-change byproduct delivered to a cell whose first debris item was just absorbed (and awaits destruction) keeps its mass as a separate item. Focused control; not in the acceptance batches. |
| `geyser` | A steam geyser shifted to its active period erupts into the owner. |
| `rocket-exhaust` | A steam rocket engine put into its burning state (as at launch) exhausts hot steam into the owner. |
| `meteor` | A rock meteor falls through the arena's air and strikes its floor with the owner's ledgers closed. |
| `sensor` | A gas element sensor set to carbon dioxide switches on in a cell where carbon dioxide is a minority (the cell shows oxygen). |
| `filter` | A pump sends oxygen and carbon dioxide through a carbon dioxide filter: its filtered port carries only carbon dioxide, its output only oxygen. |
| `storage-ledger` | Storage beyond the reservoirs stays ONI's, every crossing is booked: a mopped puddle becomes a chunk, a pitcher-pump bottle takes its share of a pool, a demolished storage vents its gas into the owner and drops its liquid as a chunk, a released chunk and a gas canister emptier return their contents. Each time the owner's mass equals what ONI's items gained or lost, germs follow the item's disease, and a chunk or bottle has the temperature of what left. |
| `pacu` | A Pacu swims in owned liquid, accumulates exposure on dry land, recovers when returned to water and dies if exposure expires. |
| `liquid-pump` | A liquid pump in a pool sends its water through a pipe into a reservoir; pump, pipe and reservoir hold what the owner lost. |
| `reservoir-mix` | A liquid reservoir holding 60 kg of water and 20 kg of polluted water and a gas reservoir holding 6 kg of oxygen, 3 kg of carbon dioxide and 1 kg of hydrogen empty through pipes into vents: every packet holds the stored proportions (to one part in 10,000), the liquid packets are at the mixture's 305 K, what stays in the reservoirs keeps its proportions, the world receives each constituent's whole amount and the pipe accounts close ([reservoirs](mixed-pipes.md#reservoirs)). |
| `pipe-throughput` | A liquid pump feeds a reservoir whose outlet feeds a second one: over 50 pipe ticks the pump, the first reservoir's outlet and the second's intake each pass at least 95 % of a full pipe ([throughput](mixed-pipes.md#throughput)). |
| `vent-duty` | Two gas pumps on one pipe feed a gas vent in a closed room of oxygen at 1.75 kg a cell: mixed pipes carry it; over 50 pipe ticks the vent releases within 5 % of the 25.0 kg ONI's own simulation releases in this layout, no pump outlet that reads 0 g stops its pump, the room's mean stays below the vent's limit, and the pipe accounts close ([throughput](mixed-pipes.md#throughput)). Also runs under `--mode colony-vanilla`, its reference. Run last (its pumps keep running). |
| `world-germs` | Slimelung and food poisoning in one polluted-oxygen cell each follow their own rule and spread; slimelung beyond a wall in oxygen follows its rule; the germ accounts close (owner mode). |
| `germ-oracle` | With `MA_COLONY_GERM_ORACLE=1`: native code evolves six sealed single-cell cultures on the shadow (growth, over-density decay, heat death, extinction) and the owner predicts every step exactly. |
| `skimmer`, `terrarium`, `deodorizer` | A carbon skimmer, algae terrarium or deodorizer in a two-gas mixture takes only its element; outputs reach the owner or its storage. |
| `rust-deoxidizer`, `coal-generator`, `oil-refinery` | Oxygen and chlorine, exhaust carbon dioxide, or natural gas reach the owner; the mixture's other gases are kept; petroleum stays stored. |
| `electrolyzer-blocked` | An electrolyzer in a mixture above its overpressure limit takes no water and draws no power. |
| `hazards` | Duplicants in hot air, dense air and water are scalded, get popped eardrums and hold their breath. |
| `germ-exposure` | A duplicant breathing air carrying slimelung is exposed. |
| `fault-containment` | A throw injected into each per-frame owner and pipe path is contained without stopping the game's step; a last, real one faults the owner once: it and its pipes freeze, a heater built afterwards still gets power and saving is refused. Run it last in a batch. |
| `spaced-out-radiation` | Spaced Out!: a radiation lamp burning uranium ore in owned polluted oxygen fills `Grid.Radiation` of owned cells (none behind the lamp), a radiation sensor switches on, and germs seeded identically in every cell die faster where it is irradiated; no fluid mass is created or lost. |
| `spaced-out-hep` | Spaced Out!: a radbolt flies through owned oxygen into a granite wall; its path gets radiation sickness, its remaining payload arrives as hot fallout and the oxygen is intact. |
| `spaced-out-reactor` | Spaced Out!: the research reactor takes coolant water through its conduit, reacts and radiates; over-hot coolant vents into the owner and dumped spent-fuel nuclear waste reaches it. |
| `spaced-out-reactor-meltdown` | The reactor's fuel past 3000 K melts down. The whole site (owned fluid, native tiles, loose items, storage, pipe) is balanced from the moment the storage empties: every comet lands, the site gets back at least the share of the melted mass that ONI's own simulation returns (49%; the game destroys its 1 kg comet bodies) and nothing leaves afterwards; ledgers closed. Also runs under ONI's own simulation (`--mode colony-vanilla --scenario spaced-out-reactor-meltdown`) for that comparison. Run last (the reactor keeps erupting). |
| `spaced-out-engine-exhaust` | Each Spaced Out! cluster engine (CO2, sugar, hydrogen, kerosene, small kerosene, steam, biodiesel) on a launch pad in a sealed vacuum compartment, put into its burning state, exhausts its element into the owner. |
| `spaced-out-landers` | A scout lander and a landing pod descend through owned vacuum, exhausting carbon dioxide; the lander's gas and liquid cargo is jettisoned into the owner on landing. |
| `spaced-out-poi-harvest` | Oxygen, carbon dioxide, water and polluted water mined into a space hex's inventory are extracted into real gas and liquid cargo bays with exact quantities and exact pipe accounts. |
| `spaced-out-rail-gun` | A rail gun takes mixed gas and liquid through its secondary input ports into its storage, and a payload opener releases a payload's gas and liquid through its secondary output ports. |
| `spaced-out-sublimation-station` | A sublimation station turns toxic sand into polluted oxygen for the owner, and a nuclear waste chunk sublimates liquid waste into it. |
| `spaced-out-centrifuge` | A uranium centrifuge separates ore; its molten uranium leaves through the liquid pipe and vent into the owner. |
| `spaced-out-sludge-press` | A sludge press (its duplicant work completed by the scenario) splits mud into dirt and water, and toxic mud into toxic sand and polluted water; the liquids reach the owner through its pipe. |
| `spaced-out-vacuum-pocket` | Five cells of hydrogen (0.1128 kg at 319 K) at the edge of a 30 × 10 vacuum: the owner keeps running, the hydrogen is conserved and the ledgers close. Placed without sliding at the natural hydrogen pocket beside the printing pod (13 cells, as in the flow-solver fault found there, fixed in `5a4155d`); it asserts that pocket exists and that the owner keeps running. |
| `spaced-out-intakes` | A mixed gas pipe feeds an enclosed telescope and a lead suit locker (oxygen kept, the carbon dioxide dumped into the owner); a mixed liquid pipe feeds a decontamination shower, which keeps both. |
| `spaced-out-dehydrator` | A food dehydrator's byproduct water, dropped as when emptied, falls into owned cells. |
| `spaced-out-critters` | Spaced Out!: a Beeta in carbon dioxide falls asleep and its element consumer takes the gas from the owner (receipts equal the owner's loss); a gas Staterpillar absorbs the arena's carbon dioxide into its storage and its connector pushes it through a pipe to a vent, and a liquid Staterpillar does the same with a pool's water; owner, pipe, creature and vent keep every kilogram. |
| `spaced-out-plants` | Spaced Out!: the swamp harvest, worm, super worm, filter, cylindrica, wine cups, toe and critter trap plants read normal pressure and a safe atmosphere in owned oxygen, a wrong atmosphere in hydrogen and (the pressure-sensitive ones) low pressure in thin air; the filter plant's consumer takes oxygen from the owner and a digesting critter trap plant vents its hydrogen into it. |

<a id="every-building"></a>
### Every building

The Fertilizer Synthesizer's fault ([1.13.7](playtest-1.13.7.md)) needed no
input and no power: the building only had to stand in an owned colony, and
no scenario had ever placed one. `every-building`, `every-rocket-building`
and `every-living` place everything, one subject at a time
(`ColonyScenarios.EveryBuilding.cs` and its two neighbours):

- **The room.** 16 × 12 cells of oxygen at 300 K over a granite floor, sealed
  like every arena. Between subjects the room's objects are removed and every
  cell that changed is replaced, so no subject meets what another left.
- **A subject's 22 ticks.** Built complete with the game's own
  `BuildingDef.Build` (a critter, plant or geyser instantiated as the game
  spawns it), left for 22 owner ticks, so each 200 ms, 1 s and 4 s update of
  its components runs at least once, then destroyed. Three more ticks belong
  to it, for what its removal logs.
- **What counts.** Every exception, error and assertion the game logs in that
  window (`Application.logMessageReceived`), reduced to a signature: the kind,
  the first line without its digits, the first game frame of the trace. A
  building that removes itself in the window, or does not fit the room, is
  recorded the same way.
- **The baseline.** Some subjects log an error wherever they are placed like
  this, with or without the mod (a geyser prefab without its configuration,
  an ice sculpture that melts at 300 K). The same scenario under
  `--mode colony-vanilla` records what each logs under ONI's own simulation;
  those signatures are `EveryBuildingBaseline` in the source, and the mod's
  run fails on anything beyond them. Regenerate the table from the
  `every-*.json` reports of the vanilla runs when a game build changes it.
- **Rockets.** A rocket module built alone has no craft, and a rocket
  interior building outside a rocket has no circuit: ONI's own circuit
  manager then throws at every frame, also without the mod. They are built
  where they belong by `every-rocket-building`, through the player's own
  construction commands (`LaunchPad.AddBaseModule`,
  `ReorderableBuilding.AddModule`) and removed through
  `ReorderableBuilding.RemoveModule`.
  The base game's own modules (a colony without Spaced Out!) stand on the
  ground or on the module below, so the room pass builds them: an engine
  alone, any other module on a steam engine that is removed after it.

A subject is idle in its 22 ticks: it has no power, no inputs and no
duplicant. What a building does when it runs stays with the scenarios that
run it.

At the end of every harness run the owner's actors are also counted against
the game (`ColonyActors.GameCensus`, `ActorCensus` in the report): every
`ElementConsumer`, `ElementEmitter` and `BuildingElementEmitter` of the game
that holds a simulation handle must be run by the owner, as a consumer or an
emitter as it is, for that component, and no two may share a handle. A
mismatch fails the run. On the user's Cycle 130 colony the game holds 42
consumers and 19 emitters and the owner runs exactly those.

### Floor arenas

`--floor f1..f5` runs one fixed comparison arena of
[docs/base-game-floor.md](base-game-floor.md) instead of scenarios
(`managed/MixedAtmospheres.Oni/FloorArenas.cs`): under the owner
(`--mode colony-owner`) or under ONI's own simulation (`--mode colony-vanilla`,
where the owner never starts). The arena is carved nine cells right of the
printing pod, after the plants, critters and debris the world left there are
removed (they keep their own temperature and would exchange heat with the
gas; the record counts them, and what their removal drops goes at the fill),
filled two ticks later (oxygen from the ideal-gas law at the
stated pressure, liquid as full cells at the catalogue's reference density at
1 atm, `ma_oni_colony_liquid_density`) and released by the protocol. Every
200 ms tick's published game data is sampled for the arena's interior into
`floor-<id>.txt`, with `floor-<id>.json` holding the event ticks, the placed
masses and each sampled element's properties read from the game.
`tools/floor_metrics.py floor-<id>.json` computes the protocol's metrics.
Numbers only: no saves or captures are kept.

Owner samples use `ma_oni_colony_sample`: requested-cell compositions from one
completed physical world, its projected binary32 temperatures, source status
and full booked fluid-plus-reservoir mass. Unlike the presentation table it
retains material whose EOS projection was refused and flags that refusal.
Records include frame/time stamps and audit counters, so repeated observations,
conversion flows and actual omissions can be distinguished. The exporter uses
the native published temperatures for solid cells. This is optional fixture
instrumentation; ordinary readers, physics, settings and checkpoint bytes are
unchanged. Earlier per-cell owner samples remain provisional until rerun.

## Verification

- `ma_oni_colony_tests` (CTest `oni_colony_owner`): a made-up asteroid with
  rock, a pool, gases and open sky; transfers with receipts, heat, the space
  sink, projection, composition, suppression, a dig and a build, ledger closure,
  exact checkpoint continuation, and rejection of a different catalogue or a
  corrupt image.
- In game (Linux, Terra seed 147147): `tools/oni_headless.py run --mode
  colony-owner --frames N` starts a normal new colony and passes after N owner
  frames without a fault; `--save-colony` also saves through ONI's ordinary save,
  and `--mode colony-owner-load --load-save <file>` loads it in a fresh process.
- To exercise the existing-colony dialog, run `--mode colony-vanilla
  --scenario vent-duty --save-colony` on Linux. Load the resulting
  `colony-vanilla.sav` with `--mode colony-owner-load --load-save <file>
  --save-colony` and either `--vanilla-choice enable` or `--vanilla-choice keep`.
  Keep the same DLC and world mods. The first choice checks for a fresh
  owner, no starting oxylite and balanced mixed pipes. The second checks
  that ONI advances and saves without the owner. Load the converted
  `colony-owner.sav` without a choice and with `--reload-in-process` to
  check the saved owner twice.
  Both choices passed on Linux 766861 with all packs and Expanded Outer
  Worlds at `SNDST-C-147147-0-V9-B7ASTARF8`. The nine-world import took
  3.7 kg from seven pipe cells. The pump delivered its remaining 0.4 kg
  through the dispenser. The pipe accounts balanced, both restores matched
  the frame 18 save, and the original ONI file was unchanged.
- Save controls (environment, colony-owner modes): `MA_COLONY_SAVE_CONTROL`
  runs, from half the frames (with a scenario: at `MA_COLONY_SAVE_FRAME`) and
  in order, `save` (an ordinary paused save of whatever is in flight),
  `particle` (a known CO2 parcel in flight at an ordinary paused save,
  `particle.sav`), `autosave` (the game's own `GameClock.DoAutoSave` path while
  the colony runs) and `io-failure` (a save whose destination is a directory:
  the write fails, nothing is left there and the owner keeps running).
  `MA_COLONY_CONTINUATION_FRAMES=N` holds the sim tick after each of the first
  N positive frames following a restore and records the owner image hash at
  exactly restored + k, per session of a menu reload.

## Diagnostics

Bounded prepared-colony replay, 2026-10-23: the immutable `b36ed23` native pair
with the pinned managed output path restored `base-trace-144` (refused since the 2026-10-27 nitrogen removal) unchanged at
owner frame 32 (saved physical profile 18). It completed 4,351 further frames,
to counter 4,383, then the flow watchdog exceeded eight seconds before frame
4,384. The run stopped at that first severe stall; its complete private
65,913,344-byte version-18 world dump passed the MAC checksum and was handed
to the solver worker. The game process group's termination was verified.
The ten-cycle check remains pending this shorter check.

This was a LOW-lock diagnostic replay with concurrent HIGH-lock work and
stage/watchdog instrumentation, **not performance acceptance**. The sampled
owner mean/p95/max was 339.119/821.478/2320.494 ms (4,309 samples); polled
observed spacing was 412.109/903.235/3509.717 ms (4,308 intervals, averaged
across missed counters). These completed-frame statistics exclude the
unfinished flow that exceeded eight seconds. No fault or skipped relaxation
was reported before termination; no separate fallback counter is exposed.
Maximum relative mass/energy errors were 6.641e-15/5.236e-17, trace sink
1.309969e-6 kg and 0.962829 J, with 71,836 rejected attempts. No profile
migration, numerical setting change or ten-cycle pass is implied.

Owner telemetry and the overall validation report are replaced atomically so
concurrent measurement readers see complete documents. A fault writes its final
state/error and last completed-frame counters before validation stops; it does
not leave a success-looking report from the previous frame.

Environment variables of the game process (the harness passes them through):

- `MA_COLONY_FLOOR_ADMISSION_DUMP=path`: F4 writes a private `MAFLRQ01`
  marker describing its exact requested binary32 fill and border. Before native
  UpdateData, the backend waits for either raw native array to match every
  requested tuple and writes both arrays once, without edits. The fresh-path
  `MAFLPR01` capture stores six u32 geometry fields, u64 native ticket, binary64
  step seconds, u32 matching-array mask and count, then each u32 public cell
  and both arrays' u32 element/float mass/float temperature. The request has
  the same geometry, u32 count and one such tuple per cell. Missing matching
  input is not admission; this diagnostic establishes no floor pass or owner
  heat alignment by itself. Leave it unset in timing runs.
- `MA_COLONY_KERNEL3=1`: explicitly request the diagnostic flag-4 game kernel
  for a **new** colony. It is exclusive with `MA_COLONY_GAME_FLOOR=1` and
  requires native capability `ma_oni_colony_game_kernel_version() == 1`;
  older bundles refuse it clearly. Normal defaults are unchanged. Loads ignore
  both new-colony selectors and restore the save's recorded flags/timestep.
  The backend's implementation and acceptance are separate solver work; this
  selector does not establish a new-profile or performance pass.
- `MA_COLONY_TRANSFER_DUMP=path`: on an individual fluid-transfer failure,
  write the exact pre-edit material/world image and a `path.request` sidecar.
  Both paths must be fresh; existing evidence is never overwritten. The world
  has the same material-record/timestep/checkpoint framing as flow dumps.
  The little-endian `MATREQ01` request contains failed frame (u64), actual
  config flags and topology (u32 each), local cell and registry species (u64),
  injection and passive-observation flags (u32), binary64 mass and temperature,
  then passive count (u32) and identity/quantity pairs (u64/binary64).
  This captures failures before flow, including legacy trace extraction faults.
  Verify both files and the checkpoint checksum before replay. Capture failure
  leaves the original owner fault intact. Successful frames do no capture work;
  physical arithmetic and checkpoint bytes are unchanged. Leave it unset for
  timing runs. Owner reports also expose actual config flags and maximum step;
  do not infer a saved profile from a fixture name (pipe controls use flags 1).
- `MA_COLONY_FAULT_DUMP=path`: on a failing flow step, write the material
  records and the world before that step; the scratch benchmark loads it.
- `MA_COLONY_DUMP_FRAME=n` (with the path): also write the world before frame
  n's flow.
- `MA_COLONY_RELEASE_DUMP=path`: fixed F1/F3/F5 owner fixtures atomically publish
  a geometry-bound gate marker before queuing removal. The owner writes a
  private material/world dump immediately before the first fully open flow,
  once per session, with frame/time in the log. The path must be fresh; malformed
  markers, failed writes and geometry mismatches fail the diagnostic. Other
  scenarios produce no release capture. It changes no fixture, physics,
  checkpoint or solver setting; leave it unset for timing runs. Verify the
  completed dump's MAC checksum before reference work and keep it private.
  This is before fluid advance but **after the owner applies terrain edits**.
  Opening a gas-filled room immediately refills new cells from its neighbours;
  the F1 image therefore already holds 6.25% of the gas in the divider. These
  captures are game intermediate states, not frozen-protocol initial worlds.
  They may support exact replay of that suffix, but must not seed initial-state
  oracle comparisons. F3/F5 also include pre-release evolution; reconstruct
  resolved starts from the fixed protocol and runtime catalogue instead.
- `MA_COLONY_SLOW_DUMP=s` (with the path): also write the world before the
  first flow step still running after s seconds (a watchdog, so a step that
  never finishes is caught).
- `MA_COLONY_STAGE_LOG=1`: every tenth owner frame, each stage's wall time and
  the frame's edit counts (in the run's `Player.log`); every fiftieth, the
  session's [natural sublimation](#natural-sublimation) totals.
- `MA_COLONY_REJECT_LOG=1` (`=2` also one line per event): the game kernel's
  "rejected attempts" are pressure refinements of the flow stage (the counter is
  the deepest region's refinement count per kernel advance). This logs, per
  advance, how many were caused by each criterion (component pressure solve
  failure, unconverged pressure, negative or non-finite pressure, or a cell's net
  swept volume above 0.4 cell), the worst offending owner-grid cell with its
  swept-volume ratio and the rejected trial interval. Events are recorded only
  while it is set; it changes no arithmetic, timestep or saved byte
  (`native/src/mac_game/reject_log.hpp`).
- `MA_COLONY_PACING_LOSS_LOG=1`: bounded aggregates for each 50 owner-frame
  window, including its first/last target frame. Records raw positive offered
  time, the existing 0.2 s cap loss, final admitted time, busy pacing loss and
  other guard loss separately. Load, continuation and callback readiness
  refusals count as other guard loss. Nested calls, exceptions and accounting
  overflow have separate counters. The observer is absent when unset and
  changes no timestep, pacing fence or saved data; it does not recover lost
  time. Compare windows 151–200, 201–250 and 251–300 for the warmed interval.
- `MA_COLONY_PUBLICATION_LOG=1`: each managed publication's view copy, snapshot
  capture, overlay, receipts, actors, retirement and presentation hand-off in
  milliseconds, plus the presentation copy and pacing CPU time separately.
  Nonempty receipt deliveries also split native copying, dispatch, byproduct
  creation, event appending, acknowledgement and managed settlement; empty
  copies over 0.1 ms are logged separately.
  Positive native-frame submissions record actor queuing and time since the
  first observed completion; first completion observations record time since
  the matching submission and owner advance time. Submission targets are
  numbered independently of the last observed completion: the next tick can
  be queued before the previous completion is published. Discard unmatched
  startup observations or aggregated timesteps when comparing latencies. Use with the
  stage log to locate work between owner advances; logging changes timing.
- `MA_COLONY_COPY_CONTROL=1`: compare pinned output-array copies against the
  previous array-marshalling path, byte for byte on matching completed frames
  (up to 64 frames). `colony-owner.json` records view/reading comparison counts
  and publications that changed between the paired calls. This adds copying
  work and is excluded from speed measurements.
- `MA_COLONY_MARSHALLED_OUTPUT=1`: benchmark the previous output-array binding
  with the same package and physical profile. Otherwise blittable output
  arrays stay pinned for the duration of the native copy. This changes no
  solver setting or saved data.
- `MA_COLONY_UNCACHED_VIEWS=1`: benchmark complete fluid-view copies on every
  publication with the same package and saved physical profile. Status and all
  other publication work run in either mode.
- `MA_COLONY_VIEW_CACHE_CONTROL=1`: compare reused views with a complete copy,
  byte for byte on matching native session/frame pairs (up to 512 comparisons).
  `colony-owner.json` records copy, hit, comparison and changed-frame counts.
  This adds copying and is excluded from speed measurements.
- `MA_COLONY_MARSHALLED_RECEIPTS=1`: benchmark the previous receipt-array
  binding with the same package and saved physical profile.
- `MA_COLONY_RECEIPT_COPY_CONTROL=1`: compare pinned receipt prefixes against
  the previous binding before acknowledgement (up to 128 nonempty and 64 empty
  queues). The owner report records comparison, entry and growth counts. This
  adds copying and is excluded from speed measurements. It also records paired
  native-call durations and compared-prefix sizes. Timing excludes the byte
  comparison; the two calls share one live queue, with no acknowledgement
  between them. Queue-lock contention and first-call warm-up remain visible.
- `MA_COLONY_DUPE_LOG=1`: every 150 owner frames, each duplicant's breath,
  health, calories and stress with the air at its cell and the cell above
  (mass, composition, breathability), and the prepared base's machines.
- `MA_COLONY_HEAT_LOG=1`: each heat or mass change ONI's native update made to
  an owned cell (its cell, element, mass, temperatures, booked joules), and
  each native item chunk in contact with one (its temperature and heat
  capacity); for small arenas, since it writes lines every frame.
- `MA_COLONY_TERRAIN_LOG=1`: every queued terrain edit, its cell and source
  (managed, shadow close/open, or waiting with the refusal).
- `MA_COLONY_GAME_FLOOR=1`: new colonies run the game-floor profile (test runs
  only until the profile is selected).

A failing transfer names its cell and the cell's contents in the fault.
