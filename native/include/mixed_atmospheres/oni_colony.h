#ifndef MIXED_ATMOSPHERES_ONI_COLONY_H
#define MIXED_ATMOSPHERES_ONI_COLONY_H
#include "oni_backend.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Colony owner (docs/colony-owner.md): one MacClosedWorld owns every gas and
 * liquid of one asteroid, with one species per catalogue material. Values the
 * game has arrive at runtime in MAOniColonyMaterial; nothing from the game is
 * compiled in. Every size and version field must match exactly. Calls are
 * serialized internally. A positive native frame hands its timestep to the
 * owner's solver thread and returns; the frame's result publishes when that
 * step completes. */
#define MA_ONI_COLONY_ABI_VERSION 1U
/* Spaced Out! packs the asteroids into one often-wide rectangle. Allow the
 * importer's full side length while bounding storage by the total area. */
#define MA_ONI_COLONY_MAXIMUM_SIDE 4096U
#define MA_ONI_COLONY_MAXIMUM_CELLS 1048576U
#define MA_ONI_COLONY_PHYSICS_CONDUCTION 1U
/* The saved base-game accuracy-floor profile (docs/base-game-floor.md), with
 * its booked trace sink. New colonies only; a restored colony keeps the
 * profile its save holds. */
#define MA_ONI_COLONY_GAME_FLOOR 2U
/* Explicit new-colony diagnostic kernel; exclusive with GAME_FLOOR. */
#define MA_ONI_COLONY_GAME_KERNEL 4U
/* With GAME_KERNEL only: create game profile 6 (heat mixing 8), the default
 * for new colonies (docs/completion-plan.md#amendments): core25 with the
 * default boil-only phase rule, core24 when evaporation below boiling is on. */
#define MA_ONI_COLONY_GAME_SURFACE 8U
/* With GAME_KERNEL|GAME_SURFACE: complete persisted activity integration,
 * profile9/core28. Older callers using flags13 keep profile8. */
#define MA_ONI_COLONY_GAME_ACTIVITY 16U

typedef struct MAOniColonyMaterial {
    uint32_t struct_size, abi_version;
    int32_t element_hash;
    uint32_t native_index;
    uint32_t phase; /* 1 gas, 2 liquid */
    uint32_t reserved;
    double molar_mass_kg_per_mol, specific_heat_j_per_kg_k, conductivity_w_per_m_k, density_kg_per_m3;
    double low_temperature_k, high_temperature_k;
    int32_t low_target, high_target, low_byproduct, high_byproduct;
    double low_byproduct_fraction, high_byproduct_fraction;
    char id[64]; /* element id, UTF-8, NUL-terminated */
} MAOniColonyMaterial;

typedef struct MAOniColonyConfig {
    uint32_t struct_size, abi_version, flags, vacuum_index;
    uint32_t grid_width, grid_height;       /* the game's public grid */
    uint32_t offset_x, offset_y, width, height; /* the owned asteroid rectangle */
    double gravity_m_per_s2, maximum_timestep_s;
} MAOniColonyConfig;

/* Read-only coordinates for explicit moving parcels. Potential energy uses
 * core-local y: public cell centre height is
 * ((public_cell / grid_width) - offset_y + 0.5) * cell_height_m.
 * Read all fields from one completed publication; no live setting changes.
 * Caller sets struct_size/abi_version and reserved=0. Other input fields are
 * ignored; failure leaves the complete output unchanged. */
typedef struct MAOniColonyParcelContext {
    uint32_t struct_size, abi_version, flags, reserved;
    uint64_t session;
    uint32_t grid_width, grid_height, offset_x, offset_y, width, height;
    double cell_width_m, cell_height_m, gravity_m_per_s2;
} MAOniColonyParcelContext;
MA_ONI_API uint32_t ma_oni_colony_parcel_context_version(void);
MA_ONI_API MAOniResult ma_oni_colony_copy_parcel_context(MAOniColonyParcelContext*);

/* One public cell of the owned rectangle at import, row-major from the bottom. */
#define MA_ONI_COLONY_SOLID 0U
#define MA_ONI_COLONY_FLUID 1U
#define MA_ONI_COLONY_SPACE 2U
/* Germs (docs/colony-owner.md#germs): a disease is ONI's disease index + 1,
 * 0 for none; counts are ONI's germ counts. */
typedef struct MAOniColonyCell {
    uint32_t native_index; /* element index; ignored for solids */
    uint32_t kind;
    float mass_kg, temperature_k;
    uint32_t disease; int32_t disease_count;
} MAOniColonyCell;

typedef struct MAOniColonyStatus {
    uint32_t struct_size, abi_version, state /* 0 off, 1 running, 2 faulted */, species;
    uint64_t session, completed_frames, native_ticket, substeps, rejected_attempts, start_thread, solver_thread;
    uint64_t committed_transfers, committed_heat, receipts_pending;
    uint64_t opened_cells, closed_cells;
    double time_seconds, last_frame_seconds, last_advance_ms, maximum_advance_ms;
    double maximum_relative_mass_error, maximum_relative_energy_error;
    double reservoir_kg, space_sink_kg, injected_kg, extracted_kg;
    /* Native bodies and actors meeting owned cells (docs/colony-owner.md#native-bodies). */
    double native_heat_j, native_mass_in_kg, native_mass_out_kg;
    uint64_t native_changes;
    /* Last frame's wall time by stage: terrain, heat, transfers, flow, space
     * sink, ledger check and publication. */
    double stage_ms[6];
    /* Phase change: liquid evaporated and vapour condensed, and frames whose
     * relaxation was skipped (it would have lowered entropy). */
    double evaporated_kg, condensed_kg;
    uint64_t skipped_relaxations, reserved_count;
    double released_kg; /* from the reservoir back into the asteroid */
    double converted_kg; /* fluid converted to another identity (byproducts leave as debris) */
    double settled_kg;   /* immiscible liquid exchanged by buoyant settling */
    /* Removed by the saved game profile's trace sink (its own ledger term,
     * apart from the space sink): mass and U+K+G. */
    double trace_sink_kg, trace_sink_j;
    char error[256];
} MAOniColonyStatus;

/* Game-facing projection of one public cell of the latest completed frame. */
#define MA_ONI_COLONY_VIEW_GAS 1U
#define MA_ONI_COLONY_VIEW_LIQUID 2U
#define MA_ONI_COLONY_VIEW_OWNED 4U
typedef struct MAOniColonyCellView {
    uint32_t element_index; /* dominant constituent of the dominant phase, or vacuum */
    uint32_t flags;
    float mass_kg;          /* mass of the dominant phase */
    float temperature_k;
    float pressure_pa;
    float liquid_fraction;  /* liquid volume / cell volume */
    uint32_t disease; int32_t disease_count; /* the cell's most numerous germ */
} MAOniColonyCellView;

/* Transfers commit at the start of the next native frame. Injection adds the
 * element at the cell (or the nearest open cell within two); extraction takes
 * up to the mass from the open cells within the radius, nearest first. */
#define MA_ONI_COLONY_INJECT 1U
#define MA_ONI_COLONY_EXTRACT 2U
/* The whole gas or liquid mixture (native_index ignored): the cells' totals of
 * that phase within the radius, nearest first, each split over its
 * constituents by mass. A receipt per constituent, with the same callback. */
#define MA_ONI_COLONY_EXTRACT_GAS 3U
#define MA_ONI_COLONY_EXTRACT_LIQUID 4U
/* Flag on an extraction kind: the callback is an element consumer's handle;
 * receipts keep the flag. */
#define MA_ONI_COLONY_CONSUMER 0x100U
/* Flag on an injection without a callback: a comet's exhaust. With a game
 * activity profile (9-11), exhaust whose cell is vacuum (no mass), not open
 * sky itself, and joined through vacuum cells to open sky leaves through the
 * space sink at once: booked as injected and space-sunk, nothing enters the
 * world (docs/colony-owner.md#open-sky). Saves keep it as a plain injection. */
#define MA_ONI_COLONY_COMET_EXHAUST 0x200U
/* Receipt only: a solid byproduct of a conversion for the game to spawn as
 * debris at public_cell; callback holds the element hash. */
#define MA_ONI_COLONY_BYPRODUCT 5U
/* An injection brings disease_count germs of its disease; an extraction's
 * receipt returns the most numerous germ the removed mass carried. */
typedef struct MAOniColonyTransfer {
    uint32_t public_cell, native_index, kind, radius;
    int32_t callback; uint32_t disease;
    double mass_kg, temperature_k, disease_count;
} MAOniColonyTransfer;
typedef struct MAOniColonyReceipt {
    uint64_t sequence, completed_frame;
    int32_t callback; uint32_t kind, native_index, public_cell;
    float mass_kg, temperature_k; /* binary32 compatibility projection; precise sidecars retain original parcels */
    uint32_t disease; int32_t disease_count;
} MAOniColonyReceipt;
/* Profile9 only: reserved=1 denotes passive solid-conduction provenance.
 * It books heat without waking a region. Actual body/contact heat separately
 * supplies a touch. Other profiles require reserved=0. */
#define MA_ONI_COLONY_HEAT_PASSIVE 1U
typedef struct MAOniColonyHeat { uint32_t public_cell, reserved; double joules, maximum_temperature_k; } MAOniColonyHeat;
/* Terrain changes commit at the start of the next native frame, before
 * transfers. Opening a solid cell (digging) makes it vacuum and refills it
 * from its gas neighbours at their pressure; closing a fluid cell (building)
 * displaces its contents into its open neighbours. */
#define MA_ONI_COLONY_OPEN 1U
#define MA_ONI_COLONY_CLOSE 2U
/* An airflow tile: the cell passes gas but no liquid (docs/colony-owner.md#airflow-tiles). */
#define MA_ONI_COLONY_BLOCK_LIQUID 3U
#define MA_ONI_COLONY_PASS_LIQUID 4U
/* ONI's element replacement with a fluid: the cell's fluid is removed (booked
 * as extracted) before the placed fluid arrives. */
#define MA_ONI_COLONY_CLEAR 5U
typedef struct MAOniColonyTerrain { uint32_t public_cell, kind; } MAOniColonyTerrain;

MA_ONI_API uint32_t ma_oni_colony_abi_version(void);
MA_ONI_API uint32_t ma_oni_colony_game_kernel_version(void);
/* Actual registered-world membership, row-major in the owner's rectangle:
 * 0 outside every world, 1 inside a world (including its solid terrain).
 * Caller fences the game submitter and sends this after start/restore, before
 * the first native shadow, and after a world layout change. Validation is
 * atomic; an open owner cell cannot be abandoned except during retirement.
 * This metadata changes no fluid inventory, time or checkpoint bytes. */
MA_ONI_API uint32_t ma_oni_colony_world_mask_version(void);
MA_ONI_API MAOniResult ma_oni_colony_set_world_mask(const uint8_t*, uint32_t count);
/* Replace the sorted public cells ONI currently exposes to space. Empty clears
 * the additional vent faces. This affects gas drag only, never custody. */
MA_ONI_API MAOniResult ma_oni_colony_set_vent_cells(const uint32_t*, uint32_t count);
/* Face forces (docs/face-forces.md): handles another mod's building holds
 * on cell faces, a fan's push for example. The force on the fluid of the
 * face between public_cell and its neighbour at (dx, dy), exactly one of
 * (1,0), (-1,0), (0,1), (0,-1) with y upwards, is
 *   F = A * stall_pressure_pa * clamp(1 - u / free_speed_m_per_s, 0, 1)
 * along (dx, dy), u being the fluid's velocity through the face that way.
 * It acts in every owner frame from the next one until the handle is set
 * again or closed. Its impulse is an external load and its work an external
 * energy input, both in the owner's accounts. Nothing is saved: a restored
 * colony has no handles, and every handle ends when the owner stops or
 * faults. None of these calls waits for an owner frame or takes the
 * backend's lifecycle lock; they may come from any thread. */
MA_ONI_API uint32_t ma_oni_colony_face_force_version(void); /* 1 */
/* 1 while a healthy colony owner runs and applies face forces, else 0. */
MA_ONI_API uint32_t ma_oni_colony_face_forces_active(void);
/* A new handle (never 0) with no force yet; 0 while not active. */
MA_ONI_API uint32_t ma_oni_colony_face_force_open(void);
#define MA_ONI_FACE_FORCE_UNKNOWN 0U /* no such handle: nothing changed */
#define MA_ONI_FACE_FORCE_SET 1U
#define MA_ONI_FACE_FORCE_INVALID 2U /* a step that is not a unit step, or a strength outside its range */
/* stall_pressure_pa is 0..10000 and free_speed_m_per_s 0..100; with either
 * below 1e-9 the handle applies no force and stays open. A cell outside the
 * colony rectangle, a neighbour outside it or solid, and a face closed to
 * flow are not errors: the handle is set and no force acts while that lasts. */
MA_ONI_API uint32_t ma_oni_colony_face_force_set(uint32_t handle, int64_t public_cell, int32_t dx, int32_t dy,
    double stall_pressure_pa, double free_speed_m_per_s);
/* Stops and forgets the handle; unknown handles are ignored. */
MA_ONI_API void ma_oni_colony_face_force_close(uint32_t handle);
/* Joules the handle's force did on the fluid in the owner frames completed
 * since the previous call (or since it was opened): the work the owner's
 * energy ledger booked, negative when fluid is driven backwards through
 * the face. 0 for an unknown handle. */
MA_ONI_API double ma_oni_colony_face_force_take_work(uint32_t handle);
/* Dynamic cluster-world boundary metadata. The caller holds the game
 * submitter; this waits for the owner and atomically replaces only the named
 * space flags. No inventory or physical time is changed. These flags already
 * belong to the owner checkpoint. */
MA_ONI_API uint32_t ma_oni_colony_cluster_world_version(void);
MA_ONI_API MAOniResult ma_oni_colony_set_space_cells(const uint32_t*, uint32_t count, uint32_t space);
/* Rocket retirement, native submitter fenced throughout. Prepare validates a
 * bounded rectangle (1..4096 cells) and builds an EXACT transient MARET001
 * inventory before changing the owner. Copy/validate/allocate the destination
 * first, then commit. A changed publication or queued work refuses commit.
 * Committed cells remain quarantined until the game has freed its native grid
 * slot and closed the empty owner cells; finish then releases quarantine.
 * Saves refuse during quarantine. No new persistent checkpoint fields. */
MA_ONI_API uint32_t ma_oni_colony_retirement_version(void);
MA_ONI_API MAOniResult ma_oni_colony_prepare_retirement(uint32_t origin,uint32_t width,uint32_t height,uint64_t* token,uint32_t* bytes);
MA_ONI_API MAOniResult ma_oni_colony_copy_retirement(uint64_t token,uint8_t* buffer,uint32_t capacity,uint32_t* bytes);
MA_ONI_API MAOniResult ma_oni_colony_commit_retirement(uint64_t token);
MA_ONI_API MAOniResult ma_oni_colony_cancel_retirement(uint64_t token);
MA_ONI_API MAOniResult ma_oni_colony_finish_retirement(uint32_t origin,uint32_t width,uint32_t height);
MA_ONI_API MAOniResult ma_oni_colony_start(const MAOniColonyConfig*, const MAOniColonyMaterial*, uint32_t material_count,
    const MAOniColonyCell*, uint32_t cell_count, MAOniColonyStatus*);
MA_ONI_API MAOniResult ma_oni_colony_restore(const MAOniColonyConfig*, const MAOniColonyMaterial*, uint32_t material_count,
    const uint8_t* image, uint32_t image_bytes, MAOniColonyStatus*);
MA_ONI_API MAOniResult ma_oni_colony_status(MAOniColonyStatus*);
MA_ONI_API MAOniResult ma_oni_colony_copy(MAOniColonyStatus*, MAOniColonyCellView*, uint32_t capacity);
/* Exact publication cache: status always refreshes as with copy(). When the
 * previous successful copy has this session/frame, leaves views untouched
 * and sets copied=0; otherwise copies the complete views and sets copied=1.
 * A new session invalidates the cache, including a restored equal frame. */
MA_ONI_API MAOniResult ma_oni_colony_copy_changed(uint64_t session, uint64_t completed_frame,
    MAOniColonyStatus*, MAOniColonyCellView*, uint32_t capacity, uint32_t* copied);
/* Constituents of one public cell: native element indices and masses. */
MA_ONI_API MAOniResult ma_oni_colony_composition(uint32_t public_cell, uint32_t* native_indices, double* masses_kg,
    uint32_t capacity, uint32_t* count);
MA_ONI_API MAOniResult ma_oni_colony_queue_transfers(const MAOniColonyTransfer*, uint32_t count);
MA_ONI_API MAOniResult ma_oni_colony_queue_heat(const MAOniColonyHeat*, uint32_t count);
MA_ONI_API MAOniResult ma_oni_colony_queue_terrain(const MAOniColonyTerrain*, uint32_t count);
/* Full census immediately after managed inputs for one positive native frame.
 * Native assigns the FIFO submission sequence; the immutable timestep binds
 * that packet to its actual native ticket. seconds=0 refreshes lifecycle census
 * without consuming any positive packet. Public-cell lists may be empty. */
typedef struct MAOniColonyActivityState {
    uint32_t struct_size, abi_version;
    uint64_t session, last_committed_sequence, next_submission_sequence, pending_head_sequence;
    double pending_head_seconds;
    uint32_t pending_frames, enabled; /* unclaimed restored packets; requested policy incl queued toggle */
} MAOniColonyActivityState;
typedef struct MAOniColonyActivityCell {
    uint32_t public_cell, actors;
    double last_activity_s, pending_s, next_remote_s;
} MAOniColonyActivityCell;
MA_ONI_API uint32_t ma_oni_colony_activity_version(void);
MA_ONI_API MAOniResult ma_oni_colony_queue_activity(uint64_t session,double seconds,
    const uint32_t* actor_cells,uint32_t actor_count,const uint32_t* touched_cells,uint32_t touched_count,uint64_t* sequence);
/* Claims the next restored packet for resubmission, retaining its saved actor
 * inputs and census. No native frame or physics is consumed by this call. */
MA_ONI_API MAOniResult ma_oni_colony_claim_activity_frame(uint64_t session,uint64_t sequence,double seconds);
/* session=0 sets the next-colony policy before start. Otherwise queues a saved
 * policy change at the next frame or zero-time lifecycle flush. */
MA_ONI_API MAOniResult ma_oni_colony_set_activity_tiers(uint64_t session,uint32_t enabled);
MA_ONI_API MAOniResult ma_oni_colony_copy_activity(MAOniColonyActivityState*);
/* Read-only coverage/control observation of 1..4096 sorted unique cells from
 * one pinned publication. session=0 accepts the latest frame; otherwise an
 * advanced session/frame returns BUSY without modifying either output. */
MA_ONI_API MAOniResult ma_oni_colony_sample_activity(uint64_t session,uint64_t frame,
    const uint32_t* cells,uint32_t count,MAOniColonyStatus*,MAOniColonyActivityCell*);
MA_ONI_API MAOniResult ma_oni_colony_copy_receipts(MAOniColonyReceipt*, uint32_t capacity, uint32_t* count);
/* Every unacknowledged receipt, ignoring the readers' pinned frame
 * (ma_oni_colony_show_frame): a census, never a delivery. */
MA_ONI_API MAOniResult ma_oni_colony_copy_pending_receipts(MAOniColonyReceipt*, uint32_t capacity, uint32_t* count);
MA_ONI_API MAOniResult ma_oni_colony_ack_receipts(uint64_t through_sequence);
/* Byproduct batches (docs/colony-owner.md#byproduct-batches): solid
 * byproducts of one cell and element gather, already extracted, until they
 * weigh 1 g or have waited 10 s of owner time, then leave as one BYPRODUCT
 * receipt. release (with the native submitter paused, e.g. at the save
 * barrier) turns every pending batch into a receipt of the current frame;
 * released counts them. copy reports the pending batches as receipts with
 * sequence 0 and completed_frame the frame of their latest byproduct (a
 * census; never delivered or acknowledged); count is the number pending.
 * version is 1. No checkpoint bytes or solver arithmetic change. */
MA_ONI_API uint32_t ma_oni_colony_byproduct_batch_version(void);
MA_ONI_API MAOniResult ma_oni_colony_release_byproducts(uint32_t* released);
MA_ONI_API MAOniResult ma_oni_colony_copy_byproduct_batches(MAOniColonyReceipt*, uint32_t capacity, uint32_t* count);
/* Optional exact adapter receipts. Enable before any outstanding receipts;
 * start/restore resets this opt-in. Repeating the current mode is harmless.
 * Size-query/copy by legacy sequence; bytes=0 means no sidecar (e.g. a solid
 * byproduct). Ack retires both representations together. Undersized buffers
 * fail without consuming the receipt. Wire format: docs/mixed-pipes.md.
 * No solver settings, checkpoint bytes or legacy receipt layouts change. */
MA_ONI_API MAOniResult ma_oni_colony_enable_precise_receipts(uint32_t enabled);
/* Highest optional receipt wire capability; durable jobs require version2
 * before any queue submission. Other clients retain MARECP01 sidecars. */
MA_ONI_API uint32_t ma_oni_colony_precise_receipt_version(void);
MA_ONI_API MAOniResult ma_oni_colony_copy_precise_receipt(uint64_t sequence, uint8_t* buffer, uint32_t capacity, uint32_t* bytes);
/* Wait for queued/running advances. Call while the game submitter is paused
 * to establish a save boundary; this does not acknowledge any receipts. */
MA_ONI_API MAOniResult ma_oni_colony_wait(void);
/* Version 2 adds the deferred heat query below.
 * With the native submitter paused, apply queued inputs
 * without advancing fluid, germs or clocks. Receipts use the CURRENT frame;
 * clients must dispatch/ack them normally. Return the number of deferred
 * inputs (e.g. refused heat), not a promise of quiescence. submitted_inputs
 * counts the batch taken from the queues, including any deferred edits.
 * Same-frame view copies remain marked changed until a positive advance.
 * No checkpoint schema or positive-tick arithmetic changes. */
MA_ONI_API uint32_t ma_oni_colony_input_flush_version(void);
MA_ONI_API MAOniResult ma_oni_colony_flush_inputs(uint32_t* submitted_inputs, uint32_t* deferred_inputs);
/* With submission fenced, number of edits still queued if a zero-time pass
 * deferred every heat edit and no other work remains. Otherwise zero.
 * A positive advance retries these edits. Never consumes or credits heat. */
MA_ONI_API uint32_t ma_oni_colony_deferred_heat_only(void);
/* Durable pipe jobs: tokens are accepted contiguously from 1. Repeating an
 * accepted token never queues another transfer; pending requests must match.
 * callback=-1, disease/count=0; kind is INJECT, EXTRACT_GAS or EXTRACT_LIQUID.
 * Passives are positive, finite and strictly ordered by nonzero identity;
 * only injections supply them. Requires precise receipts enabled.
 * State: 0 future/unknown, 1 queued, 2 committed, 3 all outcomes acknowledged.
 * last_receipt_sequence is nonzero only in state2; settle a reservation only
 * after handling every outcome through that sequence. Native pending jobs
 * survive owner checkpoint v8; transient callback handles are never persisted.
 * Save requires all committed pipe outcomes acknowledged first. */
typedef struct MAOniColonyPassive { uint64_t identity; double quantity; } MAOniColonyPassive;
/* Atomic actor enqueue: descriptors tag transfers with NEW durable pipe jobs.
 * Indices strictly increase; tokens are fresh/contiguous in descriptor order.
 * Passive slices are contiguous/exhaustive; reserved=0. The entire ordered
 * batch is admitted or rejected together. Batches containing jobs reject
 * replay; ordinary-only batches retain ordinary non-idempotent semantics.
 * Existing single-job semantics
 * and owner checkpoint v8 remain unchanged. Requires capability1 before use. */
typedef struct MAOniColonyActorJob {
    uint32_t transfer_index, first_passive, passive_count, reserved;
    uint64_t token;
} MAOniColonyActorJob;
MA_ONI_API uint32_t ma_oni_colony_actor_batch_version(void);
MA_ONI_API MAOniResult ma_oni_colony_queue_actor_batch(const MAOniColonyTransfer*, uint32_t count,
    const MAOniColonyActorJob*, uint32_t job_count, const MAOniColonyPassive*, uint32_t passive_count);
MA_ONI_API MAOniResult ma_oni_colony_queue_pipe_job(uint64_t token, const MAOniColonyTransfer*,
    const MAOniColonyPassive*, uint32_t passive_count, uint32_t* state, uint64_t* last_receipt_sequence);
MA_ONI_API MAOniResult ma_oni_colony_pipe_job_state(uint64_t token, uint32_t* state, uint64_t* last_receipt_sequence);
/* One physical mixture, canonical MAPARC01 request and MAPOUT01 outcome.
 * Uses the shared durable pipe-token sequence. Never retry an unknown request
 * under a new token until its prior outcome is settled. The session fences
 * stale asynchronous submissions; restored queued jobs use the new session.
 * A moving receipt has kind7 and zero legacy mass/temperature; settle only
 * through the complete outcome. Normal refusal is an outcome, not a fault. */
#define MA_ONI_COLONY_MOVING_PARCEL 7U
MA_ONI_API uint32_t ma_oni_colony_moving_parcel_version(void);
MA_ONI_API MAOniResult ma_oni_colony_queue_moving_parcel(uint64_t session,uint64_t token,
    const uint8_t* request,uint32_t bytes,uint32_t* state,uint64_t* last_receipt_sequence);
MA_ONI_API MAOniResult ma_oni_colony_copy_moving_outcome(uint64_t sequence,uint8_t* buffer,uint32_t capacity,uint32_t* bytes);
/* Zero for a non-pipe or acknowledged receipt. */
MA_ONI_API MAOniResult ma_oni_colony_receipt_job(uint64_t sequence, uint64_t* token);
/* Callback-owned requests across a save (docs/colony-owner.md#saves).
 * A queued request that answers a game callback (callback >= 0, or a
 * CONSUMER extraction answering an actor handle) is in flight at a save.
 * Owner wrapper 13 keeps it, in queue order, with its callback replaced by
 * its ordinal. copy_checkpoint_callbacks reports, in ordinal order, the
 * requests the most recent successful checkpoint wrote and the session
 * callback each replaced; awaiting=1 marks one restored in this session and
 * not yet rebound, whose callback is its restored ordinal. After a restore,
 * the adapter supplies one rebind per ordinal before positive time:
 * bind=1 sets the request's callback (or actor handle) in this session;
 * bind=0 releases it as an older save would have: an injection keeps its
 * mass unanswered, an extraction is withdrawn. A frame or input flush that
 * finds requests still awaiting releases them all and counts them. */
typedef struct MAOniColonyCallbackRecord {
    uint32_t struct_size, abi_version;
    int32_t callback; uint32_t kind, public_cell, native_index, awaiting, reserved;
} MAOniColonyCallbackRecord;
typedef struct MAOniColonyCallbackRebind { int32_t callback; uint32_t bind; } MAOniColonyCallbackRebind;
MA_ONI_API uint32_t ma_oni_colony_callback_rebind_version(void);
MA_ONI_API MAOniResult ma_oni_colony_copy_checkpoint_callbacks(MAOniColonyCallbackRecord*, uint32_t capacity, uint32_t* count);
/* awaiting: restored requests not yet rebound; released: restored requests
 * resolved without an actor in this session (rebind bind=0 or unbound). */
MA_ONI_API MAOniResult ma_oni_colony_callback_rebind_state(uint32_t* awaiting, uint64_t* released);
MA_ONI_API MAOniResult ma_oni_colony_rebind_callbacks(const MAOniColonyCallbackRebind*, uint32_t count);
/* Full passive observation, separate from the dominant-germ legacy view.
 * Selected cells must be sorted/unique (1..4096). Rows sort by public cell/ID.
 * expected_session=0 selects the latest immutable publication; otherwise both
 * expected session/frame must match. A stale publication returns BUSY.
 * Null rows/capacity0 queries the count and stamp. Any failure preserves ALL
 * caller outputs. This is read-only and does not enable world germ evolution. */
typedef struct MAOniColonyPassiveStamp {
    uint32_t struct_size,abi_version;
    uint64_t session,completed_frame;
    double time_seconds;
} MAOniColonyPassiveStamp;
typedef struct MAOniColonyPassiveRow {
    uint32_t public_cell,reserved;
    uint64_t identity;
    double quantity;
} MAOniColonyPassiveRow;
MA_ONI_API uint32_t ma_oni_colony_passive_snapshot_version(void);
MA_ONI_API MAOniResult ma_oni_colony_read_passives(uint64_t expected_session,uint64_t expected_frame,
    const uint32_t* cells,uint32_t cell_count,MAOniColonyPassiveStamp*,
    MAOniColonyPassiveRow* rows,uint32_t capacity,uint32_t* count);
/* World germ evolution (docs/colony-owner.md#germs). The game's disease
 * table: one record per disease index and, for each disease, one growth record
 * per element index (disease-major). Set it before start/restore; a new colony
 * then evolves every disease identity in every owned cell itself (saved owner
 * version 10), and the native simulation no longer evolves germs there. A
 * restored colony keeps its saved evolution mode. Diffusion scales above 2,
 * negative rates or NaN bounds are refused. Version 2 adds the radiation kill
 * rate and ma_oni_colony_set_radiation. */
typedef struct MAOniColonyDisease {
    uint32_t struct_size, abi_version;
    float strength;
    float temperature_range[4];      /* minimum viable, minimum growth, maximum growth, maximum viable (K) */
    float temperature_half_lives[4]; /* half-life at each bound (s); infinity: no change */
    float radiation_kill_rate;       /* germs killed per rad per 0.2 s tick (0: none; was reserved, 0) */
} MAOniColonyDisease;
typedef struct MAOniColonyDiseaseGrowth {
    float under_population_death_rate, population_half_life, over_population_half_life, diffusion_scale;
    float minimum_count_per_kg, maximum_count_per_kg;
    int32_t minimum_diffusion_count;
    uint32_t minimum_diffusion_ticks;
} MAOniColonyDiseaseGrowth;
MA_ONI_API uint32_t ma_oni_colony_world_biology_version(void);
/* The radiation (rads) of owned cells, as the game's own simulation computed it
 * for the latest published frame: each following 0.2 s tick of world evolution
 * takes radiation x the disease's kill rate germs from each listed cell (a
 * cell holding fewer empties). Replaces the previous list; an empty list
 * clears it. Cells are public cells inside the owned rectangle; rads are
 * finite and positive. The field is an environment sample: it is not saved. */
MA_ONI_API MAOniResult ma_oni_colony_set_radiation(const uint32_t* public_cells, const float* rads, uint32_t count);
MA_ONI_API MAOniResult ma_oni_colony_set_diseases(const MAOniColonyDisease*, uint32_t disease_count,
    const MAOniColonyDiseaseGrowth*, uint32_t element_count);
/* Natural sublimation (docs/colony-owner.md#natural-sublimation): the game's
 * per-element rules, one record per element that sublimates (a solid, rate in
 * kg/s) or off-gasses (a liquid, offgas_fraction of its cell's mass), with its
 * product's element index. Set them before start/restore; an empty list
 * clears them (no natural sublimation into owned cells). The rules are the
 * game's data, not saved. Totals count this session's events: the mass taken
 * from native tiles and owned liquids, and the products booked to the owner
 * (a used-up tile's own conversion included). */
#define MA_ONI_COLONY_SUBLIMATION_VERSION 1U
#define MA_ONI_COLONY_SUBLIMATES_SOLID 1U
#define MA_ONI_COLONY_SUBLIMATES_LIQUID 2U
typedef struct MAOniColonySublimation {
    uint32_t struct_size, abi_version;
    uint32_t element_index, kind, target_index, reserved;
    float rate_kg_per_s, efficiency, probability, offgas_fraction;
} MAOniColonySublimation;
typedef struct MAOniColonySublimationTotals {
    uint32_t struct_size, abi_version;
    uint64_t session, events, tiles_used_up;
    double tile_kg, liquid_kg, produced_kg;
} MAOniColonySublimationTotals;
MA_ONI_API uint32_t ma_oni_colony_sublimation_version(void);
MA_ONI_API MAOniResult ma_oni_colony_set_sublimation(const MAOniColonySublimation*, uint32_t count);
MA_ONI_API MAOniResult ma_oni_colony_sublimation_totals(MAOniColonySublimationTotals*);
/* Saved profile-6 options (docs/settings.md). A new colony created with
 * GAME_KERNEL|GAME_SURFACE takes the options last set here and saves them in
 * its physical image (core25, or core24 with evaporation below boiling);
 * other profiles and restore ignore them, and a
 * restored colony keeps the values its save holds. Set them while no owner
 * runs; NULL restores the defaults, which reproduce the colony created without
 * this call byte for byte. A value outside its range is refused and keeps the
 * previous options. copy_options reports the running game-kernel colony's
 * saved values (MA_ONI_INCOMPATIBLE for other profiles; older game profiles
 * report evaporation below boiling, their only rule). Version 2 (abi_version
 * 2, 88 bytes) adds the phase rule. Version 3 uses the last word for the
 * optional fluid sampling interval of an integrated activity colony. */
typedef struct MAOniColonyOptions {
    uint32_t struct_size, abi_version;
    uint32_t pressure_maximum_iterations; /* 400..65536 */
    uint32_t heat_maximum_iterations;     /* 800..65536 */
    uint32_t flow_parts;                  /* 1..8 */
    uint32_t sharpen_liquid_interfaces;   /* 0 or 1 */
    double maximum_timestep_s;            /* binary32 0.2, 0.1 or 0.05 */
    double trace_sink_threshold_kg;       /* 1e-11..1e-6 */
    double liquid_stiffness_ratio;        /* 0.01..1 */
    double pressure_relative_tolerance;   /* 1e-12..1e-4 */
    double gas_heat_mixing;               /* 0..32 */
    double interface_detail_fraction;     /* 0..0.5 */
    double phase_relaxation_time_s;       /* 0.1..10 */
    /* 0 (default): boil-only phase change, liquids vaporise only above their
     * boiling point at the cell's total gas pressure and vapour below it
     * condenses; 1: evaporation into unsaturated gas (equilibrium humidity). */
    uint32_t evaporation_below_boiling;
    uint32_t fluid_tick_stride;           /* 0: every tick (also required by v2), or 4, 8, 16 */
} MAOniColonyOptions;
MA_ONI_API uint32_t ma_oni_colony_options_version(void);
MA_ONI_API MAOniResult ma_oni_colony_default_options(MAOniColonyOptions*);
MA_ONI_API MAOniResult ma_oni_colony_set_options(const MAOniColonyOptions*);
/* copy_options reads the running owner itself (it waits for a frame in
 * progress), so it reports a change_options change at once. */
MA_ONI_API MAOniResult ma_oni_colony_copy_options(MAOniColonyOptions*);
/* Additive (2026-11-08): changes the running colony's saved options, the
 * player's in-colony settings (docs/settings.md). session is the running
 * owner's; ranges are those above. The call takes effect between owner
 * frames, like set_worker_count: it waits for a frame in progress, and every
 * later frame (including frames already handed to the solver), copy_options
 * and the next checkpoint's physical image use the new values; readings
 * follow at the next publication. A changed liquid stiffness re-derives the
 * occupied liquid volumes as restoring the saved image would. Bit-equal
 * options change nothing (no revision, identical checkpoint bytes). Game
 * profiles 6-12 only (core24-32; profile 6 saves the phase rule as core24 or
 * core25): MA_ONI_INCOMPATIBLE for other kernels. A stale session, a faulted
 * owner, a prepared rocket retirement or a value outside its range is
 * MA_ONI_INVALID_ARGUMENT and leaves the colony unchanged. Options for the
 * next new colony (set_options) are unaffected. Region simulation changes
 * through ma_oni_colony_set_activity_tiers. */
MA_ONI_API MAOniResult ma_oni_colony_change_options(uint64_t session, const MAOniColonyOptions*);
/* Additive (2026-11-09): how gas from machines, duplicants, vents and pumps
 * carries energy across their boundary (docs/settings.md, "Source energy").
 * 0 internal energy only; 1 real physics, the gas's flow enthalpy (pushing
 * it in heats a sealed room, drawing it out cools one); 2 compensated (the
 * default): the cell gets the enthalpy and the room around it returns the
 * same energy, so no cold or warm spot forms and the room's energy changes as
 * with internal energy. Session 0 chooses it for the next colony, new or
 * loaded (the owner does not save it: the adapter's colony record does);
 * otherwise session is the running owner's and the change applies between
 * owner frames, like change_options, and is journaled. A value above 2, a
 * stale session, a faulted owner or a prepared rocket retirement is
 * MA_ONI_INVALID_ARGUMENT. source_energy reads the running owner's rule. */
MA_ONI_API MAOniResult ma_oni_colony_set_source_energy(uint64_t session, uint32_t mode);
MA_ONI_API MAOniResult ma_oni_colony_source_energy(uint32_t* mode);
/* Unsaved execution preference, also changeable in a running colony between
 * frames. Zero selects the physical core count; 1..256 requests that many
 * workers (small grids still use fewer). Invalid values keep the old choice.
 * Physical core detection honours Linux affinity and single-group Windows
 * process affinity; topology unavailable means one worker. */
MA_ONI_API uint32_t ma_oni_colony_physical_core_count(void);
MA_ONI_API MAOniResult ma_oni_colony_set_worker_count(uint32_t workers);
/* The game's own germ edits of owned cells (ModifyDiseaseOnCell): disease is
 * the disease index + 1, change a germ count (negative removes, at most what
 * the cell holds). They commit at the start of the next frame. */
typedef struct MAOniColonyGermEdit { uint32_t public_cell, disease; double change; } MAOniColonyGermEdit;
MA_ONI_API MAOniResult ma_oni_colony_queue_germs(const MAOniColonyGermEdit*, uint32_t count);
/* Germ accounts of the latest completed frame: cumulative births, deaths
 * (incl. cultures that fell below one germ), germs moved by diffusion, and
 * edits in/out (native emitters and game edits), all identities and per
 * identity. held is the identity's world total after the last biology stage;
 * audit_error the largest relative difference between the world and the
 * accounts' expectation. The oracle fields belong to the explicit native
 * comparison control (MA_COLONY_GERM_ORACLE=1, legacy mode only). */
typedef struct MAOniColonyBiology {
    uint32_t struct_size, abi_version, mode, identities;
    uint64_t frames, cultures, germ_cells, expected_cultures;
    double born, died, culled, moved, edited_in, edited_out, audit_error;
    uint64_t oracle_comparisons, oracle_mismatches, oracle_extinctions, oracle_reserved;
    double oracle_born, oracle_died;
    char oracle_last[160];
} MAOniColonyBiology;
typedef struct MAOniColonyBiologyAccount {
    uint64_t identity;
    double born, died, culled, moved, edited_in, edited_out, held;
} MAOniColonyBiologyAccount;
/* Game-kernel pressure refinements ("rejected attempts") of the running session by criterion, a
 * diagnostic that is never saved: out[0] component pressure solve failure, out[1] unconverged
 * pressure, out[2] negative or non-finite pressure, out[3] a cell's net swept volume above 0.4
 * cell. Failures (0-2) are errors of the step; swept volume is ordinary adaptive time stepping.
 * Counts events over all regions, so they can exceed rejected_attempts (the deepest region). */
MA_ONI_API uint32_t ma_oni_colony_rejection_counts_version(void);
MA_ONI_API MAOniResult ma_oni_colony_rejection_counts(uint64_t out[4]);
MA_ONI_API MAOniResult ma_oni_colony_biology(MAOniColonyBiology*, MAOniColonyBiologyAccount* accounts, uint32_t capacity, uint32_t* count);
/* Size query with a null buffer; the image describes the latest completed frame. */
MA_ONI_API MAOniResult ma_oni_colony_checkpoint(uint8_t* buffer, uint32_t capacity, uint32_t* bytes);
MA_ONI_API MAOniResult ma_oni_colony_stop(MAOniColonyStatus*);
/* The adapter could not settle a completed frame's outcome: the owner faults
 * with this reason (state 2, fluids frozen, saving refused) and advances no
 * further. A fault already recorded is kept. */
MA_ONI_API MAOniResult ma_oni_colony_fault(const char* reason);
MA_ONI_API uint32_t ma_oni_colony_active(void);
/* Presentation of the latest completed frame (docs/colony-owner.md#presentation).
 * Species in registry order, and one reading per open owned cell holding
 * material with its constituents. Size queries take null buffers. */
typedef struct MAOniColonySpecies {
    uint32_t native_index, phase; /* 1 gas, 2 liquid */
    double molar_mass_kg_per_mol, cv_j_per_kg_k, density_kg_per_m3, energy_offset_j_per_kg;
} MAOniColonySpecies;
typedef struct MAOniColonyReading {
    uint32_t public_cell, first_constituent, constituents, reserved;
    double temperature_k, mechanical_pressure_pa, gas_pressure_pa, internal_energy_j;
    double occupied_volume_m3, liquid_volume_m3;
} MAOniColonyReading;
typedef struct MAOniColonyConstituent {
    uint32_t species, reserved;
    double mass_kg, partial_volume_m3; /* gas: thermodynamic partial volume; liquid: actual volume */
} MAOniColonyConstituent;
MA_ONI_API MAOniResult ma_oni_colony_species(MAOniColonySpecies*, uint32_t capacity, uint32_t* count);
MA_ONI_API MAOniResult ma_oni_colony_readings(uint64_t* completed_frame, MAOniColonyReading*, uint32_t capacity, uint32_t* count,
    MAOniColonyConstituent*, uint32_t constituent_capacity, uint32_t* constituent_count);
/* Fixed-arena diagnostics: all requested compositions and their projected
 * binary32 temperatures from ONE immutable completed world. Unlike the
 * presentation table, includes cells whose EOS projection was refused.
 * flags:1 owned/open,2 refused projection (temperature keeps its old view).
 * Each output row has one entry per requested cell, in request order. Parts
 * name native element indices directly. Max4096 distinct requested cells.
 * Query with null rows/parts and capacity0; count gives required parts.
 * booked_mass is the full owner's expected fluid+reservoir mass from all
 * ledger terms (including identity conversions, not only public queued-input
 * counters). It is comparable to the sampled mass only for a complete arena.
 * An undersized copy writes count only; other outputs stay unchanged. */
typedef struct MAOniColonySampleCell {
    uint32_t public_cell, first_constituent, constituents, flags;
    double temperature_k;
} MAOniColonySampleCell;
typedef struct MAOniColonySamplePart { uint32_t native_index, reserved; double mass_kg; } MAOniColonySamplePart;
MA_ONI_API MAOniResult ma_oni_colony_sample(const uint32_t* cells, uint32_t count, MAOniColonyStatus*,
    MAOniColonySampleCell* rows, MAOniColonySamplePart* parts, uint32_t capacity, uint32_t* part_count, double* booked_mass_kg);
/* Optional fixed-arena history:0 disables;1..64 retains that many immutable
 * completed frames. Requires an owner of at most4096 cells; never persisted.
 * Enable before the measured window. Exact-frame lookup fails if unavailable;
 * UINT64_MAX selects latest. Same buffer rules as sample(). booked_heat is
 * cumulative accepted EXTERNAL heat in that frame's ledger, including body
 * exchange, not a live counter of heat still queued. Solids retain flags0. */
MA_ONI_API MAOniResult ma_oni_colony_sample_history(uint32_t retained_frames);
MA_ONI_API MAOniResult ma_oni_colony_sample_frame(uint64_t completed_frame,
    const uint32_t* cells, uint32_t count, MAOniColonyStatus*, MAOniColonySampleCell*, MAOniColonySamplePart*,
    uint32_t capacity, uint32_t* part_count, double* booked_mass_kg, double* booked_heat_j);
/* Read-only whole-arena energy from one retained immutable frame (<=4096
 * cells). Requires enabled history and an exact nonzero session/frame match.
 * Components include carried primary-U remainders and canonical face J before
 * final binary64 observation. thermal_energy is U minus formation offsets,
 * summed before projection to avoid cancellation between reported scalars.
 * No simulation work or history is enabled by this call. Failure leaves the
 * entire output record unchanged. struct_size=sizeof(record), abi_version=1. */
typedef struct MAOniColonyEnergySample {
    uint32_t struct_size, abi_version;
    uint64_t session, completed_frame;
    double time_seconds, internal_energy_j, kinetic_energy_j, potential_energy_j;
    double thermal_energy_j, formation_energy_j, heat_capacity_j_per_k, fluid_mass_kg;
    double accepted_external_heat_j, trace_sink_energy_j;
} MAOniColonyEnergySample;
MA_ONI_API MAOniResult ma_oni_colony_sample_energy(uint64_t session, uint64_t completed_frame,
    MAOniColonyEnergySample*);
/* Native cell endpoints paired with ONE retained owner's native heat-input
 * batch. Captured after that native UpdateData, before the owner advances.
 * Only a single native update whose ticket matches the completed publication
 * is admissible; missing/coalesced/mismatched sources fail. Enable arena
 * history before the measured window. These endpoints measure native solids;
 * use sample_frame for owned fluids. Max4096 distinct requested cells, one
 * output per requested cell in request order. Every output stays unchanged
 * on failure. No checkpoint data or default-game capture work is added. */
typedef struct MAOniColonyNativeSampleCell {
    uint32_t public_cell, native_index;
    double mass_kg, temperature_k;
} MAOniColonyNativeSampleCell;
MA_ONI_API MAOniResult ma_oni_colony_sample_native_frame(uint64_t session, uint64_t completed_frame,
    const uint32_t* cells, uint32_t count, MAOniColonyStatus*, MAOniColonyNativeSampleCell* rows);
/* Read-only energy of 1..4096 distinct cells in a larger owner. Requires the
 * exact latest immutable session/frame; history is unnecessary. Every boundary
 * of the requested fluid region must be a wall, domain edge or closed face,
 * with zero canonical boundary momentum. Internal face K is included once.
 * Thermal exchanges with native bodies/through a boundary still require the
 * caller's separate account; no regional heat/trace ledger is inferred.
 * Primary-U remainders and canonical J enter before final binary64 observation.
 * Failure leaves the complete output unchanged. size=88, abi_version=1. */
typedef struct MAOniColonyRegionEnergySample {
    uint32_t struct_size, abi_version;
    uint64_t session, completed_frame;
    double time_seconds, internal_energy_j, kinetic_energy_j, potential_energy_j;
    double thermal_energy_j, formation_energy_j, heat_capacity_j_per_k, fluid_mass_kg;
} MAOniColonyRegionEnergySample;
MA_ONI_API MAOniResult ma_oni_colony_sample_region_energy(uint64_t session, uint64_t completed_frame,
    const uint32_t* cells, uint32_t count, MAOniColonyRegionEnergySample*);
/* A catalogue liquid's reference density (kg/m^3) at a pressure, from the
 * same material records as start: the mass of one full cell. Needs no owner. */
MA_ONI_API MAOniResult ma_oni_colony_liquid_density(const MAOniColonyMaterial*, uint32_t material_count, uint32_t native_index,
    double pressure_pa, double* density_kg_per_m3);
/* 1 while the solver thread is advancing or has a frame waiting. */
MA_ONI_API uint32_t ma_oni_colony_busy(void);
/* Overlapped pacing (docs/colony-owner.md#pacing), version 1.
 * overlapped: 1 when the running owner may be handed its next frame while it
 * computes the current one: an activity owner without exact storage heat.
 * awaiting_handoff: 1 while such an owner is healthy and the activity frame
 * `sequence` (the last positive frame the game posted) has not been handed
 * to the solver; the game holds its next 200 ms tick, and its zero-time
 * native frames, until it is.
 * Game-thread readers (status, copy, copy_changed, composition, readings,
 * read_passives, sample_activity, copy_receipts) see one publication.
 * follow_frames(session, 1) makes it the latest; (session, 0) pins it at the
 * latest. show_frame pins it to the publication the activity frame
 * `sequence` started from and never moves it back; *found is 0 when that
 * frame is not among the recent handoffs (the readers stay). While pinned,
 * copy_receipts returns only receipts of frames up to the pinned one. */
MA_ONI_API uint32_t ma_oni_colony_pacing_version(void);
MA_ONI_API uint32_t ma_oni_colony_overlapped(void);
MA_ONI_API uint32_t ma_oni_colony_awaiting_handoff(uint64_t sequence);
/* Diagnostics for the performance log: per phase [mean ms, max ms, count]
 * since the previous call, in this order: the native frame phases process,
 * next_wait, write_shadow, update_data, capture_shadow, advance,
 * copy_to_game, end_frame, then the colony's post_to_handoff, owner_wake and
 * owner_frame. Returns the number of phases written (0 if capacity is short). */
MA_ONI_API uint32_t ma_oni_native_timing(double* values, uint32_t capacity);
MA_ONI_API MAOniResult ma_oni_colony_follow_frames(uint64_t session, uint32_t follow);
MA_ONI_API MAOniResult ma_oni_colony_show_frame(uint64_t session, uint64_t sequence, uint32_t* found);
/* The cell ownership changes (opens, closes; freezes as closes) the native
 * frame that handed activity frame `sequence` captured for it, for the
 * adapter's message routing: copies up to `capacity`, *count is their number
 * (0 when the frame is not among the recent handoffs). */
MA_ONI_API MAOniResult ma_oni_colony_handoff_terrain(uint64_t session, uint64_t sequence, MAOniColonyTerrain*, uint32_t capacity, uint32_t* count);

#ifdef __cplusplus
}
#endif
#endif
