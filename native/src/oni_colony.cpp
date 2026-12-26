#include "oni_colony.hpp"
#include "oni_colony_diagnostics.hpp"
#include "oni_cpu_topology.hpp"
#include "oni_windows_lifecycle_trace.hpp"
#include "mac_kernel_detail.hpp"
#include "mac_phase_flow.hpp"
#include "mac_game/activity.hpp"
#include "mac_game/reject_log.hpp"
#include "mac_game_bridge.hpp"
#include "oni_catalogue.hpp"
#include "oni_colony_import.hpp"
#include "oni_radial_consumption.hpp"
#include "oni_precise_receipt.hpp"
#include "oni_byproduct_batches.hpp"
#include "oni_parcel_admission.hpp"
#include "oni_precision_inventory.hpp"
#include "oni_retirement_inventory.hpp"
#include "oni_liquid_boundary.hpp"
#include "oni_release_capture.hpp"
#include "oni_transfer_capture.hpp"
#include "oni_world_biology.hpp"
#include "oni_sublimation.hpp"
#include "oni_sha256.hpp"
#include "mixed_atmospheres/mac_closed_world.hpp"
#include "mixed_atmospheres/mac_kernel.hpp"
#include "mixed_atmospheres/mac_primary.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cfenv>
#include <chrono>
#if defined(__linux__)
#include <sched.h>
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <cmath>
#include <condition_variable>
#include <deque>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <numeric>
#include <type_traits>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <xmmintrin.h>

static_assert(sizeof(MAOniColonySpecies) == 40 && sizeof(MAOniColonyReading) == 64 && sizeof(MAOniColonyConstituent) == 24);
static_assert(sizeof(MAOniColonyPassive)==16);
static_assert(sizeof(MAOniColonyOptions)==88 && offsetof(MAOniColonyOptions,maximum_timestep_s)==24 &&
    offsetof(MAOniColonyOptions,evaporation_below_boiling)==80);
static_assert(sizeof(MAOniColonyActorJob)==24 && offsetof(MAOniColonyActorJob,token)==16);
static_assert(sizeof(MAOniColonyParcelContext)==72 && offsetof(MAOniColonyParcelContext,session)==16 &&
    offsetof(MAOniColonyParcelContext,cell_width_m)==48);
static_assert(sizeof(MAOniColonySampleCell)==24 && sizeof(MAOniColonySamplePart)==16);
static_assert(sizeof(MAOniColonyNativeSampleCell)==24);
static_assert(sizeof(MAOniColonyRegionEnergySample)==88);
static_assert(sizeof(MAOniColonyMaterial) == 168 && sizeof(MAOniColonyConfig) == 56 && sizeof(MAOniColonyCell) == 24 &&
    sizeof(MAOniColonyStatus) == 600 && sizeof(MAOniColonyCellView) == 32 && sizeof(MAOniColonyTransfer) == 48 &&
    sizeof(MAOniColonyReceipt) == 48 && sizeof(MAOniColonyHeat) == 24, "Colony ABI layout changed");

namespace ma::oni::colony {
namespace {
using namespace experimental;
constexpr std::uint32_t none32 = std::numeric_limits<std::uint32_t>::max();
constexpr double phase_relaxation_time_s = 1;
// Immiscible liquids settle with a 2 s time constant: a 1 mm droplet rises or
// sinks through another liquid at its Stokes speed, about half a metre per
// second for oil in water, so it crosses a cell in about two seconds.
constexpr double settling_time_s = 2;
constexpr double reservoir_release_kg_per_s = 50;
void require(bool ok, const char* why) { if (!ok) throw std::invalid_argument(why); }
bool stage_logging_enabled() noexcept {
    static const bool enabled=[] {
        const auto* value=std::getenv("MA_COLONY_STAGE_LOG");
        return value && std::strcmp(value,"1")==0;
    }();
    return enabled;
}

// Unity can use FTZ/DAZ and reduced x87 precision: select the solver's
// arithmetic on this thread and restore the caller's on exit.
struct ArithmeticScope {
    std::fenv_t saved{}; unsigned int sse = _mm_getcsr();
    ArithmeticScope() {
        if (std::feholdexcept(&saved) != 0) throw std::runtime_error("Cannot save native floating-point environment");
        if (std::fesetround(FE_TONEAREST) != 0) { (void)std::fesetenv(&saved); _mm_setcsr(sse); throw std::runtime_error("Cannot select nearest rounding"); }
        _mm_setcsr((_mm_getcsr() & ~0xe040U) | 0x1f80U);
#if defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))
        if constexpr (std::numeric_limits<long double>::digits > std::numeric_limits<double>::digits) {
            unsigned short control = 0; __asm__ volatile("fnstcw %0" : "=m"(control));
            control = static_cast<unsigned short>(control | 0x0300U); __asm__ volatile("fldcw %0" : : "m"(control));
        }
#endif
    }
    ~ArithmeticScope() { (void)std::fesetenv(&saved); _mm_setcsr(sse); }
    ArithmeticScope(const ArithmeticScope&) = delete; ArithmeticScope& operator=(const ArithmeticScope&) = delete;
};

struct NativeArenaFrame {
    std::uint64_t ticket=0, captures=1;
    std::vector<MAOniColonyNativeSampleCell> cells;
};
// Each worker initializes its entire range before publication. Reused
// views are copied in full, and fresh views and walls start from zero.
// Default initialization avoids a serial first write to all three tables.
template<class T> struct ProjectionAllocator : std::allocator<T> {
    static_assert(std::is_trivial_v<T>);
    ProjectionAllocator() = default;
    template<class U> ProjectionAllocator(const ProjectionAllocator<U>&) noexcept {}
    void construct(T* p) noexcept { ::new (static_cast<void*>(p)) T; }
};
template<class T> using ProjectionTable = std::vector<T, ProjectionAllocator<T>>;
struct Published {
    // Creation order of publications in this process (reader pinning compares it).
    std::uint64_t serial=0;
    // A lifecycle edit can publish new cells without consuming a fluid tick.
    // Frame-only clients must keep copying until the next positive advance.
    bool same_frame_edit=false;
    std::vector<detail::PrecisionParcel> precision;
    MAOniColonyConfig config{};
    double booked_mass_kg=0, booked_heat_j=0;
    MAOniColonyStatus status{};
    ProjectionTable<MAOniColonyCellView> views;
    // The presentation's readings, in cell order, made with the views.
    ProjectionTable<MAOniColonyReading> readings;
    ProjectionTable<MAOniColonyConstituent> parts;
    // Where each 1024-cell block's readings and parts start (blocks + 1
    // entries), for the next projection's reuse of unchanged blocks.
    std::vector<std::uint32_t> block_readings, block_parts;
    bool refused_reading = false; // a control refused a reading in this projection
    std::shared_ptr<const MacClosedWorld> world;
    std::shared_ptr<const Catalogue> catalogue;
    std::shared_ptr<const NativeArenaFrame> native_arena;
    std::uint64_t native_arena_owner_frames=0;
    std::uint64_t activity_sequence=0;
    // World germ accounts at this frame (docs/colony-owner.md#germs).
    MAOniColonyBiology biology{};
    std::vector<MAOniColonyBiologyAccount> germ_accounts;
};
// Conserved-quantity ledger: initial inventory plus every booked flow.
struct Ledger {
    std::vector<long double> initial, injected, extracted, sunk;
    std::vector<long double> converted; // phase change: + to the product species
    // Gross phase change per species (evaporated plus condensed), the scale of
    // a species whose only flow is phase change. The checkpoint stores lower
    // bounds on this total in its net conversion and historical audit.
    std::vector<long double> converted_gross;
    long double initial_energy = 0, heat = 0, energy_in = 0, energy_out = 0, energy_sunk = 0;
    // The saved game profile's trace sink (MacTraceSinkReport): removed mass
    // per species, U+K+G and canonical momentum, booked apart from the space sink.
    std::vector<long double> trace;
    long double energy_trace = 0, trace_momentum_x = 0, trace_momentum_y = 0;
};
struct Session {
    MAOniColonyConfig config{};
    std::vector<MAOniColonyMaterial> materials;
    std::shared_ptr<const Catalogue> catalogue;
    std::vector<std::uint8_t> space; // per owned cell
    // Extra vent faces from the game's current space-exposure map. Restored
    // by the game at load, and recorded alongside replay inputs.
    std::vector<std::size_t> vent_cells;
    // The driven face forces last written to the input journal.
    std::vector<FaceForceEntry> journaled_face_forces;
    std::vector<std::uint8_t> blocking; // per owned cell: passes gas, not liquid (airflow tile)
    std::vector<ReservoirEntry> reservoir;
    std::vector<detail::PrecisionParcel> precision;
    bool precision_used=false;
    std::uint32_t fluid_tick_stride=0; // zero keeps the saved profile's ordinary schedule
    bool conservative_liquid_boundary=false; // saved by owner wrapper 12
    std::vector<MacSaturationPair> pairs; // liquid/vapour pairs that boil and condense
    std::shared_ptr<const MacClosedWorld> world;
    // A private, byte-identical copy of `world` with its own state, made
    // while the solver thread waits for the next frame (prepare_next_world).
    // A frame starts from it only while `world` is still `prepared_source`.
    std::shared_ptr<const MacClosedWorld> prepared_source;
    std::optional<MacClosedWorld> prepared;
    // The cell chunks the last frame's heat edits wrote: the prepared copy
    // owns copies of them already, so the next frame's heat (mostly the same
    // buildings) does not copy them while ONI waits.
    std::vector<std::uint8_t> heat_chunks;
    Ledger ledger;
    MAOniColonyStatus status{};
    // World germ evolution (docs/colony-owner.md#germs), saved from owner
    // version 10: 0 legacy (native code evolves the projected germ on the
    // shadow), 1 the owner evolves every identity.
    std::uint32_t germ_mode = 0;
    // How machine and actor gas carries energy (set_source_energy); the
    // adapter's colony record saves it, not the owner.
    MacFlowWork source_energy = MacFlowWork::compensated;
    // Profile 12 runs the world rules for each carrier of a cell's germs on its
    // own (evolve_germs): `clocks` and `evolution` are the gas-carried
    // cultures' (and every culture's on older profiles), `wet_*` the
    // liquid-carried ones'.
    biology::Clocks clocks, wet_clocks;
    biology::Accounts accounts;
    biology::Evolution evolution, wet_evolution; // scratch of the germ frames, never serialized
    std::uint64_t biology_frames = 0;
    std::uint64_t activity_sequence = 0;
    std::vector<double> biology_pending_s;
    std::map<std::uint64_t, double> germs_held; // per identity after the last biology stage
    std::uint64_t germ_cells = 0;
    double biology_error = 0;
    detail::ReleaseCapture release_capture; // diagnostics only, never serialized
    std::shared_ptr<const NativeArenaFrame> native_arena; // diagnostics only
    std::uint64_t native_arena_owner_frames=0;
};
struct PreparedRetirement {
    std::uint64_t token=0;
    std::shared_ptr<const Published> before,after;
    std::unique_ptr<Session> candidate;
    std::vector<std::size_t> cells;
    std::vector<std::uint8_t> wire;
};
std::unique_ptr<PreparedRetirement> prepared_retirement; // lifecycle lock; transient
std::uint64_t retirement_sequence=0;

std::mutex lifecycle; // start, restore, stop, advance and checkpoint
std::mutex inputs;    // queued transfers and heat, receipts
std::mutex publication;
std::mutex flow_diagnostics_mutex; FlowDiagnostics flow_diagnostics_value; // performance tools only
// MA_COLONY_GAS_BATCHES=cell restores the one-cell rule for every gas batch
// (a diagnostic for comparisons; docs/colony-owner.md#gas-batches).
// Profile 12 gas vent target. Zero selects the former unrestricted flow.
constexpr double default_space_speed = 3.;
std::atomic<double> space_speed_setting{[] {
    const char* value = std::getenv("MA_COLONY_SPACE_SPEED");
    if (!value) return default_space_speed;
    char* end = nullptr;
    const double speed = std::strtod(value, &end);
    return end != value && *end == '\0' && std::isfinite(speed) && speed >= 0 ? speed : default_space_speed;
}()};
std::atomic<bool> gas_batch_spreading{[] { const char* value = std::getenv("MA_COLONY_GAS_BATCHES"); return !(value && std::strcmp(value, "cell") == 0); }()};
std::atomic<bool> enabled{};
// Face forces (docs/face-forces.md): the handles other mods hold on cell
// faces, a fan's push for example. Their own mutex: the game thread calls
// for every running fan on every simulation tick, and must never wait for
// an owner frame, which holds `lifecycle` throughout. Lock order: lifecycle,
// then this. Nothing here is saved; handles end with the owner.
struct FaceForceHandle {
    std::uint32_t public_cell=0; std::int32_t dx=0,dy=0;
    double stall_pa=0,free_speed=0;
    // The owned cell the face belongs to; none when the cell is outside the
    // colony rectangle, which drives nothing.
    std::size_t cell=SIZE_MAX;
    long double work_j=0; // booked since the last take
    bool driven() const noexcept { return cell!=SIZE_MAX && stall_pa>0 && free_speed>0; }
};
struct FaceForceRegistry {
    std::mutex m;
    bool accepting=false; // a healthy colony owner runs
    std::uint32_t last=0;
    std::map<std::uint32_t,FaceForceHandle> handles;
} face_force_registry;
void end_face_forces(bool accept) noexcept {
    std::lock_guard lock(face_force_registry.m);
    face_force_registry.handles.clear();face_force_registry.accepting=accept;
}
std::unique_ptr<Session> session;
std::shared_ptr<const Published> latest;
// What the game thread's readers see (docs/colony-owner.md#pacing). In follow
// mode they read `latest`. Pinned (overlapped pacing), they read `visible`,
// which moves forward only when the adapter shows a frame: to the publication
// an activity frame started from, recorded when that frame was handed to the
// solver. Under publication; reset with the session.
std::shared_ptr<const Published> visible;
bool readers_pinned=false;
// A handed activity frame: the publication it starts from and the cell
// ownership changes its native frame made (closes, opens, freezes), which the
// adapter's message routing has not seen yet in that publication.
struct Handoff { std::uint64_t sequence=0; std::shared_ptr<const Published> start; std::vector<MAOniColonyTerrain> native_terrain; };
std::deque<Handoff> handoffs; // the last few activity frames' starting publications
// The game thread trims handoffs to the last few when it shows a frame and
// frees their publications there, beside the owner, not on the native frame
// that hands the next one (which, overlapped, is on the owner's critical path).
constexpr std::size_t retained_handoffs=4,maximum_handoffs=16;
std::atomic<std::uint64_t> publication_serial{0};
std::atomic<std::uint64_t> handed_activity{0}; // the last activity sequence handed to the solver
std::shared_ptr<const Published> reader_publication_locked() {
    return readers_pinned && visible && latest && latest->status.state==1 && visible->status.session==latest->status.session ? visible : latest;
}
std::shared_ptr<const Published> reader_publication() { std::lock_guard lock(publication); return reader_publication_locked(); }
std::uint32_t retained_sample_frames=0;
std::map<std::uint64_t,std::shared_ptr<const Published>> sample_frames; // publication lock; diagnostics only
std::atomic<bool> capture_native_arena{false};
std::shared_ptr<const NativeArenaFrame> pending_native_arena; // input lock; diagnostics only
std::uint64_t pending_native_arena_captures=0; // counts failed captures too
// Geometry and ownership are published before enabled and unchanged while it is set.
MAOniColonyConfig geometry{};
// Catalogue membership is fixed for a session. Native solid observations
// only need this bit, including when publication is changing on the solver
// thread. Cover every possible uint16_t element without retaining a frame.
std::array<std::atomic<std::uint64_t>, 1024> native_fluid_bits{};
// Per cell: 0 closed (native), 1 owned, 2 closing (a solid replaced the
// owned fluid and the owner closes the cell at its next step; the shadow and
// native suppression already leave it to ONI), 3 opening (a queued open of a
// closed cell; ONI keeps it until the owner opens it).
std::unique_ptr<std::atomic<std::uint8_t>[]> owned;
// Transient teardown quarantine: 1 original solid, 2 evacuated fluid. No
// checkpoint is allowed until native FreeGridSpace has completed.
std::unique_ptr<std::atomic<std::uint8_t>[]> retiring;
std::atomic<std::size_t> retiring_count=0;
// Cells outside registered game worlds and retired rocket slots. Managed
// supplies actual world membership after start/restore and layout changes.
// Standalone callers without that metadata retain the conservative first-
// shadow inference. Custody never opens an excluded cell; explicit terrain
// admission clears it. Session state only, never saved.
std::unique_ptr<std::atomic<std::uint8_t>[]> outside_world;
std::atomic<bool> outside_known{false};
std::atomic<std::uint64_t> custody_logged{0};
std::size_t owned_count = 0;
std::vector<MAOniColonyTransfer> pending_transfers;
std::vector<MAOniColonyHeat> pending_heat;
// With inputs held, a nonzero count identifies heat that the last zero-time
// pass tried and could not place. Appending work breaks the size match. Taking
// any heat invalidates it. Never infer this state from a restored queue.
std::size_t paused_heat_retries=0;
std::vector<MAOniColonyTerrain> pending_terrain;
std::vector<MAOniColonyReceipt> receipts;
bool precise_receipts_enabled = false; // adapter opt-in; never part of physical state
std::map<std::uint64_t, std::vector<std::uint8_t>> precise_receipts;
struct PipeJob { MAOniColonyTransfer transfer; PassiveQuantities passives; std::uint64_t last_receipt=0; std::shared_ptr<const std::vector<std::uint8_t>> moving_wire{}; };
std::map<std::uint64_t,PipeJob> pipe_jobs; // queued or committed, until every outcome is acknowledged
std::map<std::size_t,std::uint64_t> pending_job_tokens; // indices in pending_transfers
// Callback-owned requests restored from owner wrapper 13
// (docs/colony-owner.md#saves): their pending_transfers indices in saved
// ordinal order, until the adapter rebinds each to its actor's callback in
// this session. Under inputs.
std::vector<std::size_t> awaiting_rebind;
std::uint64_t released_rebinds=0; // restored requests resolved without an actor, under inputs
// The most recent checkpoint's callback-owned requests in ordinal order,
// with the session callbacks it replaced. Under lifecycle.
std::vector<MAOniColonyCallbackRecord> checkpoint_callbacks_written;
// Diagnostic journal handles belong to the active owner. Writes and close
// both hold lifecycle, so a stopped owner releases its Windows file handle.
std::FILE* input_journal_file=nullptr;
std::uint64_t input_journal_session=0;
void close_input_journal() noexcept {
    if(input_journal_file)std::fclose(input_journal_file);
    input_journal_file=nullptr;input_journal_session=0;
}
std::map<std::uint64_t,std::uint64_t> receipt_jobs; // sequence -> durable job token
std::uint64_t accepted_job_token=0;
bool moving_protocol_used=false; // persisted only after explicit admission
std::atomic<std::uint64_t> live_parcel_session{0};
std::map<std::uint64_t,std::vector<std::uint8_t>> moving_outcomes;
std::uint64_t receipt_sequence = 0, acknowledged = 0, sessions = 0;
double tunable(const char* name, double fallback, double low, double high) {
    const char* value = std::getenv(name); if (!value || !*value) return fallback;
    char* end = nullptr; const double parsed = std::strtod(value, &end);
    return end && !*end && std::isfinite(parsed) && parsed >= low && parsed <= high ? parsed : fallback;
}
// Byproduct batches (oni_byproduct_batches.hpp, docs/colony-owner.md#byproduct-batches):
// 1 g or 10 s of owner time. MA_COLONY_BYPRODUCT_BATCH_KG / _S override them
// for measurements only (0 kg: every byproduct is released at once, as before
// batching). Under inputs; not saved: the save barrier releases them first.
detail::ByproductBatches byproduct_batches(tunable("MA_COLONY_BYPRODUCT_BATCH_KG", 1e-3, 0, 1e3),
    tunable("MA_COLONY_BYPRODUCT_BATCH_S", 10, 0, 600));
// A released batch's receipt joins the queue (inputs held).
void queue_byproduct(MAOniColonyReceipt r, std::uint64_t completed_frame) {
    require(receipt_sequence != UINT64_MAX, "Receipt sequence exhausted");
    r.sequence = ++receipt_sequence; r.completed_frame = completed_frame;
    receipts.push_back(r);
}
std::atomic<std::uint64_t> start_thread{};
// Native shadow: per owned cell, what write_shadow put there this frame.
struct ShadowCell { std::uint16_t element = 0, before = 0; bool written = false, solid_landed = false; std::size_t displaced_from = SIZE_MAX; float mass = 0, temperature = 0; std::uint32_t germ = 0; std::int32_t germs = 0; };
// Germ changes native code made on owned cells (growth and death, disease
// emitters and consumers, cell edits), applied at the start of the next step.
struct GermEdit { std::uint32_t public_cell, germ; double change; };
std::vector<GermEdit> pending_germs; // under inputs
// rect index -> rads; under inputs; not saved. Each field is immutable once
// set, so a frame takes the pointer instead of copying the map.
// The game's radiation at the owner's cells, by rectangle index (0: none; empty: no field).
// A field arrives with every publication of a Spaced Out! colony: a plain array costs a fill,
// where a hash map of its tens of thousands of cells cost the game thread 1.5 ms a tick.
std::shared_ptr<const std::vector<float>> radiation_field = std::make_shared<const std::vector<float>>();
// World germ evolution (docs/colony-owner.md#germs): the game's disease table
// (lifecycle lock), and the running session's mode for the native worker.
biology::Table disease_table;
std::atomic<std::uint32_t> biology_mode{0};
// Explicit control (MA_COLONY_GERM_ORACLE=1): a new colony keeps the legacy
// mode, and every sealed single-cell culture native code evolves on the shadow
// is compared with the owner's prediction from the same inputs.
bool germ_oracle_requested() noexcept {
    static const bool on = [] { const char* v = std::getenv("MA_COLONY_GERM_ORACLE"); return v && std::strcmp(v, "1") == 0; }();
    return on;
}
struct OracleCell { bool known = false; std::uint32_t germ = 0; float residue = 0; };
struct Oracle {
    std::mutex m;
    std::map<std::uint32_t, OracleCell> cells; // native worker
    std::uint64_t comparisons = 0, mismatches = 0, extinctions = 0;
    double born = 0, died = 0;
    std::string last;
} oracle;
// A cell native froze: its liquid leaves the owner and the cell closes.
struct Freeze { std::uint32_t public_cell, native_index; double mass_kg; };
std::vector<Freeze> pending_freezes; // under inputs
struct InputCuts {
    std::size_t transfers=0,heat=0,terrain=0,freezes=0,germs=0;
};
struct ActivityPacket {
    std::uint64_t sequence=0;
    double seconds=0;
    std::vector<std::uint32_t> actors,touched;
    InputCuts cuts;
    bool claimed=true; // session delivery only; saved packets restore unclaimed
    std::int64_t posted_ns=0; // timing only (tick_timing); never saved
};
struct InputBatch {
    std::vector<MAOniColonyTransfer> transfers;
    std::vector<MAOniColonyHeat> heat;
    std::vector<MAOniColonyTerrain> terrain;
    std::vector<Freeze> freezes;
    std::vector<GermEdit> germs;
    std::map<std::size_t,std::uint64_t> jobs;
};
struct ActivityTask {
    std::uint64_t ticket=0;
    std::int64_t handed_ns=0; // timing only (tick_timing)
    ActivityPacket packet;
    InputBatch batch;
    std::optional<bool> mode;
};
std::deque<ActivityPacket> pending_activity;
// Always-on timing of the overlapped tick chain for the performance log
// (docs/colony-owner.md#performance-log): the game posting an activity frame
// to the native frame handing it to the solver, the hand-off to the solver
// thread taking it, and the solver thread's whole frame (advance, projection
// and publication). Diagnostics only: nothing reads them back into a frame.
namespace tick_timing {
struct Stat { std::atomic<std::int64_t> sum{}, max{}, count{}; };
Stat stats[tick_timing_phases];
inline std::int64_t now() noexcept { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
inline void add(std::size_t phase, std::int64_t elapsed) noexcept {
    if (elapsed < 0) return;
    auto& stat = stats[phase];
    stat.sum.fetch_add(elapsed, std::memory_order_relaxed); stat.count.fetch_add(1, std::memory_order_relaxed);
    auto seen = stat.max.load(std::memory_order_relaxed);
    while (elapsed > seen && !stat.max.compare_exchange_weak(seen, elapsed, std::memory_order_relaxed)) {}
}
}
std::optional<ActivityPacket> lifecycle_activity;
std::optional<bool> pending_activity_mode;
std::atomic<bool> activity_owner{false};
std::uint64_t activity_session=0,accepted_activity_sequence=0;
bool next_activity_tiers=true,requested_activity_tiers=true;
MacFlowWork next_source_energy=MacFlowWork::compensated; // under lifecycle; the next session's
InputBatch native_activity_inputs;
std::vector<std::uint32_t> native_activity_touches;
std::uint64_t native_activity_ticket=0;
std::atomic<bool> native_activity_wake_all{false},native_activity_capture_failed{false};
// A native worker's adapter failure that could not be recorded as a fault.
// Every later frame refuses (and faults the owner) until the next colony.
std::atomic<bool> unrecorded_native_fault{false};
void release_unbound_rebinds();
InputCuts activity_flush_cuts() { // inputs held
    const auto cut=pending_activity.empty()?InputCuts{}:pending_activity.back().cuts;
    for(const auto index:awaiting_rebind)
        require(index<cut.transfers,"Resolve restored callback tail before lifecycle input flushing");
    return cut;
}
InputBatch take_activity_inputs(InputCuts cut,bool prefix) { // inputs held
    InputBatch out;
    const auto take=[&](auto& from,auto& to,std::size_t n) {
        require(n<=from.size(),"Activity input cut exceeds its queue");
        const auto begin=prefix?from.begin():from.begin()+static_cast<std::ptrdiff_t>(n);
        const auto end=prefix?from.begin()+static_cast<std::ptrdiff_t>(n):from.end();
        to.assign(std::make_move_iterator(begin),std::make_move_iterator(end));from.erase(begin,end);
    };
    take(pending_transfers,out.transfers,cut.transfers);take(pending_heat,out.heat,cut.heat);
    if(!out.heat.empty())paused_heat_retries=0;
    take(pending_terrain,out.terrain,cut.terrain);take(pending_freezes,out.freezes,cut.freezes);take(pending_germs,out.germs,cut.germs);
    std::map<std::size_t,std::uint64_t> kept;
    for(const auto& [index,token]:pending_job_tokens) {
        if(prefix?index<cut.transfers:index>=cut.transfers)out.jobs.emplace(prefix?index:index-cut.transfers,token);
        else kept.emplace(prefix?index-cut.transfers:index,token);
    }
    pending_job_tokens=std::move(kept);
    if(prefix)for(auto& p:pending_activity) {
        require(p.cuts.transfers>=cut.transfers && p.cuts.heat>=cut.heat && p.cuts.terrain>=cut.terrain &&
            p.cuts.freezes>=cut.freezes && p.cuts.germs>=cut.germs,"Activity input cuts are not ordered");
        p.cuts.transfers-=cut.transfers;p.cuts.heat-=cut.heat;p.cuts.terrain-=cut.terrain;
        p.cuts.freezes-=cut.freezes;p.cuts.germs-=cut.germs;
    }
    return out;
}
void append_inputs(InputBatch& out,InputBatch add) {
    require(add.jobs.empty(),"Native activity input unexpectedly owns a durable job");
    const auto append=[](auto& a,auto& b){a.insert(a.end(),std::make_move_iterator(b.begin()),std::make_move_iterator(b.end()));};
    append(out.transfers,add.transfers);append(out.heat,add.heat);append(out.terrain,add.terrain);
    append(out.freezes,add.freezes);append(out.germs,add.germs);
}
std::vector<ShadowCell> shadow;
struct SolidDisplacement {
    struct Cell { int native_cell = -1; std::uint16_t element = 0; float mass = 0; };
    int source = -1; float solid_mass = 0; std::array<Cell, 8> neighbours{};
};
std::vector<SolidDisplacement> solid_displacements; // this native frame only
std::mutex solid_displacements_mutex; // callbacks may run on native job threads
struct NativeExchange { double heat_j = 0, mass_in_kg = 0, mass_out_kg = 0; std::uint64_t changes = 0; };
NativeExchange exchanged; // under inputs
// write_shadow wrote this frame's shadow (natural sublimation needs it).
std::atomic<bool> shadow_fresh{false};
// Natural sublimation (docs/colony-owner.md#natural-sublimation). The rules
// are set while the owner is stopped; the classes follow the catalogue (per
// native element: cell 1 takes products, gas or vacuum; 2 an off-gassing
// liquid. source 1 a solid with an owner product, 2 one whose product the
// owner cannot hold). The frame is armed only for one UpdateData.
std::vector<sublimation::Rule> sublimation_rules;
struct SublimationClasses { std::shared_ptr<const Catalogue> catalogue; std::vector<std::uint8_t> cell, source; };
SublimationClasses sublimation_classes;
SublimationFrame sublimation_frame;
std::shared_ptr<const Published> sublimation_publication;
std::atomic<bool> sublimation_armed{false};
std::mutex sublimation_mutex; // native post-processing may run on several threads
std::vector<MAOniColonyTransfer> sublimation_moves; // this native frame
bool sublimation_failed = false; // under sublimation_mutex
MAOniColonySublimationTotals sublimation_total{}; // under sublimation_mutex
// The cells post-processing visits (bit 1: beside a sublimating native tile;
// bit 2: an off-gassing liquid), per native cell, from one pass over the
// rectangle every few frames; written only while disarmed.
constexpr std::uint64_t sublimation_rescan_frames = 5;
std::vector<std::uint8_t> sublimation_candidates;
std::uint64_t sublimation_scan_frame = 0, sublimation_scan_session = 0;

// What the solver thread lets go of at the end of a frame (the replaced
// publication, the world before the flow: the last holders of a frame's worth
// of cells, several ms to free) is freed on a thread of its own, so the next
// frame does not wait for it. Freeing reads and writes no value any frame
// uses: a cell chunk shared with a live world is only released.
struct Reaper {
    std::mutex m; std::condition_variable wake;
    std::vector<std::shared_ptr<const void>> queue;
    std::thread thread; bool quit = false;
    void retire(std::shared_ptr<const void> held) noexcept {
        if (!held) return;
        try {
            std::lock_guard l(m);
            if (quit) return; // freed here, on the caller's thread
            if (!thread.joinable()) thread = std::thread([this] { loop(); });
            queue.push_back(std::move(held));
        } catch (...) { return; } // no thread or no room: freed here
        wake.notify_one();
    }
    void loop() noexcept {
        std::unique_lock l(m);
        for (;;) {
            wake.wait(l, [&] { return quit || !queue.empty(); });
            auto taken = std::move(queue); queue.clear();
            l.unlock(); taken.clear(); l.lock();
            if (quit && queue.empty()) return;
        }
    }
    // Every retired object is freed before the thread ends.
    ~Reaper() { { std::lock_guard l(m); quit = true; } wake.notify_all(); if (thread.joinable()) thread.join(); }
};
#if defined(_WIN32)
// As the solver: never joined from a Windows static destructor (the loader
// lock); the module is pinned while a colony runs.
Reaper& reaper=*new Reaper;
#else
Reaper reaper; // declared before the solver, so destroyed after its thread
#endif
template <class T> void retire(T value) noexcept {
    try { reaper.retire(std::make_shared<T>(std::move(value))); } catch (...) {}
}
template <class T> void retire(std::shared_ptr<T> value) noexcept { reaper.retire(std::move(value)); }

// Solver thread (docs/colony-owner.md#pacing). ONI's game thread waits for
// each native frame right after posting it, so a positive frame only hands its
// timestep here and returns. Frames that arrive while a step runs add their
// time to the next step (at most 10 s waits), so the owner never drops game
// time; pacing in the mod normally holds the game clock instead.
void run_frame(std::uint64_t ticket, double seconds, std::uint64_t frames, const char* refusal, std::uint64_t thread,
    bool flush_only=false,std::shared_ptr<ActivityTask> activity={}) noexcept;
void prepare_next_world() noexcept;
struct Solver {
    std::mutex m; std::condition_variable wake, idle;
    std::thread thread;
    bool quit = false, running = false;
    std::function<void()> command;
    std::exception_ptr command_error;
    const char* refusal = nullptr; // a frame the owner must refuse
    std::uint64_t ticket = 0; double seconds = 0; // waiting work
    std::uint64_t frames = 0; // native frames in the waiting work (germs evolve once per frame)
    std::atomic<bool> busy{};
    std::deque<std::shared_ptr<ActivityTask>> activity_work;
    double activity_waiting_seconds=0;
    void loop() {
        // New OS threads can inherit the creator's x87 register/tag state.
        // This thread owns its FP state; each operation then installs the
        // normal ArithmeticScope and restores this clean baseline.
#if defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))
        __asm__ volatile("fninit");
#endif
        (void)std::fesetenv(FE_DFL_ENV);
        const auto id = static_cast<std::uint64_t>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
        std::unique_lock l(m);
        for (;;) {
            wake.wait(l, [&] { return quit || seconds > 0 || refusal || command || !activity_work.empty(); });
            if (quit) return;
            std::shared_ptr<ActivityTask> activity;
            if(!command && !activity_work.empty()){activity=std::move(activity_work.front());activity_work.pop_front();activity_waiting_seconds-=activity->packet.seconds;}
            const auto t = activity?activity->ticket:ticket; const double dt = activity?activity->packet.seconds:seconds;
            const auto r = refusal; const auto f = activity?1:frames;
            auto operation=std::move(command);std::exception_ptr error;
            if(!operation && !activity){seconds = 0; frames = 0; refusal = nullptr;}
            running = true;
            l.unlock();
            if(activity && activity->handed_ns)tick_timing::add(tick_timing_owner_wake,tick_timing::now()-activity->handed_ns);
            const auto frame_begun=activity?tick_timing::now():0;
            if(operation)try{operation();}catch(...){error=std::current_exception();}
            else run_frame(t,dt,f,r,id,false,std::move(activity));
            if(frame_begun)tick_timing::add(tick_timing_owner_frame,tick_timing::now()-frame_begun);
            l.lock();if(operation)command_error=error;
            running = false;
            if (seconds == 0 && !command && activity_work.empty()) busy.store(false, std::memory_order_release);
            idle.notify_all();
            // Idle until the next frame: prepare its private state copy.
            if (!quit && seconds == 0 && !refusal && !command && activity_work.empty()) { l.unlock(); prepare_next_world(); l.lock(); }
        }
    }
    // Waits until no step runs or waits; `discard` drops waiting work first.
    void settle(bool discard) {
        std::unique_lock l(m);
        if (discard) { seconds = 0; frames = 0; refusal = nullptr;activity_work.clear();activity_waiting_seconds=0; }
        idle.wait(l, [&] { return !running && seconds == 0 && !refusal && !command && activity_work.empty(); });
        busy.store(false, std::memory_order_release);
    }
    void execute(std::function<void()> operation) {
        std::unique_lock l(m);
        require(!running && seconds==0 && !refusal && !command && activity_work.empty(),"Fence positive advances before lifecycle commands");
        if(!thread.joinable())thread=std::thread([this]{loop();});
        command_error=nullptr;command=std::move(operation);busy.store(true,std::memory_order_release);wake.notify_one();
        idle.wait(l,[&]{return !running && !command && seconds==0 && !refusal && activity_work.empty();});
        if(command_error)std::rethrow_exception(command_error);
    }
    // Keep the process-resident worker asleep between colonies. Joining a
    // native worker from Unity's managed shutdown can block its DLL cleanup.
    ~Solver() { { std::lock_guard l(m); quit = true; } wake.notify_all(); if (thread.joinable()) thread.join(); }
};
#if defined(_WIN32)
// A stopped native module remains mapped for its callers. Never join threads
// from a Windows static destructor, which runs under the loader lock.
Solver& solver=*new Solver;
void pin_worker_module() {
    static const char anchor=0;
    static const bool pinned=[] {
        HMODULE module{};
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&anchor),&module))throw std::runtime_error("Cannot pin the Windows colony worker module");
        return true;
    }();
    (void)pinned;
}
#else
Solver solver; // declared after the session state, so destroyed before it
#endif

MAOniColonyStatus empty_status() { MAOniColonyStatus s{}; s.struct_size = sizeof(s); s.abi_version = MA_ONI_COLONY_ABI_VERSION; return s; }
void write_error(MAOniColonyStatus& s, const char* text) { std::snprintf(s.error, sizeof(s.error), "%s", text); }

void validate(const MAOniColonyConfig& c) {
    require(c.struct_size == sizeof(c) && c.abi_version == MA_ONI_COLONY_ABI_VERSION, "Invalid colony configuration ABI");
    require((c.flags & ~(MA_ONI_COLONY_PHYSICS_CONDUCTION | MA_ONI_COLONY_GAME_FLOOR | MA_ONI_COLONY_GAME_KERNEL | MA_ONI_COLONY_GAME_SURFACE | MA_ONI_COLONY_GAME_ACTIVITY)) == 0, "Unknown colony physics flag");
    require(!(c.flags&MA_ONI_COLONY_GAME_SURFACE) || (c.flags&MA_ONI_COLONY_GAME_KERNEL), "Game surface profile needs the game kernel");
    require(!(c.flags&MA_ONI_COLONY_GAME_ACTIVITY) || (c.flags&(MA_ONI_COLONY_GAME_KERNEL|MA_ONI_COLONY_GAME_SURFACE))==(MA_ONI_COLONY_GAME_KERNEL|MA_ONI_COLONY_GAME_SURFACE),"Activity profile needs the game surface kernel");
    require((c.flags&(MA_ONI_COLONY_GAME_FLOOR|MA_ONI_COLONY_GAME_KERNEL))!=(MA_ONI_COLONY_GAME_FLOOR|MA_ONI_COLONY_GAME_KERNEL),"Colony game profiles are exclusive");
    require(c.grid_width >= 3 && c.grid_height >= 3 && c.grid_width <= 65535 && c.grid_height <= 65535, "Invalid colony grid");
    require(c.width >= 2 && c.height >= 2 && c.width <= MA_ONI_COLONY_MAXIMUM_SIDE && c.height <= MA_ONI_COLONY_MAXIMUM_SIDE &&
        static_cast<std::uint64_t>(c.width) * c.height <= MA_ONI_COLONY_MAXIMUM_CELLS, "Colony rectangle is outside its size bounds");
    require(static_cast<std::uint64_t>(c.offset_x) + c.width <= c.grid_width && static_cast<std::uint64_t>(c.offset_y) + c.height <= c.grid_height,
        "Colony rectangle leaves the grid");
    require(std::isfinite(c.gravity_m_per_s2) && c.gravity_m_per_s2 >= 0 && c.gravity_m_per_s2 <= 100, "Invalid colony gravity");
    require(std::isfinite(c.maximum_timestep_s) && c.maximum_timestep_s > 0 && c.maximum_timestep_s <= static_cast<double>(.1f), "Invalid colony maximum timestep");
}
std::shared_ptr<const Catalogue> catalogue_of(std::span<const MAOniColonyMaterial> materials) {
    require(!materials.empty() && materials.size() <= 4096, "A colony needs 1..4096 materials");
    std::vector<GameFluidElement> elements;
    for (const auto& m : materials) {
        require(m.struct_size == sizeof(m) && m.abi_version == MA_ONI_COLONY_ABI_VERSION && (m.phase == 1 || m.phase == 2) && m.reserved == 0,
            "Invalid colony material record");
        require(std::memchr(m.id, 0, sizeof(m.id)) != nullptr, "Colony material id is not terminated");
        GameFluidElement e; e.id = m.id; e.hash = m.element_hash; e.native_index = m.native_index; e.gas = m.phase == 1;
        e.molar_mass_kg_per_mol = m.molar_mass_kg_per_mol; e.specific_heat_j_per_kg_k = m.specific_heat_j_per_kg_k;
        e.conductivity_w_per_m_k = m.conductivity_w_per_m_k; e.density_kg_per_m3 = m.density_kg_per_m3;
        e.low_temperature_k = m.low_temperature_k; e.high_temperature_k = m.high_temperature_k;
        e.low_target = m.low_target; e.high_target = m.high_target; e.low_byproduct = m.low_byproduct; e.high_byproduct = m.high_byproduct;
        e.low_byproduct_fraction = m.low_byproduct_fraction; e.high_byproduct_fraction = m.high_byproduct_fraction;
        elements.push_back(std::move(e));
    }
    return std::make_shared<const Catalogue>(build_catalogue(std::move(elements)));
}
// Each pair's critical temperature from the catalogue (no liquid above it).
std::vector<MacSaturationPair> with_critical(const Catalogue& cat, std::vector<MacSaturationPair> pairs) {
    for (auto& p : pairs) for (const auto& c : cat.pairs)
        if (c.liquid == p.liquid && c.vapour == p.vapour && c.critical_k > 0) p.critical_temperature_k = c.critical_k;
    return pairs;
}
// The game-floor profile's per-constituent trace threshold (at most 1 mg by
// the user's decision). Smallest tested decade clearing the captured faults,
// including both liquid-floor starts; new-colony selection stays opt-in.
constexpr double game_floor_trace_kg = 1e-11;
// Profile-6 options for the next new colony (docs/settings.md). The defaults
// are the values profile 5 had before options existed, with the boil-only
// phase rule (user decision 2026-10-28).
MAOniColonyOptions default_options_value() noexcept {
    MAOniColonyOptions o{};
    o.struct_size=sizeof(o);o.abi_version=3;
    o.pressure_maximum_iterations=400;o.heat_maximum_iterations=800;o.flow_parts=2;o.sharpen_liquid_interfaces=1;
    o.maximum_timestep_s=static_cast<double>(.2f);o.trace_sink_threshold_kg=game_floor_trace_kg;o.liquid_stiffness_ratio=.04;
    o.pressure_relative_tolerance=1e-8;o.gas_heat_mixing=8;o.interface_detail_fraction=0;o.phase_relaxation_time_s=1;
    return o;
}
bool sampled_fluid_stride(std::uint32_t stride) noexcept {
    return stride==4 || stride==8 || stride==16;
}
void validate_options(const MAOniColonyOptions& o) {
    const auto within=[](double v,double lo,double hi){return std::isfinite(v) && v>=lo && v<=hi;};
    require(o.struct_size==sizeof(o) && (o.abi_version==2 || o.abi_version==3),"Invalid colony options ABI");
    require(o.evaporation_below_boiling<=1,"Colony phase rule is outside its range");
    require(o.fluid_tick_stride==0 || (o.abi_version==3 && sampled_fluid_stride(o.fluid_tick_stride)),
        "Invalid colony fluid update interval");
    require(o.pressure_maximum_iterations>=400 && o.pressure_maximum_iterations<=65536 &&
        o.heat_maximum_iterations>=800 && o.heat_maximum_iterations<=65536,"Colony solver caps are outside their range");
    require(o.flow_parts>=1 && o.flow_parts<=8 && o.sharpen_liquid_interfaces<=1,"Colony flow options are outside their range");
    require(o.maximum_timestep_s==static_cast<double>(.2f) || o.maximum_timestep_s==static_cast<double>(.1f) ||
        o.maximum_timestep_s==static_cast<double>(.05f),"Colony solver steps must divide the 0.2 s frame into 1, 2 or 4");
    require(within(o.trace_sink_threshold_kg,1e-11,1e-6) && within(o.liquid_stiffness_ratio,.01,1) &&
        within(o.pressure_relative_tolerance,1e-12,1e-4) && within(o.gas_heat_mixing,0,32) &&
        within(o.interface_detail_fraction,0,.5) && within(o.phase_relaxation_time_s,.1,10),"Colony solver options are outside their range");
}
MAOniColonyOptions next_options=default_options_value(); // under lifecycle
unsigned requested_workers = 0; // under lifecycle; zero selects physical cores
MacClosedSettings settings_of(const MAOniColonyConfig& c, const MAOniColonyOptions& o) {
    if(c.flags&MA_ONI_COLONY_GAME_KERNEL) {
        require(!(c.flags&MA_ONI_COLONY_GAME_FLOOR),"Game kernels are exclusive");
        MacClosedSettings game;game.numerical_kernel=MacNumericalKernel::game;game.game_profile=MacGameProfile::game_kernel;
        game.vacuum=MacVacuumRepresentation::void_phase;game.thermal_conduction=(c.flags&MA_ONI_COLONY_PHYSICS_CONDUCTION)!=0;game.gravity_m_per_s2=c.gravity_m_per_s2;
        game.maximum_timestep_s=static_cast<double>(.2f);game.trace_sink_threshold_kg=game_floor_trace_kg;
        const auto selected=[](const char* name){const char* value=std::getenv(name);return value && std::strcmp(value,"1")==0;};
        const bool surface=(c.flags&MA_ONI_COLONY_GAME_SURFACE)!=0 || selected("MA_COLONY_KERNEL3_SURFACE");
        if (surface || selected("MA_COLONY_KERNEL3_POSITIVE")) {
            // The surface selector creates family 8: carried interface
            // momentum and the adopted 1 mg net-volume-bound floor.
            // MA_COLONY_KERNEL3_PROFILE6=1 still creates family 6 for the
            // controls written for it.
            game.game_profile=!surface?MacGameProfile::game_kernel_positive_liquid:
                selected("MA_COLONY_KERNEL3_PROFILE6")?MacGameProfile::game_kernel_bounded_pressure:
                selected("MA_COLONY_KERNEL3_PROFILE7")?MacGameProfile::game_kernel_sized_intervals:
                (c.flags&MA_ONI_COLONY_GAME_ACTIVITY)?MacGameProfile::game_kernel_activity_tiers:MacGameProfile::game_kernel_carried_momentum;
            game.game.liquid_law=MacGameLiquidLaw::positive_segments;
            game.game.pressure_maximum_iterations=400;
            game.game.heat_maximum_iterations=800;
        }
        if(c.flags&MA_ONI_COLONY_GAME_ACTIVITY) {
            // New colonies create profile12: profile9 with the layered vertical
            // remap (profile10, 2026-11-02), the convective adjustment of
            // unstable gas layers (profile11, delegated decision 2026-11-03)
            // and the thin-gas drag (user decision 2026-11-05). Saves restore
            // their own profile. MA_COLONY_KERNEL3_PROFILE9/10/11=1 still
            // creates those profiles for the controls written for them.
            game.game_profile=selected("MA_COLONY_KERNEL3_PROFILE9")?MacGameProfile::game_kernel_activity_tiers:
                selected("MA_COLONY_KERNEL3_PROFILE10")?MacGameProfile::game_kernel_layered_remap:
                selected("MA_COLONY_KERNEL3_PROFILE11")?MacGameProfile::game_kernel_convective:
                MacGameProfile::game_kernel_thin_drag;
            game.game.activity_tiers=next_activity_tiers;
        }
        // Profiles 6-8 save the adopted gas heat mixing (docs/base-game-floor.md,
        // F1 split) and the player's options; the defaults keep every value above.
        if (surface) {
            game.maximum_timestep_s=o.maximum_timestep_s;game.trace_sink_threshold_kg=o.trace_sink_threshold_kg;
            game.game.pressure_maximum_iterations=o.pressure_maximum_iterations;game.game.heat_maximum_iterations=o.heat_maximum_iterations;
            game.game.flow_parts=o.flow_parts;game.game.sharpen_liquid_interfaces=o.sharpen_liquid_interfaces!=0;
            game.game.liquid_stiffness_ratio=o.liquid_stiffness_ratio;game.game.pressure_relative_tolerance=o.pressure_relative_tolerance;
            game.game.gas_heat_mixing=o.gas_heat_mixing;game.game.interface_detail_fraction=o.interface_detail_fraction;
            game.game.phase_relaxation_time_s=o.phase_relaxation_time_s;
            game.game.phase_rule=o.evaporation_below_boiling?MacPhaseRule::equilibrium:MacPhaseRule::boil_only;
        }
        return game;
    }
    MacClosedSettings s; s.maximum_timestep_s = c.maximum_timestep_s; s.numerical_kernel = MacNumericalKernel::production;
    // Newly seeded regions of the older colony profiles must use the same
    // transport and compression laws as their checkpointed neighbours.
    s.momentum_reconstruction = MacMomentumReconstruction::limited_linear;
    s.compression_viscosity = MacCompressionViscosity::acoustic_quadratic;
    s.gravity_m_per_s2 = c.gravity_m_per_s2; s.thermal_conduction = (c.flags & MA_ONI_COLONY_PHYSICS_CONDUCTION) != 0;
    s.vacuum = MacVacuumRepresentation::void_phase; s.reconstruction = MacMaterialReconstruction::interface_plic;
    s.subcell_void = MacSubcellVoidPolicy::expand_unresolved_gas;
    s.gas_expansion_volume_fraction = .001;
    s.step_control = MacStepControl::regional_predictive;
    s.preconditioner = PressurePreconditioner::incomplete_cholesky;
    if (c.flags & MA_ONI_COLONY_GAME_FLOOR) {
        s.game_profile = MacGameProfile::base_game_floor; s.trace_sink_threshold_kg = game_floor_trace_kg;
        s.compatible_void_pressure_work = true; s.recover_mixed_eos_endpoint = true;
        const char* substep_trace = std::getenv("MA_COLONY_SUBSTEP_TRACE");
        s.trace_sink_per_substep = substep_trace && std::strcmp(substep_trace, "1") == 0;
        const char* fast_phase = std::getenv("MA_COLONY_FAST_PHASE_EOS");
        s.fast_phase_trial_eos = fast_phase && std::strcmp(fast_phase, "1") == 0;
    }
    return s;
}
// Which phase ONI's grid shows for a cell that holds gas and liquid
// (docs/colony-owner.md#the-shown-phase). Since 1.13.0 (user decision
// 2026-11-23) a cell shows its liquid whenever it holds any: from the share of
// its volume at which the readings report liquid at all (0.001 %, about 10 g
// of water; below that it is a trace, as a trace gas is). Until then liquid
// was shown only from half the cell, so a puddle under air, the top of a pool
// and a film on a floor looked like air, and the game's own tools (the mop,
// a liquid pump's intake) could not find them. A cell without gas shows its
// liquid whatever its share.
//
// Since 1.13.3 (the user's playtest of 2026-11-24: 12 and 24 g of polluted
// water hanging in a shaft's air drew whole liquid tiles) so small a liquid
// shows only where it rests: on a solid cell, the grid's floor, a closed
// face, a tile that holds liquid up (an airflow tile), or a cell that is at
// least half liquid (a pool). Liquid in mid-air shows from 0.1 % of the cell
// (about 1 kg of water: a stream, not a trace); below that the cell shows
// its gas, and the readings still report the liquid.
constexpr double shown_liquid_fraction = 1e-5;
constexpr float resting_liquid_fraction = 1e-5f, airborne_liquid_fraction = 1e-3f, pool_fraction = .5f;
// The rule without the cell's surroundings (the whole-cell germ medium of the
// profiles before carriers).
constexpr bool shows_liquid(double liquid_volume, double cell_volume, double gas_mass) noexcept {
    return liquid_volume >= shown_liquid_fraction * cell_volume || gas_mass == 0;
}
// The liquid ONI's own freezing may take with its cell: it fills at least half
// the cell, or the cell holds no gas (the cells that showed liquid before
// 1.13.0). ONI freezes a shown liquid into a tile and the cell closes. A
// smaller liquid beside gas freezes in the owner instead, into debris
// (convert_identities), so a frozen film never walls off a room's tile.
constexpr double tile_freezing_fraction = .5;
std::size_t rect_index(const MAOniColonyConfig& c, std::uint32_t public_cell) {
    const auto x = public_cell % c.grid_width, y = public_cell / c.grid_width;
    require(public_cell < c.grid_width * c.grid_height && x >= c.offset_x && x < c.offset_x + c.width && y >= c.offset_y && y < c.offset_y + c.height,
        "Cell is outside the colony rectangle");
    return (x - c.offset_x) + static_cast<std::size_t>(y - c.offset_y) * c.width;
}
std::vector<long double> totals(const MacClosedWorld& w) {
    std::vector<long double> out(w.registry().size());
    // Walls and zero masses add nothing; skipping them leaves every sum unchanged.
    const auto& st = w.state();
    for (std::size_t i = 0; i < st.cells.size(); ++i) {
        if (st.grid.walls[i]) continue;
        const auto& masses = st.cells[i].mixture.masses;
        for (std::size_t k = 0; k < out.size(); ++k) if (const double m = masses[k]; m != 0) out[k] += m;
    }
    return out;
}
// A cell's reading. A trace far below binary64's normal range (a rounding
// product of the production kernel) has no representable volume in the
// reference EOS; the reading leaves such traces out, as their mass and energy
// are far below the resolution of the cell's.
experimental::ReferenceEquilibriumState evaluate_cell(const FluidThermodynamics& eos, const MixtureInventory& m, double volume) {
    try { return eos.evaluate(m, volume); }
    catch (const std::exception&) {
        auto kept = m; bool dropped = false;
        for (auto& x : kept.masses) if (x > 0 && x < 1e-300) { x = 0; dropped = true; }
        if (!dropped) throw;
        return eos.evaluate(kept, volume);
    }
}
// U+K+G for the ledger (checked to a millionth): U with its stored
// remainder, K from each face's inertia (half the mass of each open cell
// beside it), G at cell centres.
long double energy_of(const MacClosedWorld& w) {
    const auto& st = w.state(); const auto& grid = st.grid; long double value = 0;
    const double g = w.settings().gravity_m_per_s2;
    // Reuse each exact mass; retain the original energy summation order.
    std::vector<double> mass(st.cells.size());
    for (std::size_t i = 0; i < st.cells.size(); ++i) {
        if (grid.walls[i]) continue; // a wall holds no fluid and adds nothing
        const auto& cell = st.cells[i]; mass[i]=cell.mixture.mass();
        value += static_cast<long double>(cell.mixture.energy) + cell.energy_remainder_j.projected + mac_energy_long_double(cell.energy_remainder_j.full);
        value += static_cast<long double>(mass[i]) * g * ((static_cast<double>(i / grid.width) + .5) * grid.spacing_m);
    }
    const auto half = [&](std::size_t cell) { return cell < st.cells.size() && !grid.walls[cell] ? .5L * mass[cell] : 0.L; };
    const auto jx = st.full_momentum_x.empty() ? std::vector<MacScaled>{} : mac_field_values(st.momentum_x, st.full_momentum_x);
    const auto jy = st.full_momentum_y.empty() ? std::vector<MacScaled>{} : mac_field_values(st.momentum_y, st.full_momentum_y);
    for (std::size_t y = 0; y < grid.height; ++y) for (std::size_t x = 0; x < grid.x_width(); ++x) {
        const auto f = grid.x_face(x, y); const long double j = jx.empty() ? st.momentum_x[f] : jx[f].project().value;
        if (j == 0) continue;
        const long double inertia = (x > 0 || grid.periodic_x ? half((x + grid.width - 1) % grid.width + y * grid.width) : 0.L) + (x < grid.width ? half(x + y * grid.width) : 0.L);
        if (inertia > 0) value += .5L * j * j / inertia;
    }
    for (std::size_t y = 0; y < grid.y_height(); ++y) for (std::size_t x = 0; x < grid.width; ++x) {
        const auto f = grid.y_face(x, y); const long double j = jy.empty() ? st.momentum_y[f] : jy[f].project().value;
        if (j == 0) continue;
        const long double inertia = (y > 0 || grid.periodic_y ? half(x + ((y + grid.height - 1) % grid.height) * grid.width) : 0.L) + (y < grid.height ? half(x + y * grid.width) : 0.L);
        if (inertia > 0) value += .5L * j * j / inertia;
    }
    return value;
}
using detail::dominant_germ;
long double parcel_energy(const MacFluidParcel& p) {
    return static_cast<long double>(p.internal_energy_j) + static_cast<long double>(p.flow_work_j) +
        mac_energy_long_double(p.resolved_kinetic_energy) + mac_energy_long_double(p.potential_energy);
}
std::atomic<std::size_t> refused_reading{SIZE_MAX}; // control hook: a rect cell whose reading throws
struct Projection {
    ProjectionTable<MAOniColonyCellView> views;
    ProjectionTable<MAOniColonyReading> readings;
    ProjectionTable<MAOniColonyConstituent> parts;
    std::vector<std::uint32_t> block_readings, block_parts;
    bool refused_reading = false;
    std::size_t blocks = 0, reused_blocks = 0, reused_cells = 0;
    double setup_ms = 0, cells_ms = 0, join_ms = 0; // diagnostics (stage log)
};
// The fields a cell's view and reading are made from, bit for bit: its
// energy, species masses and passive quantities.
bool same_projected_cell(const MacMaterialCell& a, const MacMaterialCell& b) noexcept {
    const auto bits = [](double x, double y) { return std::memcmp(&x, &y, sizeof x) == 0; };
    if (!bits(a.mixture.energy, b.mixture.energy)) return false;
    const auto& x = a.mixture.masses; const auto& y = b.mixture.masses;
    if (x.size() != y.size()) return false;
    // Immutable zero and frozen snapshots can already share the same bytes.
    if (x.data() != y.data() && !x.empty() && std::memcmp(x.data(), y.data(), x.size() * sizeof(double)) != 0) return false;
    if (a.passive_quantities.size() != b.passive_quantities.size()) return false;
    for (std::size_t q = 0; q < a.passive_quantities.size(); ++q)
        if (a.passive_quantities[q].identity != b.passive_quantities[q].identity ||
            !bits(a.passive_quantities[q].quantity, b.passive_quantities[q].quantity)) return false;
    return true;
}
// A block of the previous publication can stand for this projection's when
// everything its views and readings are made from is the same: the cells
// (one shared copy-on-write chunk, so equal values), walls, occupied volumes,
// the reading's EOS and settings, and the session's geometry. A world's
// species registry is its catalogue's (every owner world is built from the
// session catalogue's registry, and derived worlds copy it), so the same
// catalogue means the same registry.
bool same_projection_inputs(const Session& s, const MacClosedWorld& w, const Published& p) {
    if (!p.world || p.catalogue != s.catalogue || p.status.session != s.status.session || p.refused_reading) return false;
    const auto& a = p.world->state(); const auto& b = w.state();
    const auto& x = p.world->settings(); const auto& y = w.settings();
    return p.world->registry().size() == w.registry().size() && &p.world->thermodynamics() == &w.thermodynamics() &&
        x.numerical_kernel == y.numerical_kernel && x.game.liquid_stiffness_ratio == y.game.liquid_stiffness_ratio &&
        x.game.liquid_law == y.game.liquid_law && a.grid.width == b.grid.width && a.grid.height == b.grid.height &&
        a.grid.spacing_m == b.grid.spacing_m && a.cells.size() == b.cells.size() && p.views.size() == b.cells.size() &&
        a.occupied_volumes_m3.size() == b.occupied_volumes_m3.size() &&
        p.config.vacuum_index == s.config.vacuum_index && p.config.offset_x == s.config.offset_x &&
        p.config.offset_y == s.config.offset_y && p.config.width == s.config.width && p.config.grid_width == s.config.grid_width;
}
std::atomic<std::uint64_t> projection_blocks_reused{0}, projection_cells_reused{0};
// Stage log only: refused flow trials since the process started (count, ms).
std::pair<std::size_t, double> refused_totals{0, 0.};
// MA_COLONY_PROJECTION_FRESH=1 (diagnostic) projects every block afresh;
// results must not depend on it.
std::atomic<bool> projection_reuse_enabled{[] { const char* value = std::getenv("MA_COLONY_PROJECTION_FRESH"); return !(value && std::strcmp(value, "1") == 0); }()};
bool projection_reuse() { return projection_reuse_enabled.load(std::memory_order_relaxed); }
// The views ONI sees and the presentation's readings, from one reference EOS
// evaluation per cell on the solver thread; the game thread only copies them.
Projection project(const Session& s, const MacClosedWorld& w) {
    auto mark = std::chrono::steady_clock::now();
    const auto lap_ms = [&mark] { const auto now = std::chrono::steady_clock::now(); const double ms = std::chrono::duration<double, std::milli>(now - mark).count(); mark = now; return ms; };
    const auto& st = w.state(); const auto& registry = w.registry(); const auto& c = *s.catalogue;
    Projection out; out.views.resize(st.cells.size()); auto& views = out.views;
    constexpr std::size_t block_size = 1024;
    static_assert(block_size == MacChunkStore<MacMaterialCell>::chunk_size, "A projection block is one cell chunk");
    const auto blocks = (st.cells.size() + block_size - 1) / block_size;
    std::vector<std::vector<MAOniColonyReading>> block_readings(blocks);
    std::vector<std::vector<MAOniColonyConstituent>> block_parts(blocks);
    // A cell whose reading the reference EOS refuses keeps its previous view
    // for this frame (the owner's state is unchanged; only its reading waits).
    std::shared_ptr<const Published> previous; { std::lock_guard lock(publication); previous = latest; }
    const bool fallback = previous && previous->views.size() == views.size();
    out.refused_reading = refused_reading.load(std::memory_order_relaxed) != SIZE_MAX;
    const bool reuse = projection_reuse() && !out.refused_reading && previous &&
        previous->block_readings.size() == blocks + 1 && same_projection_inputs(s, w, *previous);
    std::vector<std::uint8_t> reused(blocks);
    // Reuse a block whose inputs equal the previous publication's.
    const auto reuse_block = [&](std::size_t block) {
        const auto& ps = previous->world->state();
        if (ps.cells.chunk_identity(block) != st.cells.chunk_identity(block)) return false;
        const auto first = block * block_size, last = std::min(st.cells.size(), first + block_size);
        if (!std::equal(st.grid.walls.begin() + static_cast<std::ptrdiff_t>(first), st.grid.walls.begin() + static_cast<std::ptrdiff_t>(last),
                        ps.grid.walls.begin() + static_cast<std::ptrdiff_t>(first))) return false;
        if (!st.occupied_volumes_m3.empty() &&
            std::memcmp(st.occupied_volumes_m3.data() + first, ps.occupied_volumes_m3.data() + first, (last - first) * sizeof(double)) != 0) return false;
        std::copy(previous->views.begin() + static_cast<std::ptrdiff_t>(first), previous->views.begin() + static_cast<std::ptrdiff_t>(last),
                  views.begin() + static_cast<std::ptrdiff_t>(first));
        // Keep the previous ranges intact until the join knows their new offsets.
        reused[block] = 1;
        return true;
    };
    // In a block that changed, a cell whose inputs equal its previous ones
    // (bit for bit) takes its previous view and reading. `at` walks the
    // previous block's readings, which are in cell order.
    std::vector<std::uint32_t> reused_cells(blocks);
    const auto reuse_cell = [&](std::size_t i, std::size_t block, std::size_t& at) {
        const auto& ps = previous->world->state();
        if (ps.grid.walls[i] != st.grid.walls[i]) return false;
        // A wall always has the default view and no reading.
        if (st.grid.walls[i]) { views[i] = {}; ++reused_cells[block]; return true; }
        if (!st.occupied_volumes_m3.empty() &&
            std::memcmp(&st.occupied_volumes_m3[i], &ps.occupied_volumes_m3[i], sizeof(double)) != 0) return false;
        // Same stamp: the same value, unread (mac_cell_store.hpp).
        if (ps.cells.cell_stamp(i) != st.cells.cell_stamp(i) && !same_projected_cell(ps.cells[i], st.cells[i])) return false;
        views[i] = previous->views[i];
        ++reused_cells[block];
        // Phase flags include even a trace that rounds to zero in the view.
        // Only a cell with a phase can have a reading. The next such cell
        // will advance the cursor past any skipped readings.
        if (!(views[i].flags & (MA_ONI_COLONY_VIEW_GAS | MA_ONI_COLONY_VIEW_LIQUID))) return true;
        const auto cell = static_cast<std::uint32_t>((geometry.offset_x + i % geometry.width) + (geometry.offset_y + i / geometry.width) * geometry.grid_width);
        const auto end = previous->block_readings[block + 1];
        while (at < end && previous->readings[at].public_cell < cell) ++at;
        if (at < end && previous->readings[at].public_cell == cell) {
            auto r = previous->readings[at++];
            auto& parts = block_parts[block];
            const auto from = previous->parts.begin() + r.first_constituent;
            r.first_constituent = static_cast<std::uint32_t>(parts.size());
            parts.insert(parts.end(), from, from + r.constituents);
            block_readings[block].push_back(r);
        }
        return true;
    };
    const auto project_cell = [&](std::size_t i, std::size_t block) {
        auto& v = views[i];
        v = {};
        if (st.grid.walls[i]) return;
        v.flags = MA_ONI_COLONY_VIEW_OWNED; v.element_index = s.config.vacuum_index;
        const auto& m = st.cells[i].mixture;
        if (m.masses.implicit_zero()) return;
        // Validated component masses are finite and nonnegative, so the
        // total is positive exactly when the first positive entry exists.
        const std::vector<double>& masses = m.masses;
        const auto first = std::find_if(masses.begin(), masses.end(), [](double mass) { return mass > 0; });
        if (first == masses.end()) return;
        // One reading per worker thread, its storage reused cell to cell.
        thread_local experimental::ReferenceEquilibriumState scratch;
        const experimental::ReferenceEquilibriumState* evaluated = nullptr;
        try {
            if (i == refused_reading.load(std::memory_order_relaxed)) throw std::runtime_error("Reading refused (control)");
            if (w.settings().numerical_kernel==MacNumericalKernel::game) w.cell_presentation(i, scratch);
            else scratch = evaluate_cell(w.thermodynamics(), m, mac_material_volume(st, i));
            evaluated = &scratch;
        }
        catch (const std::exception&) { if (w.settings().numerical_kernel==MacNumericalKernel::game || !fallback) throw; v = previous->views[i]; return; }
        if (!std::isfinite(evaluated->temperature_k)) { if (!fallback) throw std::runtime_error("A cell reads a non-finite temperature"); v = previous->views[i]; return; }
        const auto& reading = *evaluated;
        auto& parts = block_parts[block];
        MAOniColonyReading r{};
        r.first_constituent = static_cast<std::uint32_t>(parts.size());
        double gas = 0, liquid = 0, best_gas = 0, best_liquid = 0; std::size_t gas_k = 0, liquid_k = 0;
        for (std::size_t k = static_cast<std::size_t>(first - masses.begin()); k < registry.size(); ++k) {
            const double mass = masses[k]; if (mass == 0) continue;
            if (registry[k].phase == Phase::gas) { gas += mass; if (mass > best_gas) { best_gas = mass; gas_k = k; } }
            else { liquid += mass; if (mass > best_liquid) { best_liquid = mass; liquid_k = k; } }
            if (mass > 0) {
                parts.push_back({static_cast<std::uint32_t>(k), 0, mass, reading.partial_volumes_m3[k]});
                if (!c.materials[k].game.gas) r.liquid_volume_m3 += reading.partial_volumes_m3[k];
            }
        }
        // By the share alone, on the view's own binary32 value; shown_phase_by_support
        // below then settles the small liquids beside gas.
        const bool liquid_dominant = static_cast<float>(reading.liquid_volume_m3 / st.grid.volume_m3()) >= resting_liquid_fraction || gas == 0;
        v.element_index = c.materials[liquid_dominant ? liquid_k : gas_k].game.native_index;
        v.flags |= (gas > 0 ? MA_ONI_COLONY_VIEW_GAS : 0U) | (liquid > 0 ? MA_ONI_COLONY_VIEW_LIQUID : 0U);
        v.mass_kg = static_cast<float>(liquid_dominant ? liquid : gas);
        // ONI's native heat code asserts on temperatures outside its range; a
        // trace's formal temperature can lie far beyond it (a sub-resolution
        // energy over a vanishing heat capacity). ONI sees the nearest bound.
        v.temperature_k = static_cast<float>(std::clamp(reading.temperature_k, 1.0, 9999.0));
        v.pressure_pa = static_cast<float>(reading.mechanical_pressure_pa);
        v.liquid_fraction = static_cast<float>(reading.liquid_volume_m3 / st.grid.volume_m3());
        const auto germ = dominant_germ(st.cells[i].passive_quantities);
        v.disease = germ.first; v.disease_count = germ.second;
        // A cell without a reading (refused above) keeps its vanilla presentation.
        r.public_cell = static_cast<std::uint32_t>((geometry.offset_x + i % geometry.width) + (geometry.offset_y + i / geometry.width) * geometry.grid_width);
        r.temperature_k = reading.temperature_k; r.mechanical_pressure_pa = reading.mechanical_pressure_pa; r.gas_pressure_pa = reading.gas_pressure_pa;
        r.internal_energy_j = m.energy; r.occupied_volume_m3 = mac_material_volume(st, i);
        r.constituents = static_cast<std::uint32_t>(parts.size()) - r.first_constituent;
        block_readings[block].push_back(r);
    };
    const auto options = mac_kernel_default_options();
    const auto threads = static_cast<unsigned>(std::min<std::size_t>(options.threads,
        std::max<std::size_t>(1, blocks / options.minimum_blocks_per_thread)));
    out.setup_ms = lap_ms();
    mac_kernel::pool_for(threads).run(blocks, [&](std::size_t block) {
        if (reuse) {
            if (reuse_block(block)) return;
            block_readings[block].reserve(previous->block_readings[block + 1] - previous->block_readings[block]);
            block_parts[block].reserve(previous->block_parts[block + 1] - previous->block_parts[block]);
        }
        std::size_t at = reuse ? previous->block_readings[block] : 0;
        for (std::size_t i = block * block_size; i < std::min(st.cells.size(), (block + 1) * block_size); ++i)
            if (!reuse || !reuse_cell(i, block, at)) project_cell(i, block);
    });
    // The shown phase of a small liquid beside gas (shown_liquid_fraction):
    // liquid where it rests, gas in mid-air. Every such cell is decided again
    // from the finished views, a reused one too, since what lies under a cell
    // may have changed while the cell did not. A cell's flags and liquid
    // share are not changed here, so the blocks do not depend on each other.
    {
        const auto width = st.grid.width; const auto both = MA_ONI_COLONY_VIEW_GAS | MA_ONI_COLONY_VIEW_LIQUID;
        mac_kernel::pool_for(threads).run(blocks, [&](std::size_t block) {
            for (std::size_t i = block * block_size; i < std::min(st.cells.size(), (block + 1) * block_size); ++i) {
                auto& v = views[i];
                if ((v.flags & both) != both || !(v.liquid_fraction >= resting_liquid_fraction) || v.liquid_fraction >= airborne_liquid_fraction) continue;
                bool rests = i < width;
                if (!rests) {
                    const auto below = i - width; const auto& under = views[below];
                    rests = st.grid.walls[below] || (below < s.blocking.size() && s.blocking[below]) ||
                        (!st.grid.closed_y.empty() && st.grid.closed_y[st.grid.y_face(i % width, i / width)]) ||
                        ((under.flags & MA_ONI_COLONY_VIEW_LIQUID) && (!(under.flags & MA_ONI_COLONY_VIEW_GAS) || under.liquid_fraction >= pool_fraction));
                }
                const auto& m = st.cells[i].mixture;
                double held = 0, best = 0; std::size_t shown = SIZE_MAX;
                for (std::size_t k = 0; k < registry.size(); ++k) {
                    const double mass = m.masses[k];
                    if (mass == 0 || (registry[k].phase == Phase::gas) == rests) continue;
                    held += mass; if (mass > best) { best = mass; shown = k; }
                }
                if (shown == SIZE_MAX) continue;
                v.element_index = c.materials[shown].game.native_index; v.mass_kg = static_cast<float>(held);
            }
        });
    }
    out.cells_ms = lap_ms();
    // The blocks' readings and parts joined in block order: each block's
    // place found first, then each block copied into it on the pool.
    std::vector<std::size_t> reading_start(blocks + 1), part_start(blocks + 1);
    for (std::size_t b = 0; b < blocks; ++b) {
        reading_start[b + 1] = reading_start[b] + (reused[b] ?
            previous->block_readings[b + 1] - previous->block_readings[b] : block_readings[b].size());
        part_start[b + 1] = part_start[b] + (reused[b] ?
            previous->block_parts[b + 1] - previous->block_parts[b] : block_parts[b].size());
    }
    out.readings.resize(reading_start[blocks]); out.parts.resize(part_start[blocks]);
    out.block_readings.resize(blocks + 1); out.block_parts.resize(blocks + 1);
    for (std::size_t b = 0; b <= blocks; ++b) {
        out.block_readings[b] = static_cast<std::uint32_t>(reading_start[b]); out.block_parts[b] = static_cast<std::uint32_t>(part_start[b]);
    }
    mac_kernel::pool_for(threads).run(blocks, [&](std::size_t b) {
        std::span<const MAOniColonyReading> readings = block_readings[b];
        std::span<const MAOniColonyConstituent> parts = block_parts[b];
        const auto base = reused[b] ? previous->block_parts[b] : 0U;
        if (reused[b]) {
            readings = std::span(previous->readings).subspan(previous->block_readings[b], reading_start[b + 1] - reading_start[b]);
            parts = std::span(previous->parts).subspan(base, part_start[b + 1] - part_start[b]);
        }
        auto at = out.readings.begin() + static_cast<std::ptrdiff_t>(reading_start[b]);
        for (auto r : readings) { r.first_constituent = r.first_constituent - base + out.block_parts[b]; *at++ = r; }
        std::copy(parts.begin(), parts.end(), out.parts.begin() + static_cast<std::ptrdiff_t>(part_start[b]));
    });
    out.blocks = blocks; for (const auto r : reused) out.reused_blocks += r;
    for (const auto n : reused_cells) out.reused_cells += n;
    projection_blocks_reused.fetch_add(out.reused_blocks, std::memory_order_relaxed);
    projection_cells_reused.fetch_add(out.reused_cells, std::memory_order_relaxed);
    out.join_ms = lap_ms();
    return out;
}
std::shared_ptr<Published> make_publication(const Session& s, Projection projection, bool same_frame_edit=false) {
    auto p = std::make_shared<Published>();
    p->serial=publication_serial.fetch_add(1,std::memory_order_relaxed)+1;
    p->same_frame_edit=same_frame_edit;
    p->config=s.config; p->status = s.status; p->activity_sequence=s.activity_sequence; p->views = std::move(projection.views); p->readings = std::move(projection.readings); p->parts = std::move(projection.parts);
    p->block_readings = std::move(projection.block_readings); p->block_parts = std::move(projection.block_parts); p->refused_reading = projection.refused_reading;
    p->world = s.world; p->catalogue = s.catalogue; p->precision=s.precision;
    p->native_arena=s.native_arena;p->native_arena_owner_frames=s.native_arena_owner_frames;
    auto& b = p->biology; b.struct_size = sizeof(b); b.abi_version = 1; b.mode = s.germ_mode;
    b.frames = s.biology_frames; b.cultures = s.clocks.size() + s.wet_clocks.size(); b.germ_cells = s.germ_cells; b.audit_error = s.biology_error;
    for (const auto* clocks : {&s.clocks, &s.wet_clocks})
        for (const auto& held : *clocks) if (held.clock.mode == biology::expected_mode) ++b.expected_cultures;
    for (const auto& [identity, a] : s.accounts) {
        const auto held = s.germs_held.find(identity);
        p->germ_accounts.push_back({identity, static_cast<double>(a.born), static_cast<double>(a.died), static_cast<double>(a.culled),
            static_cast<double>(a.moved), static_cast<double>(a.edited_in), static_cast<double>(a.edited_out), held == s.germs_held.end() ? 0 : held->second});
        b.born += static_cast<double>(a.born); b.died += static_cast<double>(a.died); b.culled += static_cast<double>(a.culled);
        b.moved += static_cast<double>(a.moved); b.edited_in += static_cast<double>(a.edited_in); b.edited_out += static_cast<double>(a.edited_out);
    }
    b.identities = static_cast<std::uint32_t>(p->germ_accounts.size());
    long double booked=0; const auto& L=s.ledger;
    for (std::size_t k=0;k<L.initial.size();++k)
        booked+=L.initial[k]+L.injected[k]-L.extracted[k]-L.sunk[k]-L.trace[k]+L.converted[k];
    p->booked_mass_kg=static_cast<double>(booked);
    p->booked_heat_j=static_cast<double>(L.heat);
    return p;
}
void publish(const Session& s, Projection projection, bool same_frame_edit=false) {
    auto p=make_publication(s,std::move(projection),same_frame_edit);
    // The replaced publication (often the last holder of the previous
    // frame's cells, several ms to free) is released after the lock, so
    // readers never wait for it, and freed by the reaper.
    std::shared_ptr<const Published> replaced;
    {
        std::lock_guard lock(publication);
        if (retained_sample_frames) {
            sample_frames.insert_or_assign(p->status.completed_frames,p);
            while (sample_frames.size()>retained_sample_frames) sample_frames.erase(sample_frames.begin());
        }
        replaced = std::exchange(latest, std::move(p));
    }
    retire(std::move(replaced));
}
void publish(const Session& s) { publish(s, project(s, *s.world)); }
void fault(Session& s, const char* why) noexcept {
    // Keep the originating failure. Native callbacks can still arrive after
    // an adapter fault, and their missing frame inputs are only a consequence.
    if (s.status.state == 2) return;
    s.status.state = 2; write_error(s.status, why);
    end_face_forces(false);
    try { auto p = std::make_shared<Published>(); p->serial=publication_serial.fetch_add(1,std::memory_order_relaxed)+1; p->config=s.config; p->status = s.status;
        { std::lock_guard lock(publication); if (latest) { p->views = latest->views; p->readings = latest->readings; p->parts = latest->parts; p->world = latest->world; p->catalogue = latest->catalogue; p->booked_mass_kg=latest->booked_mass_kg; p->booked_heat_j=latest->booked_heat_j; p->precision=latest->precision;
            p->biology = latest->biology; p->germ_accounts = latest->germ_accounts; } latest = std::move(p); } }
    catch (...) {}
}
void activate(std::unique_ptr<Session> next, std::uint64_t thread) {
    require(!enabled.load(std::memory_order_acquire), "A colony owner is already active");
    next->release_capture.configure(std::getenv("MA_COLONY_RELEASE_DUMP"));
    // Execution only: the kernel's results never depend on its thread count.
    // Execution preference only: automatic uses physical cores; an explicit
    // request may also use SMT threads. Neither is stored in a colony save.
    auto options = mac_kernel_default_options();
    options.threads = requested_workers ? requested_workers : cpu::physical_core_count();
    options.collect_conduction_entropy = false;
    set_mac_kernel_default_options(options);
    next->source_energy = next_source_energy;
    next->status = empty_status(); next->status.state = 1; next->status.session = ++sessions; next->status.start_thread = thread;
    start_thread.store(thread, std::memory_order_relaxed);
    next->status.species = static_cast<std::uint32_t>(next->catalogue->registry.size()); next->status.time_seconds = next->world->time_s();
    for (const auto& r : next->reservoir) next->status.reservoir_kg += r.mass_kg;
    geometry = next->config; owned_count = next->world->state().grid.walls.size();
    owned = std::make_unique<std::atomic<std::uint8_t>[]>(owned_count);
    retiring=std::make_unique<std::atomic<std::uint8_t>[]>(owned_count);retiring_count=0;prepared_retirement.reset();
    outside_world=std::make_unique<std::atomic<std::uint8_t>[]>(owned_count);outside_known.store(false,std::memory_order_relaxed);custody_logged.store(0,std::memory_order_relaxed);
    for (std::size_t i = 0; i < owned_count; ++i) owned[i].store(next->world->state().grid.walls[i] ? 0 : 1, std::memory_order_relaxed);
    { std::lock_guard lock(inputs); pending_transfers.clear(); pending_heat.clear(); paused_heat_retries=0; pending_terrain.clear(); pending_freezes.clear(); pending_germs.clear(); radiation_field = std::make_shared<const std::vector<float>>(); receipts.clear();
      pending_activity.clear();lifecycle_activity.reset();pending_activity_mode.reset();
      activity_session=next->status.session;accepted_activity_sequence=next->activity_sequence;
      requested_activity_tiers=next->world->settings().game.activity_tiers;
      native_activity_inputs={};native_activity_touches.clear();native_activity_ticket=0;native_activity_wake_all.store(false,std::memory_order_relaxed);native_activity_capture_failed.store(false,std::memory_order_relaxed);unrecorded_native_fault.store(false,std::memory_order_relaxed);
      pending_native_arena.reset();pending_native_arena_captures=0;
      precise_receipts.clear(); precise_receipts_enabled = false;
      pipe_jobs.clear(); pending_job_tokens.clear(); receipt_jobs.clear(); accepted_job_token=0;
      awaiting_rebind.clear(); released_rebinds=0;
      receipt_sequence = acknowledged = 0; exchanged = {}; moving_protocol_used=false; moving_outcomes.clear();
      byproduct_batches.clear(); }
    { std::lock_guard o(oracle.m); oracle.cells.clear(); oracle.comparisons = oracle.mismatches = oracle.extinctions = 0; oracle.born = oracle.died = 0; oracle.last.clear(); }
    biology_mode.store(next->germ_mode, std::memory_order_relaxed);
    { std::lock_guard lock(publication); visible.reset(); readers_pinned=false; handoffs.clear(); }
    handed_activity.store(0,std::memory_order_release);
    publish(*next);
    session = std::move(next);
    ma::experimental::game_kernel::reject_log::reset_counts();
    live_parcel_session.store(session->status.session,std::memory_order_release);
    activity_owner.store(mac_game_activity_profile(session->world->settings().game_profile),std::memory_order_release);
    end_face_forces(true);
    for (auto& word : native_fluid_bits) word.store(0, std::memory_order_relaxed);
    for (const auto& material : session->catalogue->materials) {
        const auto id = material.game.native_index; // validated below 65535
        native_fluid_bits[id / 64].fetch_or(std::uint64_t{1} << (id % 64), std::memory_order_relaxed);
    }
    enabled.store(true, std::memory_order_release);
}

// Nearest open cell (breadth first, within `radius`) and its order.
std::vector<std::size_t> nearby(const MacTransportState& st, std::size_t centre, std::uint32_t radius) {
    const auto w = st.grid.width, h = st.grid.height; std::vector<std::size_t> order;
    if (st.grid.walls[centre] == 0) order.push_back(centre);
    // One zeroed mark per grid cell, kept between calls: only the cells this
    // search marks are cleared again, so a search costs its neighbourhood,
    // not the grid.
    thread_local std::vector<std::uint8_t> seen; thread_local std::vector<std::size_t> marked;
    if (seen.size() < st.cells.size()) seen.resize(st.cells.size(), 0);
    struct Clear { ~Clear() { for (const auto i : marked) seen[i] = 0; marked.clear(); } } clear;
    std::vector<std::pair<std::size_t, std::uint32_t>> queue{{centre, 0}}; seen[centre] = 1; marked.push_back(centre);
    for (std::size_t q = 0; q < queue.size(); ++q) {
        const auto [i, d] = queue[q]; if (d == radius) continue;
        const auto x = i % w, y = i / w;
        for (const auto n : {x > 0 ? i - 1 : SIZE_MAX, x + 1 < w ? i + 1 : SIZE_MAX, y > 0 ? i - w : SIZE_MAX, y + 1 < h ? i + w : SIZE_MAX}) {
            if (n == SIZE_MAX || seen[n]) continue;
            seen[n] = 1; marked.push_back(n);
            if (st.grid.walls[n]) continue;
            order.push_back(n); queue.emplace_back(n, d + 1);
        }
    }
    return order;
}
}

// Moves material between cells: extract each move's mass, then inject each
// target's parcels at the temperature whose internal energy is their U+K+G
// less the potential at the target. Both directions are booked, so the ledger
// closes whatever the rounding.
thread_local std::vector<std::uint8_t>* external_activity_touched=nullptr;
// until_refused: stop at the first injection too small to change its cell
// (fewer parcels than edits) instead of failing the whole batch.
MacFluidTransferResult external_transfers(MacClosedWorld&& world,std::span<const MacFluidTransfer> edits,MacFluidTransferTopology topology,
    bool until_refused=false) {
    auto result=until_refused?std::move(world).with_fluid_transfers_until_refused(edits,topology):
        std::move(world).with_fluid_transfers(edits,topology);
    if(external_activity_touched)for(const auto& parcel:result.parcels)
        if(parcel.mass_kg>0)(*external_activity_touched)[parcel.cell_index]=1;
    return result;
}
struct Move { std::size_t from = 0, to = 0, species = 0; double mass = 0; };
MacClosedWorld move_material(MacClosedWorld world, std::span<const Move> moves, Ledger& L, MAOniColonyStatus& st) {
    if (moves.empty()) return world;
    const auto& registry = world.registry(); const double g = world.settings().gravity_m_per_s2;
    struct Target { std::vector<double> masses; long double energy = 0, heat = 0, mass = 0; PassiveQuantities germs; };
    std::map<std::size_t, Target> targets;
    for (std::size_t first = 0; first < moves.size(); first += 4096) {
        std::vector<MacFluidTransfer> edits;
        for (std::size_t k = first; k < std::min(moves.size(), first + 4096); ++k) edits.push_back({moves[k].from, moves[k].species, false, moves[k].mass, 0});
        auto result = external_transfers(std::move(world),edits, MacFluidTransferTopology::occupied_mixture);
        world = std::move(result.world);
        for (std::size_t k = 0; k < result.parcels.size(); ++k) {
            const auto& p = result.parcels[k]; auto& t = targets[moves[first + k].to];
            if (t.masses.empty()) t.masses.assign(registry.size(), 0);
            t.masses[p.species_index] += p.mass_kg; t.energy += parcel_energy(p); t.heat += p.mass_kg * p.temperature_k; t.mass += p.mass_kg;
            add_passive_quantities(t.germs, p.passives, 1);
            L.extracted[p.species_index] += p.mass_kg; L.energy_out += parcel_energy(p);
        }
    }
    std::vector<MacFluidTransfer> inject;
    for (const auto& [to, t] : targets) {
        if (!(t.mass > 0)) continue;
        long double offset = 0, capacity = 0;
        for (std::size_t k = 0; k < t.masses.size(); ++k) if (t.masses[k] > 0) {
            offset += t.masses[k] * registry[k].internal_energy(0); capacity += t.masses[k] * registry[k].cv();
        }
        const long double potential = t.mass * g * ((static_cast<double>(to / world.state().grid.width) + .5) * world.state().grid.spacing_m);
        double temperature = static_cast<double>((t.energy - potential - offset) / capacity);
        if (!std::isfinite(temperature) || !(temperature > 1)) temperature = static_cast<double>(t.heat / t.mass);
        bool first = true;
        for (std::size_t k = 0; k < t.masses.size(); ++k) if (t.masses[k] > 0) {
            inject.push_back({to, k, true, t.masses[k], temperature});
            if (first) inject.back().passives = t.germs; // germs travel with the moved material
            first = false;
        }
    }
    for (std::size_t first = 0; first < inject.size(); first += 4096) {
        const std::span<const MacFluidTransfer> batch(inject.data() + first, std::min<std::size_t>(4096, inject.size() - first));
        auto result = external_transfers(std::move(world),batch, MacFluidTransferTopology::occupied_mixture);
        world = std::move(result.world);
        for (const auto& p : result.parcels) { L.injected[p.species_index] += p.mass_kg; L.energy_in += parcel_energy(p); }
    }
    (void)st;
    return world;
}
// Airflow tiles (docs/colony-owner.md#airflow-tiles): for this step every face
// of a liquid-blocking cell closes while liquid is on either side of it.
double liquid_mass(const MacClosedWorld& world, std::size_t i) {
    const auto& m = world.state().cells[i].mixture; const auto& registry = world.registry(); double total = 0;
    for (std::size_t k = 0; k < m.masses.size(); ++k) if (registry[k].phase == Phase::liquid) total += m.masses[k];
    return total;
}
// Session marks start at zero, are written as booleans and validated on
// restore. A byte search avoids both face sweeps when no tile blocks liquid.
bool has_liquid_blocker(const Session& s) {
    return !s.blocking.empty() && std::memchr(s.blocking.data(), 1, s.blocking.size());
}
MacClosedWorld close_blocked_faces(const Session& s, MacClosedWorld world) {
    const auto& grid = world.state().grid; const auto w = grid.width, h = grid.height;
    if (!has_liquid_blocker(s)) {
        if (grid.closed_x.empty() && grid.closed_y.empty()) return world;
        return world.with_closed_faces({}, {});
    }
    std::vector<std::uint8_t> x(grid.x_width() * h, 0), y(w * grid.y_height(), 0); bool any = false;
    const auto check = [&](std::size_t a, std::size_t b) {
        if (!(s.blocking[a] || s.blocking[b]) || grid.walls[a] || grid.walls[b]) return false;
        return liquid_mass(world, a) > 0 || liquid_mass(world, b) > 0;
    };
    for (std::size_t row = 0; row < h; ++row) for (std::size_t col = 1; col < w; ++col)
        if (check(col - 1 + row * w, col + row * w)) { x[grid.x_face(col, row)] = 1; any = true; }
    for (std::size_t row = 1; row < h; ++row) for (std::size_t col = 0; col < w; ++col)
        if (check(col + (row - 1) * w, col + row * w)) { y[grid.y_face(col, row)] = 1; any = true; }
    if (!any) { x.clear(); y.clear(); }
    if (x == grid.closed_x && y == grid.closed_y) return world;
    return world.with_closed_faces(std::move(x), std::move(y));
}
// Direct inputs and phase changes may place liquid inside a blocking cell.
// Move that inventory to the open neighbour holding the most liquid, or the
// one below. Legacy owners also use this for liquid arriving during flow.
MacClosedWorld expel_blocked_liquid(Session& s, MacClosedWorld world, std::span<const double> due={}) {
    const auto& grid = world.state().grid; const auto w = grid.width, h = grid.height; std::vector<struct Move> moves;
    if (!has_liquid_blocker(s)) return world;
    for (std::size_t i = 0; i < s.blocking.size(); ++i) {
        if ((!due.empty() && due[i]==0) || !s.blocking[i] || grid.walls[i] || !(liquid_mass(world, i) > 0)) continue;
        const auto x = i % w, yy = i / w; std::size_t best = SIZE_MAX; double most = -1;
        for (const auto n : {yy > 0 ? i - w : SIZE_MAX, x > 0 ? i - 1 : SIZE_MAX, x + 1 < w ? i + 1 : SIZE_MAX, yy + 1 < h ? i + w : SIZE_MAX}) {
            if (n == SIZE_MAX || grid.walls[n] || s.blocking[n] || s.space[n]) continue;
            const double held = liquid_mass(world, n);
            if (held > most) { most = held; best = n; }
        }
        if (best == SIZE_MAX) continue;
        const auto& m = world.state().cells[i].mixture; const auto& registry = world.registry();
        for (std::size_t k = 0; k < m.masses.size(); ++k) if (registry[k].phase == Phase::liquid && m.masses[k] > 0) moves.push_back({i, best, k, m.masses[k]});
    }
    return moves.empty() ? world : move_material(std::move(world), moves, s.ledger, s.status);
}
// Terrain edits at the start of a frame (docs/colony-owner.md#terrain).
std::atomic<std::uint32_t> refused_terrain{UINT32_MAX}; // control hook: a public cell whose terrain edit throws
std::atomic<std::uint32_t> refused_displacement{UINT32_MAX}; // control hook: a closing public cell whose displacement throws
std::atomic<std::size_t> refused_heat{SIZE_MAX};       // control hook: a rect cell whose heat edit is refused
std::atomic<bool> refused_relaxation{false};           // control hook: phase relaxation throws
// `to_reservoir`: a closing cell's contents go to the reservoir instead of
// its neighbours (for a close whose displacement the reference EOS refuses).
MacClosedWorld apply_terrain(Session& s, MacClosedWorld world, std::span<const MAOniColonyTerrain> edits, bool to_reservoir = false) {
    for (const auto& e : edits) if (e.public_cell == refused_terrain.load(std::memory_order_relaxed)) throw std::runtime_error("Terrain edit refused (control)");
    const auto& st0 = world.state(); const auto w = st0.grid.width, h = st0.grid.height;
    std::vector<std::size_t> opening, closing;
    // An activity owner's frame lists the game's edits, then what the native
    // frame observed in order: the shadow's closes and the cells it found ONI
    // holding otherwise than the game's last edit (ONI applies a frame's
    // messages in its own order), then its opens, closes and undone closes.
    // Each cell's last open or close decides it, so the owner ends where ONI
    // does: a cell closed and opened again within one frame (sand landing
    // natively and falling on in the same update) stays as it was. Otherwise
    // (serial pacing, whose frames take edits ONI has not applied yet) the
    // first edit that changes a cell decides it, and the shadow and custody
    // correct a cell ONI holds otherwise at the next frame. The cell is listed
    // at its first deciding edit either way.
    const bool last_decides = activity_owner.load(std::memory_order_acquire);
    std::vector<std::uint8_t> last(st0.cells.size());
    for (const auto& e : edits) if (e.kind == MA_ONI_COLONY_OPEN || e.kind == MA_ONI_COLONY_CLOSE) {
        auto& decided = last[rect_index(s.config, e.public_cell)];
        if (last_decides) decided = static_cast<std::uint8_t>(e.kind);
        else if (!decided && (e.kind == MA_ONI_COLONY_OPEN) == st0.grid.walls[rect_index(s.config, e.public_cell)]) decided = static_cast<std::uint8_t>(e.kind);
    }
    std::vector<MacFluidTransfer> cleared;
    for (const auto& e : edits) {
        const auto i = rect_index(s.config, e.public_cell);
        if (e.kind == MA_ONI_COLONY_BLOCK_LIQUID || e.kind == MA_ONI_COLONY_PASS_LIQUID) { s.blocking[i] = e.kind == MA_ONI_COLONY_BLOCK_LIQUID; continue; }
        if (e.kind == MA_ONI_COLONY_CLEAR) {
            if (st0.grid.walls[i]) continue;
            const auto& m = st0.cells[i].mixture;
            for (std::size_t k = 0; k < m.masses.size(); ++k) if (m.masses[k] > 0) cleared.push_back({i, k, false, m.masses[k], 0});
            continue;
        }
        if (last[i] != e.kind) continue;
        last[i] = 0; // listed once
        if (e.kind == MA_ONI_COLONY_OPEN && st0.grid.walls[i]) opening.push_back(i);
        if (e.kind == MA_ONI_COLONY_CLOSE && !st0.grid.walls[i]) closing.push_back(i);
    }
    if (!cleared.empty()) {
        // Replaced cells lose their fluid (traces first, the bulk last).
        std::stable_sort(cleared.begin(), cleared.end(), [](const MacFluidTransfer& a, const MacFluidTransfer& b) {
            return a.cell_index != b.cell_index ? a.cell_index < b.cell_index : a.mass_kg < b.mass_kg; });
        for (std::size_t first = 0; first < cleared.size(); first += 4096) {
            const std::span<const MacFluidTransfer> batch(cleared.data() + first, std::min<std::size_t>(4096, cleared.size() - first));
            auto result = external_transfers(std::move(world),batch, MacFluidTransferTopology::occupied_mixture);
            world = std::move(result.world);
            for (const auto& p : result.parcels) { s.ledger.extracted[p.species_index] += p.mass_kg; s.ledger.energy_out += parcel_energy(p); s.status.extracted_kg += p.mass_kg; }
        }
    }
    const auto neighbours = [&](std::size_t i) {
        std::vector<std::size_t> out; const auto x = i % w, y = i / w;
        for (const auto n : {x > 0 ? i - 1 : SIZE_MAX, x + 1 < w ? i + 1 : SIZE_MAX, y > 0 ? i - w : SIZE_MAX, y + 1 < h ? i + w : SIZE_MAX})
            if (n != SIZE_MAX) out.push_back(n);
        return out;
    };
    if (!closing.empty()) {
        // Displace each closing cell's contents equally into its open neighbours.
        std::vector<Move> moves; std::vector<std::uint8_t> closes(st0.cells.size()); std::vector<MacFluidTransfer> traces;
        for (const auto i : closing) closes[i] = 1;
        for (const auto i : closing) {
            const auto& m = world.state().cells[i].mixture; if (!(m.mass() > 0)) continue;
            if (!to_reservoir && refused_displacement.load(std::memory_order_relaxed) != UINT32_MAX &&
                rect_index(s.config, refused_displacement.load(std::memory_order_relaxed)) == i) throw std::runtime_error("Displacement refused (control)");
            std::vector<std::size_t> open;
            if (!to_reservoir) for (const auto n : neighbours(i)) if (!world.state().grid.walls[n] && !closes[n] && !s.space[n]) open.push_back(n);
            if (open.empty() && !to_reservoir) {
                // Inside a block closing at once, the contents go to the nearest
                // open cell reached through the block (within 16 steps).
                std::vector<std::size_t> frontier{i}, seen{i}; std::size_t found = SIZE_MAX;
                for (int depth = 0; depth < 16 && found == SIZE_MAX && !frontier.empty(); ++depth) {
                    std::vector<std::size_t> next;
                    for (const auto c : frontier) for (const auto n : neighbours(c)) {
                        if (found != SIZE_MAX || std::find(seen.begin(), seen.end(), n) != seen.end()) continue;
                        seen.push_back(n);
                        if (world.state().grid.walls[n] || s.space[n]) continue;
                        if (!closes[n]) { found = n; break; }
                        next.push_back(n);
                    }
                    frontier = std::move(next);
                }
                if (found != SIZE_MAX) open.push_back(found);
            }
            if (open.empty()) {
                // A sealed cell's contents go to the reservoir.
                std::vector<MacFluidTransfer> drain;
                for (std::size_t k = 0; k < m.masses.size(); ++k) if (m.masses[k] > 0) drain.push_back({i, k, false, m.masses[k], 0});
                std::stable_sort(drain.begin(), drain.end(), [](const MacFluidTransfer& a, const MacFluidTransfer& b) { return a.mass_kg < b.mass_kg; });
                auto result = external_transfers(std::move(world),drain, MacFluidTransferTopology::occupied_mixture);
                world = std::move(result.world);
                for (const auto& p : result.parcels) {
                    s.ledger.extracted[p.species_index] += p.mass_kg; s.ledger.energy_out += parcel_energy(p);
                    s.reservoir.push_back({i, p.species_index, p.mass_kg, p.temperature_k}); s.status.reservoir_kg += p.mass_kg;
                }
                continue;
            }
            // Smallest constituents first: a trace left beside nothing would
            // keep only rounding residue of the cell's energy. Rounding-sized
            // traces (below 1e-12 of the cell) cannot be added to a neighbour
            // holding more of them: they leave, booked as extracted.
            std::vector<std::size_t> held;
            for (std::size_t k = 0; k < m.masses.size(); ++k) if (m.masses[k] > 0) held.push_back(k);
            std::stable_sort(held.begin(), held.end(), [&](std::size_t a, std::size_t b) { return m.masses[a] < m.masses[b]; });
            for (const auto k : held) if (m.masses[k] < 1e-12 * m.mass()) traces.push_back({i, k, false, m.masses[k], 0});
            for (const auto k : held) {
                if (m.masses[k] < 1e-12 * m.mass()) continue;
                double left = m.masses[k];
                for (std::size_t q = 0; q < open.size(); ++q) {
                    const double share = q + 1 == open.size() ? left : m.masses[k] / static_cast<double>(open.size());
                    moves.push_back({i, open[q], k, share}); left -= share;
                }
            }
        }
        for (std::size_t first = 0; first < traces.size(); first += 4096) {
            const std::span<const MacFluidTransfer> batch(traces.data() + first, std::min<std::size_t>(4096, traces.size() - first));
            auto result = external_transfers(std::move(world),batch, MacFluidTransferTopology::occupied_mixture);
            world = std::move(result.world);
            for (const auto& p : result.parcels) { s.ledger.extracted[p.species_index] += p.mass_kg; s.ledger.energy_out += parcel_energy(p); s.status.extracted_kg += p.mass_kg; }
        }
        world = move_material(std::move(world), moves, s.ledger, s.status);
        world = world.with_closed_cells(closing);
        for (const auto i : closing) {
            // A cell whose solid ONI removed while this close was in flight is
            // already queued to open again.
            auto state = owned[i].load(std::memory_order_relaxed);
            while (state != 3 && !owned[i].compare_exchange_weak(state, 0, std::memory_order_relaxed)) {}
        }
        s.status.closed_cells += closing.size();
    }
    if (!opening.empty()) {
        world = world.with_opened_cells(opening);
        for (const auto i : opening) { owned[i].store(1, std::memory_order_relaxed); outside_world[i].store(0, std::memory_order_relaxed); }
        if(world.settings().numerical_kernel!=MacNumericalKernel::game){
        // Refill each opened cell from its gas neighbours at their pressure:
        // with m such neighbours each gives 1/(m+1) of its gas.
        std::vector<Move> moves; const auto& registry = world.registry();
        std::vector<std::uint8_t> opens(world.state().cells.size()); for (const auto i : opening) opens[i] = 1;
        for (const auto i : opening) {
            std::vector<std::size_t> donors;
            for (const auto n : neighbours(i)) {
                if (world.state().grid.walls[n] || opens[n]) continue;
                const auto& m = world.state().cells[n].mixture;
                for (std::size_t k = 0; k < m.masses.size(); ++k) if (m.masses[k] > 0 && registry[k].phase == Phase::gas) { donors.push_back(n); break; }
            }
            for (const auto n : donors) {
                const auto& m = world.state().cells[n].mixture;
                for (std::size_t k = 0; k < m.masses.size(); ++k) if (m.masses[k] > 0 && registry[k].phase == Phase::gas)
                    moves.push_back({n, i, k, m.masses[k] / static_cast<double>(donors.size() + 1)});
            }
        }
        world = move_material(std::move(world), moves, s.ledger, s.status);
        }
        s.status.opened_cells += opening.size();
    }
    if (activity_owner.load(std::memory_order_acquire)) {
        // An activity owner marks a frame's opens and closes only in the native
        // frame that hands them (after the step before it): every cell this
        // batch edited now has exactly the owner's state, never a stale mark.
        for (const auto& e : edits) if (e.kind == MA_ONI_COLONY_CLOSE || e.kind == MA_ONI_COLONY_OPEN) {
            const auto i = rect_index(s.config, e.public_cell);
            owned[i].store(world.state().grid.walls[i] ? 0 : 1, std::memory_order_relaxed);
        }
        return world;
    }
    // A queued close or open that did not happen (the cell already had that
    // state, or another edit of the cell came first) returns an open cell to
    // the owner.
    for (const auto& e : edits) if (e.kind == MA_ONI_COLONY_CLOSE || e.kind == MA_ONI_COLONY_OPEN) {
        const auto i = rect_index(s.config, e.public_cell); std::uint8_t pending = e.kind == MA_ONI_COLONY_CLOSE ? 2 : 3;
        if (!world.state().grid.walls[i]) owned[i].compare_exchange_strong(pending, 1, std::memory_order_relaxed);
    }
    return world;
}

// Audited conversions (docs/colony-owner.md#conversions): a fluid past one of
// its game transitions whose target is another fluid outside its own
// liquid/vapour pair (polluted water boiling to steam, crude oil cracking to
// petroleum) converts at the cell's temperature, 1 - exp(-dt / 1 s) of it per
// step. A solid byproduct (salt from salt water) leaves the owner and is
// spawned by the game as debris through a byproduct receipt. Mass moves by
// booked transfers; the energy difference is booked with them, as the game's
// own transitions keep the temperature.
MacClosedWorld convert_identities(Session& s, MacClosedWorld world, double seconds, std::span<const double> due={}) {
    const auto& cat = *s.catalogue; const auto& st = world.state();
    struct Rule { std::size_t from, to; std::int32_t byproduct; double fraction; bool high; double threshold; bool unseen = false; };
    std::vector<Rule> rules;
    for (std::size_t k = 0; k < cat.materials.size(); ++k) {
        const auto& g = cat.materials[k].game;
        for (const bool high : {true, false}) {
            const auto target = high ? g.high_target : g.low_target;
            if (target == 0) continue;
            std::size_t to;
            try { to = cat.species_of_hash(target); }
            catch (...) {
                // A solid target: ONI freezes the liquid that fills at least
                // half its cell (allow_native_transition); a smaller liquid
                // beside gas (a puddle, a film, a minority liquid) freezes
                // here, all of it into the solid as debris.
                if (!high && !g.gas) rules.push_back({k, k, target, 1.0, false, g.low_temperature_k, true});
                continue;
            }
            bool pair = false;
            for (const auto& p : s.pairs) pair = pair || (p.liquid == k && p.vapour == to) || (p.vapour == k && p.liquid == to);
            if (pair || to == k) continue;
            rules.push_back({k, to, high ? g.high_byproduct : g.low_byproduct, high ? g.high_byproduct_fraction : g.low_byproduct_fraction,
                high, high ? g.high_temperature_k : g.low_temperature_k});
        }
    }
    if (rules.empty()) return world;
    const double share = 1 - std::exp(-seconds / phase_relaxation_time_s);
    std::vector<MacFluidTransfer> edits; struct Product { std::size_t cell, species; double mass; std::int32_t byproduct; double byproduct_kg; };
    std::vector<Product> products;
    // Scan independent row-major blocks. Only cells crossing a transition
    // need serial admission. The presentation reading supplies exactly the
    // two scalars used here without computing entropy or specific energies.
    struct Candidate { std::size_t cell; double t, liquid_volume; };
    constexpr std::size_t block_size = 1024;
    const auto blocks = (st.cells.size() + block_size - 1) / block_size;
    std::vector<std::vector<Candidate>> candidates(blocks);
    const auto scan_start = std::chrono::steady_clock::now();
    const auto threads = static_cast<unsigned>(std::min<std::size_t>(mac_kernel_default_options().threads, std::max<std::size_t>(1, blocks)));
    mac_kernel::pool_for(threads).run(blocks, [&](std::size_t block) {
        ReferenceEquilibriumState reading;
        for (auto i = block * block_size; i < std::min(st.cells.size(), (block + 1) * block_size); ++i) {
            if (st.grid.walls[i] || s.space[i] || (!due.empty() && due[i] == 0)) continue;
            const auto& m = st.cells[i].mixture;
            if (std::none_of(rules.begin(), rules.end(), [&](const Rule& r) { return m.masses[r.from] > 0; })) continue;
            try {
                if (world.settings().numerical_kernel == MacNumericalKernel::game) world.cell_presentation(i, reading);
                else reading = evaluate_cell(*cat.eos, m, mac_material_volume(st, i));
            } catch (...) { continue; }
            const auto t = reading.temperature_k;
            if (std::any_of(rules.begin(), rules.end(), [&](const Rule& r) {
                return (r.high ? t > r.threshold : t < r.threshold) && m.masses[r.from] > 0;
            })) candidates[block].push_back({i, t, reading.liquid_volume_m3});
        }
    });
    const auto read_done = std::chrono::steady_clock::now();
    std::vector<double> temperature;
    for (const auto& block : candidates) for (const auto& c : block) {
        if (edits.size() >= 4000) break;
        const auto i = c.cell; const auto& m = st.cells[i].mixture;
        const double t = c.t, liquid_volume = c.liquid_volume;
        // The liquid ONI's own freezing takes (allow_native_transition).
        std::size_t shown = SIZE_MAX; double best = 0;
        if (liquid_volume >= tile_freezing_fraction * st.grid.volume_m3())
            for (std::size_t k = 0; k < m.masses.size(); ++k) if (!cat.materials[k].game.gas && m.masses[k] > best) { best = m.masses[k]; shown = k; }
        for (const auto& r : rules) {
            if (!(m.masses[r.from] > 0) || (r.high ? !(t > r.threshold) : !(t < r.threshold))) continue;
            if (r.unseen && r.from == shown) continue;
            // A conversion too small to change the cell's masses in binary64
            // waits (traces stay unconverted).
            const double converted = m.masses[r.from] * (due.empty()?share:1-std::exp(-due[i]/phase_relaxation_time_s));
            if (!(converted > 1e-9 * m.mass())) continue;
            const double byproduct = r.byproduct != 0 ? (r.unseen ? converted : converted * std::clamp(r.fraction, 0.0, 1.0)) : 0;
            edits.push_back({i, r.from, false, converted, 0});
            products.push_back({i, r.to, converted - byproduct, r.byproduct, byproduct});
            // The cell's temperature before conversion is the products' temperature.
            temperature.push_back(t);
        }
    }
    const auto plan_done = std::chrono::steady_clock::now();
    if (edits.empty()) return world;
    auto& L = s.ledger;
    // Sterile products need no extraction receipt to construct their passives.
    // Keep the original take/give order while sharing its state copy/admission.
    const auto planned_gives = static_cast<std::size_t>(std::count_if(products.begin(), products.end(), [](const auto& p) { return p.mass > 0; }));
    const bool sterile = planned_gives <= 4096 && edits.size() <= 4096 - planned_gives &&
        std::all_of(edits.begin(), edits.end(), [&](const auto& e) {
        return world.state().cells[e.cell_index].passive_quantities.empty();
    });
    std::size_t joined_gives = 0;
    auto taken = [&] {
        if (!sterile) return external_transfers(std::move(world),edits, MacFluidTransferTopology::occupied_mixture);
        auto combined = edits;
        for (std::size_t q = 0; q < products.size(); ++q) if (products[q].mass > 0)
            combined.push_back({products[q].cell, products[q].species, true, products[q].mass, temperature[q]});
        joined_gives = combined.size() - edits.size();
        return external_transfers(std::move(world),combined, MacFluidTransferTopology::occupied_mixture);
    }();
    world = std::move(taken.world);
    std::vector<MacFluidTransfer> given;
    for (std::size_t q = 0; q < products.size(); ++q) {
        const auto& parcel = taken.parcels[q];
        L.extracted[parcel.species_index] += parcel.mass_kg; L.energy_out += parcel_energy(parcel);
        s.status.converted_kg += parcel.mass_kg;
        // The product keeps the germs the converted mass carried.
        if (!sterile && products[q].mass > 0) given.push_back({products[q].cell, products[q].species, true, products[q].mass, temperature[q], parcel.passives});
        if (products[q].byproduct_kg > 0) {
            std::lock_guard lock(inputs);
            const auto public_cell = static_cast<std::uint32_t>((s.config.offset_x + products[q].cell % s.config.width) +
                (s.config.offset_y + products[q].cell / s.config.width) * s.config.grid_width);
            // A conversion whose whole mass leaves as the solid (a hidden liquid
            // freezing) has no product to keep its germs: they ride the debris as
            // the one disease of ONI's item. Otherwise the product keeps them.
            MAOniColonyReceipt released{};
            if (byproduct_batches.add(public_cell, products[q].byproduct, products[q].byproduct_kg, temperature[q],
                    products[q].mass > 0 ? std::span<const PassiveQuantity>{} : std::span<const PassiveQuantity>(parcel.passives),
                    world.time_s(), s.status.completed_frames + 1, released))
                queue_byproduct(released, s.status.completed_frames + 1);
        }
    }
    if (joined_gives > 0) {
        // The original two batches each incremented the saved revision.
        world = world.with_passive_edits({});
        for (std::size_t q = edits.size(); q < taken.parcels.size(); ++q) {
            const auto& parcel = taken.parcels[q];
            L.injected[parcel.species_index] += parcel.mass_kg; L.energy_in += parcel_energy(parcel);
        }
    } else if (!given.empty()) {
        auto result = external_transfers(std::move(world),given, MacFluidTransferTopology::occupied_mixture);
        world = std::move(result.world);
        for (const auto& parcel : result.parcels) { L.injected[parcel.species_index] += parcel.mass_kg; L.energy_in += parcel_energy(parcel); }
    }
    const bool stage_log = stage_logging_enabled();
    if (stage_log && s.status.completed_frames % 10 == 9) {
        const auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
        std::fprintf(stderr, "[Mixed Atmospheres] conversions: %zu candidates read %.1f ms, plan %.1f ms, %zu edits applied %.1f ms, joined %zu\n",
            std::accumulate(candidates.begin(), candidates.end(), std::size_t{}, [](auto n, const auto& block) { return n + block.size(); }), ms(scan_start, read_done), ms(read_done, plan_done), edits.size(), ms(plan_done, std::chrono::steady_clock::now()), joined_gives);
    }
    return world;
}

// Runs on the solver thread between frames. Nothing holds `lifecycle` while
// it waits for the solver (a frame takes that lock), so this cannot deadlock;
// a lifecycle call or frame arriving meanwhile waits at most for one copy.
namespace {
std::atomic<bool> world_preparation{true};
std::atomic<std::uint64_t> prepared_world_uses{0};
void prepare_next_world() noexcept {
    if (!world_preparation.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(lifecycle);
    if (!session || session->status.state != 1 || !session->world || session->prepared_source == session->world) return;
    auto& s = *session;
    s.prepared.reset(); s.prepared_source.reset();
    try {
        const ArithmeticScope arithmetic;
        MacClosedWorld copy = *s.world;
        if (!MacGameKernelAccess::detach_heat_state(copy, s.heat_chunks)) return; // only the game kernel shares state this way
        s.prepared.emplace(std::move(copy)); s.prepared_source = s.world;
    } catch (...) { s.prepared.reset(); s.prepared_source.reset(); }
}
}
void set_world_preparation(bool enabled) noexcept { world_preparation.store(enabled, std::memory_order_relaxed); }
std::uint64_t prepared_world_frames() noexcept { return prepared_world_uses.load(std::memory_order_relaxed); }

bool active() noexcept { return enabled.load(std::memory_order_acquire); }
bool busy() noexcept { return solver.busy.load(std::memory_order_acquire); }
bool claims_inputs_at_submission() noexcept { return activity_owner.load(std::memory_order_acquire); }
void wait() noexcept { solver.settle(false); }
bool needs_shadow_refresh() noexcept {
    std::lock_guard lock(publication);
    return retiring_count.load(std::memory_order_relaxed)!=0 || (latest && latest->same_frame_edit);
}
// Reader pinning for overlapped pacing (docs/colony-owner.md#pacing).
void follow_frames(std::uint64_t session_id,bool follow) {
    std::lock_guard lock(publication);
    require(latest && latest->status.session==session_id,"Stale colony reader session");
    readers_pinned=!follow; visible=latest;
}
bool show_frame(std::uint64_t session_id,std::uint64_t sequence) {
    std::vector<Handoff> expired; std::shared_ptr<const Published> previous; // freed after unlocking, by the reaper
    struct Released {
        std::vector<Handoff>& expired; std::shared_ptr<const Published>& previous;
        ~Released() { retire(std::move(previous)); for (auto& h : expired) retire(std::move(h.start)); }
    } released{expired, previous};
    std::lock_guard lock(publication);
    require(latest && latest->status.session==session_id,"Stale colony reader session");
    if(!readers_pinned || !visible || visible->status.session!=session_id){readers_pinned=true;previous=std::exchange(visible,latest);}
    while(handoffs.size()>retained_handoffs){expired.push_back(std::move(handoffs.front()));handoffs.pop_front();}
    for(const auto& h:handoffs) if(h.sequence==sequence && h.start) {
        // Readers never move back: after a save barrier they hold its frame
        // until the frames handed after it catch up.
        if(h.start->status.session==session_id && h.start->serial>visible->serial)previous=std::exchange(visible,h.start);
        return true;
    }
    return false;
}
std::uint32_t handoff_terrain(std::uint64_t session_id,std::uint64_t sequence,MAOniColonyTerrain* out,std::uint32_t capacity) {
    std::lock_guard lock(publication);
    require(latest && latest->status.session==session_id,"Stale colony reader session");
    for(const auto& h:handoffs) if(h.sequence==sequence) {
        require(h.native_terrain.size()<=UINT32_MAX,"Too many native ownership changes");
        const auto n=static_cast<std::uint32_t>(h.native_terrain.size());
        if(out)std::copy_n(h.native_terrain.begin(),std::min(n,capacity),out);
        return n;
    }
    return 0;
}
void set_space_speed(double speed) noexcept { space_speed_setting.store(std::isfinite(speed) && speed > 0 ? speed : 0., std::memory_order_relaxed); }
void set_gas_batch_spreading(bool on) noexcept { gas_batch_spreading.store(on, std::memory_order_relaxed); }
void enable_flow_diagnostics(bool on) noexcept { ma::experimental::game_kernel::region_samples::enabled().store(on); }
FlowDiagnostics flow_diagnostics() { std::lock_guard held(flow_diagnostics_mutex); return flow_diagnostics_value; }
void take_tick_timing(double* out) noexcept {
    for (std::size_t k=0;k<tick_timing_phases;++k) {
        auto& stat=tick_timing::stats[k];
        const auto n=stat.count.exchange(0), sum=stat.sum.exchange(0), max=stat.max.exchange(0);
        out[3*k]=n?static_cast<double>(sum)/1e6/static_cast<double>(n):0.0;
        out[3*k+1]=static_cast<double>(max)/1e6;out[3*k+2]=static_cast<double>(n);
    }
}
bool awaiting_handoff(std::uint64_t sequence) noexcept {
    if(!enabled.load(std::memory_order_acquire) || !activity_owner.load(std::memory_order_acquire))return false;
    if(handed_activity.load(std::memory_order_acquire)>=sequence)return false;
    std::lock_guard lock(publication);
    return latest && latest->status.state==1;
}

void start(const MAOniColonyConfig& config, std::span<const MAOniColonyMaterial> materials, std::span<const MAOniColonyCell> cells, std::uint64_t thread) {
    std::lock_guard lock(lifecycle);
    const ArithmeticScope arithmetic;
    validate(config);
#if defined(_WIN32)
    pin_worker_module();
#endif
    require(cells.size() == static_cast<std::size_t>(config.width) * config.height, "The colony inventory must cover the rectangle");
    auto next = std::make_unique<Session>();
    next->config = config; next->materials.assign(materials.begin(), materials.end()); next->catalogue = catalogue_of(materials);
    next->conservative_liquid_boundary=(config.flags&MA_ONI_COLONY_GAME_KERNEL)!=0;
    if(config.flags&MA_ONI_COLONY_GAME_ACTIVITY)next->fluid_tick_stride=next_options.fluid_tick_stride;
    const auto& cat = *next->catalogue;
    std::vector<ImportCell> imported(cells.size()); next->space.assign(cells.size(), 0); next->blocking.assign(cells.size(), 0);
    for (std::size_t i = 0; i < cells.size(); ++i) {
        const auto& c = cells[i];
        require(c.kind <= MA_ONI_COLONY_SPACE && std::isfinite(c.mass_kg) && c.mass_kg >= 0 && std::isfinite(c.temperature_k) && c.temperature_k >= 0,
            "Invalid colony import cell");
        if (c.kind == MA_ONI_COLONY_SOLID) { imported[i] = {ImportCellKind::solid, import_vacuum, 0, 0}; continue; }
        if (c.kind == MA_ONI_COLONY_SPACE) { imported[i] = {ImportCellKind::space, import_vacuum, 0, 0}; next->space[i] = 1; continue; }
        if (c.native_index == config.vacuum_index || c.mass_kg == 0) { imported[i] = {ImportCellKind::fluid, import_vacuum, 0, 0}; continue; }
        require(cat.has_native(c.native_index), "A fluid cell holds an element outside the colony catalogue");
        require(c.temperature_k > 0, "A fluid cell has no positive temperature");
        imported[i] = {ImportCellKind::fluid, static_cast<std::uint32_t>(cat.species_of_native(c.native_index)), c.mass_kg, c.temperature_k};
    }
    auto settled = settle_import(cat, config.width, config.height, imported, config.gravity_m_per_s2);
    // Germs stay in their cell if it still holds fluid after the settle.
    for (std::size_t i = 0; i < cells.size(); ++i) {
        const auto& c = cells[i]; auto& cell = settled.state.cells[i];
        require(c.disease <= 256 && c.disease_count >= 0 && (c.disease != 0 || c.disease_count == 0), "Invalid colony import germs");
        if (c.disease != 0 && c.disease_count > 0 && cell.mixture.mass() > 0) cell.passive_quantities = {{c.disease, static_cast<double>(c.disease_count)}};
    }
    next->reservoir = std::move(settled.reservoir);
    if(config.flags&MA_ONI_COLONY_GAME_KERNEL) {
        auto cfg=settings_of(config,next_options);cfg.game.saturation_pairs=with_critical(cat,mac_saturation_pairs(cat.registry,*cat.eos));
        for(auto& pair:cfg.game.saturation_pairs)if(!std::isfinite(pair.critical_temperature_k))pair.critical_temperature_k=1e300;
        std::vector<double> temperatures(settled.state.cells.size());
        for(std::size_t i=0;i<temperatures.size();++i)if(!settled.state.grid.walls[i]&&settled.state.cells[i].mixture.mass()>0)
            temperatures[i]=cat.eos->evaluate(settled.state.cells[i].mixture,mac_material_volume(settled.state,i)).temperature_k;
        // Profile 12 carries each cell's germs with its gas or its liquid.
        next->world=std::make_shared<const MacClosedWorld>(MacClosedWorld::game_colony(cat.registry,cat.eos,std::move(settled.state),temperatures,cfg).with_carried_passives());
    } else {
    next->world = std::make_shared<const MacClosedWorld>(cat.registry, cat.eos, std::move(settled.state), settings_of(config,next_options));
    }
    next->ledger.initial = totals(*next->world); next->ledger.initial_energy = energy_of(*next->world);
    for (auto* v : {&next->ledger.injected, &next->ledger.extracted, &next->ledger.sunk, &next->ledger.converted, &next->ledger.converted_gross,
                    &next->ledger.trace}) v->assign(cat.registry.size(), 0);
    next->pairs = with_critical(cat, mac_saturation_pairs(cat.registry, *cat.eos));
    // New colonies evolve world germs in the owner when the game supplied its
    // disease table; the explicit oracle control keeps the legacy mode.
    next->germ_mode = !disease_table.empty() && !germ_oracle_requested() ? 1 : 0;
    activate(std::move(next), thread);
}

void stop() noexcept {
    ma::oni::windows_lifecycle_trace("colony stop entered");
    enabled.store(false, std::memory_order_release);
    end_face_forces(false);
    activity_owner.store(false,std::memory_order_release);
    capture_native_arena.store(false,std::memory_order_release);
    biology_mode.store(0, std::memory_order_relaxed);
    solver.settle(true);
    ma::oni::windows_lifecycle_trace("colony solver settled");
    // The Windows solver and kernel registry are process-resident and pinned.
    // After settlement their workers sleep and are reused by the next colony;
    // process exit reclaims them without a join during managed/DLL teardown.
    ma::oni::windows_lifecycle_trace("colony process-resident workers parked");
    std::lock_guard lock(lifecycle);
    ma::oni::windows_lifecycle_trace("colony lifecycle locked");
    close_input_journal();
    session.reset();prepared_retirement.reset();retiring_count=0;
    std::scoped_lock p(publication,inputs);latest.reset();visible.reset();readers_pinned=false;handoffs.clear();sample_frames.clear();retained_sample_frames=0;
    capture_native_arena.store(false,std::memory_order_release);
    pending_native_arena.reset();pending_native_arena_captures=0;
    ma::oni::windows_lifecycle_trace("colony stop completed");
}

// The adapter could not settle a completed frame's outcome (a pipe receipt
// it must refuse): the owner faults like a failed frame and advances no more.
void fault_from_adapter(const char* reason) {
    if (!reason || !*reason) throw std::invalid_argument("A colony fault needs a reason");
    std::lock_guard lock(lifecycle);
    if (!session) throw std::invalid_argument("No colony owner is active");
    char why[512]{}; std::snprintf(why, sizeof why, "Adapter: %s", reason); // no allocation can lose the fault
    if (session->status.state == 1) fault(*session, why);
}
// Native worker form: fail closed. If the fault cannot be recorded here, the
// owner refuses its next frame, faulting there, instead of losing the frame.
void fault_native(const char* reason) noexcept {
    try { fault_from_adapter(reason && *reason ? reason : "Unnamed native adapter failure"); return; }
    catch (...) {}
    unrecorded_native_fault.store(true, std::memory_order_release);
}

// The owner's own latest status (barriers, diagnostics); the game's readers
// get theirs with the views (copy_published).
MAOniColonyStatus status() {
    std::lock_guard lock(publication);
    auto s = latest ? latest->status : empty_status();
    std::lock_guard q(inputs); s.receipts_pending = receipts.size();
    s.native_heat_j = exchanged.heat_j; s.native_mass_in_kg = exchanged.mass_in_kg; s.native_mass_out_kg = exchanged.mass_out_kg;
    s.native_changes = exchanged.changes;
    return s;
}
MAOniColonyParcelContext parcel_context() {
    std::shared_ptr<const Published> p; { std::lock_guard lock(publication); p=latest; }
    require(p && p->world,"No colony owner is active");
    const auto& c=p->config;
    const auto spacing=p->world->state().grid.spacing_m;
    return {sizeof(MAOniColonyParcelContext),1,c.flags,0,p->status.session,
        c.grid_width,c.grid_height,c.offset_x,c.offset_y,c.width,c.height,
        spacing,spacing,p->world->settings().gravity_m_per_s2};
}
namespace {
bool copy_published(MAOniColonyStatus& out, MAOniColonyCellView* views, std::uint32_t capacity,
    std::optional<std::pair<std::uint64_t,std::uint64_t>> previous) {
    const auto p = reader_publication();
    require(p != nullptr, "No colony owner is active");
    const bool changed=p->same_frame_edit || !previous || previous->first!=p->status.session || previous->second!=p->status.completed_frames;
    if (views) {
        require(capacity >= p->views.size(), "Colony view buffer is too small");
        if (changed) std::copy(p->views.begin(), p->views.end(), views);
    }
    out = p->status;
    std::lock_guard q(inputs);
    out.native_heat_j = exchanged.heat_j; out.native_mass_in_kg = exchanged.mass_in_kg; out.native_mass_out_kg = exchanged.mass_out_kg;
    out.native_changes = exchanged.changes;
    return changed;
}
}
void copy(MAOniColonyStatus& out,MAOniColonyCellView* views,std::uint32_t capacity) {
    (void)copy_published(out,views,capacity,std::nullopt);
}
bool copy_changed(std::uint64_t session_id,std::uint64_t frame,MAOniColonyStatus& out,MAOniColonyCellView* views,std::uint32_t capacity) {
    return copy_published(out,views,capacity,std::pair{session_id,frame});
}
std::uint32_t composition(std::uint32_t public_cell, std::uint32_t* indices, double* masses, std::uint32_t capacity) {
    const auto p = reader_publication();
    require(p != nullptr && p->world != nullptr, "No colony owner is active");
    const auto i = rect_index(geometry, public_cell);
    const auto& m = p->world->state().cells[i].mixture; std::uint32_t count = 0;
    for (std::size_t k = 0; k < m.masses.size(); ++k) if (m.masses[k] > 0) {
        if (count < capacity) { indices[count] = p->catalogue->materials[k].game.native_index; masses[count] = m.masses[k]; }
        ++count;
    }
    return count;
}
std::vector<std::uint8_t> precision_inventory() {
    std::shared_ptr<const Published> p; { std::lock_guard lock(publication); p=latest; }
    require(p!=nullptr,"No colony owner is active");
    return detail::encode_precision_inventory(p->precision);
}
std::uint32_t species(MAOniColonySpecies* out, std::uint32_t capacity) {
    std::shared_ptr<const Published> p; { std::lock_guard lock(publication); p = latest; }
    require(p != nullptr && p->catalogue != nullptr, "No colony owner is active");
    const auto& cat = *p->catalogue; const auto& materials = cat.eos->reference().materials();
    const auto n = static_cast<std::uint32_t>(cat.materials.size());
    if (!out) return n;
    require(capacity >= n, "Colony species buffer is too small");
    for (std::uint32_t k = 0; k < n; ++k) {
        const auto& m = materials[k];
        out[k] = {cat.materials[k].game.native_index, cat.materials[k].game.gas ? 1U : 2U, m.molar_mass_kg_per_mol, m.cv_j_per_kg_k,
            m.zero_pressure_density_kg_per_m3, m.energy_offset_j_per_kg};
    }
    return n;
}
void refuse_relaxation(bool refused) { refused_relaxation.store(refused, std::memory_order_relaxed); }
void refuse_heat(std::int64_t public_cell) {
    refused_heat.store(public_cell < 0 ? SIZE_MAX : rect_index(geometry, static_cast<std::uint32_t>(public_cell)), std::memory_order_relaxed);
}
void refuse_terrain(std::int64_t public_cell) { refused_terrain.store(public_cell < 0 ? UINT32_MAX : static_cast<std::uint32_t>(public_cell), std::memory_order_relaxed); }
void refuse_displacement(std::int64_t public_cell) { refused_displacement.store(public_cell < 0 ? UINT32_MAX : static_cast<std::uint32_t>(public_cell), std::memory_order_relaxed); }
void refuse_reading(std::int64_t public_cell) {
    refused_reading.store(public_cell < 0 ? SIZE_MAX : rect_index(geometry, static_cast<std::uint32_t>(public_cell)), std::memory_order_relaxed);
}
double trace_reading_temperature(std::uint32_t public_cell, std::uint32_t native_index, double trace_kg) {
    const auto p = reader_publication();
    require(p != nullptr && p->world != nullptr, "No colony owner is active");
    const ArithmeticScope arithmetic;
    const auto& w = *p->world; const auto i = rect_index(geometry, public_cell);
    auto m = w.state().cells[i].mixture; m.masses[p->catalogue->species_of_native(native_index)] = trace_kg;
    return evaluate_cell(w.thermodynamics(), m, mac_material_volume(w.state(), i)).temperature_k;
}
// The reference liquid has no thermal expansion: its density depends on
// pressure only.
double liquid_density(std::span<const MAOniColonyMaterial> materials, std::uint32_t native_index, double pressure_pa) {
    require(std::isfinite(pressure_pa) && pressure_pa >= 0, "Invalid liquid density pressure");
    const auto c = catalogue_of(materials);
    const auto k = c->species_of_native(native_index);
    require(!c->materials[k].game.gas, "Liquid density of a gas");
    return 1 / c->eos->reference().liquid_response(k, pressure_pa).specific_volume_m3_per_kg;
}
ReadingSnapshot reading_snapshot() {
    const auto p = reader_publication();
    require(p && p->world,"No colony owner is active");
    return {p,p->readings,p->parts,p->status.completed_frames};
}
bool sample_activity(std::uint64_t expected_session,std::uint64_t expected_frame,
    std::span<const std::uint32_t> cells,MAOniColonyStatus& status,std::span<MAOniColonyActivityCell> rows) {
    require(!cells.empty() && cells.size()<=4096 && rows.size()==cells.size(),"Invalid activity observation coverage");
    for(std::size_t i=1;i<cells.size();++i)require(cells[i]>cells[i-1],"Activity observation cells must be sorted and unique");
    const auto p=reader_publication();
    require(p && p->world,"No colony owner is active");
    if(expected_session && (expected_session!=p->status.session || expected_frame!=p->status.completed_frames))return false;
    if(!mac_game_activity_profile(p->world->settings().game_profile))
        throw std::domain_error("The published colony has no activity tiers");
    const auto activity=p->world->game_activity();
    for(const auto cell:cells)require(rect_index(p->config,cell)<activity.size(),"Activity observation is outside its world");
    for(std::size_t i=0;i<cells.size();++i) {
        const auto& c=activity[rect_index(p->config,cells[i])];
        rows[i]={cells[i],c.actors?1u:0u,c.last_activity_s,c.pending_s,c.next_remote_s};
    }
    status=p->status;return true;
}
std::uint64_t reused_projection_blocks() noexcept { return projection_blocks_reused.load(std::memory_order_relaxed); }
std::uint64_t reused_projection_cells() noexcept { return projection_cells_reused.load(std::memory_order_relaxed); }
void set_projection_reuse(bool enabled) noexcept { projection_reuse_enabled.store(enabled, std::memory_order_relaxed); }
std::uint64_t readings(std::vector<MAOniColonyReading>& out,std::vector<MAOniColonyConstituent>& parts) {
    const auto p=reading_snapshot();out.assign(p.readings.begin(),p.readings.end());parts.assign(p.parts.begin(),p.parts.end());return p.frame;
}
bool read_passives(std::uint64_t expected_session,std::uint64_t expected_frame,std::span<const std::uint32_t> cells,
    MAOniColonyPassiveStamp& stamp,std::vector<MAOniColonyPassiveRow>& rows) {
    require(!cells.empty() && cells.size()<=4096,"Passive observation requires 1..4096 cells");
    for(std::size_t i=1;i<cells.size();++i)require(cells[i]>cells[i-1],"Passive observation cells must be sorted and unique");
    const auto p=reader_publication();
    require(p && p->world,"No colony owner is active");
    if(expected_session && (expected_session!=p->status.session || expected_frame!=p->status.completed_frames))return false;
    const auto& state=p->world->state();std::size_t count=0;
    for(const auto cell : cells) {
        const auto i=rect_index(p->config,cell);const auto size=state.cells[i].passive_quantities.size();
        require(size<=(1u<<20)-count,"Passive observation exceeds the row limit");count+=size;
    }
    // Rows name plain identities: a germ's gas-carried and liquid-carried counts add.
    std::vector<MAOniColonyPassiveRow> next;next.reserve(count);
    for(const auto cell : cells) {
        const auto i=rect_index(p->config,cell);
        for(const auto& value : plain_passive_quantities(state.cells[i].passive_quantities))next.push_back({cell,0,value.identity,value.quantity});
    }
    std::sort(next.begin(),next.end(),[](const auto& a,const auto& b) {
        return a.public_cell<b.public_cell || (a.public_cell==b.public_cell && a.identity<b.identity);
    });
    const MAOniColonyPassiveStamp source{sizeof(MAOniColonyPassiveStamp),1,p->status.session,p->status.completed_frames,p->world->time_s()};
    rows=std::move(next);stamp=source;return true;
}
void sample_history(std::uint32_t frames) {
    require(frames<=64,"Arena history requires 0..64 retained frames");
    std::scoped_lock lock(publication,inputs);
    require(latest && latest->world && latest->config.width*static_cast<std::uint64_t>(latest->config.height)<=4096,
        "History requires an active small arena owner");
    std::map<std::uint64_t,std::shared_ptr<const Published>> next;
    if (frames) next.emplace(latest->status.completed_frames,latest);
    sample_frames.swap(next); retained_sample_frames=frames;
    pending_native_arena.reset();pending_native_arena_captures=0;capture_native_arena.store(frames!=0,std::memory_order_release);
}
void sample_frame(std::uint64_t frame,std::span<const std::uint32_t> cells,MAOniColonyStatus& source,
    std::vector<MAOniColonySampleCell>& rows,std::vector<MAOniColonySamplePart>& parts,double* booked_mass,double* booked_heat) {
    require(!cells.empty() && cells.size()<=4096,"An arena sample requires 1..4096 cells");
    std::shared_ptr<const Published> p;
    { std::lock_guard lock(publication);
      if (frame==UINT64_MAX) p=latest;
      else if (const auto found=sample_frames.find(frame); found!=sample_frames.end()) p=found->second;
    }
    require(p!=nullptr,"Requested arena frame is not retained");
    require(p && p->world && p->catalogue,"No colony owner is active");
    const ArithmeticScope arithmetic;
    auto ordered=std::vector<std::uint32_t>(cells.begin(),cells.end()); std::sort(ordered.begin(),ordered.end());
    require(std::adjacent_find(ordered.begin(),ordered.end())==ordered.end(),"Duplicate arena sample cell");
    for (const auto cell : cells) (void)rect_index(p->config,cell);
    std::vector<MAOniColonySampleCell> sampled; std::vector<MAOniColonySamplePart> compositions; sampled.reserve(cells.size());
    const auto& state=p->world->state();
    for (const auto cell : cells) {
        const auto index=rect_index(p->config,cell); const auto& mixture=state.cells[index].mixture;
        MAOniColonySampleCell row{}; row.public_cell=cell; row.first_constituent=static_cast<std::uint32_t>(compositions.size());
        if (!state.grid.walls[index]) {
            row.flags=1; row.temperature_k=p->views[index].temperature_k;
            for (std::size_t k=0;k<mixture.masses.size();++k) if (mixture.masses[k]>0)
                compositions.push_back({p->catalogue->materials[k].game.native_index,0,mixture.masses[k]});
            row.constituents=static_cast<std::uint32_t>(compositions.size())-row.first_constituent;
            if (row.constituents) {
                const auto reading=std::lower_bound(p->readings.begin(),p->readings.end(),cell,
                    [](const MAOniColonyReading& r,std::uint32_t c){return r.public_cell<c;});
                if (reading==p->readings.end() || reading->public_cell!=cell) row.flags|=2;
            }
        }
        sampled.push_back(row);
    }
    source=p->status; rows=std::move(sampled); parts=std::move(compositions);
    // The fluid ledger books transfers to the held reservoir as extraction.
    // This diagnostic's documented inventory includes that same-frame hold.
    if (booked_mass) *booked_mass=p->booked_mass_kg+p->status.reservoir_kg;
    if (booked_heat) *booked_heat=p->booked_heat_j;
}
void sample(std::span<const std::uint32_t> cells,MAOniColonyStatus& source,
    std::vector<MAOniColonySampleCell>& rows,std::vector<MAOniColonySamplePart>& parts,double* booked_mass) {
    sample_frame(UINT64_MAX,cells,source,rows,parts,booked_mass,nullptr);
}

static MAOniColonyEnergySample observe_energy_components(const MacClosedWorld& world,
    const std::vector<std::uint8_t>* selected_cells=nullptr,const std::vector<std::uint8_t>* selected_x=nullptr,
    const std::vector<std::uint8_t>* selected_y=nullptr) {
    const ArithmeticScope arithmetic;
    const auto& state=world.state(); const auto& grid=state.grid;
    MacEnergySum internal,kinetic,potential,thermal,formation,capacity,total_mass;
    for (std::size_t i=0;i<state.cells.size();++i) {
        if (grid.walls[i] || (selected_cells && !(*selected_cells)[i])) continue;
        const auto& cell=state.cells[i];
        account_mac_cell_internal_energy(internal,cell);
        account_mac_cell_internal_energy(thermal,cell);
        const double height=(static_cast<double>(i/grid.width)+.5)*grid.spacing_m;
        for (std::size_t k=0;k<cell.mixture.masses.size();++k) {
            const auto mass=MacScaled::from_double(cell.mixture.masses[k]);
            if (mass.is_zero()) continue;
            const auto offset=mass.multiplied(world.registry()[k].internal_energy(0));
            formation.add(offset); thermal.add(offset.negated());
            capacity.add(mass.multiplied(world.registry()[k].cv())); total_mass.add(mass);
            potential.add(mass.multiplied(world.settings().gravity_m_per_s2).multiplied(height));
        }
    }
    const auto inertia=world.settings().numerical_kernel==MacNumericalKernel::game?
        MacGameKernelAccess::inertias(world.registry(),state):mac_face_inertias(world.registry(),state,world.thermodynamics());
    const auto faces=[&](const auto& projected,const auto& carried,const auto& inertias,const std::vector<std::uint8_t>* selected) {
        if(selected) {
            for(std::size_t f=0;f<projected.size();++f)if((*selected)[f]) {
                const auto momentum=carried.empty()?MacScaled::from_double(projected[f]):carried[f];
                if(!momentum.is_zero())kinetic.add(MacEnergy::kinetic(inertias[f],momentum));
            }
            return;
        }
        const auto momentum=mac_field_values(projected,carried);
        for (std::size_t f=0;f<momentum.size();++f)
            if (!momentum[f].is_zero()) kinetic.add(MacEnergy::kinetic(inertias[f],momentum[f]));
    };
    faces(state.momentum_x,state.full_momentum_x,inertia.x,selected_x);
    faces(state.momentum_y,state.full_momentum_y,inertia.y,selected_y);
    const auto observe=[](const MacEnergySum& sum) {
        const auto value=sum.value().project();
        require(!value.rounded,"Arena energy observation is below binary64 range");
        return value.value;
    };
    MAOniColonyEnergySample out{}; out.struct_size=sizeof(out);out.abi_version=1;
    out.time_seconds=world.time_s();out.internal_energy_j=observe(internal);
    out.kinetic_energy_j=observe(kinetic);out.potential_energy_j=observe(potential);
    out.thermal_energy_j=observe(thermal);out.formation_energy_j=observe(formation);
    out.heat_capacity_j_per_k=observe(capacity);out.fluid_mass_kg=observe(total_mass);
    return out;
}
MAOniColonyEnergySample energy_components(const MacClosedWorld& world) {
    require(world.state().cells.size()<=4096,"Energy samples require a small arena owner");
    return observe_energy_components(world);
}
MAOniColonyEnergySample region_energy_components(const MacClosedWorld& world,std::span<const std::size_t> cells) {
    require(!cells.empty() && cells.size()<=4096,"Region energy requires 1..4096 cells");
    const auto& state=world.state();const auto& grid=state.grid;const auto none=std::numeric_limits<std::size_t>::max();
    std::vector<std::uint8_t> selected(state.cells.size()),selected_x(state.momentum_x.size()),selected_y(state.momentum_y.size());
    for(const auto i:cells) {
        require(i<selected.size() && !selected[i],"Duplicate or out-of-range region energy cell");selected[i]=1;
    }
    const auto inspect=[&](bool x,const auto& projected,const auto& carried,const auto& closed,auto& admitted) {
        const auto present=[&](std::size_t i){return i!=none && selected[i] && !grid.walls[i];};
        for(std::size_t f=0;f<projected.size();++f) {
            const auto cx=x?f%grid.x_width():f%grid.width,cy=x?f/grid.x_width():f/grid.width;
            const auto left=x ? (cx?cx-1+cy*grid.width:grid.periodic_x?grid.width-1+cy*grid.width:none)
                              : (cy?cx+(cy-1)*grid.width:grid.periodic_y?cx+(grid.height-1)*grid.width:none);
            const auto right=x ? (cx<grid.width?cx+cy*grid.width:none)
                               : (cy<grid.height?cx+cy*grid.width:none);
            const bool l=present(left),r=present(right);
            if(!l && !r)continue;
            if(l && r){admitted[f]=1;continue;}
            const auto other=l?right:left;
            require(other==none || grid.walls[other] || (!closed.empty() && closed[f]),
                "Region energy boundary has an open fluid face");
            const auto momentum=carried.empty()?MacScaled::from_double(projected[f]):carried[f];
            require(momentum.is_zero(),"Region energy boundary retains canonical momentum");
        }
    };
    inspect(true,state.momentum_x,state.full_momentum_x,grid.closed_x,selected_x);
    inspect(false,state.momentum_y,state.full_momentum_y,grid.closed_y,selected_y);
    return observe_energy_components(world,&selected,&selected_x,&selected_y);
}
MAOniColonyRegionEnergySample sample_region_energy(std::uint64_t expected_session,std::uint64_t frame,
    std::span<const std::uint32_t> cells) {
    require(expected_session!=0,"Region energy requires an explicit session");
    std::shared_ptr<const Published> p;{std::lock_guard lock(publication);p=latest;}
    require(p && p->world && p->status.session==expected_session && p->status.completed_frames==frame,
        "Requested region energy session/frame is not the latest publication");
    std::vector<std::size_t> indices;indices.reserve(cells.size());
    for(const auto cell:cells)indices.push_back(rect_index(p->config,cell));
    const auto e=region_energy_components(*p->world,indices);
    return {sizeof(MAOniColonyRegionEnergySample),1,p->status.session,p->status.completed_frames,e.time_seconds,
        e.internal_energy_j,e.kinetic_energy_j,e.potential_energy_j,e.thermal_energy_j,e.formation_energy_j,
        e.heat_capacity_j_per_k,e.fluid_mass_kg};
}
MAOniColonyEnergySample sample_energy(std::uint64_t expected_session,std::uint64_t frame) {
    require(expected_session!=0,"Energy samples require an explicit session");
    std::shared_ptr<const Published> p;
    { std::lock_guard lock(publication);
      require(retained_sample_frames!=0,"Energy samples require enabled arena history");
      if (const auto found=sample_frames.find(frame);found!=sample_frames.end()) p=found->second;
    }
    require(p && p->world && p->status.session==expected_session && p->status.completed_frames==frame,
        "Requested arena energy session/frame is not retained");
    auto out=energy_components(*p->world);
    out.session=p->status.session;out.completed_frame=p->status.completed_frames;
    out.accepted_external_heat_j=p->booked_heat_j;out.trace_sink_energy_j=p->status.trace_sink_j;
    return out;
}
void sample_native_frame(std::uint64_t expected_session,std::uint64_t frame,std::span<const std::uint32_t> cells,
    MAOniColonyStatus& source,std::vector<MAOniColonyNativeSampleCell>& rows) {
    require(expected_session!=0 && !cells.empty() && cells.size()<=4096,"Native arena samples require a session and 1..4096 cells");
    std::shared_ptr<const Published> p;
    {std::lock_guard lock(publication);
     require(retained_sample_frames!=0,"Native arena samples require enabled history");
     if(const auto found=sample_frames.find(frame);found!=sample_frames.end())p=found->second;}
    require(p && p->world && p->status.session==expected_session && p->status.completed_frames==frame,
        "Requested native arena session/frame is not retained");
    require(p->native_arena && p->native_arena->ticket!=0 && p->native_arena->ticket==p->status.native_ticket &&
        p->native_arena->captures==1 && p->native_arena_owner_frames==1,
        "Native arena input batch is missing, coalesced or differs from the owner ticket");
    auto ordered=std::vector<std::uint32_t>(cells.begin(),cells.end());std::sort(ordered.begin(),ordered.end());
    require(std::adjacent_find(ordered.begin(),ordered.end())==ordered.end(),"Duplicate native arena sample cell");
    std::vector<MAOniColonyNativeSampleCell> sampled;sampled.reserve(cells.size());
    for(const auto cell:cells) {
        const auto i=rect_index(p->config,cell);
        require(i<p->native_arena->cells.size() && p->native_arena->cells[i].public_cell==cell,"Native arena geometry differs");
        const auto& value=p->native_arena->cells[i];
        require(std::isfinite(value.mass_kg) && value.mass_kg>=0 && std::isfinite(value.temperature_k) && value.temperature_k>=0,
            "Native arena endpoint has invalid mass/temperature");
        sampled.push_back(p->native_arena->cells[i]);
    }
    source=p->status;rows=std::move(sampled);
}

namespace {
void validate_transfer(const MAOniColonyTransfer& e) {
        const auto kind = e.kind & ~(MA_ONI_COLONY_CONSUMER | MA_ONI_COLONY_COMET_EXHAUST);
        // Comet exhaust marks a plain injection that no one is told about.
        const bool exhaust = (e.kind & MA_ONI_COLONY_COMET_EXHAUST) != 0;
        require(kind >= MA_ONI_COLONY_INJECT && kind <= MA_ONI_COLONY_EXTRACT_LIQUID &&
            (kind != MA_ONI_COLONY_INJECT || kind == (e.kind & ~MA_ONI_COLONY_COMET_EXHAUST)) &&
            (!exhaust || (kind == MA_ONI_COLONY_INJECT && e.callback == -1)) &&
            e.disease <= 256 && e.radius <= 64 && std::isfinite(e.disease_count) && e.disease_count >= 0 && (e.disease != 0 || e.disease_count == 0) &&
            std::isfinite(e.mass_kg) && e.mass_kg >= 0 && std::isfinite(e.temperature_k) && e.temperature_k >= 0, "Invalid colony transfer");
        (void)rect_index(geometry, e.public_cell);
}
std::pair<std::uint32_t,std::uint64_t> job_state_locked(std::uint64_t token) {
    if (!token || token>accepted_job_token) return {0,0};
    const auto found=pipe_jobs.find(token);
    if (found==pipe_jobs.end()) return {3,0};
    return {found->second.last_receipt?2u:1u,found->second.last_receipt};
}
}
void queue_transfers(std::span<const MAOniColonyTransfer> edits) {
    require(active(), "No colony owner is active");
    for (const auto& e : edits) validate_transfer(e);
    std::lock_guard lock(inputs);
    require(pending_transfers.size() + edits.size() <= 1u << 20, "Too many queued colony transfers");
    pending_transfers.insert(pending_transfers.end(), edits.begin(), edits.end());
}
void queue_actor_batch(std::span<const MAOniColonyTransfer> edits,std::span<const MAOniColonyActorJob> jobs,
    std::span<const MAOniColonyPassive> passives) {
    const ArithmeticScope arithmetic;
    require(active(),"No colony owner is active");
    require(!edits.empty() && edits.size()<=(1u<<20) && jobs.size()<=edits.size(),"Invalid actor batch size");
    for (const auto& edit : edits) validate_transfer(edit);
    std::map<std::uint64_t,PipeJob> staged_jobs;
    std::size_t passive_cursor=0; std::uint32_t previous_index=0; std::uint64_t previous_token=0;
    for (std::size_t n=0;n<jobs.size();++n) {
        const auto& job=jobs[n];
        require(job.reserved==0 && job.transfer_index<edits.size() && (!n || job.transfer_index>previous_index) &&
            job.token && (!n || (previous_token!=UINT64_MAX && job.token==previous_token+1)) &&
            job.first_passive==passive_cursor && job.passive_count<=65537 &&
            passive_cursor<=passives.size() && job.passive_count<=passives.size()-passive_cursor,"Invalid actor job descriptor");
        const auto& transfer=edits[job.transfer_index];
        require(transfer.callback==-1 && transfer.disease==0 && transfer.disease_count==0 &&
            (transfer.kind==MA_ONI_COLONY_INJECT || transfer.kind==MA_ONI_COLONY_EXTRACT_GAS || transfer.kind==MA_ONI_COLONY_EXTRACT_LIQUID) &&
            (transfer.kind==MA_ONI_COLONY_INJECT || job.passive_count==0),"Invalid actor pipe job request");
        PassiveQuantities germs; germs.reserve(job.passive_count); std::uint64_t previous_identity=0;
        for (const auto& passive : passives.subspan(passive_cursor,job.passive_count)) {
            require(passive.identity>previous_identity && std::isfinite(passive.quantity) && passive.quantity>0,"Invalid actor pipe passive");
            germs.push_back({passive.identity,passive.quantity}); previous_identity=passive.identity;
        }
        validate_passive_quantities(germs);
        staged_jobs.emplace(job.token,PipeJob{transfer,std::move(germs)});
        passive_cursor+=job.passive_count; previous_index=job.transfer_index; previous_token=job.token;
    }
    require(passive_cursor==passives.size(),"Unused actor batch passives");
    std::lock_guard lock(inputs);
    require(jobs.empty() || precise_receipts_enabled,"Actor pipe jobs require precise receipts");
    require(pending_transfers.size()<= (1u<<20)-edits.size(),"Too many queued colony transfers");
    require(jobs.empty() || (accepted_job_token!=UINT64_MAX && jobs.front().token==accepted_job_token+1),"Actor pipe tokens must be fresh and contiguous");
    // Allocate every map node and vector capacity before changing the pending
    // input sequence. Integer-key node merges and reserved POD appends cannot
    // allocate or throw; the worker cannot drain until this lock is released.
    std::map<std::size_t,std::uint64_t> staged_indices;
    for (const auto& job : jobs) staged_indices.emplace(pending_transfers.size()+job.transfer_index,job.token);
    pending_transfers.reserve(pending_transfers.size()+edits.size());
    pending_transfers.insert(pending_transfers.end(),edits.begin(),edits.end());
    pending_job_tokens.merge(staged_indices); pipe_jobs.merge(staged_jobs);
    if (!jobs.empty()) accepted_job_token=jobs.back().token;
}
std::pair<std::uint32_t,std::uint64_t> queue_pipe_job(std::uint64_t token,const MAOniColonyTransfer& transfer,std::span<const MAOniColonyPassive> passives) {
    const ArithmeticScope arithmetic;
    require(active(),"No colony owner is active"); validate_transfer(transfer);
    require(token && transfer.callback==-1 && transfer.disease==0 && transfer.disease_count==0 &&
        (transfer.kind==MA_ONI_COLONY_INJECT || transfer.kind==MA_ONI_COLONY_EXTRACT_GAS || transfer.kind==MA_ONI_COLONY_EXTRACT_LIQUID),"Invalid pipe job request");
    require(passives.size()<=65537 && (transfer.kind==MA_ONI_COLONY_INJECT || passives.empty()),"Invalid pipe job passives");
    PassiveQuantities germs; germs.reserve(passives.size()); std::uint64_t previous=0;
    for (const auto& passive : passives) {
        require(passive.identity>previous && std::isfinite(passive.quantity) && passive.quantity>0,"Invalid pipe job passive quantity");
        germs.push_back({passive.identity,passive.quantity}); previous=passive.identity;
    }
    validate_passive_quantities(germs);
    std::lock_guard lock(inputs);
    require(precise_receipts_enabled,"Pipe jobs require precise receipts");
    if (token<=accepted_job_token) {
        if (const auto found=pipe_jobs.find(token); found!=pipe_jobs.end()) {
            require(!found->second.moving_wire && std::memcmp(&found->second.transfer,&transfer,sizeof(transfer))==0 && found->second.passives.size()==germs.size(),"Pipe token reused for a different request");
            for (std::size_t i=0;i<germs.size();++i)
                require(found->second.passives[i].identity==germs[i].identity && found->second.passives[i].quantity==germs[i].quantity,"Pipe token reused for different passives");
        }
        return job_state_locked(token);
    }
    require(accepted_job_token!=std::numeric_limits<std::uint64_t>::max() && token==accepted_job_token+1,"Pipe tokens must be contiguous");
    require(pending_transfers.size()<1u<<20,"Too many queued colony transfers");
    // All potentially allocating operations precede the accepted watermark.
    // Roll back metadata if an allocation refuses the transfer.
    const auto index=pending_transfers.size();
    pipe_jobs.emplace(token,PipeJob{transfer,std::move(germs)});
    try { pending_job_tokens.emplace(index,token); pending_transfers.push_back(transfer); }
    catch (...) { pending_job_tokens.erase(index); pipe_jobs.erase(token); throw; }
    accepted_job_token=token; return {1,0};
}
std::pair<std::uint32_t,std::uint64_t> queue_moving_parcel(std::uint64_t expected_session,std::uint64_t token,std::span<const std::uint8_t> wire) {
    const ArithmeticScope arithmetic;
    require(active(),"No colony owner is active");
    const auto context=parcel_context();
    require(expected_session && context.session==expected_session,"Stale moving parcel session");
    const auto request=detail::decode_moving_parcels(wire);
    for(const auto& item : request) {
        const auto x=item.public_cell%context.grid_width,y=item.public_cell/context.grid_width;
        require(x>=context.offset_x && y>=context.offset_y && x-context.offset_x<context.width && y-context.offset_y<context.height,
            "Moving parcel cell is outside the owner");
    }
    auto payload=std::make_shared<const std::vector<std::uint8_t>>(wire.begin(),wire.end());
    MAOniColonyTransfer marker{};marker.kind=MA_ONI_COLONY_INJECT;marker.callback=-1;
    marker.public_cell=request.front().public_cell;marker.native_index=request.front().native_index;
    std::lock_guard lock(inputs);
    require(active() && expected_session && live_parcel_session.load(std::memory_order_acquire)==expected_session,"Stale moving parcel session");
    require(token && precise_receipts_enabled,"Moving parcels require a token and precise receipts");
    if(token<=accepted_job_token) {
        if(const auto found=pipe_jobs.find(token);found!=pipe_jobs.end())
            require(found->second.moving_wire && *found->second.moving_wire==*payload,"Moving token reused for a different request");
        return job_state_locked(token);
    }
    require(accepted_job_token!=UINT64_MAX && token==accepted_job_token+1,"Moving tokens must be contiguous");
    require(pending_transfers.size()<1u<<20,"Too many queued colony transfers");
    const auto index=pending_transfers.size();
    pipe_jobs.emplace(token,PipeJob{marker,{},0,std::move(payload)});
    try {pending_job_tokens.emplace(index,token);pending_transfers.push_back(marker);}
    catch(...) {pending_job_tokens.erase(index);pipe_jobs.erase(token);throw;}
    accepted_job_token=token;moving_protocol_used=true;return {1,0};
}
std::uint32_t copy_moving_outcome(std::uint64_t sequence,std::uint8_t* output,std::uint32_t capacity) {
    std::lock_guard lock(inputs);
    const auto job=receipt_jobs.find(sequence);
    if(job==receipt_jobs.end() || !pipe_jobs.at(job->second).last_receipt)return 0;
    const auto found=moving_outcomes.find(sequence);if(found==moving_outcomes.end())return 0;
    const auto size=static_cast<std::uint32_t>(found->second.size());
    if(output && capacity>=size)std::copy(found->second.begin(),found->second.end(),output);
    return size;
}
std::pair<std::uint32_t,std::uint64_t> pipe_job_state(std::uint64_t token) {
    require(active(),"No colony owner is active"); std::lock_guard lock(inputs); return job_state_locked(token);
}
std::uint64_t receipt_job(std::uint64_t sequence) {
    std::lock_guard lock(inputs); const auto found=receipt_jobs.find(sequence); return found==receipt_jobs.end()?0:found->second;
}
namespace { void journal_diseases(std::span<const MAOniColonyDisease>,std::span<const MAOniColonyDiseaseGrowth>,std::uint32_t) noexcept; }
void set_diseases(std::span<const MAOniColonyDisease> diseases, std::span<const MAOniColonyDiseaseGrowth> growth, std::uint32_t elements) {
    std::lock_guard lock(lifecycle);
    journal_diseases(diseases,growth,elements);
    require(!enabled.load(std::memory_order_acquire), "Set the disease table before the colony owner starts");
    require(growth.size() == diseases.size() * elements, "World disease growth table size differs");
    biology::Table table; table.elements = elements;
    for (const auto& d : diseases) {
        require(d.struct_size == sizeof(d) && d.abi_version == 1, "Invalid disease record");
        biology::Disease rules; rules.strength = d.strength; rules.radiation_kill_rate = d.radiation_kill_rate;
        for (int k = 0; k < 4; ++k) { rules.range[k] = d.temperature_range[k]; rules.half_lives[k] = d.temperature_half_lives[k]; }
        table.diseases.push_back(rules);
    }
    for (const auto& g : growth) {
        require(g.minimum_diffusion_ticks <= 255, "Invalid disease diffusion ticks");
        table.growth.push_back({g.under_population_death_rate, g.population_half_life, g.over_population_half_life, g.diffusion_scale,
            g.minimum_count_per_kg, g.maximum_count_per_kg, g.minimum_diffusion_count, static_cast<std::uint8_t>(g.minimum_diffusion_ticks)});
    }
    if (!table.diseases.empty()) biology::validate(table);
    disease_table = std::move(table);
}
MAOniColonyOptions default_options() noexcept { return default_options_value(); }
unsigned physical_core_count() noexcept { return cpu::physical_core_count(); }
void set_worker_count(unsigned count) {
    require(count <= 256, "Colony workers must be 0 (physical cores) or 1..256");
    // Frames hold lifecycle too: change the pool choice only between frames.
    std::lock_guard lock(lifecycle);
    auto options = mac_kernel_default_options();
    options.threads = count ? count : cpu::physical_core_count();
    set_mac_kernel_default_options(options);
    requested_workers = count;
}
void set_options(const MAOniColonyOptions* options) {
    std::lock_guard lock(lifecycle);
    require(!enabled.load(std::memory_order_acquire), "Set the colony options before the colony owner starts");
    const auto value=options ? *options : default_options_value();
    validate_options(value);
    next_options=value;
}
// The owner's world, not the latest publication: a change between frames
// (change_options) is what the next frame and save use before any frame
// publishes it. Frames hold lifecycle, so a copy waits for one in progress.
bool copy_options(MAOniColonyOptions& out) {
    std::lock_guard lock(lifecycle);
    require(session != nullptr && session->world != nullptr, "No colony owner is active");
    const auto& s=session->world->settings();
    if (s.numerical_kernel!=MacNumericalKernel::game) return false;
    MAOniColonyOptions o{};o.struct_size=sizeof(o);o.abi_version=3;
    o.pressure_maximum_iterations=s.game.pressure_maximum_iterations;o.heat_maximum_iterations=s.game.heat_maximum_iterations;
    o.flow_parts=s.game.flow_parts;o.sharpen_liquid_interfaces=s.game.sharpen_liquid_interfaces?1:0;
    o.maximum_timestep_s=s.maximum_timestep_s;o.trace_sink_threshold_kg=s.trace_sink_threshold_kg;
    o.liquid_stiffness_ratio=s.game.liquid_stiffness_ratio;o.pressure_relative_tolerance=s.game.pressure_relative_tolerance;
    o.gas_heat_mixing=s.game.gas_heat_mixing;o.interface_detail_fraction=s.game.interface_detail_fraction;
    o.phase_relaxation_time_s=s.game.phase_relaxation_time_s;
    o.evaporation_below_boiling=s.game.phase_rule==MacPhaseRule::equilibrium?1:0;
    o.fluid_tick_stride=session->fluid_tick_stride;
    out=o;return true;
}
namespace { std::FILE* session_journal(const Session&) noexcept; }
// A loaded colony's saved options changed by the player (docs/settings.md).
// Under lifecycle, so between owner frames: every later frame, including one
// already handed to the solver, and the next checkpoint use them. Readings
// follow at the next publication. Equal options leave the owner untouched.
bool change_options(std::uint64_t expected,const MAOniColonyOptions& o) {
    validate_options(o);
    std::lock_guard lock(lifecycle);
    require(enabled.load(std::memory_order_acquire) && session && session->world && session->status.session==expected,"Stale colony options session");
    require(session->status.state==1,"A faulted colony owner keeps its options");
    // A prepared rocket retirement commits a copy of this session.
    require(!prepared_retirement,"Finish native rocket grid cleanup before changing colony options");
    auto& s=*session;
    const auto& current=s.world->settings();
    const auto profile=current.game_profile;
    if(o.fluid_tick_stride && !(s.config.flags&MA_ONI_COLONY_GAME_ACTIVITY))return false;
    if(current.numerical_kernel!=MacNumericalKernel::game || !(profile==MacGameProfile::game_kernel_bounded_pressure ||
        profile==MacGameProfile::game_kernel_sized_intervals || profile==MacGameProfile::game_kernel_carried_momentum ||
        mac_game_activity_profile(profile)))return false;
    const ArithmeticScope arithmetic;
    auto tunables=current;
    tunables.maximum_timestep_s=o.maximum_timestep_s;tunables.trace_sink_threshold_kg=o.trace_sink_threshold_kg;
    auto& g=tunables.game;
    g.pressure_maximum_iterations=o.pressure_maximum_iterations;g.heat_maximum_iterations=o.heat_maximum_iterations;
    g.flow_parts=o.flow_parts;g.sharpen_liquid_interfaces=o.sharpen_liquid_interfaces!=0;g.liquid_stiffness_ratio=o.liquid_stiffness_ratio;
    g.pressure_relative_tolerance=o.pressure_relative_tolerance;g.gas_heat_mixing=o.gas_heat_mixing;
    g.interface_detail_fraction=o.interface_detail_fraction;g.phase_relaxation_time_s=o.phase_relaxation_time_s;
    g.phase_rule=o.evaporation_below_boiling?MacPhaseRule::equilibrium:MacPhaseRule::boil_only;
    auto next=s.world->with_game_tunables(tunables);
    if(next.revision()==s.world->revision() && s.fluid_tick_stride==o.fluid_tick_stride)return true;
    s.world=std::make_shared<const MacClosedWorld>(std::move(next));
    s.fluid_tick_stride=o.fluid_tick_stride;
    s.prepared.reset();s.prepared_source.reset();
    // Input journal replays (oni_colony_replay) apply it before the next frame.
    if(auto* file=session_journal(s)) {
        std::fprintf(file,"options %u %u %u %u %a %a %a %a %a %a %a %u %u\n",o.pressure_maximum_iterations,o.heat_maximum_iterations,o.flow_parts,
            o.sharpen_liquid_interfaces,o.maximum_timestep_s,o.trace_sink_threshold_kg,o.liquid_stiffness_ratio,o.pressure_relative_tolerance,
            o.gas_heat_mixing,o.interface_detail_fraction,o.phase_relaxation_time_s,o.evaporation_below_boiling,o.fluid_tick_stride);
        std::fflush(file);
    }
    return true;
}
void set_source_energy(std::uint64_t expected,std::uint32_t mode) {
    require(mode<=2,"Colony source energy is outside its range");
    const auto value=static_cast<MacFlowWork>(mode);
    std::lock_guard lock(lifecycle);
    if(!expected){require(!enabled.load(std::memory_order_acquire),"Prestart source energy needs a stopped colony");next_source_energy=value;return;}
    require(enabled.load(std::memory_order_acquire) && session && session->status.session==expected,"Stale colony source energy session");
    require(session->status.state==1,"A faulted colony owner keeps its source energy");
    require(!prepared_retirement,"Finish native rocket grid cleanup before changing colony options");
    if(session->source_energy==value)return;
    session->source_energy=value;
    // Input journal replays apply it before the next frame.
    if(auto* file=session_journal(*session)){std::fprintf(file,"energy %u\n",mode);std::fflush(file);}
}
std::uint32_t source_energy() {
    std::lock_guard lock(lifecycle);
    require(session != nullptr,"No colony owner is active");
    return static_cast<std::uint32_t>(session->source_energy);
}
std::uint64_t queue_activity(std::uint64_t expected,double seconds,std::span<const std::uint32_t> actors,
    std::span<const std::uint32_t> touched) {
    require(activity_owner.load(std::memory_order_acquire),"Activity census needs an activity colony");
    require(std::isfinite(seconds) && seconds>=0 && seconds<=1,"Invalid activity census timestep");
    const auto cells=[](auto values) {
        require(values.size()<=1u<<20,"Too many activity cells");
        std::vector<std::uint32_t> out(values.begin(),values.end());
        for(const auto cell:out)(void)rect_index(geometry,cell);
        std::sort(out.begin(),out.end());out.erase(std::unique(out.begin(),out.end()),out.end());return out;
    };
    ActivityPacket packet;packet.seconds=seconds;packet.actors=cells(actors);packet.touched=cells(touched);
    std::lock_guard q(inputs);
    require(enabled.load(std::memory_order_acquire) && expected==activity_session,"Stale activity census session");
    const auto merge_lifecycle_touches=[&] {
        if(lifecycle_activity){packet.touched.insert(packet.touched.end(),lifecycle_activity->touched.begin(),lifecycle_activity->touched.end());
            std::sort(packet.touched.begin(),packet.touched.end());packet.touched.erase(std::unique(packet.touched.begin(),packet.touched.end()),packet.touched.end());}
    };
    if(seconds==0){merge_lifecycle_touches();lifecycle_activity=std::move(packet);return 0;}
    require(!requested_activity_tiers || seconds==static_cast<double>(.2f),"Activity tiers require a 0.2 s native frame");
    require(pending_activity.size()<1024 && accepted_activity_sequence<UINT64_MAX,"Activity submission queue exhausted");
    packet.sequence=accepted_activity_sequence+1;
    packet.cuts={pending_transfers.size(),pending_heat.size(),pending_terrain.size(),pending_freezes.size(),pending_germs.size()};
    packet.posted_ns=tick_timing::now();
    merge_lifecycle_touches();pending_activity.push_back(std::move(packet));lifecycle_activity.reset();return ++accepted_activity_sequence;
}
void claim_activity_frame(std::uint64_t expected,std::uint64_t sequence,double seconds) {
    std::lock_guard q(inputs);require(enabled.load(std::memory_order_acquire) && expected==activity_session,"Stale activity claim session");
    const auto head=std::find_if(pending_activity.begin(),pending_activity.end(),[](const auto& p){return !p.claimed;});
    require(head!=pending_activity.end() && head->sequence==sequence &&
        std::bit_cast<std::uint64_t>(head->seconds)==std::bit_cast<std::uint64_t>(seconds),"Restored activity claim differs from the saved frame");
    head->claimed=true;
}
void set_activity_tiers(std::uint64_t expected,bool on) {
    if(!expected){std::lock_guard lock(lifecycle);require(!enabled.load(std::memory_order_acquire),"Prestart activity policy needs a stopped colony");next_activity_tiers=on;return;}
    std::lock_guard q(inputs);require(activity_owner.load(std::memory_order_acquire) && enabled.load(std::memory_order_acquire) &&
        expected==activity_session,"Stale activity policy session");
    if(on)for(const auto& packet:pending_activity)require(packet.seconds==static_cast<double>(.2f),"Pending frames need 0.2 s before enabling activity tiers");
    requested_activity_tiers=on;pending_activity_mode=on;
}
bool copy_activity(MAOniColonyActivityState& out) {
    std::scoped_lock lock(inputs,publication);
    require(latest && latest->world,"No colony owner is active");
    MAOniColonyActivityState value{};value.struct_size=sizeof(value);value.abi_version=1;value.session=latest->status.session;
    if(mac_game_activity_profile(latest->world->settings().game_profile)) {
        value.last_committed_sequence=latest->activity_sequence;value.next_submission_sequence=accepted_activity_sequence+1;
        value.enabled=requested_activity_tiers?1U:0U;
        for(const auto& p:pending_activity)if(!p.claimed) {
            if(!value.pending_frames){value.pending_head_sequence=p.sequence;value.pending_head_seconds=p.seconds;}
            ++value.pending_frames;
        }
    }
    out=value;return true;
}
void wake_native_cell(int cell) noexcept {
    if(!activity_owner.load(std::memory_order_acquire) || cell<0)return;
    try {
        const auto pitch=geometry.grid_width+2;const auto native=static_cast<std::uint32_t>(cell);
        const auto nx=native%pitch,ny=native/pitch;if(!nx||!ny)return;
        const auto x=nx-1,y=ny-1;
        if(x<geometry.offset_x||y<geometry.offset_y||x-geometry.offset_x>=geometry.width||y-geometry.offset_y>=geometry.height)return;
        std::lock_guard q(inputs);
        if(native_activity_touches.size()<1u<<20)native_activity_touches.push_back(x+y*geometry.grid_width);
        else native_activity_wake_all.store(true,std::memory_order_relaxed);
    }catch(...){native_activity_wake_all.store(true,std::memory_order_relaxed);}
}

void queue_germs(std::span<const MAOniColonyGermEdit> edits) {
    require(active(), "No colony owner is active");
    for (const auto& e : edits) {
        require(biology::disease_identity(e.disease) && std::isfinite(e.change), "Invalid colony germ edit");
        (void)rect_index(geometry, e.public_cell);
    }
    std::lock_guard lock(inputs);
    require(pending_germs.size() + edits.size() <= 1u << 20, "Too many queued colony germ edits");
    for (const auto& e : edits) if (e.change != 0) pending_germs.push_back({e.public_cell, e.disease, e.change});
}
void set_radiation(std::span<const std::uint32_t> cells, std::span<const float> rads) {
    require(active(), "No colony owner is active");
    require(cells.size() == rads.size() && cells.size() <= 1u << 22, "Invalid colony radiation field");
    std::vector<float> field;
    if (!cells.empty()) field.assign(static_cast<std::size_t>(geometry.width) * geometry.height, 0.0f);
    for (std::size_t k = 0; k < cells.size(); ++k) {
        require(std::isfinite(rads[k]) && rads[k] > 0, "Invalid colony radiation value");
        field[rect_index(geometry, cells[k])] = rads[k];
    }
    auto shared = std::make_shared<const std::vector<float>>(std::move(field));
    std::lock_guard lock(inputs);
    radiation_field = std::move(shared);
}
std::array<std::uint64_t, 4> rejection_counts() { return ma::experimental::game_kernel::reject_log::counts(); }
void germ_accounts(MAOniColonyBiology& out, std::vector<MAOniColonyBiologyAccount>& accounts) {
    std::shared_ptr<const Published> p; { std::lock_guard lock(publication); p = latest; }
    require(p != nullptr, "No colony owner is active");
    out = p->biology; out.struct_size = sizeof(out); out.abi_version = 1; accounts = p->germ_accounts;
    std::lock_guard o(oracle.m);
    out.oracle_comparisons = oracle.comparisons; out.oracle_mismatches = oracle.mismatches; out.oracle_extinctions = oracle.extinctions;
    out.oracle_born = oracle.born; out.oracle_died = oracle.died;
    std::snprintf(out.oracle_last, sizeof out.oracle_last, "%s", oracle.last.c_str());
}
void queue_heat(std::span<const MAOniColonyHeat> edits) {
    require(active(), "No colony owner is active");
    for (const auto& e : edits) {
        require(std::isfinite(e.joules) && std::isfinite(e.maximum_temperature_k) && (e.reserved == 0 || (activity_owner.load(std::memory_order_acquire) && e.reserved==1)), "Invalid colony heat edit");
        (void)rect_index(geometry, e.public_cell);
    }
    std::lock_guard lock(inputs);
    require(pending_heat.size() + edits.size() <= 1u << 20, "Too many queued colony heat edits");
    pending_heat.insert(pending_heat.end(), edits.begin(), edits.end());
}
// MA_COLONY_TERRAIN_LOG=1: every queued terrain edit with its source (stderr).
void log_terrain(const char* source, std::span<const MAOniColonyTerrain> edits) noexcept {
    static const bool on = std::getenv("MA_COLONY_TERRAIN_LOG") != nullptr;
    if (!on) return;
    for (const auto& e : edits)
        std::fprintf(stderr, "[Mixed Atmospheres] terrain %s: kind %u at %u,%u\n", source, e.kind,
            e.public_cell % geometry.grid_width, e.public_cell / geometry.grid_width);
}
void queue_terrain(std::span<const MAOniColonyTerrain> edits) {
    require(active(), "No colony owner is active");
    for (const auto& e : edits) {
        require(e.kind >= MA_ONI_COLONY_OPEN && e.kind <= MA_ONI_COLONY_CLEAR, "Invalid colony terrain edit");
        (void)rect_index(geometry, e.public_cell);
    }
    std::lock_guard lock(inputs);
    require(pending_terrain.size() + edits.size() <= 1u << 20, "Too many queued colony terrain edits");
    // A queued close leaves the cell to ONI at once (the solid that replaced
    // it is native); the owner displaces its fluid at its next step. A queued
    // open marks the wall as opening, so the shadow does not open it again.
    if(!activity_owner.load(std::memory_order_acquire))for (const auto& e : edits) {
        auto& state = owned[rect_index(geometry, e.public_cell)];
        if (e.kind == MA_ONI_COLONY_CLOSE) { std::uint8_t open = 1; state.compare_exchange_strong(open, 2, std::memory_order_relaxed); }
        if (e.kind == MA_ONI_COLONY_OPEN) { std::uint8_t closed = 0; state.compare_exchange_strong(closed, 3, std::memory_order_relaxed); }
    }
    pending_terrain.insert(pending_terrain.end(), edits.begin(), edits.end());
    log_terrain("managed", edits);
}
void set_world_mask(std::span<const std::uint8_t> membership) {
    // The game submitter is fenced by the caller, as for set_space_cells.
    // Native vacuum does not prove a cell is outside a world: a saved terrain
    // mismatch can leave an ordinary room cell closed in the owner. Keep the
    // actual game-world identity separate from that fluid/solid state.
    wait();
    std::lock_guard lock(lifecycle);
    require(active() && session && session->status.state==1,"A healthy colony owner is required for world membership");
    require(membership.size()==owned_count,"World membership mask differs from the owner rectangle");
    const auto& walls=session->world->state().grid.walls;
    // 2 marks an open cell outside every world that the caller releases with
    // its next terrain edits (a restored colony may hold such cells, see the
    // capture below); any other open cell must stay in a world.
    std::size_t abandoned=0,first=0,x_low=SIZE_MAX,x_high=0,y_low=SIZE_MAX,y_high=0;
    const std::size_t row=session->config.width;
    for(std::size_t i=0;i<membership.size();++i) {
        require(membership[i]<=2,"Invalid world membership value");
        if(membership[i] || walls[i] || retiring[i].load(std::memory_order_relaxed)!=0)continue;
        if(!abandoned++)first=i;
        x_low=std::min(x_low,i%row);x_high=std::max(x_high,i%row);
        y_low=std::min(y_low,i/row);y_high=std::max(y_high,i/row);
    }
    if(abandoned) {
        // Name the cells: a refused load is otherwise undiagnosable from a player's log.
        char why[192];
        std::snprintf(why,sizeof why,"World membership cannot abandon an open owner cell (%zu cells, first at %zu,%zu, within %zu,%zu to %zu,%zu)",
            abandoned,first%row+session->config.offset_x,first/row+session->config.offset_y,
            x_low+session->config.offset_x,y_low+session->config.offset_y,x_high+session->config.offset_x,y_high+session->config.offset_y);
        throw std::invalid_argument(why);
    }
    // Validate the complete batch before changing any exclusion. Retirement's
    // quarantine still wins in write/capture_shadow even for a retained world.
    for(std::size_t i=0;i<membership.size();++i)
        outside_world[i].store(membership[i]==1?0:1,std::memory_order_relaxed);
    outside_known.store(true,std::memory_order_release);
}
void set_vent_cells(std::span<const std::uint32_t> cells) {
    wait();
    std::lock_guard lock(lifecycle);
    require(active() && session && session->status.state==1,"A healthy owner is required for space exposure");
    require(cells.size()<=owned_count,"Invalid space exposure coverage");
    std::vector<std::size_t> extra;
    for(std::size_t n=0;n<cells.size();++n) {
        require(!n || cells[n-1]<cells[n],"Space exposure cells must be sorted and unique");
        extra.push_back(rect_index(session->config,cells[n]));
    }
    session->vent_cells=std::move(extra);
    if(auto* file=session_journal(*session)) {
        std::fputs("vents",file);
        for(const auto cell:cells)std::fprintf(file," %u",cell);
        std::fputc('\n',file);std::fflush(file);
    }
}
// Face forces (docs/face-forces.md). None of these waits for the owner.
bool face_forces_active() noexcept {
    std::lock_guard lock(face_force_registry.m);
    return face_force_registry.accepting;
}
std::uint32_t open_face_force() {
    auto& r=face_force_registry;
    std::lock_guard lock(r.m);
    if(!r.accepting)return 0;
    do { if(++r.last==0)++r.last; } while(r.handles.count(r.last));
    r.handles.emplace(r.last,FaceForceHandle{});
    return r.last;
}
bool set_face_force(std::uint32_t handle,std::int64_t public_cell,std::int32_t dx,std::int32_t dy,double stall_pa,double free_speed) {
    auto& r=face_force_registry;
    std::lock_guard lock(r.m);
    const auto found=r.handles.find(handle);
    if(found==r.handles.end())return false;
    require((dx==1 && dy==0) || (dx==-1 && dy==0) || (dx==0 && dy==1) || (dx==0 && dy==-1),"A face force needs a unit step to a neighbouring cell");
    require(stall_pa>=0 && stall_pa<=face_force_maximum_stall_pa,"A face force's stall pressure is outside 0 to 10000 Pa");
    require(free_speed>=0 && free_speed<=face_force_maximum_speed,"A face force's free speed is outside 0 to 100 m/s");
    auto& h=found->second;
    // geometry is the active session's: handles exist only while one accepts.
    const auto& c=geometry;
    std::size_t cell=SIZE_MAX;
    if(public_cell>=0 && public_cell<static_cast<std::int64_t>(c.grid_width)*c.grid_height) {
        const auto x=static_cast<std::uint32_t>(public_cell%c.grid_width),y=static_cast<std::uint32_t>(public_cell/c.grid_width);
        if(x>=c.offset_x && x<c.offset_x+c.width && y>=c.offset_y && y<c.offset_y+c.height)
            cell=(x-c.offset_x)+static_cast<std::size_t>(y-c.offset_y)*c.width;
    }
    h.public_cell=cell==SIZE_MAX?0:static_cast<std::uint32_t>(public_cell);h.cell=cell;h.dx=dx;h.dy=dy;
    // Below these floors a strength is zero: the handle stays open and
    // applies no force.
    h.stall_pa=stall_pa<face_force_minimum?0:stall_pa;h.free_speed=free_speed<face_force_minimum?0:free_speed;
    return true;
}
void close_face_force(std::uint32_t handle) noexcept {
    std::lock_guard lock(face_force_registry.m);
    face_force_registry.handles.erase(handle);
}
double take_face_force_work(std::uint32_t handle) noexcept {
    std::lock_guard lock(face_force_registry.m);
    const auto found=face_force_registry.handles.find(handle);
    if(found==face_force_registry.handles.end())return 0;
    const auto joules=static_cast<double>(found->second.work_j);
    found->second.work_j=0;
    return std::isfinite(joules)?joules:0;
}
std::vector<FaceForceEntry> face_force_entries() {
    std::lock_guard lock(face_force_registry.m);
    std::vector<FaceForceEntry> out;
    for(const auto& [handle,h]:face_force_registry.handles)
        if(h.driven())out.push_back({handle,h.public_cell,h.dx,h.dy,h.stall_pa,h.free_speed});
    return out;
}
void replace_face_forces(std::span<const FaceForceEntry> entries) {
    auto& r=face_force_registry;
    std::lock_guard lock(r.m);
    require(r.accepting,"A healthy colony owner is required for face forces");
    r.handles.clear();
    const auto& c=geometry;
    for(const auto& e:entries) {
        require(e.handle!=0 && !r.handles.count(e.handle),"Replayed face force handles must be unique");
        const auto x=e.public_cell%c.grid_width,y=e.public_cell/c.grid_width;
        require(e.public_cell<c.grid_width*c.grid_height && x>=c.offset_x && x<c.offset_x+c.width && y>=c.offset_y && y<c.offset_y+c.height,
            "A replayed face force lies outside the colony rectangle");
        FaceForceHandle h;h.public_cell=e.public_cell;h.dx=e.dx;h.dy=e.dy;h.stall_pa=e.stall_pa;h.free_speed=e.free_speed;
        h.cell=(x-c.offset_x)+static_cast<std::size_t>(y-c.offset_y)*c.width;
        r.handles.emplace(e.handle,h);r.last=std::max(r.last,e.handle);
    }
}
void set_space_cells(std::span<const std::uint32_t> cells,bool space) {
    // A template is prepared by the game thread before it can submit more
    // world work. Serialize this boundary change with any prior owner step;
    // do not reset its clock, ledger, fluids, momentum or queued inputs.
    wait();
    std::lock_guard lock(lifecycle);
    require(active() && session && session->status.state==1,"A healthy colony owner is required for cluster boundaries");
    require(!cells.empty() && cells.size()<=MA_ONI_COLONY_MAXIMUM_CELLS,"Invalid cluster boundary cell count");
    for(const auto cell:cells)(void)rect_index(session->config,cell);
    for(const auto cell:cells)session->space[rect_index(session->config,cell)]=space?1:0;
    if(activity_owner.load(std::memory_order_acquire)){std::lock_guard q(inputs);native_activity_touches.insert(native_activity_touches.end(),cells.begin(),cells.end());}
}
std::uint32_t copy_receipts(MAOniColonyReceipt* out, std::uint32_t capacity, bool pending) {
    // Pinned readers receive the outcomes of the frames they see, no later
    // ones (docs/colony-owner.md#overlapped-pacing); `pending` (a census of
    // everything not yet acknowledged) sees them all.
    std::uint64_t through_frame=UINT64_MAX;
    if (!pending) { std::lock_guard p(publication);
      if (const auto shown=reader_publication_locked(); readers_pinned && shown && shown==visible) through_frame=shown->status.completed_frames; }
    std::lock_guard lock(inputs);
    std::size_t available=receipts.size();
    if (!receipt_jobs.empty() || through_frame!=UINT64_MAX) {
        available=0;
        for (const auto& receipt : receipts) {
            if (receipt.completed_frame>through_frame) break;
            const auto job=receipt_jobs.find(receipt.sequence);
            if (job!=receipt_jobs.end() && pipe_jobs.at(job->second).last_receipt==0) break;
            ++available;
        }
    }
    const auto count = static_cast<std::uint32_t>(std::min<std::size_t>(capacity, available));
    if (out) std::copy(receipts.begin(), receipts.begin() + count, out);
    return static_cast<std::uint32_t>(available);
}
std::uint32_t release_byproducts() {
    wait();
    std::uint64_t frame = 0;
    { std::lock_guard lock(lifecycle); require(session && session->status.state == 1, "Releasing byproducts requires a healthy colony owner");
      frame = session->status.completed_frames; }
    std::lock_guard lock(inputs);
    const auto count = static_cast<std::uint32_t>(byproduct_batches.size());
    byproduct_batches.release_all([&](const MAOniColonyReceipt& r) { queue_byproduct(r, frame); });
    return count;
}
std::uint32_t copy_byproduct_batches(MAOniColonyReceipt* out, std::uint32_t capacity) {
    std::lock_guard lock(inputs);
    return byproduct_batches.copy(out, capacity);
}
void ack_receipts(std::uint64_t through) {
    std::lock_guard lock(inputs);
    require(through >= acknowledged && through <= receipt_sequence, "Colony receipt acknowledgement is out of order");
    for (const auto& [sequence,token] : receipt_jobs)
        if (sequence<=through) require(pipe_jobs.at(token).last_receipt!=0,"Cannot acknowledge an unfinished pipe job");
    std::erase_if(receipts, [&](const MAOniColonyReceipt& r) { return r.sequence <= through; });
    precise_receipts.erase(precise_receipts.begin(), precise_receipts.upper_bound(through));
    moving_outcomes.erase(moving_outcomes.begin(),moving_outcomes.upper_bound(through));
    receipt_jobs.erase(receipt_jobs.begin(),receipt_jobs.upper_bound(through));
    std::erase_if(pipe_jobs,[&](const auto& item){return item.second.last_receipt && item.second.last_receipt<=through;});
    acknowledged = through;
}
void enable_precise_receipts(bool enabled_mode) {
    std::lock_guard lock(inputs);
    require(active(), "No colony owner is active");
    if (precise_receipts_enabled == enabled_mode) return;
    require(receipts.empty(), "Cannot change precise receipt mode with outstanding receipts");
    require(pipe_jobs.empty(),"Cannot change precise receipt mode with pending pipe jobs");
    precise_receipts_enabled = enabled_mode;
}
std::uint32_t copy_precise_receipt(std::uint64_t sequence, std::uint8_t* out, std::uint32_t capacity) {
    std::lock_guard lock(inputs);
    if (const auto job=receipt_jobs.find(sequence); job!=receipt_jobs.end() && pipe_jobs.at(job->second).last_receipt==0) return 0;
    const auto found = precise_receipts.find(sequence);
    if (found == precise_receipts.end()) return 0;
    require(found->second.size() <= std::numeric_limits<std::uint32_t>::max(), "Precise receipt exceeds 4 GiB");
    const auto size = static_cast<std::uint32_t>(found->second.size());
    if (out && capacity >= size) std::copy(found->second.begin(), found->second.end(), out);
    return size;
}

bool owns(int native_cell) noexcept {
    if (!enabled.load(std::memory_order_acquire) || native_cell < 0) return false;
    const auto pitch = geometry.grid_width + 2, position = static_cast<std::uint32_t>(native_cell);
    const auto nx = position % pitch, ny = position / pitch;
    if (!nx || !ny) return false;
    const auto x = nx - 1, y = ny - 1;
    if (x < geometry.offset_x || x - geometry.offset_x >= geometry.width || y < geometry.offset_y || y - geometry.offset_y >= geometry.height) return false;
    return owned[(x - geometry.offset_x) + static_cast<std::size_t>(y - geometry.offset_y) * geometry.width].load(std::memory_order_relaxed) == 1;
}

bool beside_owned(int native_cell, bool diagonals) noexcept {
    if (!enabled.load(std::memory_order_acquire) || native_cell < 0) return false;
    const auto pitch = static_cast<int>(geometry.grid_width + 2);
    // Interior checks use one native-to-owner conversion for the whole
    // neighborhood. Edges, the native halo and positions outside the owner
    // rectangle keep the individual bounds checks below.
    const auto x = static_cast<std::uint32_t>(native_cell % pitch) - 1 - geometry.offset_x;
    const auto y = static_cast<std::uint32_t>(native_cell / pitch) - 1 - geometry.offset_y;
    if (x > 0 && x < geometry.width - 1 && y > 0 && y < geometry.height - 1) {
        const auto width = geometry.width;
        const auto i = x + static_cast<std::size_t>(y) * width;
        const auto at = [](std::size_t j) { return owned[j].load(std::memory_order_relaxed) == 1; };
        return at(i - 1) || at(i + 1) || at(i - width) || at(i + width) ||
            (diagonals && (at(i - width - 1) || at(i - width + 1) || at(i + width - 1) || at(i + width + 1)));
    }
    return owns(native_cell - 1) || owns(native_cell + 1) || owns(native_cell - pitch) || owns(native_cell + pitch) ||
        (diagonals && (owns(native_cell - pitch - 1) || owns(native_cell - pitch + 1) ||
            owns(native_cell + pitch - 1) || owns(native_cell + pitch + 1)));
}

bool is_fluid_element(std::uint16_t native_element) noexcept {
    if (!enabled.load(std::memory_order_acquire)) return false;
    const auto word = native_fluid_bits[native_element / 64].load(std::memory_order_relaxed);
    return (word & (std::uint64_t{1} << (native_element % 64))) != 0;
}

void write_shadow(const NativeCells& n) noexcept {
    shadow_fresh.store(false, std::memory_order_relaxed);
    if (!enabled.load(std::memory_order_acquire)) return;
    // A native frame can be queued before managed pacing sees the owner
    // become busy. Never apply its contacts to the preceding stale image.
    wait();
    std::shared_ptr<const Published> p; { std::lock_guard lock(publication); p = latest; }
    if (!p || !p->catalogue || p->views.size() != owned_count || p->status.state != 1 || n.pitch != geometry.grid_width + 2) return;
    const auto& cat = *p->catalogue; const auto vacuum = geometry.vacuum_index;
    // Cells the game both opened and closed this frame, with the last of those
    // edits: ONI has applied their messages by now, in its own order (it
    // applies a dig before a replacement sent ahead of it in the same frame).
    std::vector<MAOniColonyTerrain> edited;
    if(activity_owner.load(std::memory_order_acquire)) {
        std::lock_guard q(inputs);
        const auto count=pending_activity.empty()?std::size_t{0}:pending_activity.front().cuts.terrain;
        try {
            for(std::size_t k=0;k<count;++k) {
                const auto& edit=pending_terrain[k];auto& state=owned[rect_index(geometry,edit.public_cell)];
                if(edit.kind==MA_ONI_COLONY_CLOSE){std::uint8_t open=1;state.compare_exchange_strong(open,2,std::memory_order_relaxed);}
                if(edit.kind==MA_ONI_COLONY_OPEN){std::uint8_t closed=0;state.compare_exchange_strong(closed,3,std::memory_order_relaxed);}
                if(edit.kind==MA_ONI_COLONY_CLOSE || edit.kind==MA_ONI_COLONY_OPEN)edited.push_back(edit);
            }
            std::stable_sort(edited.begin(),edited.end(),[](const auto& a,const auto& b){return a.public_cell<b.public_cell;});
            std::vector<MAOniColonyTerrain> both;
            for(std::size_t k=0;k<edited.size();) {
                std::size_t end=k;bool open=false,close=false;
                for(;end<edited.size() && edited[end].public_cell==edited[k].public_cell;++end)(edited[end].kind==MA_ONI_COLONY_OPEN?open:close)=true;
                if(open && close)both.push_back(edited[end-1]);
                k=end;
            }
            edited=std::move(both);
        } catch (...) {native_activity_capture_failed.store(true,std::memory_order_relaxed);return;}
    }
    try { shadow.resize(owned_count); solid_displacements.clear(); } catch (...) { return; }
    // Cells are independent: blocks run in parallel and their closes join in
    // cell order, so the queued terrain is the same as a serial pass.
    constexpr std::size_t block_size = 4096;
    const auto blocks = (owned_count + block_size - 1) / block_size;
    std::vector<std::vector<MAOniColonyTerrain>> block_closes;
    try { block_closes.resize(blocks); }
    catch (...) { std::fill(shadow.begin(), shadow.end(), ShadowCell{}); return; }
    const auto options = mac_kernel_default_options();
    const auto threads = static_cast<unsigned>(std::max<std::size_t>(1, std::min<std::size_t>(options.threads, blocks)));
    // Legacy standalone callers do not supply game-world membership. Infer
    // their exclusions conservatively once. The game supplies an explicit
    // mask before its first shadow, including after restore: an inherited
    // closed-owner/native-vacuum room cell must remain eligible for custody.
    const bool seal = !outside_known.load(std::memory_order_acquire);
    mac_kernel::pool_for(threads).run(blocks, [&](std::size_t block) {
      for (std::size_t i = block * block_size; i < std::min(owned_count, (block + 1) * block_size); ++i) {
            const std::size_t c = (geometry.offset_x + i % geometry.width + 1) + (geometry.offset_y + i / geometry.width + 1) * static_cast<std::size_t>(n.pitch);
            const auto present = n.element[0][c];
            // A block owns each record until the worker join. Clear stale
            // displacement, solid, fluid and germ fields before any skip.
            shadow[i] = ShadowCell{};
            shadow[i].before = present;
            if (seal) outside_world[i].store(owned[i].load(std::memory_order_relaxed) == 0 && (present == vacuum || cat.has_native(present)) ? 1 : 0,
                std::memory_order_relaxed);
            if(retiring[i].load(std::memory_order_relaxed)==2) {
                for(int b=0;b<2;++b) {
                    n.element[b][c]=static_cast<std::uint16_t>(vacuum);n.mass[b][c]=n.temperature[b][c]=0;
                    if(n.disease[b]&&n.disease_count[b]){n.disease[b][c]=255;n.disease_count[b][c]=0;}
                }
                continue;
            }
            if (owned[i].load(std::memory_order_relaxed) != 1) continue;
            // A solid native placed in an owned cell (landing sand, a tile) stays
            // native, and the owner closes the cell at its next step.
            if (present != vacuum && !cat.has_native(present)) {
                std::uint8_t open = 1;
                if (owned[i].compare_exchange_strong(open, 2, std::memory_order_relaxed))
                    block_closes[block].push_back({static_cast<std::uint32_t>((geometry.offset_x + i % geometry.width) + (geometry.offset_y + i / geometry.width) * geometry.grid_width), MA_ONI_COLONY_CLOSE});
                continue;
            }
            // A trace (under a milligram) is vacuum to ONI's native code: its heat
            // exchange would give so little mass extreme temperatures. The owner
            // keeps it; readers use the owner's own view.
            const auto& v = p->views[i]; const bool empty = !(v.mass_kg >= 1e-6f);
            auto& sh = shadow[i];
            sh.element = static_cast<std::uint16_t>(empty ? vacuum : v.element_index); sh.written = true;
            sh.mass = empty ? 0.f : v.mass_kg; sh.temperature = empty ? 0.f : v.temperature_k;
            for (int b = 0; b < 2; ++b) { n.element[b][c] = sh.element; n.mass[b][c] = sh.mass; n.temperature[b][c] = sh.temperature; }
            if (n.disease[0] && n.disease[1] && n.disease_count[0] && n.disease_count[1]) {
                // The owner evolves world germs itself (mode 1): native code sees
                // none, so only its emitters add germs to the shadow.
                sh.germ = empty || biology_mode.load(std::memory_order_relaxed) == 1 ? 0 : v.disease; sh.germs = sh.germ ? v.disease_count : 0;
                const auto idx = static_cast<std::uint8_t>(sh.germ ? sh.germ - 1 : 255);
                for (int b = 0; b < 2; ++b) { n.disease[b][c] = idx; n.disease_count[b][c] = sh.germs; }
            }
      }
    });
    if (seal) outside_known.store(true, std::memory_order_release);
    std::vector<MAOniColonyTerrain> closes;
    for (auto& part : block_closes) closes.insert(closes.end(), part.begin(), part.end());
    // Such a cell that ONI does not hold as its last edit says follows ONI:
    // the cell as ONI holds it now joins the frame's native observations,
    // after the game's edits, so it decides (docs/colony-owner.md#terrain).
    // (A solid in a cell the owner held is closed by the shadow already.)
    const auto shadow_closes = closes.size();
    const auto shadow_closed = [&](std::uint32_t cell) {
        return std::binary_search(closes.begin(), closes.begin() + static_cast<std::ptrdiff_t>(shadow_closes), MAOniColonyTerrain{cell, MA_ONI_COLONY_CLOSE},
            [](const MAOniColonyTerrain& a, const MAOniColonyTerrain& b) { return a.public_cell < b.public_cell; });
    };
    try {
        for (const auto& e : edited) {
            const auto i = rect_index(geometry, e.public_cell);
            if (retiring[i].load(std::memory_order_relaxed) != 0) continue;
            const bool open = shadow[i].before == vacuum || cat.has_native(shadow[i].before);
            if (open != (e.kind == MA_ONI_COLONY_OPEN) && !(!open && shadow_closed(e.public_cell)))
                closes.push_back({e.public_cell, open ? MA_ONI_COLONY_OPEN : MA_ONI_COLONY_CLOSE});
        }
    } catch (...) { native_activity_capture_failed.store(true, std::memory_order_relaxed); }
    if (!closes.empty()) {
        std::lock_guard q(inputs);
        try {
            auto& queue=activity_owner.load(std::memory_order_acquire)?native_activity_inputs.terrain:pending_terrain;
            queue.insert(queue.end(),closes.begin(),closes.end());
        } catch (...) {if(activity_owner.load(std::memory_order_acquire))native_activity_capture_failed.store(true,std::memory_order_relaxed);}
        log_terrain("shadow close or follow", closes);
    }
    shadow_fresh.store(true, std::memory_order_release);
}

void observe_native_solid(const NativeCells& n, int source) noexcept {
    SolidDisplacement out;
    if (!enabled.load(std::memory_order_acquire) || n.pitch != geometry.grid_width + 2 || source < 0 ||
        static_cast<std::size_t>(source) >= static_cast<std::size_t>(n.pitch) * n.rows) return;
    if (n.element[1][source] == geometry.vacuum_index || is_fluid_element(n.element[1][source])) return;
    out.source = source; out.solid_mass = n.mass[1][source];
    std::size_t q = 0;
    for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
        if (!dx && !dy) continue;
        const int c = source + dy * static_cast<int>(n.pitch) + dx;
        if (owns(c)) out.neighbours[q] = {c, n.element[1][c], n.mass[1][c]};
        ++q;
    }
    try { std::lock_guard lock(solid_displacements_mutex); solid_displacements.push_back(out); } catch (...) {}
}

// ---- Natural sublimation (docs/colony-owner.md#natural-sublimation)
void set_sublimation(std::span<const MAOniColonySublimation> records) {
    std::lock_guard lock(lifecycle);
    require(!enabled.load(std::memory_order_acquire), "Set the sublimation rules before the colony owner starts");
    std::vector<sublimation::Rule> rules;
    for (const auto& r : records) {
        require(r.struct_size == sizeof(r) && r.abi_version == MA_ONI_COLONY_SUBLIMATION_VERSION, "Invalid sublimation record");
        require(r.element_index < 65535 && r.target_index < 65535 && r.element_index != r.target_index, "Invalid sublimation element");
        require(r.kind == MA_ONI_COLONY_SUBLIMATES_SOLID || r.kind == MA_ONI_COLONY_SUBLIMATES_LIQUID, "Invalid sublimation kind");
        const auto finite = [](float v) { return std::isfinite(v) && v >= 0; };
        require(finite(r.rate_kg_per_s) && finite(r.efficiency) && r.efficiency <= 1 && finite(r.probability) && r.probability <= 1 &&
            finite(r.offgas_fraction) && r.offgas_fraction <= 1, "Invalid sublimation rule");
        if (rules.size() <= r.element_index) rules.resize(r.element_index + 1u);
        auto& rule = rules[r.element_index];
        require(rule.kind == sublimation::Kind::none, "Duplicate sublimation rule");
        rule.kind = r.kind == MA_ONI_COLONY_SUBLIMATES_SOLID ? sublimation::Kind::solid : sublimation::Kind::liquid;
        rule.target = static_cast<std::uint16_t>(r.target_index);
        rule.rate = r.rate_kg_per_s; rule.efficiency = r.efficiency; rule.probability = r.probability; rule.offgas = r.offgas_fraction;
    }
    sublimation_rules = std::move(rules); sublimation_classes = {};
}
MAOniColonySublimationTotals sublimation_totals() noexcept {
    std::lock_guard lock(sublimation_mutex);
    auto out = sublimation_total; out.struct_size = sizeof(out); out.abi_version = MA_ONI_COLONY_SUBLIMATION_VERSION;
    return out;
}
void disarm_sublimation() noexcept { sublimation_armed.store(false, std::memory_order_release); }
void arm_sublimation(const SublimationFrame& frame) noexcept {
    sublimation_armed.store(false, std::memory_order_relaxed);
    if (sublimation_rules.empty() || !enabled.load(std::memory_order_acquire) || !shadow_fresh.load(std::memory_order_acquire) ||
        frame.cells.pitch != geometry.grid_width + 2 || frame.cells.rows != geometry.grid_height + 2) return;
    std::shared_ptr<const Published> p; { std::lock_guard lock(publication); p = latest; }
    if (!p || !p->catalogue || p->views.size() != owned_count || p->status.state != 1) return;
    try {
        if (sublimation_classes.catalogue != p->catalogue) {
            const auto& cat = *p->catalogue; SublimationClasses k; k.catalogue = p->catalogue;
            const auto elements = std::max<std::size_t>(sublimation_rules.size(), geometry.vacuum_index + 1u);
            k.cell.assign(elements, 0); k.source.assign(elements, 0);
            for (std::size_t e = 0; e < elements; ++e) {
                const auto fluid = cat.has_native(static_cast<std::uint32_t>(e));
                const bool gas = fluid && cat.materials[cat.species_of_native(static_cast<std::uint32_t>(e))].game.gas;
                if (e == geometry.vacuum_index || gas) k.cell[e] = 1;
                if (e >= sublimation_rules.size()) continue;
                const auto& rule = sublimation_rules[e];
                if (rule.kind == sublimation::Kind::none || rule.target == sublimation::no_element) continue;
                const bool product = cat.has_native(rule.target);
                if (rule.kind == sublimation::Kind::liquid && fluid && !gas && product && rule.offgas > 0) k.cell[e] = 2;
                if (rule.kind == sublimation::Kind::solid && !fluid) k.source[e] = product ? 1 : 2;
            }
            sublimation_classes = std::move(k);
        }
        // A tile newly exposed (or a liquid newly under gas) waits at most the
        // rescan interval; post-processing then reads one byte per owned cell.
        const auto& n = frame.cells; const auto& k = sublimation_classes;
        const std::size_t pitch = n.pitch, native = pitch * n.rows, frames = p->status.completed_frames;
        if (sublimation_candidates.size() != native || sublimation_scan_session != p->status.session ||
            frames - sublimation_scan_frame >= sublimation_rescan_frames) {
            sublimation_candidates.assign(native, 0); auto* mark = sublimation_candidates.data();
            for (std::size_t y = 0; y < geometry.height; ++y) {
                const std::size_t row = (geometry.offset_y + y + 1) * pitch + geometry.offset_x + 1;
                for (std::size_t x = 0; x < geometry.width; ++x) {
                    const auto c = row + x; const auto e = n.element[1][c];
                    if (e >= k.cell.size()) continue;
                    if (k.source[e] == 1) { mark[c + pitch] |= 1u; mark[c + 1] |= 1u; mark[c - 1] |= 1u; mark[c - pitch] |= 1u; }
                    else if (k.cell[e] == 2) mark[c] |= 2u;
                }
            }
            sublimation_scan_frame = frames; sublimation_scan_session = p->status.session;
        }
        std::lock_guard lock(sublimation_mutex);
        sublimation_moves.clear(); sublimation_failed = false;
        if (sublimation_total.session != p->status.session) { sublimation_total = {}; sublimation_total.session = p->status.session; }
        if (stage_logging_enabled() && p->status.completed_frames % 50 == 0)
            std::fprintf(stderr, "[Mixed Atmospheres] natural sublimation frame %llu: %llu events, tiles %.6g kg, liquids %.6g kg, products %.6g kg, %llu tiles used up\n",
                static_cast<unsigned long long>(p->status.completed_frames), static_cast<unsigned long long>(sublimation_total.events),
                sublimation_total.tile_kg, sublimation_total.liquid_kg, sublimation_total.produced_kg, static_cast<unsigned long long>(sublimation_total.tiles_used_up));
    } catch (...) { return; }
    sublimation_frame = frame; sublimation_publication = std::move(p);
    sublimation_armed.store(true, std::memory_order_release);
}
namespace {
std::uint32_t public_of_native(std::size_t c, std::uint32_t pitch) noexcept {
    return static_cast<std::uint32_t>((c % pitch - 1) + (c / pitch - 1) * geometry.grid_width);
}
void book_sublimation(std::span<const MAOniColonyTransfer> made, std::uint64_t events, std::uint64_t used_up,
    double tile_kg, double liquid_kg, double produced_kg) noexcept {
    std::lock_guard lock(sublimation_mutex);
    try { sublimation_moves.insert(sublimation_moves.end(), made.begin(), made.end()); }
    catch (...) { sublimation_failed = true; return; }
    sublimation_total.events += events; sublimation_total.tiles_used_up += used_up;
    sublimation_total.tile_kg += tile_kg; sublimation_total.liquid_kg += liquid_kg; sublimation_total.produced_kg += produced_kg;
}
// A gas or vacuum owned cell: ONI's own DoSublimation releases its native
// solid neighbours' products into the shadow, and they become owner
// injections. The cell's shadow is put back as it was, so the shadow capture
// books nothing else there; a tile used up converts in place to its product
// (ONI's own conversion and events), which the capture opens and takes.
void sublimate_into(void* data, void* events, std::size_t g, NativeSublimation original) {
    const auto& f = sublimation_frame; const auto& n = f.cells; const auto& k = sublimation_classes;
    const auto vacuum = static_cast<std::uint16_t>(geometry.vacuum_index);
    // ONI: a gas-impermeable vacuum cell (a door's) takes nothing; a cell
    // holding the cap or more takes nothing.
    if (n.element[1][g] == vacuum && f.properties && (f.properties[g] & 1u)) return;
    if (!(n.mass[1][g] < sublimation::pressure_cap_kg)) return;
    struct Before { std::size_t cell; std::uint16_t element; float mass, temperature; std::uint8_t disease; std::int32_t germs; };
    std::array<Before, 4> before{}; std::size_t sources = 0;
    const bool germs = n.disease[1] && n.disease_count[1];
    for (const auto c : {g + n.pitch, g + 1, g - 1, g - n.pitch}) { // ONI's order: above, right, left, below
        const auto s = n.element[1][c];
        if (s >= k.source.size() || !k.source[s]) continue;
        if (k.source[s] != 1) return; // a product the owner cannot hold: ONI's own step would lose it here
        before[sources++] = {c, s, n.mass[1][c], n.temperature[1][c], germs ? n.disease[1][c] : std::uint8_t{255}, germs ? n.disease_count[1][c] : 0};
    }
    if (!sources) return;
    const auto element = n.element[1][g]; const float mass = n.mass[1][g], temperature = n.temperature[1][g];
    const auto disease = germs ? n.disease[1][g] : std::uint8_t{255}; const auto count = germs ? n.disease_count[1][g] : 0;
    // ONI reads only the receiving cell's state from its definition: a
    // vacuum state never displaces the owner's gas into neighbours (ONI's
    // cells hold one element; the owner's hold mixtures). Shown as the first
    // product, the cell holds that product to the cap as ONI does.
    static constexpr std::array<std::uint32_t, 11> vacuum_definition{};
    n.element[1][g] = sublimation_rules[before[0].element].target;
    (void)original(data, events, static_cast<int>(g), vacuum_definition.data());
    n.element[1][g] = element; n.mass[1][g] = mass; n.temperature[1][g] = temperature;
    if (germs) { n.disease[1][g] = disease; n.disease_count[1][g] = count; }
    std::array<MAOniColonyTransfer, 4> made{}; std::size_t moves = 0; std::uint64_t events_made = 0, used_up = 0;
    double tile_kg = 0, produced_kg = 0;
    const auto cell = public_of_native(g, n.pitch);
    for (std::size_t q = 0; q < sources; ++q) {
        const auto& b = before[q]; const auto& rule = sublimation_rules[b.element];
        const auto y = sublimation::yield(rule, vacuum, b.element, b.mass, b.disease, b.germs, n.element[1][b.cell], n.mass[1][b.cell],
            germs ? n.disease[1][b.cell] : std::uint8_t{255}, germs ? n.disease_count[1][b.cell] : 0);
        if (y.converted) {
            ++events_made; ++used_up; tile_kg += b.mass;
            if (std::isfinite(n.mass[1][b.cell]) && n.mass[1][b.cell] > 0) produced_kg += n.mass[1][b.cell];
            continue;
        }
        if (!(y.removed > 0)) continue;
        ++events_made; tile_kg += y.removed; produced_kg += y.gas;
        if (!(y.gas > 0)) continue;
        made[moves++] = {cell, rule.target, MA_ONI_COLONY_INJECT, 0, -1, y.germs > 0 ? b.disease + 1u : 0u, y.gas,
            static_cast<double>(b.temperature), static_cast<double>(y.germs)};
    }
    if (events_made) book_sublimation(std::span(made.data(), moves), events_made, used_up, tile_kg, 0, produced_kg);
}
// An owned cell shown as an off-gassing liquid (polluted water) with gas or
// vacuum above: ONI's inline rule, as an owner extraction of the liquid and
// an injection of its product. ONI's displacement of a different gas above
// does not apply: the owner's cells hold mixtures.
void offgas_from(std::size_t g) {
    const auto& f = sublimation_frame; const auto& n = f.cells; const auto& k = sublimation_classes;
    const auto liquid = n.element[1][g]; const auto& rule = sublimation_rules[liquid];
    const auto above = g + n.pitch, below = g - n.pitch;
    if (!owns(static_cast<int>(above))) return;
    if (!(n.mass[1][above] < sublimation::pressure_cap_kg)) return;
    const auto up = n.element[1][above];
    if (up >= k.cell.size() || k.cell[up] != 1 || !f.seed) return;
    const float roll = sublimation::draw(*f.seed); // ONI draws before its impermeability check
    if (f.properties && (f.properties[above] & 1u)) return;
    if (!(roll < rule.probability)) return;
    const bool same_below = n.element[1][below] == liquid && owns(static_cast<int>(below));
    const auto out = sublimation::offgas(rule, n.mass[1][g], same_below ? n.mass[1][below] : 0.f, n.mass[1][above]);
    if (out.kind == sublimation::Offgas::Kind::none) return;
    // The germs the taken share of the liquid carries go with its product.
    const auto& view = sublimation_publication->views[rect_index(geometry, public_of_native(g, n.pitch))];
    const double carried = view.disease && view.disease_count > 0 && n.mass[1][g] > 0 ?
        std::floor(static_cast<double>(view.disease_count) * std::min(1.0, static_cast<double>(out.amount) / n.mass[1][g])) : 0;
    const auto cell = public_of_native(g, n.pitch);
    std::array<MAOniColonyTransfer, 4> made{}; std::size_t moves = 0;
    made[moves++] = {cell, liquid, MA_ONI_COLONY_EXTRACT, 0, -1, 0, out.amount, 0, 0};
    const auto destination = out.kind == sublimation::Offgas::Kind::film ? cell : public_of_native(above, n.pitch);
    made[moves++] = {destination, rule.target, MA_ONI_COLONY_INJECT, 0, -1, carried > 0 ? view.disease : 0u, out.produced,
        static_cast<double>(n.temperature[1][g]), carried};
    if (out.from_below > 0) {
        made[moves++] = {public_of_native(below, n.pitch), liquid, MA_ONI_COLONY_EXTRACT, 0, -1, 0, out.from_below, 0, 0};
        made[moves++] = {cell, rule.target, MA_ONI_COLONY_INJECT, 0, -1, 0, out.produced_below, static_cast<double>(n.temperature[1][below]), 0};
    }
    // The inspector's emission rate reads ONI's accumulated flow at the
    // liquid cell; ONI adds a surface event's take there (not a film's).
    if (out.kind == sublimation::Offgas::Kind::surface && f.accumulated_flow) f.accumulated_flow[g] += out.amount;
    book_sublimation(std::span(made.data(), moves), 1, 0, 0, static_cast<double>(out.amount) + out.from_below,
        static_cast<double>(out.produced) + out.produced_below);
}
}
void sublimate(void* data, void* events, int native_cell, NativeSublimation original) noexcept {
    if (!sublimation_armed.load(std::memory_order_acquire)) return;
    const auto& n = sublimation_frame.cells; const auto& k = sublimation_classes;
    if (native_cell < static_cast<int>(n.pitch) || static_cast<std::uint64_t>(native_cell) >= static_cast<std::uint64_t>(n.pitch) * (n.rows - 1)) return;
    // Only owned cells come here: inside the rectangle, never on the native
    // border column, so their four neighbours exist.
    const auto g = static_cast<std::size_t>(native_cell);
    const auto mark = sublimation_candidates[g];
    if (!mark) return;
    const auto e = n.element[1][g];
    if (e >= k.cell.size()) return;
    try {
        if (k.cell[e] == 1 && (mark & 1u)) { if (original) sublimate_into(data, events, g, original); }
        else if (k.cell[e] == 2 && (mark & 2u)) offgas_from(g);
    } catch (...) { std::lock_guard lock(sublimation_mutex); sublimation_failed = true; }
}
namespace {
bool resolve_solid_displacement(const NativeCells& n, const SolidDisplacement& before) noexcept {
    const auto index = [&](int c) -> std::size_t {
        const auto x = static_cast<std::uint32_t>(c) % n.pitch - 1;
        const auto y = static_cast<std::uint32_t>(c) / n.pitch - 1;
        return x >= geometry.offset_x && x - geometry.offset_x < geometry.width &&
            y >= geometry.offset_y && y - geometry.offset_y < geometry.height ?
            x - geometry.offset_x + static_cast<std::size_t>(y - geometry.offset_y) * geometry.width : SIZE_MAX;
    };
    const auto source = index(before.source);
    if (source == SIZE_MAX) return true; // outside this owned domain
    std::size_t matched = SIZE_MAX;
    for (const auto& old : before.neighbours) {
        const int c = old.native_cell;
        if (c < 0 || n.element[1][before.source] != old.element || n.mass[1][before.source] != old.mass ||
            n.mass[1][c] != before.solid_mass ||
            (n.element[1][c] == old.element && n.mass[1][c] == old.mass)) continue;
        const auto destination = index(c);
        if (destination == SIZE_MAX || !shadow[destination].written) continue;
        if (matched != SIZE_MAX && matched != destination) return false;
        matched = destination;
    }
    if (matched == SIZE_MAX) return true;
    const auto previous = shadow[source].displaced_from;
    if ((previous != SIZE_MAX && previous != matched) || (shadow[matched].solid_landed && previous != matched)) return false;
    // Native moved the owner's scalar copy into the solid's old cell.
    // Keep the real mixture in MacClosedWorld; its terrain/flow operators
    // move it. Capture admits only the actual solid melt, not the copy.
    shadow[source].displaced_from = matched;
    shadow[matched].solid_landed = true;
    return true;
}

// The germ oracle control (MA_COLONY_GERM_ORACLE=1, legacy mode): native code
// has just evolved a sealed single cell's projected culture on the shadow;
// predict that step from the same inputs (count, element, mass, temperature,
// and the residue native keeps, zero after the cell was last empty) and count
// agreement. A cell is followed only while nothing else can change it.
void observe_oracle(const Catalogue& cat, std::uint32_t cell, const ShadowCell& sh, std::uint16_t e, float m, float t,
    std::uint32_t germ, std::int32_t count, bool sealed) {
    std::lock_guard lock(oracle.m);
    auto& o = oracle.cells[cell];
    if (sh.germ == 0) { o = {true, 0, 0}; return; }
    if (!o.known) return;
    if (!sealed || e != sh.element || !(m > 0) || !cat.has_native(e) || sh.germs < 1 || sh.germ > disease_table.diseases.size() ||
        e >= disease_table.elements) { o.known = false; return; }
    biology::Medium medium; medium.open = true; medium.state = cat.materials[cat.species_of_native(e)].game.gas ? 1 : 2;
    medium.element = e; medium.temperature_k = t; medium.mass_kg = m; medium.parts = {{e, static_cast<double>(m)}};
    const auto step = biology::grow(disease_table, sh.germ - 1, medium, sh.germs, biology::Clock{biology::native_mode, 0, o.residue});
    const bool extinct = !(step.population > 0);
    const bool match = extinct ? germ == 0 : germ == sh.germ && static_cast<double>(count) == step.population;
    ++oracle.comparisons;
    if (extinct) ++oracle.extinctions;
    if (step.change > 0) oracle.born += step.change; else oracle.died -= step.change;
    if (!match) {
        ++oracle.mismatches; o.known = false;
        char text[160];
        std::snprintf(text, sizeof text, "cell %u germ %u: native %u/%d, predicted %.0f from %d at %.3f K, %.6g kg element %u",
            cell, sh.germ, germ, count, step.population, sh.germs, static_cast<double>(t), static_cast<double>(m), static_cast<unsigned>(e));
        oracle.last = text;
        return;
    }
    o.residue = extinct ? 0.f : step.clock.residue;
}
}
double native_specific_heat(std::uint16_t native_element) noexcept {
    try {
        std::shared_ptr<const Published> p;{std::lock_guard lock(publication);p=latest;}
        if(!p || !p->catalogue || !p->catalogue->has_native(native_element))return 0;
        return p->catalogue->materials[p->catalogue->species_of_native(native_element)].game.specific_heat_j_per_kg_k;
    }catch(...){return 0;}
}
NativeHeatProjection native_heat_projection(int native_cell) noexcept {
    if(!owns(native_cell) || !geometry.width)return {};
    const auto c=static_cast<std::uint32_t>(native_cell),pitch=geometry.grid_width+2;
    const auto x=c%pitch-1,y=c/pitch-1;
    if(x<geometry.offset_x || x-geometry.offset_x>=geometry.width || y<geometry.offset_y || y-geometry.offset_y>=geometry.height)return {};
    const auto i=x-geometry.offset_x+static_cast<std::size_t>(y-geometry.offset_y)*geometry.width;
    if(i>=shadow.size())return {};
    const auto& sh=shadow[i];
    if(!sh.written || retiring[i].load(std::memory_order_relaxed)!=0 || sh.solid_landed || sh.displaced_from!=SIZE_MAX)return {};
    return {sh.element,sh.mass,sh.temperature,true};
}
void capture_shadow(const NativeCells& n,std::uint64_t native_ticket,std::span<const NativeHeatAdjustment> paired_heat) noexcept {
    if (!enabled.load(std::memory_order_acquire) || shadow.size() != owned_count || n.pitch != geometry.grid_width + 2) return;
    std::shared_ptr<const Published> p; { std::lock_guard lock(publication); p = latest; }
    if (!p || !p->catalogue) return;
    try {
        // Native solid work can melt first and swap later in the containing
        // update. Resolve its observed endpoints only after all of UpdateData.
        for (const auto& displacement : solid_displacements) if (!resolve_solid_displacement(n, displacement)) {
            std::lock_guard lock(lifecycle);
            if (session) fault(*session, "Native solid displacement has ambiguous owned endpoints");
            return;
        }
        const auto& cat = *p->catalogue; const auto vacuum = geometry.vacuum_index;
        const auto heat_capacity = [&](std::uint16_t e) { return cat.materials[cat.species_of_native(e)].game.specific_heat_j_per_kg_k; };
        for(const auto& adjustment:paired_heat) {
            const auto c=adjustment.native_cell;
            bool valid=native_ticket && c>=0 && static_cast<std::uint64_t>(c)<static_cast<std::uint64_t>(n.pitch)*n.rows && owns(c) && std::isfinite(adjustment.joules);
            std::size_t i=SIZE_MAX;
            if(valid) {
                const auto x=static_cast<std::uint32_t>(c)%n.pitch-1,y=static_cast<std::uint32_t>(c)/n.pitch-1;
                valid=x>=geometry.offset_x && x-geometry.offset_x<geometry.width && y>=geometry.offset_y && y-geometry.offset_y<geometry.height;
                if(valid)i=x-geometry.offset_x+static_cast<std::size_t>(y-geometry.offset_y)*geometry.width;
            }
            if(valid) {
                const auto& sh=shadow[i];
                valid=retiring[i].load(std::memory_order_relaxed)==0 && sh.written && !sh.solid_landed && sh.displaced_from==SIZE_MAX &&
                    sh.element==adjustment.element && std::bit_cast<std::uint32_t>(sh.mass)==adjustment.mass_bits &&
                    std::bit_cast<std::uint32_t>(sh.temperature)==adjustment.initial_temperature_bits &&
                    n.element[1][c]==adjustment.element && std::bit_cast<std::uint32_t>(n.mass[1][c])==adjustment.mass_bits &&
                    std::bit_cast<std::uint32_t>(n.temperature[1][c])==adjustment.final_temperature_bits;
            }
            if(!valid) {
                if(std::getenv("MA_ONI_PAIRED_HEAT_TRACE")) {
                    const bool native_valid=c>=0 && static_cast<std::uint64_t>(c)<static_cast<std::uint64_t>(n.pitch)*n.rows;
                    const auto print=[&](const ShadowCell* sh) {
                        std::fprintf(stderr,"[Mixed Atmospheres] paired capture refusal ticket %llu native-cell %d owner-index %zu owned %u retiring %u written %u landed %u displaced %zu expected %u/%08x/%08x/%08x shadow %u/%08x/%08x final %u/%08x/%08x old %u/%08x/%08x\n",
                            static_cast<unsigned long long>(native_ticket),c,i,owns(c)?1U:0U,i<owned_count?retiring[i].load(std::memory_order_relaxed):255U,
                            sh&&sh->written?1U:0U,sh&&sh->solid_landed?1U:0U,sh?sh->displaced_from:SIZE_MAX,
                            adjustment.element,adjustment.mass_bits,adjustment.initial_temperature_bits,adjustment.final_temperature_bits,
                            sh?sh->element:0U,sh?std::bit_cast<std::uint32_t>(sh->mass):0U,sh?std::bit_cast<std::uint32_t>(sh->temperature):0U,
                            native_valid?n.element[1][c]:0U,native_valid?std::bit_cast<std::uint32_t>(n.mass[1][c]):0U,native_valid?std::bit_cast<std::uint32_t>(n.temperature[1][c]):0U,
                            native_valid?n.element[0][c]:0U,native_valid?std::bit_cast<std::uint32_t>(n.mass[0][c]):0U,native_valid?std::bit_cast<std::uint32_t>(n.temperature[0][c]):0U);
                    };
                    print(i<shadow.size()?&shadow[i]:nullptr);
                }
                std::lock_guard lock(lifecycle);if(session)fault(*session,"Paired native heat lost its stable projection at capture");return;
            }
        }
        std::vector<MAOniColonyHeat> heat; std::vector<MAOniColonyTransfer> moves; std::vector<MAOniColonyTerrain> opened, custody;
        const auto beside_owned_index = [&](std::size_t i) {
            const auto x = i % geometry.width, y = i / geometry.width;
            return (x > 0 && owned[i - 1].load(std::memory_order_relaxed) == 1) ||
                (x + 1 < geometry.width && owned[i + 1].load(std::memory_order_relaxed) == 1) ||
                (y > 0 && owned[i - geometry.width].load(std::memory_order_relaxed) == 1) ||
                (y + 1 < geometry.height && owned[i + geometry.width].load(std::memory_order_relaxed) == 1);
        };
        std::vector<Freeze> froze; std::vector<GermEdit> germs; NativeExchange sum; std::vector<std::pair<std::size_t, std::uint32_t>> undone;
        const auto fluid = [&](std::uint16_t e) { return e == vacuum || cat.has_native(e); };
        const bool oracle_on = germ_oracle_requested() && biology_mode.load(std::memory_order_relaxed) == 0 && !disease_table.empty();
        // Walk the same owner order, carrying the three row strides instead of
        // dividing every local index to recover native and public positions.
        const auto grid = geometry;
        for (std::size_t row = 0; row < grid.height; ++row) for (std::size_t col = 0; col < grid.width; ++col) {
            const auto i = row * grid.width + col;
            if(retiring[i].load(std::memory_order_relaxed)!=0)continue;
            const auto& sh = shadow[i];
            const auto c = grid.offset_x + col + 1 + (grid.offset_y + row + 1) * n.pitch;
            const auto e = n.element[1][c]; const float m = n.mass[1][c], t = n.temperature[1][c];
            const auto cell = static_cast<std::uint32_t>(grid.offset_x + col + (grid.offset_y + row) * grid.grid_width);
            if (sh.displaced_from != SIZE_MAX) {
                // Native heat/biology followed the moved scalar copy. Book
                // those changes at its real owner, whose mixture is retained.
                const auto& original = shadow[sh.displaced_from];
                const auto origin = static_cast<std::uint32_t>((geometry.offset_x + sh.displaced_from % geometry.width) +
                    (geometry.offset_y + sh.displaced_from / geometry.width) * geometry.grid_width);
                if (e == original.element && m == original.mass && e != vacuum && m > 0) {
                    const double joules = static_cast<double>(m) * heat_capacity(e) * (static_cast<double>(t) - original.temperature);
                    if (joules != 0) { heat.push_back({origin, 0, joules, 0}); sum.heat_j += joules; }
                    if (n.disease[1] && n.disease_count[1]) {
                        const auto idx = n.disease[1][c]; const auto count = n.disease_count[1][c];
                        const std::uint32_t germ = idx == 255 || count <= 0 ? 0 : idx + 1u;
                        if (germ == original.germ && germ != 0) germs.push_back({origin, germ, static_cast<double>(count) - original.germs});
                        else if (germ != original.germ) {
                            if (original.germ != 0) germs.push_back({origin, original.germ, -static_cast<double>(original.germs)});
                            if (germ != 0) germs.push_back({origin, germ, static_cast<double>(count)});
                        }
                    }
                }
            }
            if (!sh.written) {
                if (!fluid(e)) continue;
                const auto state = owned[i].load(std::memory_order_relaxed);
                if (fluid(sh.before)) {
                    // Custody: ONI holds vacuum, since before this frame's
                    // shadow, in a wall beside owned cells, and no edit is left
                    // to open it. Native physics never fills a cell beside
                    // owned ones, so it would stay a hole: the owner opens it,
                    // adopting nothing. Never a wall outside every world.
                    if (state == 0 && e == vacuum && outside_known.load(std::memory_order_relaxed) &&
                        outside_world[i].load(std::memory_order_relaxed) == 0 && beside_owned_index(i)) {
                        std::uint8_t closed = 0; owned[i].compare_exchange_strong(closed, 3, std::memory_order_relaxed);
                        opened.push_back({cell, MA_ONI_COLONY_OPEN}); custody.push_back({cell, MA_ONI_COLONY_OPEN}); ++sum.changes; continue;
                    }
                    // ONI holds fluid in a cell the owner closed and does not
                    // reopen: a solid placed after its close was queued and
                    // melted within the same native update. The owner opens the
                    // cell again and takes ONI's fluid.
                    if (state != 0 || e == vacuum || !(std::isfinite(m) && m > 0 && std::isfinite(t) && t > 0)) continue;
                    // Never a wall outside every world: ONI lets a meteor leave
                    // the grid's left edge still emitting exhaust, and the cell
                    // index wraps to the last columns, which belong to no
                    // asteroid. That gas stays ONI's, as without the mod.
                    if (outside_known.load(std::memory_order_relaxed) && outside_world[i].load(std::memory_order_relaxed) != 0) continue;
                } else if (state == 2) {
                    // A solid placed over owned fluid and gone before the owner
                    // closed the cell (unstable sand falling at once): the close is
                    // undone. The fluid native put back is its copy of the owner's.
                    undone.push_back({i, cell}); ++sum.changes; continue;
                } else if (!(std::isfinite(m) && m >= 0 && std::isfinite(t) && t >= 0)) continue;
                // A native solid that melted (or sublimated away) this frame:
                // the owner opens the cell and takes its fluid, once.
                std::uint8_t closed = 0; owned[i].compare_exchange_strong(closed, 3, std::memory_order_relaxed);
                opened.push_back({cell, MA_ONI_COLONY_OPEN});
                if (sh.displaced_from == SIZE_MAX && e != vacuum && m > 0 && t > 0) { moves.push_back({cell, e, MA_ONI_COLONY_INJECT, 0, -1, 0, m, t, 0}); sum.mass_in_kg += m; }
                ++sum.changes; continue;
            }
            if (sh.solid_landed) {
                // A solid moved into this cell during native postprocessing.
                // If it melted immediately, its fluid is additional material,
                // not a replacement of the owner's hidden constituents.
                if (!fluid(e)) {
                    owned[i].store(2, std::memory_order_relaxed);
                    opened.push_back({cell, MA_ONI_COLONY_CLOSE});
                } else if (e != vacuum && std::isfinite(m) && m > 0 && std::isfinite(t) && t > 0) {
                    moves.push_back({cell, e, MA_ONI_COLONY_INJECT, 0, -1, 0, m, t, 0}); sum.mass_in_kg += m;
                    // Germs in the melt came with the native solid; they are
                    // additional to every identity retained in the real fluid.
                    if (n.disease[1] && n.disease_count[1] && n.disease[1][c] != 255 && n.disease_count[1][c] > 0)
                        germs.push_back({cell, n.disease[1][c] + 1u, static_cast<double>(n.disease_count[1][c])});
                }
                ++sum.changes; continue;
            }
            if (n.disease[1] && n.disease_count[1] && fluid(e)) {
                const std::uint8_t idx = n.disease[1][c]; const std::int32_t count = n.disease_count[1][c];
                const std::uint32_t germ = idx == 255 || count <= 0 ? 0 : idx + 1u;
                if (oracle_on) {
                    bool sealed = true;
                    for (const auto k : {c - 1, c + 1, c - n.pitch, c + n.pitch}) sealed = sealed && !fluid(n.element[0][k]);
                    observe_oracle(cat, cell, sh, e, m, t, germ, count, sealed);
                }
                if (germ == sh.germ && count != sh.germs && germ != 0) germs.push_back({cell, germ, static_cast<double>(count) - sh.germs});
                else if (germ != sh.germ) {
                    if (sh.germ != 0) germs.push_back({cell, sh.germ, -static_cast<double>(sh.germs)});
                    if (germ != 0) germs.push_back({cell, germ, static_cast<double>(count)});
                }
            }
            if (e == sh.element && m == sh.mass && t == sh.temperature) continue;
            if (!fluid(e)) {
                // Native froze the cell: its liquid leaves and the cell closes.
                if (sh.element != vacuum && sh.mass > 0) { froze.push_back({cell, sh.element, sh.mass}); sum.mass_out_kg += sh.mass; }
                ++sum.changes; continue;
            }
            if (!(std::isfinite(m) && m >= 0 && std::isfinite(t) && t >= 0)) continue;
            ++sum.changes;
            if (e == sh.element && m == sh.mass) {
                // ONI's own heat exchange (tiles, buildings, items, pipes) with the shadow.
                if (e == vacuum || !(m > 0)) continue;
                const double joules = static_cast<double>(m) * heat_capacity(e) * (static_cast<double>(t) - sh.temperature);
                heat.push_back({cell, 0, joules, 0}); sum.heat_j += joules;
                static const bool heat_log = std::getenv("MA_COLONY_HEAT_LOG") != nullptr;
                if (heat_log)
                    std::fprintf(stderr, "[Mixed Atmospheres] native heat at %u,%u: element %u, %.6g kg, %.6f -> %.6f K, %.6g J\n",
                        cell % geometry.grid_width, cell / geometry.grid_width, static_cast<unsigned>(e), static_cast<double>(m),
                        static_cast<double>(sh.temperature), static_cast<double>(t), joules);
                continue;
            }
            // Native processes changed the mass (the owner runs element
            // consumers and emitters). A take from the gas projection (ONI
            // deleting gas exposed to space) takes the cell's gas mixture by
            // mass; a cell left at no mass gives up all of its gas, traces
            // included (the binary32 projection would leave a residue).
            const auto take = [&](std::uint16_t element, double mass, bool all = false) {
                const bool gas = cat.materials[cat.species_of_native(element)].game.gas;
                moves.push_back({cell, gas ? 0u : element, gas ? MA_ONI_COLONY_EXTRACT_GAS : MA_ONI_COLONY_EXTRACT, 0, -1, 0,
                    all && gas ? 2 * mass + 1 : mass, 0, 0});
                sum.mass_out_kg += mass; };
            const auto give = [&](std::uint16_t element, double mass, double temperature) {
                moves.push_back({cell, element, MA_ONI_COLONY_INJECT, 0, -1, 0, mass, temperature, 0}); sum.mass_in_kg += mass; };
            static const bool mass_log = std::getenv("MA_COLONY_HEAT_LOG") != nullptr;
            if (mass_log)
                std::fprintf(stderr, "[Mixed Atmospheres] native mass at %u,%u: element %u %.6g kg %.4f K -> element %u %.6g kg %.4f K\n",
                    cell % geometry.grid_width, cell / geometry.grid_width, static_cast<unsigned>(sh.element), static_cast<double>(sh.mass),
                    static_cast<double>(sh.temperature), static_cast<unsigned>(e), static_cast<double>(m), static_cast<double>(t));
            if (e == sh.element) {
                const double delta = static_cast<double>(m) - sh.mass;
                if (delta < 0) take(e, -delta, !(m > 0));
                else {
                    // The emitted parcel's temperature, from the mixed endpoint.
                    const double emitted = (static_cast<double>(m) * t - static_cast<double>(sh.mass) * sh.temperature) / delta;
                    give(e, delta, emitted > 0 && std::isfinite(emitted) ? emitted : t);
                }
            } else {
                if (sh.element != vacuum && sh.mass > 0) take(sh.element, sh.mass, true);
                if (e != vacuum && m > 0 && t > 0) give(e, m, t);
            }
        }
        for(const auto& adjustment:paired_heat) {
            const auto c=static_cast<std::uint32_t>(adjustment.native_cell);
            const auto cell=(c%n.pitch-1)+(c/n.pitch-1)*geometry.grid_width;
            heat.push_back({cell,0,adjustment.joules,0});sum.heat_j+=adjustment.joules;
        }
        std::shared_ptr<NativeArenaFrame> native_arena;
        const bool capture_arena=capture_native_arena.load(std::memory_order_acquire);
        if(capture_arena)try {
            require(owned_count<=4096 && n.rows==geometry.grid_height+2,"Native arena capture geometry differs");
            native_arena=std::make_shared<NativeArenaFrame>();native_arena->ticket=native_ticket;
            native_arena->cells.reserve(owned_count);
            for(std::size_t i=0;i<owned_count;++i) {
                const auto x=geometry.offset_x+i%geometry.width,y=geometry.offset_y+i/geometry.width;
                const auto c=(x+1)+(y+1)*static_cast<std::size_t>(n.pitch);
                native_arena->cells.push_back({static_cast<std::uint32_t>(x+y*geometry.grid_width),n.element[1][c],
                    static_cast<double>(n.mass[1][c]),static_cast<double>(n.temperature[1][c])});
            }
        }catch(...){native_arena.reset();} // A failed diagnostic cannot discard physical boundary inputs.
        bool sublimation_lost = false;
        {
            // This frame's natural sublimation (docs/colony-owner.md#natural-sublimation).
            std::lock_guard lock(sublimation_mutex);
            sublimation_lost = sublimation_failed; sublimation_failed = false;
            if (!sublimation_lost) {
                for (const auto& t : sublimation_moves) { (t.kind == MA_ONI_COLONY_INJECT ? sum.mass_in_kg : sum.mass_out_kg) += t.mass_kg; ++sum.changes; }
                moves.insert(moves.end(), sublimation_moves.begin(), sublimation_moves.end());
            }
            sublimation_moves.clear();
        }
        if (sublimation_lost) { std::lock_guard life(lifecycle); if (session) fault(*session, "Natural sublimation could not book its products"); return; }
        std::lock_guard q(inputs);
        for (const auto& [i, cell] : undone) {
            // Cancel a close not yet taken by the owner; one already taken is
            // followed by an open at the next step.
            const auto before = pending_terrain.size();
            const auto eligible=activity_owner.load(std::memory_order_acquire)?
                (pending_activity.empty()?std::size_t{0}:pending_activity.front().cuts.terrain):pending_terrain.size();
            std::vector<std::uint8_t> removed(pending_terrain.size());
            for(std::size_t k=0;k<eligible;++k)removed[k]=(pending_terrain[k].public_cell==cell && pending_terrain[k].kind==MA_ONI_COLONY_CLOSE)?1:0;
            if(activity_owner.load(std::memory_order_acquire))for(auto& packet:pending_activity) {
                const auto end=removed.begin()+static_cast<std::ptrdiff_t>(packet.cuts.terrain);
                packet.cuts.terrain-=static_cast<std::size_t>(std::count(removed.begin(),end,std::uint8_t{1}));
            }
            std::size_t ordinal=0;
            std::erase_if(pending_terrain, [&](const MAOniColonyTerrain&) { return removed[ordinal++]!=0; });
            // A native close of the cell this frame (the shadow's, or one
            // following ONI) needs the open below as well.
            const bool native_close=activity_owner.load(std::memory_order_acquire) &&
                std::any_of(native_activity_inputs.terrain.begin(),native_activity_inputs.terrain.end(),
                    [&](const MAOniColonyTerrain& t){return t.public_cell==cell && t.kind==MA_ONI_COLONY_CLOSE;});
            if (pending_terrain.size() != before && !native_close) { owned[i].store(1, std::memory_order_relaxed); continue; }
            // The close is in flight or done: the cell opens again without
            // taking ONI's fluid (its copy of the owner's).
            auto state = owned[i].load(std::memory_order_relaxed);
            while ((state == 0 || state == 2) && !owned[i].compare_exchange_weak(state, 3, std::memory_order_relaxed)) {}
            opened.push_back({cell, MA_ONI_COLONY_OPEN});
        }
        if(activity_owner.load(std::memory_order_acquire) && native_ticket) {
            require(!native_activity_ticket || native_activity_ticket==native_ticket,"Native activity frames overlapped capture");
            native_activity_ticket=native_ticket;
            for(auto& h:heat)h.reserved=1; // passive unless an actual body/contact hook marked a touch
            native_activity_inputs.germs.insert(native_activity_inputs.germs.end(),germs.begin(),germs.end());
            native_activity_inputs.heat.insert(native_activity_inputs.heat.end(),heat.begin(),heat.end());
            native_activity_inputs.terrain.insert(native_activity_inputs.terrain.end(),opened.begin(),opened.end());
            native_activity_inputs.transfers.insert(native_activity_inputs.transfers.end(),moves.begin(),moves.end());
            native_activity_inputs.freezes.insert(native_activity_inputs.freezes.end(),froze.begin(),froze.end());
        } else {
            pending_germs.insert(pending_germs.end(), germs.begin(), germs.end());
            pending_heat.insert(pending_heat.end(), heat.begin(), heat.end());
            pending_terrain.insert(pending_terrain.end(), opened.begin(), opened.end());
            pending_transfers.insert(pending_transfers.end(), moves.begin(), moves.end());
            pending_freezes.insert(pending_freezes.end(), froze.begin(), froze.end());
        }
        log_terrain("shadow open", opened);
        // Custody is a safety net: every reopening is reported (the first 64 per session).
        for (const auto& e : custody) if (custody_logged.fetch_add(1, std::memory_order_relaxed) < 64)
            std::fprintf(stderr, "[Mixed Atmospheres] custody reopened an open wall at %u,%u (ticket %llu)\n",
                e.public_cell % geometry.grid_width, e.public_cell / geometry.grid_width, static_cast<unsigned long long>(native_ticket));
        if(capture_arena) {
            ++pending_native_arena_captures;
            if(native_arena)native_arena->captures=pending_native_arena_captures;
            pending_native_arena=std::move(native_arena);
        }
        exchanged.heat_j += sum.heat_j; exchanged.mass_in_kg += sum.mass_in_kg; exchanged.mass_out_kg += sum.mass_out_kg; exchanged.changes += sum.changes;
    } catch (...) {
        // A capture that failed part-way has dropped native changes the owner
        // must book (heat, moves, freezes, opens): refuse the next frame
        // instead of advancing without them.
        if (activity_owner.load(std::memory_order_acquire)) native_activity_capture_failed.store(true, std::memory_order_relaxed);
        else unrecorded_native_fault.store(true, std::memory_order_release);
    }
}

bool allow_native_transition(int native_cell, std::uint16_t element, float temperature) noexcept {
    if (!owns(native_cell)) return true;
    std::shared_ptr<const Published> p; { std::lock_guard lock(publication); p = latest; }
    if (!p || !p->catalogue) return false;
    const auto& cat = *p->catalogue;
    if (!cat.has_native(element)) return true; // a solid native placed this frame
    try {
        const auto& game = cat.materials[cat.species_of_native(element)].game;
        const std::int32_t target = temperature < game.low_temperature_k ? game.low_target : temperature > game.high_temperature_k ? game.high_target : 0;
        if (target == 0) return false;
        // A fluid target is the owner's (phase relaxation); a solid one native's.
        (void)cat.species_of_hash(target);
        return false;
    } catch (...) {}
    // A solid target. ONI takes the cell with the liquid, so only a liquid
    // that fills at least half the cell, or a cell without gas, freezes this
    // way; a film or puddle the grid shows beside gas is the owner's to
    // freeze into debris (convert_identities).
    try {
        const auto pitch = geometry.grid_width + 2;
        const auto& view = p->views.at(rect_index(geometry, public_of_native(static_cast<std::size_t>(native_cell), pitch)));
        return !(view.flags & MA_ONI_COLONY_VIEW_GAS) || !(view.flags & MA_ONI_COLONY_VIEW_LIQUID) ||
            static_cast<double>(view.liquid_fraction) >= tile_freezing_fraction;
    } catch (...) { return true; }
}

bool suppress(std::uint32_t /*hook*/, int native_cell) noexcept {
    if (!enabled.load(std::memory_order_acquire) || native_cell < 0) return false;
    const auto pitch = geometry.grid_width + 2, position = static_cast<std::uint32_t>(native_cell);
    const auto nx = position % pitch, ny = position / pitch;
    if (!nx || !ny) return false;
    const auto x = nx - 1, y = ny - 1;
    if (x < geometry.offset_x || x - geometry.offset_x >= geometry.width || y < geometry.offset_y || y - geometry.offset_y >= geometry.height) return false;
    // Native transitions, sublimation and post-processing act on native
    // solids; their effect on owned cells is captured through the shadow.
    if (owned[(x - geometry.offset_x) + static_cast<std::size_t>(y - geometry.offset_y) * geometry.width].load(std::memory_order_relaxed) != 1) return false;
    return true;
}

void advance(std::uint64_t ticket, double seconds, std::uint64_t thread) noexcept {
    if (!enabled.load(std::memory_order_acquire)) return;
    try {
        if (unrecorded_native_fault.load(std::memory_order_acquire)) throw std::runtime_error("a native adapter failure could not be recorded");
        { std::lock_guard lock(publication); if (!latest || latest->status.state != 1) return; }
        std::unique_lock l(solver.m);
#if defined(_WIN32)
        if(!enabled.load(std::memory_order_acquire))return;
#endif
        const char* why = !(seconds > 0 && seconds <= 1) ? "Native frame timestep is invalid" :
            thread == start_thread.load(std::memory_order_relaxed) ? "A colony frame came from the game thread instead of a native worker" : nullptr;
        if (why) { solver.refusal = why; seconds = 0; }
#if defined(_WIN32)
        solver.idle.wait(l, [&] { return !enabled.load(std::memory_order_acquire) || solver.quit || solver.seconds + seconds <= 10; });
        if (!enabled.load(std::memory_order_acquire) || solver.quit) return;
#else
        solver.idle.wait(l, [&] { return solver.quit || solver.seconds + seconds <= 10; });
        if (solver.quit) return;
#endif
        if(activity_owner.load(std::memory_order_acquire) && seconds>0 && !why) {
            // stop() clears `enabled` and discards waiting work: a frame
            // released by that settle must not take a packet during shutdown.
            solver.idle.wait(l,[&]{return !enabled.load(std::memory_order_acquire) || solver.quit || solver.activity_waiting_seconds+seconds<=10;});
            if(!enabled.load(std::memory_order_acquire) || solver.quit)return;
            auto task=std::make_shared<ActivityTask>();task->ticket=ticket;
            std::vector<MAOniColonyTerrain> native_terrain;
            {std::lock_guard q(inputs);release_unbound_rebinds();
                require(!native_activity_capture_failed.load(std::memory_order_relaxed),"Native activity capture could not retain its terrain input");
                require(!pending_activity.empty() && pending_activity.front().claimed,"Native activity frame lacks its claimed census");
                require(std::bit_cast<std::uint64_t>(pending_activity.front().seconds)==std::bit_cast<std::uint64_t>(seconds),"Native activity timestep differs from its census");
                require(!native_activity_ticket || native_activity_ticket==ticket,"Native activity capture ticket differs");
                task->packet=std::move(pending_activity.front());pending_activity.pop_front();
                task->batch=take_activity_inputs(task->packet.cuts,true);
                for(const auto& e:native_activity_inputs.terrain)if(e.kind==MA_ONI_COLONY_OPEN || e.kind==MA_ONI_COLONY_CLOSE)native_terrain.push_back(e);
                for(const auto& f:native_activity_inputs.freezes)native_terrain.push_back({f.public_cell,MA_ONI_COLONY_CLOSE});
                append_inputs(task->batch,std::move(native_activity_inputs));native_activity_inputs={};native_activity_ticket=0;
                task->packet.touched.insert(task->packet.touched.end(),native_activity_touches.begin(),native_activity_touches.end());
                if(native_activity_wake_all.load(std::memory_order_relaxed)) {
                    task->packet.touched.clear();task->packet.touched.reserve(owned_count);
                    for(std::size_t i=0;i<owned_count;++i)task->packet.touched.push_back(static_cast<std::uint32_t>((geometry.offset_x+i%geometry.width)+(geometry.offset_y+i/geometry.width)*geometry.grid_width));
                }
                native_activity_touches.clear();native_activity_wake_all.store(false,std::memory_order_relaxed);
                task->mode=pending_activity_mode;pending_activity_mode.reset();
            }
            // The frame starts from the latest publication: the one this
            // native frame's shadow showed native physics. Readers pinned to
            // this frame see exactly it (docs/colony-owner.md#pacing).
            {std::lock_guard p(publication);
                if(readers_pinned && handoffs.size()<maximum_handoffs)handoffs.push_back({task->packet.sequence,latest,std::move(native_terrain)});}
            handed_activity.store(task->packet.sequence,std::memory_order_release);
            task->handed_ns=tick_timing::now();
            if(task->packet.posted_ns)tick_timing::add(tick_timing_post_to_handoff,task->handed_ns-task->packet.posted_ns);
            solver.activity_waiting_seconds+=seconds;solver.activity_work.push_back(std::move(task));
            solver.busy.store(true,std::memory_order_release);
            if(!solver.thread.joinable())solver.thread=std::thread([]{solver.loop();});
            solver.wake.notify_one();return;
        }
        solver.ticket = ticket; solver.seconds += seconds; if (seconds > 0) ++solver.frames;
        solver.busy.store(true, std::memory_order_release);
        if (!solver.thread.joinable()) solver.thread = std::thread([] { solver.loop(); });
        solver.wake.notify_one();
    } catch (const std::exception& error) {
        std::lock_guard lock(lifecycle);
        if (session) {
            char reason[512]{};
            std::snprintf(reason,sizeof(reason),"The colony solver thread could not take a frame: %s",error.what());
            fault(*session,reason);
        }
    } catch (...) {
        std::lock_guard lock(lifecycle);
        if (session) fault(*session, "The colony solver thread could not take a frame");
    }
}

namespace {
// What the saved game profile's trace sink removed leaves the ledgers as its
// own term. Germs on removed traces leave with them (reported, not booked).
void book_trace(Session& s, const MacTraceSinkReport& r) {
    if (r.constituents == 0) return;
    auto& L = s.ledger;
    require(r.mass_kg.size() == L.trace.size(), "A trace sink report names a different species list");
    long double kg = 0;
    for (std::size_t k = 0; k < r.mass_kg.size(); ++k) { const auto m = mac_energy_long_double(r.mass_kg[k]); L.trace[k] += m; kg += m; }
    const auto joules = mac_energy_long_double(r.internal_energy_j) + mac_energy_long_double(r.kinetic_energy_j) + mac_energy_long_double(r.potential_energy_j);
    L.energy_trace += joules; L.trace_momentum_x += mac_energy_long_double(r.momentum_x); L.trace_momentum_y += mac_energy_long_double(r.momentum_y);
    s.status.trace_sink_kg += static_cast<double>(kg); s.status.trace_sink_j += static_cast<double>(joules);
}
// The profile's sink after the owner's own edits that follow the flow step
// (the flow applies it at both ends of its interval, so traces imported or
// made by the edits before it leave there).
MacClosedWorld sink_traces(Session& s, MacClosedWorld world,std::span<const double> due={}) {
    if (!(world.settings().trace_sink_threshold_kg > 0)) return world;
    if (due.empty()) {
        auto sunk = world.with_trace_sink();
        book_trace(s, sunk.report);
        return std::move(sunk.world);
    }
    // The due cells, as with_trace_sink_in_cells would select them from
    // their list: its eligibility mask, made directly.
    require(world.settings().numerical_kernel == MacNumericalKernel::game, "Selected trace removal requires the game kernel");
    require(due.size() == world.state().cells.size(), "Selected trace cells must be sorted, unique and in range");
    std::vector<std::uint8_t> eligible(due.size()); bool any = false;
    for (std::size_t i = 0; i < due.size(); ++i) if (due[i] > 0) { eligible[i] = 1; any = true; }
    if (!any) return world;
    auto sunk = MacGameKernelAccess::trace(std::move(world), eligible);
    book_trace(s, sunk.report);
    return std::move(sunk.world);
}
// World germ evolution (docs/colony-owner.md#germs): the queued germ edits
// (native emitters acting on the shadow, the game's own cell edits), then one
// frame of the game's world rules per native frame, all applied as one ordered
// passive edit. Media come from the publication this world produced.
MacClosedWorld evolve_germs(Session& s, MacClosedWorld world, std::span<const GermEdit> queued, std::uint64_t frames,std::span<const double> due={}) {
    // MA_COLONY_STAGE_LOG=1: every tenth frame, this stage's parts (stderr).
    const bool part_log = stage_logging_enabled() && (s.status.completed_frames + 1) % 10 == 0;
    std::string parts_line; auto part_mark = std::chrono::steady_clock::now();
    const auto part = [&](const char* name) {
        if (!part_log) return;
        const auto now = std::chrono::steady_clock::now(); char item[64];
        std::snprintf(item, sizeof item, " %s %.2f", name, std::chrono::duration<double, std::milli>(now - part_mark).count());
        parts_line += item; part_mark = now;
    };
    // Profile 12 carries each germ with the gas or the liquid of its cell
    // (passive_quantities.hpp) and the world rules below run for each carrier
    // on its own, so the germs of a pool's water never diffuse into the air
    // over it. A germ whose carrier its cell no longer holds (the liquid
    // boiled away, the gas left), or a plain one (a moving parcel's), first
    // goes to a phase the cell holds.
    const bool carried = world.carries_passives();
    const auto& cat = *s.catalogue;
    // Find germ cells per block and book them serially in cell order. On
    // the opening scan also check the carriers of every kind of passive.
    const auto germs_of = [&](bool check_carriers, const auto& book) {
        const auto& state = world.state();
        constexpr std::size_t block_size = 4096;
        const auto blocks = (state.cells.size() + block_size - 1) / block_size;
        std::vector<std::vector<std::size_t>> found(blocks);
        std::vector<std::uint8_t> stale(check_carriers ? blocks : 0);
        const auto options = mac_kernel_default_options();
        const auto threads = static_cast<unsigned>(std::min<std::size_t>(options.threads, std::max<std::size_t>(1, blocks / options.minimum_blocks_per_thread)));
        if (blocks > 0) mac_kernel::pool_for(threads).run(blocks, [&](std::size_t block) {
            for (std::size_t i = block * block_size; i < std::min(state.cells.size(), (block + 1) * block_size); ++i) {
                if (state.grid.walls[i]) continue;
                const auto& passives = state.cells[i].passive_quantities;
                if (passives.empty()) continue;
                for (const auto& q : passives)
                    if (biology::disease_identity(plain_passive_identity(q.identity))) { found[block].push_back(i); break; }
                if (!check_carriers || stale[block]) continue;
                bool gas_needed = false, liquid_needed = false;
                for (const auto& q : passives) {
                    if ((q.identity & passive_carrier_mask) == 0) stale[block] = 1;
                    (q.identity & passive_liquid_carrier ? liquid_needed : gas_needed) = true;
                }
                const std::vector<double>& masses = state.cells[i].mixture.masses;
                for (std::size_t k = 0; k < masses.size() && (gas_needed || liquid_needed); ++k)
                    if (masses[k] > 0) (cat.materials[k].game.gas ? gas_needed : liquid_needed) = false;
                if (gas_needed || liquid_needed) stale[block] = 1;
            }
        });
        // Relabelling can merge carriers within a cell. It preserves the
        // cells and plain identities found above. Read their final lists.
        if (std::find(stale.begin(), stale.end(), 1) != stale.end()) world = MacGameKernelAccess::carried_passives(std::move(world));
        const auto& current = world.state();
        for (const auto& list : found) for (const auto i : list) book(i, current.cells[i].passive_quantities);
    };
    // The germ cultures as flat (cell, identity) entries, and what the world
    // holds per identity (disease identities are 1..256).
    // With carriers, `cells` are the gas-carried cultures and `wet` the
    // liquid-carried ones, both by plain identity (a cell's passives are
    // sorted with its gas-carried identities first).
    biology::Field cells, wet; cells.reserve(s.germ_cells + s.germ_cells / 2 + 64);
    std::array<long double, 257> before{};
    germs_of(carried, [&](std::size_t i, const PassiveQuantities& passives) {
        for (const auto& q : passives) {
            const auto identity = plain_passive_identity(q.identity);
            if (!biology::disease_identity(identity)) continue;
            require(!carried || (q.identity & passive_carrier_mask) != 0, "A carried world holds a plain germ");
            (q.identity & passive_liquid_carrier ? wet : cells).push_back({i, identity, q.quantity}); before[identity] += q.quantity;
        }
    });
    part("scan");
    const auto& st = world.state();
    const auto previous = s.accounts;
    const auto held_in = [&](std::size_t i, std::uint64_t identity) { return biology::quantity_in(cells, i, identity) + biology::quantity_in(wet, i, identity); };
    // The edits of the gas-carried cultures (of every culture without
    // carriers) and of the liquid-carried ones, each in the order to apply.
    std::vector<biology::Edit> edits, wet_edits;
    for (const auto& g : queued) {
        const auto i = rect_index(s.config, g.public_cell);
        if (st.grid.walls[i] || !biology::disease_identity(g.germ)) continue;
        const double held = held_in(i, g.germ);
        const bool has_mass = st.cells[i].mixture.mass() > 0;
        if (!carried) {
            const biology::Edit e{i, g.germ, g.change};
            if (!biology::apply(cells, e, has_mass)) continue;
            edits.push_back(e);
        } else {
            // A queued edit names the germ, not its carrier. As the solver
            // does for a plain edit, the change is shared among the cell's
            // cultures of the germ in proportion to what each holds, and a
            // new culture goes to the phase holding most of the cell's mass.
            const double dry = biology::quantity_in(cells, i, g.germ), in_liquid = biology::quantity_in(wet, i, g.germ);
            if (!has_mass || g.change == 0 || (!(held > 0) && !(g.change > 0))) continue;
            double gas = 0, liquid = 0;
            if (!(held > 0)) for (std::size_t k = 0; k < st.cells[i].mixture.masses.size(); ++k)
                (cat.materials[k].game.gas ? gas : liquid) += st.cells[i].mixture.masses[k];
            const bool leaves = !(held + g.change > 0);
            const std::array<double, 2> share{
                !(held > 0) ? (liquid >= gas && liquid > 0 ? 0. : g.change) : leaves ? -dry : in_liquid > 0 ? g.change * (dry / held) : g.change,
                !(held > 0) ? (liquid >= gas && liquid > 0 ? g.change : 0.) : leaves ? -in_liquid : dry > 0 ? g.change * (in_liquid / held) : g.change};
            if (share[0] != 0 && (dry > 0 || !(held > 0))) { const biology::Edit e{i, g.germ, share[0]}; if (biology::apply(cells, e, true)) edits.push_back(e); }
            if (share[1] != 0 && (in_liquid > 0 || !(held > 0))) { const biology::Edit e{i, g.germ, share[1]}; if (biology::apply(wet, e, true)) wet_edits.push_back(e); }
        }
        const double change = held_in(i, g.germ) > 0 ? g.change : -held;
        auto& a = s.accounts[g.germ]; if (change > 0) a.edited_in += change; else a.edited_out -= change;
    }
    std::shared_ptr<const Published> p; { std::lock_guard lock(publication); p = latest; }
    if (frames > 0 && !disease_table.empty() && p && p->views.size() == st.cells.size()) {
        std::shared_ptr<const std::vector<float>> field; { std::lock_guard lock(inputs); field = radiation_field; }
        const auto& radiation = *field;
        // A cell's medium is read once per call, when the first frame needs it
        // (cell_presentation gives cell_reading's temperature and liquid volume
        // without the entropy and specific energies, which are not used here).
        // phase 0: the whole cell as the game shows it (no carriers); 1: the cell's gas, as the gas-carried germs
        // meet it; 2: its liquid, for the liquid-carried ones. A cell without the phase is closed to that carrier.
        const auto medium_of = [&](unsigned phase) -> biology::Evolution::Fill { return [&, phase](std::size_t i, biology::Fluid& m, std::vector<biology::Part>& parts) {
            thread_local experimental::ReferenceEquilibriumState reading; // filled on several threads
            if (st.grid.walls[i]) return;
            const auto& mixture = st.cells[i].mixture; const auto& v = p->views[i];
            // One pass over the species: the cell's mass (the sum of its positive entries in species order, which is
            // mixture.mass()), its constituents, and with activity tiers or carriers its heaviest gas and liquid.
            const std::vector<double>& masses = mixture.masses;
            const bool pick = !due.empty();
            double total = 0, gas = 0, liquid = 0, best_gas = 0, best_liquid = 0; std::size_t gas_k = 0, liquid_k = 0;
            for (std::size_t k = 0; k < masses.size(); ++k) {
                const double mass = masses[k];
                if (!(mass > 0)) continue;
                total += mass;
                const auto& game = cat.materials[k].game;
                if (phase == 0 || game.gas == (phase == 1)) parts.push_back({game.native_index, mass});
                if (!pick && phase == 0) continue;
                if (game.gas) { gas += mass; if (mass > best_gas) { best_gas = mass; gas_k = k; } }
                else { liquid += mass; if (mass > best_liquid) { best_liquid = mass; liquid_k = k; } }
            }
            if (phase != 0) {
                const double held = phase == 1 ? gas : liquid;
                if (!(held > 0)) return;
                m.open = true; m.mass_kg = held; m.temperature_k = v.temperature_k; m.state = static_cast<std::uint8_t>(phase);
                m.element = cat.materials[phase == 1 ? gas_k : liquid_k].game.native_index;
                if (i < radiation.size() && radiation[i] > 0) m.radiation = radiation[i];
                if (pick) { world.cell_presentation(i, reading); m.temperature_k = static_cast<float>(std::clamp(reading.temperature_k, 1., 9999.)); }
                return;
            }
            m.open = true; m.mass_kg = total; m.temperature_k = v.temperature_k; m.element = v.element_index;
            if (i < radiation.size() && radiation[i] > 0) m.radiation = radiation[i];
            if (pick && m.mass_kg > 0) {
                world.cell_presentation(i, reading);m.temperature_k=static_cast<float>(std::clamp(reading.temperature_k,1.,9999.));
                m.element=cat.materials[shows_liquid(reading.liquid_volume_m3,st.grid.volume_m3(),gas)?liquid_k:gas_k].game.native_index;
            }
            if (m.mass_kg > 0 && cat.has_native(m.element)) m.state = cat.materials[cat.species_of_native(m.element)].game.gas ? 1 : 2;
        }; };
        // The media are filled on the pool (each is read-only work on the world and the same
        // on any thread); the frames below then find them all.
        const biology::Evolution::Runner runner = [](std::size_t blocks, const std::function<void(std::size_t)>& job) {
            const auto options = mac_kernel_default_options();
            const auto threads = static_cast<unsigned>(std::min<std::size_t>(options.threads, std::max<std::size_t>(1, blocks / options.minimum_blocks_per_thread)));
            mac_kernel::pool_for(threads).run(blocks, job);
        };
        s.evolution.begin(disease_table, st.grid.width, st.grid.height, medium_of(carried ? 1 : 0), runner);
        if (carried) s.wet_evolution.begin(disease_table, st.grid.width, st.grid.height, medium_of(2), runner);
        if(due.empty()) {
            s.evolution.prefill(cells);
            if (carried) s.wet_evolution.prefill(wet);
            for (std::uint64_t f = 0; f < frames; ++f) {
                s.evolution.frame(cells, s.clocks, s.accounts, edits);
                if (carried) s.wet_evolution.frame(wet, s.wet_clocks, s.accounts, wet_edits);
            }
            s.biology_frames += frames;
        } else {
            if(s.biology_pending_s.empty())s.biology_pending_s.assign(st.cells.size(),0);
            // The per-cell frame counts and the active mask live in the evolution's scratch (reused between calls).
            auto& ticks=s.evolution.tick_counts;ticks.resize(st.cells.size());
            auto& active=s.evolution.active_mask;active.resize(st.cells.size());
            // Each clock accumulates and subtracts whole frames independently.
            // Only the largest count matters to the serial culture updates.
            constexpr double whole_frame=static_cast<double>(biology::frame_seconds);
            constexpr std::size_t block=8192;
            const auto blocks=(due.size()+block-1)/block;
            std::vector<unsigned> maxima(blocks);
            auto& pool=mac_kernel::pool_for(mac_kernel_default_options().threads);
            pool.run(blocks,[&](std::size_t b) {
                unsigned most=0;
                for(std::size_t i=b*block,end=std::min(due.size(),i+block);i<end;++i) {
                    auto& pending=s.biology_pending_s[i];
                    pending+=due[i];
                    unsigned count=0;
                    while(pending>=whole_frame) {
                        require(count<8,"Activity biology interval exceeds one remote event");
                        pending-=whole_frame;++count;
                    }
                    ticks[i]=static_cast<std::uint8_t>(count);
                    active[i]=count!=0;
                    most=std::max(most,count);
                }
                maxima[b]=most;
            });
            const auto maximum=maxima.empty() ? 0U : *std::max_element(maxima.begin(),maxima.end());
            part("ticks");
            for(unsigned f=0;f<maximum;++f) {
                if(f!=0)std::transform(ticks.begin(),ticks.end(),active.begin(),
                    [f](std::uint8_t count) { return count>f; });
                if(f==0) {
                    // The first frame has the widest mask: every medium the frames ask for is read now, on the pool.
                    s.evolution.prefill(cells,active);
                    if (carried) s.wet_evolution.prefill(wet,active);
                    part("prefill");
                }
                s.evolution.frame(cells,s.clocks,s.accounts,edits,active);
                if (carried) s.wet_evolution.frame(wet,s.wet_clocks,s.accounts,wet_edits,active);
            }
            part("frames");
            // Public/saved elapsed frames count native frames, not an unrelated
            // region's largest remote batch. Per-cell evolution above is unchanged.
            s.biology_frames+=frames;
        }
    }
    if (!edits.empty() || !wet_edits.empty()) {
        // With carriers each edit names its culture's own entry (the two
        // carriers of a germ in a cell never share one).
        std::vector<MacPassiveEdit> passive; passive.reserve(edits.size() + wet_edits.size());
        for (const auto& e : edits) passive.push_back({e.cell, carried ? e.identity | passive_gas_carrier : e.identity, e.change});
        for (const auto& e : wet_edits) passive.push_back({e.cell, e.identity | passive_liquid_carrier, e.change});
        world = std::move(world).with_passive_edits(passive);
    }
    part("edits");
    // Audit: per identity, the world holds what it held plus the stage's
    // booked edits, births, deaths and culled germs (diffusion only moves).
    std::array<long double, 257> after{}; std::uint64_t germ_cells = 0;
    germs_of(false, [&](std::size_t, const PassiveQuantities& passives) {
        for (const auto& q : passives)
            if (const auto identity = plain_passive_identity(q.identity); biology::disease_identity(identity)) after[identity] += q.quantity;
        ++germ_cells;
    });
    std::map<std::uint64_t, double> held;
    for (const auto& [identity, a] : s.accounts) {
        require(identity < before.size(), "A germ account names an unknown identity");
        const auto old = previous.find(identity);
        const biology::Account o = old == previous.end() ? biology::Account{} : old->second;
        const long double expected = before[identity] + (a.edited_in - o.edited_in) - (a.edited_out - o.edited_out) +
            (a.born - o.born) - (a.died - o.died) - (a.culled - o.culled);
        const long double actual = after[identity];
        const long double scale = std::max({1.0L, std::abs(actual), std::abs(before[identity])});
        s.biology_error = std::max(s.biology_error, static_cast<double>(std::abs(actual - expected) / scale));
        held[identity] = static_cast<double>(actual);
    }
    s.germs_held = std::move(held); s.germ_cells = germ_cells;
    part("audit");
    if (part_log) {
        std::size_t occupied = 0;
        for (const auto* field : {&cells, &wet})
            for (std::size_t e = 0; e < field->size(); ++e) if (e == 0 || (*field)[e].cell != (*field)[e - 1].cell) ++occupied;
        std::fprintf(stderr, "[Mixed Atmospheres] germ evolution frame %llu: germ cells %zu edits %zu cultures %zu;%s\n",
        static_cast<unsigned long long>(s.status.completed_frames + 1), occupied, edits.size() + wet_edits.size(), s.clocks.size() + s.wet_clocks.size(), parts_line.c_str()); std::fflush(stderr); }
    return world;
}
// Resolve the restored callback-owned requests, under inputs: bind each to
// its actor's callback in this session, or release it as an older save did
// (an injection keeps its mass unanswered; an extraction is withdrawn).
void resolve_rebinds(std::span<const MAOniColonyCallbackRebind> values) {
    require(values.size()==awaiting_rebind.size(),"Callback rebinds must name every restored request");
    std::vector<bool> withdrawn(pending_transfers.size());
    for (std::size_t o=0;o<values.size();++o) {
        const auto index=awaiting_rebind[o]; require(index<pending_transfers.size(),"Restored request left the queue");
        auto& t=pending_transfers[index]; const auto& v=values[o];
        // Receipts answer every callback but -1 (no callback) and actor handles. ONI's handles
        // carry a version in the top byte, so a slot reused 128 times is a negative integer.
        require(v.bind<=1 && (v.bind==0 || v.callback!=-1),"Invalid callback rebind");
        if (v.bind) { t.callback=v.callback; continue; }
        ++released_rebinds;
        if ((t.kind&~MA_ONI_COLONY_CONSUMER)==MA_ONI_COLONY_INJECT) { t.callback=-1; t.kind&=~MA_ONI_COLONY_CONSUMER; }
        else withdrawn[index]=true;
    }
    awaiting_rebind.clear();
    if (std::find(withdrawn.begin(),withdrawn.end(),true)==withdrawn.end()) return;
    // Withdraw in place; durable job indices move with their transfers.
    std::vector<MAOniColonyTransfer> kept; kept.reserve(pending_transfers.size());
    std::map<std::size_t,std::uint64_t> tokens;
    for (std::size_t i=0;i<pending_transfers.size();++i) {
        if (withdrawn[i]) { require(!pending_job_tokens.contains(i),"A durable pipe job cannot be a callback-owned request"); continue; }
        if (const auto job=pending_job_tokens.find(i); job!=pending_job_tokens.end()) tokens.emplace(kept.size(),job->second);
        kept.push_back(pending_transfers[i]);
    }
    for(auto& packet:pending_activity) {
        const auto end=withdrawn.begin()+static_cast<std::ptrdiff_t>(packet.cuts.transfers);
        packet.cuts.transfers-=static_cast<std::size_t>(std::count(withdrawn.begin(),end,true));
    }
    pending_transfers=std::move(kept); pending_job_tokens=std::move(tokens);
}
void release_unbound_rebinds() {
    if (awaiting_rebind.empty()) return;
    const std::vector<MAOniColonyCallbackRebind> none(awaiting_rebind.size(),MAOniColonyCallbackRebind{-1,0});
    resolve_rebinds(none);
}
// MA_COLONY_INPUT_JOURNAL_DIR=<existing directory> (diagnostic, private
// output): every committed input batch in commit order, one text file per
// session, so two branches from one save can be compared input by input.
// Floating values are exact hexadecimal. Callback values are session-local
// handles and are written in their own column. Physics is unaffected.
const char* journal_directory() noexcept {
    const char* const directory=std::getenv("MA_COLONY_INPUT_JOURNAL_DIR");
    return directory&&*directory?directory:nullptr;
}
// The game's disease table, which a replay must install before restoring.
void journal_diseases(std::span<const MAOniColonyDisease> diseases,std::span<const MAOniColonyDiseaseGrowth> growth,std::uint32_t elements) noexcept {
    const auto* directory=journal_directory(); if(!directory)return;
    static int written=0;
    const auto path=std::string(directory)+"/diseases-"+std::to_string(++written)+".bin";
    if(auto* file=std::fopen(path.c_str(),"wbx")) {
        const std::uint32_t counts[3]{static_cast<std::uint32_t>(diseases.size()),static_cast<std::uint32_t>(growth.size()),elements};
        std::fwrite(counts,sizeof(counts),1,file);
        if(!diseases.empty())std::fwrite(diseases.data(),sizeof(MAOniColonyDisease),diseases.size(),file);
        if(!growth.empty())std::fwrite(growth.data(),sizeof(MAOniColonyDiseaseGrowth),growth.size(),file);
        std::fclose(file);
    }
}
// The active session's input journal, opened at its first entry; null
// without MA_COLONY_INPUT_JOURNAL_DIR. Under lifecycle.
std::FILE* session_journal(const Session& s) noexcept {
    const auto* directory=journal_directory();
    if(!directory)return nullptr;
    auto*& file=input_journal_file; auto& file_session=input_journal_session;
    if(file_session!=s.status.session) {
        close_input_journal();
        const auto path=std::string(directory)+"/inputs-"+std::to_string(s.status.session)+".txt";
        file=std::fopen(path.c_str(),"wx"); file_session=s.status.session;
        if(file)std::fprintf(file,"session %llu restored_frames %llu\nenergy %u\n",static_cast<unsigned long long>(s.status.session),
            static_cast<unsigned long long>(s.status.completed_frames),static_cast<unsigned>(s.source_energy));
    }
    return file;
}
void journal_inputs(const Session& s,std::uint64_t ticket,double seconds,std::uint64_t frames,bool flush_only,const std::vector<MAOniColonyTransfer>& transfers,
    const std::vector<MAOniColonyHeat>& heat,const std::vector<MAOniColonyTerrain>& terrain,const std::vector<Freeze>& freezes,
    const std::vector<GermEdit>& germs,const std::map<std::size_t,std::uint64_t>& jobs,const ActivityTask* activity) noexcept {
    auto* file=session_journal(s);
    if(!file)return;
    std::fprintf(file,"frame %llu flush %d seconds %a ticket %llu transfers %zu heat %zu terrain %zu freezes %zu germs %zu jobs %zu frames %llu\n",
        static_cast<unsigned long long>(s.status.completed_frames+(flush_only?0:1)),flush_only?1:0,seconds,static_cast<unsigned long long>(ticket),
        transfers.size(),heat.size(),terrain.size(),freezes.size(),germs.size(),jobs.size(),static_cast<unsigned long long>(frames));
    for(std::size_t i=0;i<transfers.size();++i) {
        const auto& t=transfers[i]; const auto job=jobs.find(i);
        std::fprintf(file,"T %u %u %u %u %u %a %a %a job %llu cb %d\n",t.public_cell,t.native_index,t.kind,t.radius,t.disease,t.mass_kg,t.temperature_k,
            t.disease_count,static_cast<unsigned long long>(job==jobs.end()?0:job->second),t.callback);
        if(job==jobs.end())continue;
        // A durable job's passives or moving payload belong to its input.
        if(const auto held=pipe_jobs.find(job->second);held!=pipe_jobs.end()) {
            for(const auto& p:held->second.passives)std::fprintf(file,"P %llu %a\n",static_cast<unsigned long long>(p.identity),p.quantity);
            if(held->second.moving_wire) {
                std::fprintf(file,"W ");
                for(const auto byte:*held->second.moving_wire)std::fprintf(file,"%02x",byte);
                std::fprintf(file,"\n");
            }
        }
    }
    for(const auto& h:heat) {
        if(activity)std::fprintf(file,"H %u %a %a %u\n",h.public_cell,h.joules,h.maximum_temperature_k,h.reserved);
        else std::fprintf(file,"H %u %a %a\n",h.public_cell,h.joules,h.maximum_temperature_k);
    }
    for(const auto& t:terrain)std::fprintf(file,"R %u %u\n",t.public_cell,t.kind);
    for(const auto& f:freezes)std::fprintf(file,"F %u %u %a\n",f.public_cell,f.native_index,f.mass_kg);
    for(const auto& g:germs)std::fprintf(file,"G %u %u %a\n",g.public_cell,g.germ,g.change);
    if(activity) {
        std::fprintf(file,"A %llu %d\n",static_cast<unsigned long long>(activity->packet.sequence),activity->mode?(*activity->mode?1:0):-1);
        for(const auto cell:activity->packet.actors)std::fprintf(file,"C %u\n",cell);
        for(const auto cell:activity->packet.touched)std::fprintf(file,"D %u\n",cell);
    }
    std::fflush(file);
}
void run_frame(std::uint64_t ticket,double seconds,std::uint64_t frames,const char* refusal,std::uint64_t thread,
    bool flush_only,std::shared_ptr<ActivityTask> activity) noexcept {
    std::lock_guard lock(lifecycle);
    if (!session || session->status.state != 1) return;
    auto& s = *session;
    const char* doing = "frame input"; // named in a fault
    // MA_COLONY_STAGE_LOG=1: every tenth frame, each stage's wall time (stderr).
    const bool stage_log = stage_logging_enabled();
    std::vector<std::pair<const char*, double>> steps; auto step_mark = std::chrono::steady_clock::now();
    // With the stage log, each stage's cell chunk copies (first writes).
    std::vector<std::uint64_t> step_copies; auto copies_mark = MacChunkStore<MacMaterialCell>::copied_chunks().load(std::memory_order_relaxed);
    const auto step = [&](const char* next) {
        if (stage_log) {
            const auto now = std::chrono::steady_clock::now();
            steps.emplace_back(doing, std::chrono::duration<double, std::milli>(now - step_mark).count()); step_mark = now;
            const auto copies = MacChunkStore<MacMaterialCell>::copied_chunks().load(std::memory_order_relaxed);
            step_copies.push_back(copies - copies_mark); copies_mark = copies;
        }
        doing = next;
    };
    try {
        const ArithmeticScope arithmetic;
        const auto started = std::chrono::steady_clock::now();
        if (refusal) throw std::runtime_error(refusal);
        if (!flush_only && (!ticket || ticket <= s.status.native_ticket || !std::isfinite(seconds) || seconds <= 0 || seconds > 10))
            throw std::runtime_error("Native frame ticket or timestep is invalid");
        require(!flush_only || (!ticket && !frames && seconds==0),"An input flush cannot advance simulation time");
        const auto completed_frame=s.status.completed_frames+(flush_only?0:1);
        std::vector<MAOniColonyTransfer> transfers; std::vector<MAOniColonyHeat> heat; std::vector<MAOniColonyTerrain> terrain;
        std::vector<Freeze> freezes; std::vector<GermEdit> germ_edits;
        std::map<std::size_t,std::uint64_t> job_tokens;
        std::map<std::size_t,PassiveQuantities> job_passives;
        std::map<std::size_t,std::shared_ptr<const std::vector<std::uint8_t>>> moving_jobs;
        std::map<std::uint64_t,std::uint64_t> committed_jobs;
        { std::lock_guard q(inputs);
          if(!flush_only || !activity_owner.load(std::memory_order_acquire))release_unbound_rebinds();
          if(activity) {
              transfers=std::move(activity->batch.transfers);heat=std::move(activity->batch.heat);
              terrain=std::move(activity->batch.terrain);freezes=std::move(activity->batch.freezes);
              germ_edits=std::move(activity->batch.germs);job_tokens=std::move(activity->batch.jobs);
          } else if(flush_only && activity_owner.load(std::memory_order_acquire)) {
              const auto cuts=activity_flush_cuts();
              auto batch=take_activity_inputs(cuts,false);
              transfers=std::move(batch.transfers);heat=std::move(batch.heat);terrain=std::move(batch.terrain);
              freezes=std::move(batch.freezes);germ_edits=std::move(batch.germs);job_tokens=std::move(batch.jobs);
              activity=std::make_shared<ActivityTask>();
              if(lifecycle_activity && pending_activity.empty()){activity->packet=std::move(*lifecycle_activity);lifecycle_activity.reset();}
              else for(std::size_t i=0;i<s.world->game_activity().size();++i)if(s.world->game_activity()[i].actors)
                  activity->packet.actors.push_back(static_cast<std::uint32_t>((s.config.offset_x+i%s.config.width)+(s.config.offset_y+i/s.config.width)*s.config.grid_width));
              activity->mode=pending_activity_mode;pending_activity_mode.reset();
          } else {
              transfers.swap(pending_transfers);heat.swap(pending_heat);paused_heat_retries=0;terrain.swap(pending_terrain);freezes.swap(pending_freezes);
              germ_edits.swap(pending_germs);job_tokens.swap(pending_job_tokens);
          }
          if(!flush_only) { s.native_arena=std::move(pending_native_arena);s.native_arena_owner_frames=frames;pending_native_arena_captures=0; }
          for (const auto& [index,token] : job_tokens) {
              const auto& job=pipe_jobs.at(token);
              if(job.moving_wire)moving_jobs.emplace(index,job.moving_wire);
              else job_passives.emplace(index,job.passives);
          } }
        // Face forces driven in this frame (docs/face-forces.md), in handle
        // order. A change is journaled ahead of its frame for replays.
        const auto frame_forces=flush_only?std::vector<FaceForceEntry>{}:face_force_entries();
        std::vector<double> frame_force_work; // by frame_forces index, once the flow has run
        if(!flush_only && frame_forces!=s.journaled_face_forces) {
            if(auto* file=session_journal(s)) {
                std::fprintf(file,"forces %zu",frame_forces.size());
                for(const auto& f:frame_forces)std::fprintf(file," %u %u %d %d %a %a",f.handle,f.public_cell,f.dx,f.dy,f.stall_pa,f.free_speed);
                std::fputc('\n',file);
            }
            s.journaled_face_forces=frame_forces;
        }
        journal_inputs(s,ticket,seconds,frames,flush_only,transfers,heat,terrain,freezes,germ_edits,job_tokens,activity.get());
        // The frame's first in-place edit detaches the state the published
        // world shares; an identical copy prepared while the owner was idle
        // saves that copy on the frame's critical path.
        // Without one (the next frame was already waiting, as when the owner
        // sets the pace), the same copy is made here: the state, and on the
        // pool the cell chunks the last frame's heat edits wrote, which this
        // frame's heat edits would otherwise copy one by one as they write.
        auto world = [&] {
            std::optional<MacClosedWorld> prepared; prepared.swap(s.prepared);
            const bool current = prepared && s.prepared_source == s.world; s.prepared_source.reset();
            if (current) { prepared_world_uses.fetch_add(1, std::memory_order_relaxed); return std::move(*prepared); }
            MacClosedWorld copy = *s.world;
            if (!flush_only) try { (void)MacGameKernelAccess::detach_heat_state(copy, s.heat_chunks); } catch (...) {}
            return copy;
        }();
        if(activity && activity->mode) {
            if(world.settings().game.activity_tiers!=*activity->mode)s.biology_pending_s.assign(world.state().cells.size(),0);
            world=world.with_game_activity_tiers(*activity->mode);
        }
        const bool adaptive=mac_game_activity_profile(world.settings().game_profile) && world.settings().game.activity_tiers;
        require(!adaptive || flush_only || seconds==static_cast<double>(.2f),"Activity owner requires exactly one 0.2 s native frame");
        std::vector<std::uint8_t> touched(world.state().cells.size());
        struct TouchScope { ~TouchScope(){external_activity_touched=nullptr;} } touch_scope;
        if(activity) {
            external_activity_touched=&touched;
            for(const auto cell:activity->packet.touched)touched[rect_index(s.config,cell)]=1;
            // A driven face is activity: a fan switched on in a paused
            // region wakes it and keeps it stepping every frame. A face with
            // a solid cell on either side is not driven and wakes nothing.
            for(const auto& f:frame_forces) {
                const auto cell=rect_index(s.config,f.public_cell);
                const auto x=cell%s.config.width,y=cell/s.config.width;
                if((f.dx<0 && x==0) || (f.dx>0 && x+1>=s.config.width) || (f.dy<0 && y==0) || (f.dy>0 && y+1>=s.config.height))continue;
                const auto other=cell+static_cast<std::size_t>(static_cast<std::ptrdiff_t>(f.dx)+static_cast<std::ptrdiff_t>(f.dy)*static_cast<std::ptrdiff_t>(s.config.width));
                const auto& walls=world.state().grid.walls;
                if(walls[cell] || walls[other])continue;
                touched[cell]=1;touched[other]=1;
            }
            for(const auto& e:terrain)touched[rect_index(s.config,e.public_cell)]=1;
            for(const auto& e:freezes)touched[rect_index(s.config,e.public_cell)]=1;
            for(const auto& e:germ_edits)touched[rect_index(s.config,e.public_cell)]=1;
        }
        const auto& cat = *s.catalogue; const auto& registry = cat.registry;
        auto& L = s.ledger;
        auto mark = std::chrono::steady_clock::now(); double stage[6]{};
        const auto lap = [&](int k) { const auto now = std::chrono::steady_clock::now(); stage[k] = std::chrono::duration<double, std::milli>(now - mark).count(); mark = now; };
        step("biology");
        if (s.germ_mode == 1 && !adaptive) world = evolve_germs(s, std::move(world), germ_edits, frames);
        // Frozen cells: the liquid native turned solid leaves, then the cell closes.
        step("freezing");
        if (!freezes.empty()) {
            std::vector<MacFluidTransfer> taken; const auto& st = world.state(); std::size_t frozen = 0;
            for (const auto& f : freezes) {
                const auto i = rect_index(s.config, f.public_cell);
                if (st.grid.walls[i] || !cat.has_native(f.native_index)) continue;
                // Native froze the cell's whole projected liquid (binary32 of the
                // owner's mass): all of it leaves, so no rounding residue remains.
                const auto k = cat.species_of_native(f.native_index);
                const auto& held = st.cells[i].mixture;
                const double mass = held.masses[k];
                // Traces beside the liquid would keep only rounding residue of
                // the cell's energy: they leave with it, the liquid last, so the
                // last removal takes exactly what is stored. A real headspace
                // stays and is displaced when the cell closes.
                if (held.mass() - mass <= 1e-6 * held.mass())
                    for (std::size_t q = 0; q < held.masses.size(); ++q)
                        if (q != k && held.masses[q] > 0) taken.push_back({i, q, false, held.masses[q], 0});
                if (mass > 0) taken.push_back({i, k, false, mass, 0});
                terrain.insert(terrain.begin(), MAOniColonyTerrain{f.public_cell, MA_ONI_COLONY_CLOSE}); ++frozen;
            }
            if (frozen) {
                // A freeze is what the native frame ended with: an open of the
                // cell earlier in the frame (a dig of liquid changes nothing)
                // must not undo its close, and a cell's last open or close
                // decides it, so the close is repeated after such an open.
                std::vector<std::uint32_t> cells, again;
                for (std::size_t q = 0; q < frozen; ++q) cells.push_back(terrain[q].public_cell);
                std::sort(cells.begin(), cells.end());
                for (std::size_t q = frozen; q < terrain.size(); ++q)
                    if (terrain[q].kind == MA_ONI_COLONY_OPEN && std::binary_search(cells.begin(), cells.end(), terrain[q].public_cell)) again.push_back(terrain[q].public_cell);
                std::sort(again.begin(), again.end()); again.erase(std::unique(again.begin(), again.end()), again.end());
                for (const auto cell : again) terrain.push_back({cell, MA_ONI_COLONY_CLOSE});
            }
            // Every frozen cell's liquid leaves, however many froze in one
            // native frame: a cell whose liquid stayed would be closed over it
            // and its liquid displaced into the neighbours, beside the ice ONI
            // already holds (extraction used to stop at 4,096 edits).
            for (std::size_t first = 0; first < taken.size(); first += 4096) {
                const std::span<const MacFluidTransfer> batch(taken.data() + first, std::min<std::size_t>(4096, taken.size() - first));
                auto result = external_transfers(std::move(world),batch, MacFluidTransferTopology::occupied_mixture);
                world = std::move(result.world);
                for (const auto& parcel : result.parcels) {
                    L.extracted[parcel.species_index] += parcel.mass_kg; L.energy_out += parcel_energy(parcel); s.status.extracted_kg += parcel.mass_kg;
                }
            }
        }
        step("terrain");
        if (!terrain.empty()) {
            // Debris of a cell that closes (a tile built, a native freeze)
            // arrives before the solid does, as unbatched byproducts did.
            { std::lock_guard q(inputs);
              for (const auto& e : terrain) if (e.kind == MA_ONI_COLONY_CLOSE)
                  byproduct_batches.release_cell(e.public_cell, [&](const MAOniColonyReceipt& r) { queue_byproduct(r, completed_frame); }); }
            const auto before_terrain = world; const Session before_session = s;
            try { world = apply_terrain(s, std::move(world), terrain); }
            catch (const std::exception& refused) {
                // One edit at a time: an edit the reference EOS refuses (a
                // displacement into a cell it cannot evaluate) is tried again,
                // a close then sending its cell's contents to the reservoir
                // (the cell is solid in ONI either way); one still refused
                // waits, unbooked, for the next frame. The others apply.
                world = before_terrain; s = before_session;
                std::vector<MAOniColonyTerrain> waiting;
                for (const auto& e : terrain) {
                    bool applied = false;
                    for (const bool to_reservoir : {false, true}) {
                        if (applied || (!to_reservoir && terrain.size() == 1) || (to_reservoir && e.kind != MA_ONI_COLONY_CLOSE)) continue;
                        const auto world_before = world; const Session session_before = s;
                        try { world = apply_terrain(s, std::move(world), std::span(&e, 1), to_reservoir); applied = true; }
                        catch (const std::exception&) { world = world_before; s = session_before; }
                    }
                    if (!applied) waiting.push_back(e);
                }
                if (!waiting.empty()) {
                    std::lock_guard q(inputs); pending_terrain.insert(pending_terrain.end(), waiting.begin(), waiting.end());
                    log_terrain((std::string("waiting (") + refused.what() + ")").c_str(), waiting);
                }
            }
        }
        step("blocked faces");
        world = close_blocked_faces(s, std::move(world));
        step("germs");
        if (s.germ_mode == 0 && !germ_edits.empty()) {
            // Legacy mode: native code's changes to the projected germ.
            std::vector<MacPassiveEdit> edits;
            for (const auto& g : germ_edits) {
                const auto i = rect_index(s.config, g.public_cell);
                if (world.state().grid.walls[i]) continue;
                edits.push_back({i, g.germ, g.change});
                auto& a = s.accounts[g.germ]; if (g.change > 0) a.edited_in += g.change; else a.edited_out -= g.change;
            }
            world = world.with_passive_edits(edits);
        }
        lap(0); step("heat");
        // Heat edits. A batch the solver refuses is split until the refused
        // edits are found (a cell the reference EOS cannot evaluate, as for a
        // liquid trace below binary64's normal range); the rest apply. A
        // refused edit's heat goes to an open neighbour of its cell; with none
        // it stays queued, unbooked, merged per cell, for the next frame.
        std::vector<MAOniColonyHeat> deferred;
        {
            const auto& st0 = world.state(); const auto W = st0.grid.width;
            const auto cell_count = st0.cells.size();
            std::vector<MacCellHeat> edits; std::vector<std::size_t> source;
            // Which edits name an open cell holding mass: judged on the pool
            // (each reads its cell's whole mass list), then taken in order.
            std::vector<std::uint8_t> open_cell(heat.size());
            {
                constexpr std::size_t block = 256;
                const auto blocks = (heat.size() + block - 1) / block;
                const auto threads = static_cast<unsigned>(std::min<std::size_t>(mac_kernel_default_options().threads, std::max<std::size_t>(1, blocks)));
                mac_kernel::pool_for(threads).run(blocks, [&](std::size_t b) {
                    // A cell outside the rectangle is left to the loop below,
                    // which throws there as before.
                    for (std::size_t k = b * block, end = std::min(heat.size(), k + block); k < end; ++k) try {
                        const auto i = rect_index(s.config, heat[k].public_cell);
                        open_cell[k] = !st0.grid.walls[i] && st0.cells[i].mixture.mass() > 0;
                    } catch (const std::exception&) {}
                });
            }
            for (std::size_t k = 0; k < heat.size(); ++k) {
                const auto i = rect_index(s.config, heat[k].public_cell);
                if (!open_cell[k] || heat[k].joules == 0) continue;
                edits.push_back({i, heat[k].joules, heat[k].maximum_temperature_k > 0 ? heat[k].maximum_temperature_k : 1e5});
                source.push_back(k); L.heat += heat[k].joules;
            }
            std::vector<std::size_t> refused;
            // `known`: an edit at which the range's edits, run from the
            // current state as one batch of 32 or more, fail first (learned
            // from a failed larger batch that began where this range begins,
            // or that ran every edit before it; SIZE_MAX if none is known).
            // Such a batch holding it is not tried: it would fail there and
            // leave the world as it was. The batches that are applied, and
            // their order, are those of trying every one. Returns whether
            // every edit of the range was applied.
            const auto apply = [&](const auto& self, std::size_t from, std::size_t count, std::size_t known) -> bool {
                if (count == 0) return true;
                const auto hook = refused_heat.load(std::memory_order_relaxed);
                const bool control = std::any_of(edits.begin() + static_cast<std::ptrdiff_t>(from), edits.begin() + static_cast<std::ptrdiff_t>(from + count),
                    [&](const MacCellHeat& e) { return e.cell_index == hook; });
                const bool batch = count >= 32;
                std::size_t failed = batch && known >= from && known < from + count ? known : SIZE_MAX;
                if (!control && failed == SIZE_MAX) try {
                    MacGameKernelAccess::heat_failure() = SIZE_MAX;
                    (void)MacGameKernelAccess::detach_heat_state(world);
                    world = std::move(world).with_cell_heat(std::span(edits.data() + from, count));
                    if(activity)for(std::size_t q=from;q<from+count;++q)if(heat[source[q]].reserved==0)touched[edits[q].cell_index]=1;
                    return true;
                }
                catch (const std::exception&) {
                    const auto at = MacGameKernelAccess::heat_failure();
                    if (batch && world.settings().numerical_kernel == MacNumericalKernel::game && at < count) failed = from + at;
                }
                if (count == 1) { refused.push_back(from); return false; }
                const auto half = count / 2;
                const bool whole = self(self, from, half, failed);
                return self(self, from + half, count - half, whole && failed != SIZE_MAX && failed >= from + half ? failed : SIZE_MAX) && whole;
            };
            for (std::size_t first = 0; first < edits.size(); first += 4096) apply(apply, first, std::min<std::size_t>(4096, edits.size() - first), SIZE_MAX);
            if (!flush_only) {
                s.heat_chunks.assign((cell_count >> MacChunkStore<MacMaterialCell>::chunk_shift) + 1, 0);
                for (const auto& e : edits) s.heat_chunks[e.cell_index >> MacChunkStore<MacMaterialCell>::chunk_shift] = 1;
            }
            for (const auto q : refused) {
                const auto i = edits[q].cell_index; bool placed = false;
                for (const auto n : {i % W > 0 ? i - 1 : SIZE_MAX, i % W + 1 < W ? i + 1 : SIZE_MAX, i >= W ? i - W : SIZE_MAX, i + W < cell_count ? i + W : SIZE_MAX}) {
                    if (n == SIZE_MAX || world.state().grid.walls[n] || !(world.state().cells[n].mixture.mass() > 0)) continue;
                    MacCellHeat moved = edits[q]; moved.cell_index = n;
                    try { (void)MacGameKernelAccess::detach_heat_state(world);
                        world = std::move(world).with_cell_heat(std::span(&moved, 1));
                        if(activity && heat[source[q]].reserved==0){touched[i]=1;touched[n]=1;}
                        placed = true; break; } catch (const std::exception&) {}
                }
                if (placed) continue;
                L.heat -= edits[q].joules;
                const auto& h = heat[source[q]];
                auto same = std::find_if(deferred.begin(), deferred.end(), [&](const MAOniColonyHeat& d) { return d.public_cell == h.public_cell; });
                if (same != deferred.end()){same->joules += h.joules;same->reserved=(same->reserved && h.reserved)?1u:0u;}else deferred.push_back(h);
                if (std::getenv("MA_COLONY_LEDGER_LOG")) { std::fprintf(stderr, "[Mixed Atmospheres] heat refused at cell %u (%.6g J), deferred\n", h.public_cell, h.joules); std::fflush(stderr); }
            }
            s.status.committed_heat += edits.size() - deferred.size();
        }
        if (!deferred.empty()) {
            std::lock_guard q(inputs);
            if(flush_only && pending_heat.empty() && deferred.size()==heat.size())
                paused_heat_retries=deferred.size();
            pending_heat.insert(pending_heat.end(), deferred.begin(), deferred.end());
        }
        lap(1); step("reservoir");
        // Compensated source energy: this frame's machine and actor edits push
        // and draw with enthalpy, and their flow work goes back across their
        // rooms once, after the transfers (MacClosedWorld::with_flow_return),
        // however the edits were batched or retried.
        const auto edit_rule = s.source_energy == MacFlowWork::compensated ? MacFlowWork::enthalpy : s.source_energy;
        std::vector<MacFlowReturn> flow_returns;
        const auto collect_return = [&](const MacFluidParcel& parcel) {
            if (s.source_energy == MacFlowWork::compensated && parcel.flow_work_j > 0)
                flow_returns.push_back({parcel.cell_index, parcel.flow_work_j, parcel.injected, parcel.injected ? 0 : parcel.temperature_k});
        };
        // Reservoir release: liquid booked at import (it did not fit its
        // sealed pocket) or from a sealed closing seeps back once there is room
        // near its anchor, at most reservoir_release_kg_per_s, at its own
        // temperature. The anchor's open cells within three take it, the cell
        // with the least liquid first.
        if (!flush_only && !s.reservoir.empty()) {
            const auto& st = world.state(); std::vector<MacFluidTransfer> released; std::vector<std::size_t> from;
            const auto& eos_materials = cat.eos->reference().materials();
            for (std::size_t e = 0; e < s.reservoir.size() && released.size() < 4096; ++e) {
                auto& entry = s.reservoir[e];
                if (!(entry.mass_kg > 0)) continue;
                const auto order = nearby(st, entry.region_cell, 3);
                std::size_t best = SIZE_MAX; double best_volume = 2;
                for (const auto i : order) {
                    if (s.space[i]) continue;
                    double liquid = 0; const auto& m = st.cells[i].mixture;
                    for (std::size_t k = 0; k < m.masses.size(); ++k) if (!cat.materials[k].game.gas && m.masses[k] > 0)
                        liquid += m.masses[k] / eos_materials[k].zero_pressure_density_kg_per_m3;
                    if (liquid < best_volume) { best_volume = liquid; best = i; }
                }
                const bool gas = cat.materials[entry.species].game.gas;
                if (best == SIZE_MAX || (!gas && best_volume > .9)) continue;
                double mass = std::min(entry.mass_kg, reservoir_release_kg_per_s * seconds);
                if (!gas) mass = std::min(mass, (.95 - best_volume) * eos_materials[entry.species].zero_pressure_density_kg_per_m3);
                if (!(mass > 0)) continue;
                released.push_back({best, entry.species, true, mass, entry.temperature_k}); released.back().flow_work = edit_rule; from.push_back(e);
            }
            if (!released.empty()) {
                auto result = external_transfers(std::move(world),released, MacFluidTransferTopology::occupied_mixture);
                world = std::move(result.world);
                for (std::size_t q = 0; q < result.parcels.size(); ++q) {
                    const auto& parcel = result.parcels[q];
                    L.injected[parcel.species_index] += parcel.mass_kg; L.energy_in += parcel_energy(parcel); collect_return(parcel);
                    s.reservoir[from[q]].mass_kg -= parcel.mass_kg; s.status.reservoir_kg -= parcel.mass_kg;
                    s.status.released_kg += parcel.mass_kg;
                }
                std::erase_if(s.reservoir, [](const ReservoirEntry& r) { return !(r.mass_kg > 1e-9); });
            }
        }
        step("transfers");
        // MA_COLONY_STAGE_LOG=1: every tenth frame, the transfer stage's parts.
        const bool transfer_log = stage_log && (s.status.completed_frames + 1) % 10 == 0;
        auto transfer_mark = std::chrono::steady_clock::now(); std::string transfer_parts;
        const auto transfer_part = [&](const char* name) {
            if (!transfer_log) return;
            const auto now = std::chrono::steady_clock::now(); char item[64];
            std::snprintf(item, sizeof item, " %s %.2f", name, std::chrono::duration<double, std::milli>(now - transfer_mark).count());
            transfer_parts += item; transfer_mark = now;
        };
        std::size_t transfer_singles = 0, transfer_failed_batches = 0, transfer_refused = 0, transfer_held = 0, precision_released = 0;
        // Unchanged entries have invariant encoded sizes during this pass.
        // Validate each changed entry and update the total only on admission.
        // This cache is local to the pass, never part of saved owner state.
        std::optional<std::size_t> precision_wire_size;
        // Transfers: plan against the current state, then commit in batches.
        std::vector<MacFluidTransfer> edits; struct Pending { std::size_t first, count; const MAOniColonyTransfer* source; };
        std::vector<Pending> plans;
        // Every plan reads the frame-start state, and edits commit in plan
        // order. Each cell's planned net change per constituent lets a later
        // plan see what earlier ones leave in a cell they share.
        std::unordered_map<std::size_t, std::vector<std::pair<std::size_t, double>>> planned;
        std::vector<std::uint8_t> sky_verdict; // comet exhaust: 0 unknown, 1 open to the sky, 2 sealed
        std::unordered_set<std::size_t> extracting; // cells this frame's plans take from
        const auto plan_edit = [&](const MacFluidTransfer& edit) {
            // A planned edit ends the cell's vacuum: earlier verdicts lapse.
            if (!sky_verdict.empty() && sky_verdict[edit.cell_index]) std::fill(sky_verdict.begin(), sky_verdict.end(), std::uint8_t{0});
            if (!edit.inject) extracting.insert(edit.cell_index);
            auto& net = planned[edit.cell_index];
            auto at = std::find_if(net.begin(), net.end(), [&](const auto& n) { return n.first == edit.species_index; });
            if (at == net.end()) at = net.insert(net.end(), {edit.species_index, 0.});
            at->second += edit.inject ? edit.mass_kg : -edit.mass_kg;
            // Machines and actors push and draw their gas (set_source_energy).
            edits.push_back(edit); edits.back().flow_work = edit_rule;
        };
        // Game activity profiles: comet exhaust whose cell is vacuum joined
        // through vacuum to open sky leaves through the space sink. A cell is
        // vacuum when it holds no mass at the frame's start and no earlier
        // plan of this frame edits it; a blocking (airflow) cell never joins.
        // Each search is bounded and only frames with exhaust run one; its
        // verdict holds for every cell it visited (one vacuum component).
        const bool exhaust_to_sky = mac_game_activity_profile(world.settings().game_profile);
        std::size_t exhaust_sunk = 0; double exhaust_sunk_kg = 0;
        std::vector<std::size_t> sky_search;
        const auto open_sky_vacuum = [&](std::size_t start_cell) {
            const auto& st = world.state(); const auto& walls = st.grid.walls;
            const std::size_t W = s.config.width, H = s.config.height;
            const auto vacuum = [&](std::size_t i) {
                return !walls[i] && !s.blocking[i] && !planned.contains(i) && st.cells[i].mixture.mass() == 0;
            };
            if (s.space[start_cell] || !vacuum(start_cell)) return false;
            if (sky_verdict.empty()) sky_verdict.assign(st.cells.size(), 0);
            if (sky_verdict[start_cell]) return sky_verdict[start_cell] == 1;
            constexpr std::size_t limit = 1u << 16;
            sky_search.assign(1, start_cell); sky_verdict[start_cell] = 3; // 3: queued in this search
            bool open = false;
            for (std::size_t at = 0; at < sky_search.size() && !open && sky_search.size() <= limit; ++at) {
                const auto i = sky_search[at]; const auto x = i % W, y = i / W;
                for (const auto n : {x > 0 ? i - 1 : SIZE_MAX, x + 1 < W ? i + 1 : SIZE_MAX, y > 0 ? i - W : SIZE_MAX, y + 1 < H ? i + W : SIZE_MAX}) {
                    if (n == SIZE_MAX || walls[n] || s.blocking[n]) continue;
                    if (s.space[n]) { open = true; break; }
                    if (sky_verdict[n] == 1) { open = true; break; }
                    if (sky_verdict[n] || !vacuum(n)) continue;
                    sky_verdict[n] = 3; sky_search.push_back(n);
                }
            }
            // An unfinished search keeps its cells unknown and the exhaust.
            const bool finished = open || sky_search.size() <= limit;
            for (const auto i : sky_search) sky_verdict[i] = finished ? (open ? 1 : 2) : 0;
            return finished && open;
        };
        // A pipe receives an extraction at the temperature its exact energy
        // gives. A cell that stays occupied changes its energy only in steps
        // of the energy's ulp, so a take whose thermal energy is within 2^10
        // such steps would reach the pipe more than 2^-11 off the cell's
        // temperature, or with no thermal energy at all (a 3.5e-18 kg liquid
        // trace from a gas cell arrived with 0 J, "Invalid pipe temperature
        // -61.8 K"). Such a take stays in the cell, mass and energy together.
        const auto& extraction_materials = cat.eos->reference().materials();
        const auto resolved = [&](std::size_t cell, std::size_t k, double x) {
            const double u = std::abs(world.state().cells[cell].mixture.energy);
            const double ulp = std::nextafter(u, std::numeric_limits<double>::infinity()) - u;
            return x * extraction_materials[k].cv_j_per_kg_k * world.cell_reading(cell).temperature_k >= 0x1p10 * ulp;
        };
        // One cell's removals, smallest constituent first. A cell that would
        // keep less than the plan's binary32 quantum (rounding-sized traces of
        // any phase) gives those up too: a trace left beside nothing would
        // keep only rounding residue of the cell's energy.
        const auto remove = [&](std::size_t cell, std::vector<std::pair<std::size_t, double>> take, double quantum, bool precise) {
            const auto& m = world.state().cells[cell].mixture;
            const auto shared = planned.find(cell);
            if (shared == planned.end()) {
                double kept = m.mass(); for (const auto& [k, x] : take) kept -= x;
                if (kept < quantum) {
                    for (std::size_t q = 0; q < m.masses.size(); ++q)
                        if (m.masses[q] > 0 && std::none_of(take.begin(), take.end(), [&](const auto& t) { return t.first == q; })) take.push_back({q, m.masses[q]});
                } else if (precise) std::erase_if(take, [&](const auto& t) { return t.second > 0 && !resolved(cell, t.first, t.second); });
                std::stable_sort(take.begin(), take.end(), [&](const auto& a, const auto& b) { return m.masses[a.first] < m.masses[b.first]; });
                for (const auto& [k, x] : take) if (x > 0) plan_edit({cell, k, false, x, 0});
                return;
            }
            // Earlier plans this frame already take from the cell. Judge what
            // they and this one leave together; if that is under the quantum,
            // every constituent left leaves whole with this plan.
            std::vector<double> left(m.masses.begin(), m.masses.end());
            for (const auto& [q, change] : shared->second) left[q] = std::max(0., left[q] + change);
            double kept = 0; for (const double x : left) kept += x;
            for (const auto& [k, x] : take) kept -= std::min(x, left[k]);
            const bool empties = kept < quantum;
            if (empties) {
                for (auto& [k, x] : take) x = std::max(x, left[k]);
                for (std::size_t q = 0; q < left.size(); ++q)
                    if (left[q] > 0 && std::none_of(take.begin(), take.end(), [&](const auto& t) { return t.first == q; })) take.push_back({q, left[q]});
            } else if (precise) std::erase_if(take, [&](const auto& t) { return t.second > 0 && !resolved(cell, t.first, std::min(t.second, left[t.first])); });
            std::stable_sort(take.begin(), take.end(), [&](const auto& a, const auto& b) {
                return empties ? left[a.first] < left[b.first] : m.masses[a.first] < m.masses[b.first]; });
            for (const auto& [k, x] : take) if (x > 0) plan_edit({cell, k, false, x, 0});
        };
        // Each extraction's per-cell source masses. The allocation reads only
        // the cells of its search order, so one grid-sized buffer serves every
        // plan, zeroed at just those cells first (a fresh zeroed grid per
        // plan cost about 20 us on a large map, 55 ms a frame for 2,600 plans).
        std::vector<double> available_buffer;
        const auto sources = [&](const std::vector<std::size_t>& order) -> std::vector<double>& {
            if (available_buffer.size() != world.state().cells.size()) available_buffer.assign(world.state().cells.size(), 0.);
            for (const auto i : order) available_buffer[i] = 0.;
            return available_buffer;
        };
        // Gas batches (docs/colony-owner.md#gas-batches). ONI's machines hand
        // over their gas in lumps, most of them once a second at one cell:
        // 0.888 kg of oxygen from an electrolyser, a kilogram into a
        // wheezewort. Put into or taken from one cell, a lump that is a large
        // part of that cell's gas is a local shock that the whole region's
        // flow then resolves in millisecond intervals (a 4,800-cell base ran
        // 5.5 flow intervals a frame for a few such cells instead of 2). A
        // gas batch above a quarter of its cell's gas is therefore shared by
        // the open cells within two, each in proportion to the gas it holds,
        // provided that changes none of them by more than half; thinner
        // surroundings, a batch whose own cell is open sky, and a take meant
        // to empty its cell, keep the one-cell rule. Shares are counted in moles, as the pressure sees
        // them: an electrolyser's 0.112 kg of hydrogen is twice the amount of
        // its 0.888 kg of oxygen. Liquids are never spread: a lump is a small
        // part of a liquid cell.
        const double space_speed = space_speed_setting.load(std::memory_order_relaxed);
        const bool spread_gas = gas_batch_spreading.load(std::memory_order_relaxed) && (s.config.flags & MA_ONI_COLONY_GAME_ACTIVITY) != 0;
        constexpr double batch_share = .25, spread_share = .5;
        constexpr std::uint32_t spread_radius = 2;
        for (const auto& t : transfers) {
            if(moving_jobs.contains(static_cast<std::size_t>(&t-transfers.data())))continue;
            const auto centre = rect_index(s.config, t.public_cell);
            const auto& st = world.state();
            const auto kind = t.kind & ~(MA_ONI_COLONY_CONSUMER | MA_ONI_COLONY_COMET_EXHAUST);
            const auto gas_moles = [&](std::size_t cell) {
                double moles = 0;
                for (std::size_t q = 0; q < cat.materials.size(); ++q)
                    if (cat.materials[q].game.gas && st.cells[cell].mixture.masses[q] > 0) moles += st.cells[cell].mixture.masses[q] / cat.materials[q].game.molar_mass_kg_per_mol;
                return moles;
            };
            // The order and allocation of a gas take of `requested` kg
            // (`moles` of gas) whose per-cell sources `fill` writes: spread
            // when the rule above allows.
            const auto gas_take = [&](double requested, double moles, auto&& fill) -> std::pair<std::vector<std::size_t>, radial::Plan> {
                auto order = nearby(st, centre, t.radius);
                auto* available = &sources(order);
                fill(*available, order);
                // Anonymous, zero-radius whole-phase deletions belong to the native
                // cell that disappeared. Never pay their excess from another cell.
                const bool empty_cell = kind == MA_ONI_COLONY_EXTRACT_GAS && t.radius == 0 &&
                    t.callback == -1 && !order.empty() && requested >= (*available)[order.front()];
                if (spread_gas && !empty_cell && !order.empty() && !s.space[order.front()] && t.radius <= spread_radius && moles > batch_share * gas_moles(order.front())) {
                    auto wide = t.radius == spread_radius ? order : nearby(st, centre, spread_radius);
                    std::erase_if(wide, [&](std::size_t i) { return s.space[i] != 0; });
                    available = &sources(wide);
                    fill(*available, wide);
                    double total = 0;
                    for (const auto i : wide) total += (*available)[i];
                    if (wide.size() > 1 && requested <= spread_share * total)
                        return {wide, radial::allocate_spread(*available, wide, requested)};
                    available = &sources(order);
                    fill(*available, order);
                }
                return {order, radial::allocate_order(*available, order, requested)};
            };
            const bool precise = job_tokens.contains(static_cast<std::size_t>(&t - transfers.data()));
            if (kind == MA_ONI_COLONY_EXTRACT_GAS || kind == MA_ONI_COLONY_EXTRACT_LIQUID) {
                // A phase's mixture (a pump or an any-gas consumer): the cells'
                // totals of that phase, nearest first, each cell's share split
                // over its constituents by mass.
                const bool gas = kind == MA_ONI_COLONY_EXTRACT_GAS;
                const auto phase_masses = [&](std::vector<double>& out, const std::vector<std::size_t>& cells) {
                    for (const auto i : cells) for (std::size_t k = 0; k < cat.materials.size(); ++k)
                        if (cat.materials[k].game.gas == gas) out[i] += st.cells[i].mixture.masses[k];
                };
                std::vector<std::size_t> order; radial::Plan plan;
                if (gas) {
                    // A mixture leaves in its cell's proportions: its share of the mass is its share of the moles.
                    const double requested = static_cast<double>(static_cast<float>(t.mass_kg));
                    double here = 0;
                    if (!st.grid.walls[centre]) for (std::size_t k = 0; k < cat.materials.size(); ++k) if (cat.materials[k].game.gas) here += st.cells[centre].mixture.masses[k];
                    std::tie(order, plan) = gas_take(requested, here > 0 ? gas_moles(centre) * (requested / here) : std::numeric_limits<double>::infinity(), phase_masses);
                }
                else {
                    order = nearby(st, centre, t.radius);
                    phase_masses(sources(order), order);
                    plan = radial::allocate_order(available_buffer, order, static_cast<double>(static_cast<float>(t.mass_kg)));
                }
                auto& available = available_buffer;
                const double quantum = std::ldexp(1.0, plan.quantum_exponent);
                const auto first = edits.size();
                for (const auto& a : plan.allocations) {
                    const auto& m = st.cells[a.cell].mixture;
                    // A cell the plan empties to within its binary32 quantum
                    // gives up all of its phase together, traces included.
                    const bool whole = available[a.cell] - a.mass < quantum;
                    std::vector<std::pair<std::size_t, double>> take;
                    for (std::size_t k = 0; k < cat.materials.size(); ++k)
                        if (cat.materials[k].game.gas == gas && m.masses[k] > 0) take.push_back({k, whole ? m.masses[k] : a.mass * (m.masses[k] / available[a.cell])});
                    remove(a.cell, std::move(take), quantum, precise);
                }
                plans.push_back({first, edits.size() - first, &t});
                continue;
            }
            if (!cat.has_native(t.native_index)) { plans.push_back({edits.size(), 0, &t}); continue; }
            const auto k = cat.species_of_native(t.native_index);
            if (kind == MA_ONI_COLONY_INJECT) {
                const auto order = nearby(st, centre, 2);
                if (order.empty() && t.callback == -1 && !job_tokens.contains(static_cast<std::size_t>(&t-transfers.data())) &&
                    t.mass_kg > 0 && std::isfinite(t.mass_kg) && t.temperature_k > 0 && std::isfinite(t.temperature_k)) {
                    // Nothing open within two of an addition no one is told
                    // about (a machine's output, a dumped item): it waits in
                    // the reservoir at the cell and seeps back when there is
                    // room, rather than being lost.
                    s.reservoir.push_back({centre, k, t.mass_kg, t.temperature_k}); s.status.reservoir_kg += t.mass_kg;
                    plans.push_back({edits.size(), 0, &t}); continue;
                }
                if (order.empty() || !(t.mass_kg > 0) || !(t.temperature_k > 0)) { plans.push_back({edits.size(), 0, &t}); continue; }
                if ((t.kind & MA_ONI_COLONY_COMET_EXHAUST) && exhaust_to_sky && open_sky_vacuum(order.front())) {
                    // Comet exhaust in vacuum open to the sky leaves through
                    // the space sink at once (user decision 2026-11-04): booked
                    // as injected and space-sunk alike; nothing enters the world.
                    const auto& material = cat.eos->reference().materials()[k];
                    const long double energy = static_cast<long double>(t.mass_kg) *
                        (static_cast<long double>(material.energy_offset_j_per_kg) + static_cast<long double>(material.cv_j_per_kg_k) * t.temperature_k) +
                        mac_energy_long_double(detail::precision_potential(world, order.front(), t.mass_kg));
                    require(std::isfinite(energy), "Comet exhaust energy is not finite");
                    L.injected[k] += t.mass_kg; L.energy_in += energy; s.status.injected_kg += t.mass_kg;
                    L.sunk[k] += t.mass_kg; L.energy_sunk += energy; s.status.space_sink_kg += t.mass_kg;
                    ++exhaust_sunk; exhaust_sunk_kg += t.mass_kg;
                    plans.push_back({edits.size(), 0, &t}); continue;
                }
                if (spread_gas && cat.materials[k].game.gas && order.size() > 1 && !s.space[order.front()] && t.callback == -1 && t.disease == 0 &&
                    !(t.kind & MA_ONI_COLONY_COMET_EXHAUST) && !job_tokens.contains(static_cast<std::size_t>(&t-transfers.data()))) {
                    // A batch no one is told about (a machine's own output),
                    // free of germs: shared by the gas cells within two that
                    // liquid fills less than half of.
                    const auto mostly_liquid = [&](std::size_t cell) {
                        double volume = 0;
                        for (std::size_t q = 0; q < cat.materials.size(); ++q)
                            if (!cat.materials[q].game.gas && st.cells[cell].mixture.masses[q] > 0 && cat.materials[q].game.density_kg_per_m3 > 0)
                                volume += st.cells[cell].mixture.masses[q] / cat.materials[q].game.density_kg_per_m3;
                        return volume > .5 * st.grid.volume_m3();
                    };
                    const double moles = t.mass_kg / cat.materials[k].game.molar_mass_kg_per_mol;
                    if (moles > batch_share * gas_moles(order.front())) {
                        std::vector<std::pair<std::size_t, double>> targets; double total = 0;
                        for (const auto cell : order) {
                            const double held = gas_moles(cell);
                            if (s.space[cell] || !(held > 0) || mostly_liquid(cell)) continue;
                            targets.push_back({cell, held}); total += held;
                        }
                        if (targets.size() > 1 && moles <= spread_share * total) {
                            const auto first = edits.size(); double left = t.mass_kg;
                            for (std::size_t n = 0; n < targets.size() && left > 0; ++n) {
                                const double share = n + 1 == targets.size() ? left : std::min(left, t.mass_kg * (targets[n].second / total));
                                left -= share;
                                if (share > 0) plan_edit({targets[n].first, k, true, share, t.temperature_k});
                            }
                            plans.push_back({first, edits.size() - first, &t});
                            continue;
                        }
                    }
                }
                plans.push_back({edits.size(), 1, &t}); plan_edit({order.front(), k, true, t.mass_kg, t.temperature_k});
                const auto input=job_passives.find(static_cast<std::size_t>(&t-transfers.data()));
                if (input!=job_passives.end()) edits.back().passives=input->second;
                else if (t.disease != 0 && t.disease_count >= 1) edits.back().passives = {{t.disease, t.disease_count}};
            } else {
                const auto species_masses = [&](std::vector<double>& out, const std::vector<std::size_t>& cells) {
                    for (const auto i : cells) out[i] = st.cells[i].mixture.masses[k];
                };
                std::vector<std::size_t> order; radial::Plan plan;
                if (cat.materials[k].game.gas)
                    std::tie(order, plan) = gas_take(static_cast<double>(static_cast<float>(t.mass_kg)),
                        static_cast<double>(static_cast<float>(t.mass_kg)) / cat.materials[k].game.molar_mass_kg_per_mol, species_masses);
                else {
                    order = nearby(st, centre, t.radius);
                    species_masses(sources(order), order);
                    plan = radial::allocate_order(available_buffer, order, static_cast<double>(static_cast<float>(t.mass_kg)));
                }
                auto& available = available_buffer;
                const double quantum = std::ldexp(1.0, plan.quantum_exponent);
                const auto first = edits.size();
                for (const auto& a : plan.allocations) {
                    const auto& m = st.cells[a.cell].mixture;
                    if (available[a.cell] - a.mass >= quantum) {
                        // A cell earlier plans share is judged on what they
                        // leave; a pipe's take, on whether its heat can leave.
                        if (planned.contains(a.cell) || precise) remove(a.cell, {{k, a.mass}}, quantum, precise);
                        else plan_edit({a.cell, k, false, a.mass, 0});
                        continue;
                    }
                    // The constituent leaves whole; what its phase keeps below
                    // the quantum (rounding residue) leaves with it.
                    std::vector<std::pair<std::size_t, double>> take{{k, m.masses[k]}};
                    double rest = 0;
                    for (std::size_t q = 0; q < cat.materials.size(); ++q) if (q != k && cat.materials[q].game.gas == cat.materials[k].game.gas) rest += m.masses[q];
                    if (rest < quantum)
                        for (std::size_t q = 0; q < cat.materials.size(); ++q)
                            if (q != k && cat.materials[q].game.gas == cat.materials[k].game.gas && m.masses[q] > 0) take.push_back({q, m.masses[q]});
                    remove(a.cell, std::move(take), quantum, precise);
                }
                plans.push_back({first, edits.size() - first, &t});
            }
        }
        if (stage_log && exhaust_sunk)
            std::fprintf(stderr, "[Mixed Atmospheres] open-sky exhaust frame %llu: parcels %zu kg %.9g\n",
                static_cast<unsigned long long>(s.status.completed_frames + 1), exhaust_sunk, exhaust_sunk_kg);
        for (const auto& p : plans)
            if (job_tokens.contains(static_cast<std::size_t>(p.source-transfers.data())))
                for (std::size_t e=p.first;e<p.first+p.count;++e) edits[e].observe_passives=true;
        // Cells this frame's plans take everything from (judged on the
        // frame-start state the plans read).
        std::unordered_set<std::size_t> emptied;
        for (const auto cell : extracting) {
            const auto& m = world.state().cells[cell].mixture;
            std::vector<double> left(m.masses.begin(), m.masses.end());
            for (const auto& [q, change] : planned.at(cell)) left[q] += change;
            if (std::all_of(left.begin(), left.end(), [](double x) { return x <= 0; })) emptied.insert(cell);
        }
        std::vector<MacFluidParcel> parcels; parcels.reserve(edits.size());
        transfer_part("plan");
        for (std::size_t first = 0; first < edits.size(); first += 4096) {
            const std::span<const MacFluidTransfer> batch(edits.data() + first, std::min<std::size_t>(4096, edits.size() - first));
            // The batch stops at an injection too small to change its cell
            // (a pipe port's sub-ulp rest, every frame in a piped colony):
            // that one edit is handled below, as when edits ran one by one,
            // and the batch goes on after it. The edits before it are applied
            // exactly as a batch of their own, so the order of every edit and
            // of the handling is that of one-by-one application.
            for (std::size_t at = 0; at < batch.size();) {
                constexpr std::string_view mass_refusal = "Game transfer mass is unrepresentable";
                std::span<const MacFluidTransfer> singly;
                bool refused_injection = false;
                try {
                    auto result = external_transfers(std::move(world),batch.subspan(at), MacFluidTransferTopology::occupied_mixture,true);
                    world = std::move(result.world);
                    parcels.insert(parcels.end(), result.parcels.begin(), result.parcels.end());
                    at += result.parcels.size();
                    if (at < batch.size()) {
                        // A short prefix from with_fluid_transfers_until_refused
                        // identifies exactly this refusal. Retrying the same
                        // injection would throw before changing the world.
                        refused_injection = true;
                        singly = batch.subspan(at, 1); ++at; ++transfer_refused;
                    }
                } catch (const std::exception&) {
                    // Any other failure, one by one from here: an edit too
                    // small to change its cell in binary64 (a few nanograms on
                    // a full liquid cell) is dropped as a zero parcel; any
                    // other failing edit faults, naming its cell.
                    ++transfer_failed_batches; singly = batch.subspan(at); at = batch.size(); transfer_singles += singly.size();
                }
                for (const auto& e : singly) {
                    std::string failure;
                    if (!refused_injection) {
                        try {
                            auto one = external_transfers(std::move(world),std::span(&e, 1), MacFluidTransferTopology::occupied_mixture);
                            world = std::move(one.world); parcels.push_back(one.parcels.front()); continue;
                        } catch (const std::exception& single) { failure = single.what(); }
                    }
                    if (e.inject && world.settings().numerical_kernel == MacNumericalKernel::game &&
                        (refused_injection || failure == mass_refusal)) {
                        // A precise source keeps a sub-ULP remainder when this
                        // cell cannot represent it. Another cell in the same
                        // permitted source neighbourhood may accept it exactly.
                        // Search from the original source, not the first open
                        // cell, so a closed source never widens the radius.
                        const auto index = static_cast<std::size_t>(&e - edits.data());
                        const auto plan = std::find_if(plans.begin(), plans.end(), [&](const Pending& p) {
                            return p.first <= index && index - p.first < p.count;
                        });
                        require(plan != plans.end(), "Injection has no source plan");
                        bool placed = false, all_mass_refusals=true;
                        for (const auto cell : nearby(world.state(), rect_index(s.config, plan->source->public_cell), 2)) {
                            // Not into a cell this frame's plans empty: they
                            // never saw this trace, and would leave it beside
                            // nothing.
                            if (cell == e.cell_index || emptied.contains(cell)) continue;
                            {
                                // The core's own mass admission (an injection
                                // never gives the cell more than its source
                                // gave): a neighbour it would refuse for the
                                // same reason needs no call and no unwinding.
                                const double held = world.state().cells[cell].mixture.masses[e.species_index];
                                double sum = held + e.mass_kg;
                                if (std::isfinite(sum)) {
                                    const double back = sum - held;
                                    if ((held - (sum - back)) + (e.mass_kg - back) < 0) sum = std::nextafter(sum, held);
                                    if (sum == held) continue;
                                }
                            }
                            auto candidate = e; candidate.cell_index = cell;
                            try {
                                auto one = external_transfers(std::move(world),std::span(&candidate, 1), MacFluidTransferTopology::occupied_mixture);
                                world = std::move(one.world); parcels.push_back(one.parcels.front()); placed = true; break;
                            } catch (const std::exception& error) { all_mass_refusals=all_mass_refusals && std::string_view(error.what())==mass_refusal; }
                        }
                        if (placed) continue;
                        const bool durable=job_tokens.contains(static_cast<std::size_t>(plan->source-transfers.data()));
                        if(all_mass_refusals && durable && precise_receipts_enabled && e.passives.empty() && cat.materials[e.species_index].game.gas &&
                            s.precision.size()<detail::maximum_parcel_entries) {
                            // Ownership moves to durable native precision inventory,
                            // not to a fictitious grid write. No germs enter here.
                            const auto& material=cat.eos->reference().materials()[e.species_index];
                            MacFluidParcel held{};held.cell_index=e.cell_index;held.species_index=e.species_index;held.injected=true;
                            held.mass_kg=e.mass_kg;held.temperature_k=e.temperature_k;
                            held.internal_energy_j=e.mass_kg*(material.energy_offset_j_per_kg+material.cv_j_per_kg_k*e.temperature_k);
                            held.potential_energy=detail::precision_potential(world,e.cell_index,e.mass_kg);
                            held.passives_before=held.passives_after=plain_passive_quantities(world.state().cells[e.cell_index].passive_quantities);
                            if(std::isfinite(held.internal_energy_j) && e.temperature_k>=material.minimum_temperature_k &&
                                e.temperature_k<=material.maximum_temperature_k) {
                                const auto anchor=static_cast<std::uint32_t>((s.config.offset_x+e.cell_index%s.config.width)+
                                    (s.config.offset_y+e.cell_index/s.config.width)*s.config.grid_width);
                                detail::PrecisionParcel entry{plan->source->public_cell,anchor,2,cat.materials[e.species_index].game.native_index,e.mass_kg,e.temperature_k,{}};
                                entry.energy_j.add(held.internal_energy_j);entry.energy_j.add(held.potential_energy);
                                if(auto canonical=detail::canonical_precision_sum(entry.energy_j))entry.energy_j=std::move(*canonical);
                                // Bound durable allocation before claiming a receipt.
                                // Coalesce with the entries of the same source, cell
                                // and material, whatever their temperature: an entry's
                                // energy is its own exact sum, and its temperature only
                                // prices a later release (the difference stays in that
                                // sum). No mass is rounded: what a rounded sum leaves
                                // over goes on to the key's next entry, or becomes one.
                                // A source's rests therefore gather in a few entries
                                // that grow until a cell can take them, instead of one
                                // entry a frame (36,000 entries for seven sources after
                                // one cycle of the industrial save, none ever released).
                                struct Change { std::size_t index; detail::PrecisionParcel value; };
                                std::vector<Change> changes; std::optional<detail::PrecisionParcel> added;
                                auto pending=entry; bool whole=true; // pending still carries the admission's energy
                                for(std::size_t q=0;q<s.precision.size() && pending.mass_kg>0;++q) {
                                    const auto& prior=s.precision[q];
                                    if(prior.source!=entry.source || prior.anchor!=entry.anchor || prior.radius!=entry.radius ||
                                        prior.native_index!=entry.native_index)continue;
                                    const double nearest=prior.mass_kg+pending.mass_kg;if(!std::isfinite(nearest))continue;
                                    // Two-sum; a sum that rounded up steps down, so the rest is never negative.
                                    const double back=nearest-prior.mass_kg;
                                    const double error=(prior.mass_kg-(nearest-back))+(pending.mass_kg-back);
                                    const double sum=error<0?std::nextafter(nearest,prior.mass_kg):nearest;
                                    const double rest=error<0?error+(nearest-sum):error;
                                    MacEnergySum check;check.add(prior.mass_kg);check.add(pending.mass_kg);check.add(-sum);check.add(-rest);
                                    if(!(sum>prior.mass_kg) || !(rest>=0) || check.sign()!=0)continue; // never round a coalesced mass
                                    auto next=prior;next.mass_kg=sum;
                                    if(whole) {
                                        auto energy=prior.energy_j;detail::add_precision_sum(energy,pending.energy_j);
                                        auto canonical=detail::canonical_precision_sum(std::move(energy));if(!canonical)continue;
                                        next.energy_j=std::move(*canonical);
                                    }
                                    changes.push_back({q,std::move(next)});
                                    pending.mass_kg=rest;
                                    if(whole){pending.energy_j={};whole=false;}
                                }
                                if(whole || pending.mass_kg>0)added=pending;
                                // The inventory must still encode. Every other entry
                                // already did (each change is checked here or by its
                                // release, and loads are decoded), so only the changed
                                // entries and the total size can refuse.
                                bool fits=true;std::size_t bytes=0;
                                try {
                                    if(!precision_wire_size) {
                                        std::size_t total=12;
                                        for(const auto& old:s.precision)total+=detail::precision_wire_bytes(old);
                                        precision_wire_size=total;
                                    }
                                    bytes=*precision_wire_size;
                                    for(const auto& change:changes)
                                        bytes=bytes-detail::precision_wire_bytes(s.precision[change.index])+
                                            detail::encode_precision_inventory(std::span(&change.value,1)).size()-12;
                                    if(added)bytes+=detail::encode_precision_inventory(std::span(&*added,1)).size()-12;
                                    detail::ParcelWireReader::require(bytes<=detail::maximum_parcel_wire_bytes,"Moving parcel wire is too large");
                                } catch(const std::invalid_argument&) { fits=false; }
                                if(fits) {
                                    precision_wire_size=bytes;
                                    ++transfer_held;
                                    for(auto& change:changes)s.precision[change.index]=std::move(change.value);
                                    if(added)s.precision.push_back(std::move(*added));
                                    s.precision_used=true;parcels.push_back(held);continue;
                                }
                            }
                        }
                    }
                    if (e.mass_kg <= 1e-9 * world.state().cells[e.cell_index].mixture.mass()) {
                        MacFluidParcel zero{}; zero.cell_index = e.cell_index; zero.species_index = e.species_index; zero.injected = e.inject;
                        if (e.observe_passives) zero.passives_before=zero.passives_after=plain_passive_quantities(world.state().cells[e.cell_index].passive_quantities);
                        parcels.push_back(zero); continue;
                    }
                    const auto& m = world.state().cells[e.cell_index].mixture; const auto W = world.state().grid.width;
                    std::string where = " (" + std::string(e.inject ? "injecting " : "extracting ") + std::to_string(e.mass_kg) + " kg " + cat.materials[e.species_index].game.id +
                        " at " + std::to_string(s.config.offset_x + e.cell_index % W) + "," + std::to_string(s.config.offset_y + e.cell_index / W) + " holding";
                    for (std::size_t k = 0; k < m.masses.size(); ++k) if (m.masses[k] > 0) { char b[64]; std::snprintf(b, sizeof b, " %s %.3g", cat.materials[k].game.id.c_str(), m.masses[k]); where += b; }
                    if (const auto* path=std::getenv("MA_COLONY_TRANSFER_DUMP"); path && *path) {
                        bool captured=false;
                        try { const auto image=world.checkpoint(); captured=detail::capture_transfer(path,s.materials,image,seconds,e,s.status.completed_frames+1,s.config.flags); }
                        catch (...) {}
                        std::fprintf(stderr,"[Mixed Atmospheres] failed transfer capture %s at frame %llu: %s\n",
                            captured?"saved":"failed",static_cast<unsigned long long>(s.status.completed_frames+1),path);
                        std::fflush(stderr);
                    }
                    if (refused_injection) failure = mass_refusal;
                    throw std::runtime_error(failure + where + ")");
                }
            }
        }
        transfer_part("commit");
        if (!plans.empty()) {
            std::lock_guard q(inputs);
            const auto receipt = [&](const MAOniColonyTransfer& t, std::uint32_t native_index, long double mass, long double heat_capacity_t,
                                     const PassiveQuantities& germs, const Pending& p, std::optional<std::size_t> only_species) {
                MAOniColonyReceipt r{}; r.sequence = ++receipt_sequence; r.completed_frame = completed_frame;
                r.callback = t.callback; r.kind = t.kind; r.native_index = native_index; r.public_cell = t.public_cell;
                r.mass_kg = static_cast<float>(mass); r.temperature_k = mass > 0 ? static_cast<float>(heat_capacity_t / mass) : 0;
                const auto germ = dominant_germ(germs); r.disease = germ.first; r.disease_count = germ.second;
                receipts.push_back(r);
                const auto job=job_tokens.find(static_cast<std::size_t>(p.source-transfers.data()));
                if (job!=job_tokens.end()) {
                    receipt_jobs.emplace(r.sequence,job->second); committed_jobs[job->second]=r.sequence;
                }
                if (precise_receipts_enabled) {
                    std::size_t count = 0;
                    for (std::size_t e = p.first; e < p.first + p.count; ++e)
                        if (!only_species || parcels[e].species_index == *only_species) ++count;
                    detail::PreciseReceiptWriter wire; wire.header(r.sequence, r.completed_frame, count,job!=job_tokens.end());
                    for (std::size_t e = p.first; e < p.first + p.count; ++e) {
                        const auto& parcel = parcels[e];
                        if (only_species && parcel.species_index != *only_species) continue;
                        const auto cell = static_cast<std::uint32_t>(parcel.cell_index);
                        const auto public_cell = (s.config.offset_x + cell % s.config.width) +
                            (s.config.offset_y + cell / s.config.width) * s.config.grid_width;
                        // The solver returns extracted passives on the parcel;
                        // a successful injection adds its full supplied list.
                        // Its parcel deliberately leaves that list empty.
                        const auto carried=parcel.injected && parcel.mass_kg>0 ?
                            std::span<const PassiveQuantity>(edits[e].passives) : std::span<const PassiveQuantity>(parcel.passives);
                        wire.parcel(parcel, cat.materials[parcel.species_index].game.native_index, public_cell,carried);
                    }
                    precise_receipts.emplace(r.sequence, std::move(wire.bytes));
                }
            };
            for (const auto& p : plans) {
                std::map<std::size_t, std::pair<long double, long double>> by_species; // mass, sum m T
                std::map<std::size_t, PassiveQuantities> germs_of; PassiveQuantities all_germs;
                for (std::size_t e = p.first; e < p.first + p.count; ++e) {
                    const auto& parcel = parcels[e];
                    auto& entry = by_species[parcel.species_index];
                    entry.first += parcel.mass_kg; entry.second += parcel.mass_kg * parcel.temperature_k;
                    if (!parcel.injected && !parcel.passives.empty()) {
                        add_passive_quantities(germs_of[parcel.species_index], parcel.passives, 1); add_passive_quantities(all_germs, parcel.passives, 1);
                    }
                    (parcel.injected ? L.injected : L.extracted)[parcel.species_index] += parcel.mass_kg;
                    (parcel.injected ? L.energy_in : L.energy_out) += parcel_energy(parcel);
                    (parcel.injected ? s.status.injected_kg : s.status.extracted_kg) += parcel.mass_kg;
                }
                ++s.status.committed_transfers;
                if (p.source->callback == -1 && !job_tokens.contains(static_cast<std::size_t>(p.source-transfers.data()))) continue;
                const auto kind = p.source->kind & ~MA_ONI_COLONY_CONSUMER;
                const bool phase = kind == MA_ONI_COLONY_EXTRACT_GAS || kind == MA_ONI_COLONY_EXTRACT_LIQUID;
                if (!phase) {
                    long double mass = 0, heat_capacity_t = 0;
                    for (const auto& [k, entry] : by_species) { mass += entry.first; heat_capacity_t += entry.second; }
                    receipt(*p.source, p.source->native_index, mass, heat_capacity_t, all_germs, p, {});
                } else if (by_species.empty()) receipt(*p.source, geometry.vacuum_index, 0, 0, {}, p, {});
                // A mixture leaves one receipt per constituent.
                else for (const auto& [k, entry] : by_species) receipt(*p.source, cat.materials[k].game.native_index, entry.first, entry.second, germs_of[k], p, k);
            }
        }
        transfer_part("receipts");
        for (const auto& parcel : parcels) collect_return(parcel);
        if (!flow_returns.empty()) {
            // A refused return (none is expected) leaves the work where the
            // edits booked it, as real physics would.
            try { long double applied = 0; world = std::move(world).with_flow_return(flow_returns, &applied); L.heat += applied; }
            catch (const std::exception& refused) {
                if (std::getenv("MA_COLONY_LEDGER_LOG")) { std::fprintf(stderr, "[Mixed Atmospheres] flow work return refused: %s\n", refused.what()); std::fflush(stderr); }
            }
        }
        transfer_part("compensation");
        const auto precision_held = s.precision.size(); detail::precision_retry_counts = {};
        // Retry held precision inventory after external edits have made their
        // recipients available, before flow. This does not create new input.
        // A source's destinations depend only on the walls, which releases
        // never change: search once per source and radius. A refused retry
        // leaves the world and the parcel untouched, so nothing is copied.
        std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::size_t>> precision_destinations;
        std::optional<detail::PrecisionReleaseWireSize> release_wire_size;
        for(auto& held:s.precision) {
            auto [found,fresh]=precision_destinations.try_emplace({held.source,held.radius});
            if(fresh)found->second=nearby(world.state(),rect_index(s.config,held.source),held.radius);
            const auto& destinations=found->second;
            auto released=detail::try_release_precision_parcel(world,held,cat.species_of_native(held.native_index),
                rect_index(s.config,held.anchor),destinations);
            if(!released)continue;
            ++precision_released;
            const auto before_held=held;
            if(!release_wire_size)release_wire_size.emplace(s.precision);
            held.mass_kg=released->mass_kg;held.energy_j=std::move(released->energy_j);
            try {
                release_wire_size->replace(before_held,held);
            } catch(const std::invalid_argument&) { held=before_held; continue; }
            if(activity && held.mass_kg!=before_held.mass_kg) {
                touched[rect_index(s.config,held.source)]=1;touched[rect_index(s.config,held.anchor)]=1;
                for(const auto cell:destinations)if(released->world.state().cells[cell].mixture.masses!=world.state().cells[cell].mixture.masses)touched[cell]=1;
            }
            world=std::move(released->world);
        }
        std::erase_if(s.precision,[](const auto& held){return held.mass_kg==0 && held.energy_j.sign()==0;});
        transfer_part("precision");
        if (transfer_log)
            std::fprintf(stderr, "[Mixed Atmospheres] transfers frame %llu:%s edits %zu plans %zu failed_batches %zu singles %zu refused %zu held_new %zu precision %zu released %zu moving %zu/%zu heat %zu/%zu\n",
                static_cast<unsigned long long>(s.status.completed_frames + 1), transfer_parts.c_str(), edits.size(), plans.size(),
                transfer_failed_batches, transfer_singles, transfer_refused, transfer_held, precision_held, precision_released,
                detail::precision_retry_counts.moving_accepted, detail::precision_retry_counts.moving,
                detail::precision_retry_counts.heat_accepted, detail::precision_retry_counts.heat);
        const auto moving_started=std::chrono::steady_clock::now();
        std::size_t moving_items=0,moving_accepted=0,moving_refused=0;
        if(!moving_jobs.empty())step("moving parcels");
        for(const auto& [index,payload] : moving_jobs) {
            const auto requests=detail::decode_moving_parcels(*payload);moving_items+=requests.size();
            const auto token=job_tokens.at(index);
            detail::MovingParcelOutcome outcome;
            {std::lock_guard q(inputs);require(receipt_sequence!=UINT64_MAX,"Receipt sequence exhausted");outcome.sequence=receipt_sequence+1;}
            outcome.frame=s.status.completed_frames+1;outcome.token=token;outcome.session=s.status.session;
            std::vector<MacMovingParcel> batch;batch.reserve(requests.size());
            for(const auto& item : requests) {
                if(!cat.has_native(item.native_index)) {outcome.refusal=1;outcome.reason="Unknown moving parcel material";break;}
                MacMovingParcel parcel;parcel.cell_index=rect_index(s.config,item.public_cell);parcel.species_index=cat.species_of_native(item.native_index);
                parcel.mass_kg=item.mass_kg;parcel.internal_energy_j=item.internal_energy_j;parcel.kinetic_energy_j=item.kinetic_energy_j;
                parcel.potential_energy_j=item.potential_energy_j;parcel.momentum_x=item.momentum_x;parcel.momentum_y=item.momentum_y;parcel.passives=item.passives;
                batch.push_back(std::move(parcel));
            }
            std::optional<MacParcelDepositResult> candidate;
            if(!outcome.refusal) {candidate.emplace(world.with_moving_parcels(batch));detail::append_core_outcome(outcome,*candidate,requests);}
            std::vector<long double> masses;long double energy=0;
            if(!outcome.refusal) {
                try {
                    masses.resize(batch.size());
                    const auto total=[](const MacEnergySum& sum) {
                        long double value=0;for(std::size_t n=0;n<sum.size();++n)value+=mac_energy_long_double(sum.component(n));
                        if(!std::isfinite(value))throw std::invalid_argument("Moving parcel exceeds owner reporting range");
                        return value;
                    };
                    for(std::size_t n=0;n<outcome.grid.size();++n) {
                        masses[n]=total(outcome.grid[n].mass_kg);
                        energy+=total(outcome.grid[n].internal_energy_j)+total(outcome.grid[n].kinetic_energy_j)+total(outcome.grid[n].potential_energy_j);
                    }
                    if(!std::isfinite(energy))throw std::invalid_argument("Moving parcel exceeds owner reporting range");
                } catch(const std::exception&) {outcome.refusal=16;outcome.reason="Moving parcel exceeds owner reporting range";outcome.consumed.clear();outcome.grid.clear();}
            }
            std::vector<std::uint8_t> encoded;
            try {encoded=detail::encode_moving_outcome(outcome);}
            catch(const std::invalid_argument&) {
                outcome.refusal=17;outcome.reason="Moving parcel receipt capacity";outcome.consumed.clear();outcome.grid.clear();
                encoded=detail::encode_moving_outcome(outcome);
            }
            MAOniColonyReceipt receipt{};receipt.sequence=outcome.sequence;receipt.completed_frame=outcome.frame;
            receipt.callback=-1;receipt.kind=MA_ONI_COLONY_MOVING_PARCEL;receipt.public_cell=requests.front().public_cell;
            receipt.native_index=requests.front().native_index;
            // Reserve publication storage before committing the physical edit.
            {std::lock_guard q(inputs);
                receipts.reserve(receipts.size()+1);moving_outcomes.emplace(receipt.sequence,std::move(encoded));
                receipt_jobs.emplace(receipt.sequence,token);committed_jobs.emplace(token,receipt.sequence);
                receipts.push_back(receipt);receipt_sequence=receipt.sequence;
            }
            if(!outcome.refusal) {
                for(std::size_t n=0;n<batch.size();++n) {L.injected[batch[n].species_index]+=masses[n];s.status.injected_kg+=static_cast<double>(masses[n]);}
                L.energy_in+=energy;world=std::move(candidate->world);++moving_accepted;
                if(activity)for(std::size_t n=0;n<batch.size();++n)if(masses[n]>0)touched[batch[n].cell_index]=1;
            } else ++moving_refused;
            ++s.status.committed_transfers;
        }
        if(stage_log && !moving_jobs.empty()) {
            const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-moving_started).count();
            std::fprintf(stderr,"[Mixed Atmospheres] moving parcels frame %llu: batches %zu items %zu accepted %zu refused %zu ms %.6f\n",
                static_cast<unsigned long long>(s.status.completed_frames+1),moving_jobs.size(),moving_items,moving_accepted,moving_refused,ms);
        }
        external_activity_touched=nullptr;
        std::vector<double> due;
        if(activity) {
            step("activity census");
            // Keep the prior activity span alive through clock resets, then
            // release its physical-state alias before biology edits.
            {
                std::vector<std::uint8_t> actors(touched.size());
                for(const auto cell:activity->packet.actors)actors[rect_index(s.config,cell)]=1;
                const auto previous_world=world;const auto previous=previous_world.game_activity();
                auto census=world.with_game_activity(touched,actors);
                const auto next_census=census.game_activity();
                if(!flush_only || std::any_of(touched.begin(),touched.end(),[](auto value){return value!=0;}) ||
                    !std::equal(previous.begin(),previous.end(),next_census.begin(),[](const auto& a,const auto& b){return a.actors==b.actors;}))
                    world=std::move(census);
                step("activity clocks");
                if(adaptive) {
                    if(s.biology_pending_s.empty())s.biology_pending_s.assign(touched.size(),0);
                    const auto current=world.game_activity();
                    // Each cell on its own: fixed blocks on the pool.
                    constexpr std::size_t block=16384;
                    const auto blocks=(current.size()+block-1)/block;
                    const auto threads=static_cast<unsigned>(std::min<std::size_t>(mac_kernel_default_options().threads,std::max<std::size_t>(1,blocks)));
                    mac_kernel::pool_for(threads).run(blocks,[&](std::size_t b) {
                        for(std::size_t i=b*block,end=std::min(current.size(),i+block);i<end;++i)
                            if(current[i].next_remote_s==0 && (previous[i].next_remote_s>0 || current[i].last_activity_s>previous[i].last_activity_s || current[i].last_activity_s<0 ||
                                (!current[i].actors && world.time_s()-current[i].last_activity_s>=world.settings().game.activity_pause_s)))s.biology_pending_s[i]=0;
                    });
                }
            }
            if(adaptive) {
                step("activity steps");
                if(!flush_only)due=world.game_activity_steps(seconds);
                step("germ evolution");
                if(s.germ_mode==1)world=evolve_germs(s,std::move(world),germ_edits,frames,due);
            }
        }
        std::uint64_t substeps=0,rejected_attempts=0;
        // Open sky is a sink: each due space cell gives up all its material
        // (booked to the space-sink ledger) after flow, and with region
        // activity tiers (profiles 9 and 10) also before it, so a parcel
        // placed in open sky (comet exhaust) leaves at once instead of first
        // expanding across the vacuum for a whole frame (delegated decisions
        // 2026-11-02/03). Older profiles keep the after-flow sink only;
        // MA_COLONY_SPACE_PRESINK=1 forces it there for diagnostics.
        const auto sink_space=[&] {
            // The due space cells' constituents, in cell order: found per
            // fixed block of cells on the pool, joined in block order.
            std::vector<MacFluidTransfer> sink;
            {
                constexpr std::size_t block = 4096;
                const auto& cells = world.state().cells;
                const auto blocks = (s.space.size() + block - 1) / block;
                std::vector<std::vector<MacFluidTransfer>> found(blocks);
                const auto threads = static_cast<unsigned>(std::min<std::size_t>(mac_kernel_default_options().threads, std::max<std::size_t>(1, blocks)));
                mac_kernel::pool_for(threads).run(blocks, [&](std::size_t b) {
                    for (std::size_t i = b * block, end = std::min(s.space.size(), i + block); i < end; ++i) if (s.space[i] && (due.empty() || due[i]>0)) {
                        const auto& m = cells[i].mixture;
                        if (m.masses.implicit_zero()) continue;
                        const std::vector<double>& masses = m.masses;
                        for (std::size_t k = 0; k < masses.size(); ++k) if (masses[k] > 0) found[b].push_back({i, k, false, masses[k], 0});
                    }
                });
                std::size_t count = 0;
                for (const auto& list : found) count += list.size();
                sink.reserve(count);
                for (auto& list : found) for (auto& edit : list) sink.push_back(std::move(edit));
            }
            for (std::size_t first = 0; first < sink.size(); first += 4096) {
                const std::span<const MacFluidTransfer> batch(sink.data() + first, std::min<std::size_t>(4096, sink.size() - first));
                auto result = external_transfers(std::move(world),batch, MacFluidTransferTopology::occupied_mixture);
                world = std::move(result.world);
                for (const auto& parcel : result.parcels) { L.sunk[parcel.species_index] += parcel.mass_kg; L.energy_sunk += parcel_energy(parcel); s.status.space_sink_kg += parcel.mass_kg; }
            }
        };
        static const bool forced_presink=[]{const char* v=std::getenv("MA_COLONY_SPACE_PRESINK");return v && v[0]=='1' && v[1]==0;}();
        if(!flush_only && (forced_presink || mac_game_activity_profile(world.settings().game_profile))) {
            step("open-sky sink"); sink_space();
        }
        if(!flush_only) {
        // The profile's trace sink before the flow is the flow's own (advanced()
        // applies it at both ends of its interval).
        lap(2); step("flow");
        // Flow. A debugging request (MA_COLONY_FAULT_DUMP=path) writes the
        // world before a failing flow step and the material records there.
        // MA_COLONY_DUMP_FRAME=n also writes the world before frame n's flow.
        const auto dump = [&](const char* path) {
            if (std::FILE* f = path ? std::fopen(path, "wb") : nullptr) {
                const auto image = world.checkpoint(); const auto count = static_cast<std::uint32_t>(s.materials.size());
                const bool ok = std::fwrite(&count, 4, 1, f)==1 && std::fwrite(s.materials.data(), sizeof(MAOniColonyMaterial), count, f)==count &&
                    std::fwrite(&seconds, 8, 1, f)==1 && std::fwrite(image.data(), 1, image.size(), f)==image.size();
                return std::fclose(f)==0 && ok;
            }
            return false;
        };
        if (s.release_capture.ready(s.config,world.state().grid.walls,[&](std::size_t cell,std::uint32_t native,float mass,float temperature) {
            // MAREL002 is a diagnostic admission predicate only. A partial
            // fill that already evolved cannot become its own initial state.
            if(!cat.has_native(native))return false;
            const auto species=cat.species_of_native(native);const auto& state=world.state();
            const auto& reference=world.thermodynamics().reference().materials();
            const auto material=std::find_if(reference.begin(),reference.end(),[&](const auto& value){return value.id==cat.registry[species].id;});
            if(material==reference.end() || !detail::exact_initial_gas_cell(state.cells[cell],species,mass,temperature,*material))return false;
            for(const auto& momentum:mac_field_values(state.momentum_x,state.full_momentum_x))if(!momentum.is_zero())return false;
            for(const auto& momentum:mac_field_values(state.momentum_y,state.full_momentum_y))if(!momentum.is_zero())return false;
            return true;
        })) {
            const auto temporary=s.release_capture.path+".tmp";
            require(dump(temporary.c_str()),"Could not write the requested release capture");
            require(std::rename(temporary.c_str(),s.release_capture.path.c_str())==0,"Could not publish the requested release capture");
            s.release_capture.captured();
            std::fprintf(stderr,"[Mixed Atmospheres] release capture before frame %llu at %.17g s: %s\n",
                static_cast<unsigned long long>(s.status.completed_frames+1),world.time_s(),s.release_capture.path.c_str());
        }
        if (const char* frame = std::getenv("MA_COLONY_DUMP_FRAME"); frame && s.status.completed_frames + 1 == std::strtoull(frame, nullptr, 10))
            dump(std::getenv("MA_COLONY_FAULT_DUMP"));
        MacGameKernelAccess::sinks().speed = 0;
        if (space_speed > 0) {
            auto& sinks = MacGameKernelAccess::sinks();
            sinks.speed = space_speed; sinks.cells.assign(s.space.begin(), s.space.end());
            for (const auto i : s.vent_cells) sinks.cells[i] = 1;
        }
        // Face forces: this frame's request to the kernel, cleared when the
        // flow stage ends however it ends.
        struct ForceScope { ~ForceScope(){MacGameKernelAccess::face_forces().clear();} } force_scope;
        {
            auto& requested=MacGameKernelAccess::face_forces();requested.clear();
            for(const auto& f:frame_forces)requested.push_back({rect_index(s.config,f.public_cell),f.dx,f.dy,f.stall_pa,f.free_speed});
        }
        std::optional<MacPhaseFlow> flowed;
        // MA_COLONY_SLOW_DUMP=s also writes the world before the first flow
        // step still running after s seconds (a watchdog, so a step that
        // never finishes is caught too).
        static std::atomic<bool> slow_dumped{false};
        std::mutex watch; std::condition_variable flow_done; bool finished = false; std::thread watchdog;
        if (const char* slow = std::getenv("MA_COLONY_SLOW_DUMP"); slow && !slow_dumped.load())
            watchdog = std::thread([&, limit = std::atof(slow)] {
                std::unique_lock held(watch);
                if (!flow_done.wait_for(held, std::chrono::duration<double>(limit), [&] { return finished; }) && !slow_dumped.exchange(true))
                    dump(std::getenv("MA_COLONY_FAULT_DUMP"));
            });
        const auto stop_watchdog = [&] {
            { std::lock_guard held(watch); finished = true; }
            flow_done.notify_all(); if (watchdog.joinable()) watchdog.join();
        };
        auto flow_frame=MacGameFlowFrame::normal;
        if(s.fluid_tick_stride)
            flow_frame=s.status.completed_frames%s.fluid_tick_stride==0 ? MacGameFlowFrame::sampled : MacGameFlowFrame::held;
        try {
            if(s.conservative_liquid_boundary) {
                auto boundary=detail::advance_liquid_boundary(world,seconds,65536,s.blocking,flow_frame);
                auto& report=boundary.advance.report;
                MacPhaseFlow next{std::move(boundary.advance.world),std::move(report.trace_sink),
                    report.substeps,report.rejected_attempts,{}, {},report.evaporated_kg,report.condensed_kg,{}};
                next.converted.assign(report.game_converted_mass_kg.begin(),report.game_converted_mass_kg.end());
                for(auto mass:next.converted)next.converted_gross.push_back(std::abs(mass));
                next.face_force_work_j=std::move(report.game_face_force_work_j);
                flowed.emplace(std::move(next));
                if(stage_log && boundary.retries)
                    std::fprintf(stderr,"[Mixed Atmospheres] liquid boundary frame %llu: retries %zu closed faces %zu\n",
                        static_cast<unsigned long long>(s.status.completed_frames+1),boundary.retries,boundary.added_faces);
            } else flowed.emplace(advance_mac_phase_flow(world, seconds, 65536, s.pairs));
        }
        catch (...) { stop_watchdog(); dump(std::getenv("MA_COLONY_FAULT_DUMP")); throw; }
        stop_watchdog();
        auto advanced = std::move(*flowed);
        MacGameKernelAccess::face_forces().clear();
        substeps=advanced.substeps;rejected_attempts=advanced.rejected_attempts;
        // The forces' work entered the fluid from outside: the energy ledger
        // books it with the heat. (A held fluid frame reports none.)
        if(advanced.face_force_work_j.size()==frame_forces.size())
            for(std::size_t k=0;k<frame_forces.size();++k){frame_force_work.push_back(advanced.face_force_work_j[k]);L.heat+=advanced.face_force_work_j[k];}
        if(ma::experimental::game_kernel::reject_log::level()) {
            // MA_COLONY_REJECT_LOG: why this advance's pressure refinements happened (diagnostic only).
            namespace rl=ma::experimental::game_kernel::reject_log;
            const auto events=rl::drain();
            if(!events.empty()) {
                const auto width=std::max<std::size_t>(1,world.state().grid.width);
                std::array<std::size_t,4> counts{};const rl::Event* worst=nullptr;
                for(const auto& e:events) {
                    ++counts[static_cast<std::size_t>(e.reason)];
                    if(rl::level()>=2)
                        std::fprintf(stderr,"[Mixed Atmospheres] reject frame %llu: %s cell %zu (x %zu y %zu) ratio %.4g dt %.6g\n",
                            static_cast<unsigned long long>(s.status.completed_frames+1),rl::name(e.reason),e.cell,
                            e.cell==rl::no_cell?0:e.cell%width,e.cell==rl::no_cell?0:e.cell/width,e.ratio,e.trial_dt);
                    if(e.reason==rl::Reason::swept_volume && (!worst || e.ratio>worst->ratio))worst=&e;
                }
                std::fprintf(stderr,"[Mixed Atmospheres] reject frame %llu: events %zu (kernel rejected_attempts %llu, substeps %llu) solve_failure %zu not_converged %zu negative_pressure %zu swept_volume %zu",
                    static_cast<unsigned long long>(s.status.completed_frames+1),events.size(),static_cast<unsigned long long>(rejected_attempts),
                    static_cast<unsigned long long>(substeps),counts[0],counts[1],counts[2],counts[3]);
                if(worst)std::fprintf(stderr,"; worst swept ratio %.4g at cell %zu (x %zu y %zu) dt %.6g",worst->ratio,worst->cell,worst->cell%width,worst->cell/width,worst->trial_dt);
                std::fprintf(stderr,"\n");
            }
        }
        book_trace(s, advanced.trace_sink);
        for (std::size_t k = 0; k < advanced.converted.size(); ++k) {
            L.converted[k] += advanced.converted[k]; L.converted_gross[k] += advanced.converted_gross[k];
        }
        s.status.evaporated_kg += advanced.evaporated_kg; s.status.condensed_kg += advanced.condensed_kg;
        // The world before the flow holds the chunks this frame's edits
        // copied: the reaper frees them.
        retire(std::exchange(world, std::move(advanced.world)));
        if (stage_log) { const auto& g = MacGameKernelAccess::last_stages(); refused_totals.first += g.pressure_refinements; refused_totals.second += g.refused_trial_ms; }
        if (ma::experimental::game_kernel::region_samples::enabled().load(std::memory_order_relaxed)) {
            std::lock_guard held(flow_diagnostics_mutex);
            flow_diagnostics_value.frame = s.status.completed_frames + 1;
            flow_diagnostics_value.stages = MacGameKernelAccess::last_stages();
            flow_diagnostics_value.regions = ma::experimental::game_kernel::region_samples::last();
        }
        // Phase change (the production kernel has none): each cell holding a
        // liquid/vapour pair relaxes toward saturation at fixed U and volume.
        step("phase change");
        if (world.settings().numerical_kernel!=MacNumericalKernel::game && !s.pairs.empty()) {
            const auto before = totals(world);
            try {
                // First-order relaxation with a 1 s time constant: a cell moves
                // 1 - exp(-dt / 1 s) of the way to equilibrium per frame, so a
                // superheated pool boils over seconds instead of flashing.
                if (refused_relaxation.load(std::memory_order_relaxed)) throw std::runtime_error("Phase relaxation refused (control)");
                auto relaxed = world.with_phase_relaxation(s.pairs, 1 - std::exp(-seconds / phase_relaxation_time_s));
                if (relaxed.report.evaporated_kg + relaxed.report.condensed_kg > 0) {
                    const auto after = totals(relaxed.world);
                    for (std::size_t k = 0; k < after.size(); ++k) { L.converted[k] += after[k] - before[k]; L.converted_gross[k] += std::abs(after[k] - before[k]); }
                    s.status.evaporated_kg += relaxed.report.evaporated_kg; s.status.condensed_kg += relaxed.report.condensed_kg;
                }
                world = std::move(relaxed.world);
            } catch (const std::domain_error&) { ++s.status.skipped_relaxations; }
            catch (const std::exception& error) {
                // A cell the reference EOS cannot evaluate stops the frame's
                // relaxation (the frame skips it, as for a domain error). The
                // first such world is dumped for replay (MA_COLONY_FAULT_DUMP).
                ++s.status.skipped_relaxations;
                static std::atomic<bool> dumped{false};
                if (!dumped.exchange(true)) {
                    if (const char* path = std::getenv("MA_COLONY_FAULT_DUMP")) dump((std::string(path) + ".relaxation").c_str());
                    if (std::getenv("MA_COLONY_LEDGER_LOG")) { std::fprintf(stderr, "[Mixed Atmospheres] phase relaxation skipped: %s\n", error.what()); std::fflush(stderr); }
                }
            }
        }
        step("settling");
        if(world.settings().numerical_kernel!=MacNumericalKernel::game) try {
            auto settled = world.with_liquid_settling(std::min(.25, 1 - std::exp(-seconds / settling_time_s)));
            s.status.settled_kg += settled.report.moved_kg; world = std::move(settled.world);
        } catch (const std::domain_error&) { ++s.status.skipped_relaxations; }
        step("airflow tiles");
        world = expel_blocked_liquid(s, std::move(world),due);
        step("conversions");
        std::vector<double> sampled_due;
        std::span<const double> fluid_due=due;
        if(flow_frame==MacGameFlowFrame::sampled && !due.empty()) {
            // Sample every awake remote room, including rooms whose ordinary
            // one-second deadline fell between two movement frames.
            sampled_due=due;
            const auto clocks=world.game_activity();
            for(std::size_t i=0;i<sampled_due.size();++i)
                if(sampled_due[i]>0 || clocks[i].next_remote_s>0)sampled_due[i]=seconds;
            fluid_due=sampled_due;
        }
        if(flow_frame!=MacGameFlowFrame::held)
            world=convert_identities(s,std::move(world),seconds,fluid_due);
        { std::lock_guard q(inputs); byproduct_batches.release_due(world.time_s(), [&](const MAOniColonyReceipt& r) { queue_byproduct(r, completed_frame); }); }
        step("trace sink");
        if(flow_frame!=MacGameFlowFrame::held)
            world=sink_traces(s,std::move(world),fluid_due);
        lap(3); step("space sink");
        // Open sky: whatever reaches a space cell leaves through the sink.
        sink_space();
        }
        lap(4); step("ledger");
        // Ledgers close: every species and U+K+G against the booked flows.
        // The world's audit totals when its last operation kept them.
        // A lifecycle boundary has not completed the tick that refreshes the
        // kernel's audit snapshot. Audit its actual cells instead. This is a
        // rare boundary, so retain the full scan rather than relying on a
        // cache whose producer may precede a topology/passive operation.
        auto kept = world.game_audit_totals();
        if(flush_only)kept.reset();
        auto now = kept ? kept->species_kg : totals(world);
        long double precision_energy=0;
        for(const auto& held:s.precision) { now[cat.species_of_native(held.native_index)]+=held.mass_kg;precision_energy+=detail::precision_value(held.energy_j); }
        double mass_error = 0; std::size_t worst = 0;
        for (std::size_t k = 0; k < now.size(); ++k) {
            const long double expected = L.initial[k] + L.injected[k] - L.extracted[k] - L.sunk[k] - L.trace[k] + L.converted[k];
            const long double scale = L.initial[k] + L.injected[k] + L.extracted[k] + L.sunk[k] + L.trace[k] + L.converted_gross[k];
            if (scale > 0) { const auto e = static_cast<double>(std::abs(now[k] - expected) / scale); if (e > mass_error) { mass_error = e; worst = k; } }
            else if (now[k] != 0) {
                char detail[256];std::snprintf(detail,sizeof detail,"The colony created an unbooked constituent: %s %.17Lg kg",
                    cat.materials[k].game.id.c_str(),now[k]);
                throw std::runtime_error(detail);
            }
        }
        // MA_COLONY_LEDGER_LOG=1: report each frame that raises the worst
        // relative mass error above 1e-12, with its species (stderr).
        if (mass_error > 1e-12 && mass_error > s.status.maximum_relative_mass_error && std::getenv("MA_COLONY_LEDGER_LOG")) {
            const long double expected = L.initial[worst] + L.injected[worst] - L.extracted[worst] - L.sunk[worst] - L.trace[worst] + L.converted[worst];
            std::fprintf(stderr, "[Mixed Atmospheres] ledger frame %llu (%s): %s relative mass error %.3g (held %.17Lg, booked %.17Lg; injected %.6Lg extracted %.6Lg sunk %.6Lg converted %.6Lg)\n",
                static_cast<unsigned long long>(s.status.completed_frames + 1), doing, cat.materials[worst].game.id.c_str(), mass_error, now[worst], expected,
                L.injected[worst], L.extracted[worst], L.sunk[worst], L.converted[worst]);
            std::fflush(stderr);
        }
        const long double expected_energy = L.initial_energy + L.heat + L.energy_in - L.energy_out - L.energy_sunk - L.energy_trace;
        const long double energy_scale = std::abs(L.initial_energy) + std::abs(L.heat) + std::abs(L.energy_in) + std::abs(L.energy_out) +
            std::abs(L.energy_sunk) + std::abs(L.energy_trace);
        const long double held_energy = kept ? kept->energy_j : energy_of(world);
        const double energy_error = static_cast<double>(std::abs(held_energy + precision_energy - expected_energy) / energy_scale);
        s.status.maximum_relative_mass_error = std::max(s.status.maximum_relative_mass_error, mass_error);
        s.status.maximum_relative_energy_error = std::max(s.status.maximum_relative_energy_error, energy_error);
        if (mass_error > 1e-8 || energy_error > 1e-6) throw std::runtime_error("The colony exceeded its mass/energy ledger bound");
        (void)registry;
        // The frame is committed: each handle is credited with its work.
        if(!frame_force_work.empty()) {
            std::lock_guard held(face_force_registry.m);
            for(std::size_t k=0;k<frame_force_work.size();++k)
                if(const auto found=face_force_registry.handles.find(frame_forces[k].handle);found!=face_force_registry.handles.end())
                    found->second.work_j+=frame_force_work[k];
        }
        s.world = std::make_shared<const MacClosedWorld>(std::move(world));
        if(!flush_only) {
            ++s.status.completed_frames; s.status.native_ticket = ticket; s.status.solver_thread = thread;
            s.status.substeps += substeps; s.status.rejected_attempts += rejected_attempts;
            s.status.time_seconds = s.world->time_s(); s.status.last_frame_seconds = seconds;
            s.status.last_advance_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
            s.status.maximum_advance_ms = std::max(s.status.maximum_advance_ms, s.status.last_advance_ms);
        }
        step("projection");
        auto projection = project(s, *s.world);
        lap(5); if(!flush_only)std::copy(std::begin(stage), std::end(stage), s.status.stage_ms);
        step("publication");
        // Also any frame slower than 250 ms, whatever its number.
        if (!flush_only && stage_log && (s.status.completed_frames % 10 == 0 || s.status.last_advance_ms > 250)) {
            std::string line = "[Mixed Atmospheres] stages frame " + std::to_string(s.status.completed_frames) + ":";
            char item[256];
            for (std::size_t n = 0; n < steps.size(); ++n) {
                if (step_copies[n]) std::snprintf(item, sizeof item, " %s %.1f (%llu copies)", steps[n].first, steps[n].second, static_cast<unsigned long long>(step_copies[n]));
                else std::snprintf(item, sizeof item, " %s %.1f", steps[n].first, steps[n].second);
                line += item;
            }
            std::snprintf(item, sizeof item, "; heat %zu transfers %zu terrain %zu germs %zu", heat.size(), transfers.size(), terrain.size(), germ_edits.size()); line += item;
            std::snprintf(item, sizeof item, "; projection reused %zu/%zu blocks and %zu cells (setup %.2f cells %.2f join %.2f)", projection.reused_blocks, projection.blocks,
                          projection.reused_cells, projection.setup_ms, projection.cells_ms, projection.join_ms); line += item;
            const auto& g = MacGameKernelAccess::last_stages();
            std::snprintf(item, sizeof item, "; flow sparse %.2f tick %.2f dense %.2f (regional setup %.2f capture %.2f run %.2f merge %.2f rebuild %.2f; refinements %zu refused %.2f ms)",
                          g.sparse_ms, g.tick_ms, g.dense_ms, g.regional_setup_ms, g.regional_capture_ms, g.regional_run_ms, g.regional_merge_ms, g.regional_rebuild_ms,
                          g.pressure_refinements, g.refused_trial_ms); line += item;
            std::snprintf(item, sizeof item, "; run refinements %zu refused %.1f ms", refused_totals.first, refused_totals.second); line += item;
            std::fprintf(stderr, "%s\n", line.c_str()); std::fflush(stderr);
        }
        if(activity && !flush_only)s.activity_sequence=activity->packet.sequence;
        publish(s, std::move(projection),flush_only);
        // Pipe outcomes become readable only after the physical frame is
        // committed and published; a fault cannot credit an uncommitted edit.
        if (!committed_jobs.empty()) { std::lock_guard q(inputs);
          for (const auto& [token,last] : committed_jobs) pipe_jobs.at(token).last_receipt=last; }
    } catch (const std::exception& error) { fault(s, (std::string(doing) + ": " + error.what()).c_str()); }
      catch (...) { fault(s, "Unknown colony advance failure"); }
}
}

std::uint32_t flush_inputs(std::uint32_t* submitted) {
    // The caller fences the native submitter. Queues retain their usual
    // ordering and durable outcomes; this function never dispatches callbacks.
    wait();
    const auto pending=[] {
        std::lock_guard q(inputs);
        // Reject an unresolved restored tail before dispatch: the owner and
        // all queues remain healthy/unchanged so explicit rebinding can retry.
        const auto cut=activity_owner.load(std::memory_order_acquire)?activity_flush_cuts():InputCuts{};
        return static_cast<std::uint32_t>(pending_transfers.size()-cut.transfers+pending_heat.size()-cut.heat+pending_terrain.size()-cut.terrain+
            pending_freezes.size()-cut.freezes+pending_germs.size()-cut.germs+(lifecycle_activity && pending_activity.empty()?1:0)+(pending_activity_mode?1:0));
    };
    { std::lock_guard lock(lifecycle); require(session && session->status.state==1,"Input flushing requires a healthy colony owner"); }
    const auto count=pending();
    if(submitted)*submitted=count;
    // Use the same execution thread as physical advances. Unity's calling
    // thread can carry native FP state beyond its rounding/control words.
    if(count)solver.execute([]{run_frame(0,0,0,nullptr,0,true);});
    { std::lock_guard lock(lifecycle);
      require(session!=nullptr,"The colony owner stopped during input flushing");
      if(session->status.state!=1)throw std::invalid_argument(std::string("Colony input flush: ")+session->status.error); }
    return pending();
}

namespace {
std::vector<std::size_t> retirement_cells(const Session& s,std::uint32_t origin,std::uint32_t width,std::uint32_t height) {
    require(width && height && static_cast<std::uint64_t>(width)*height<=4096,"A rocket retirement requires 1..4096 cells");
    const auto first=rect_index(s.config,origin);
    require(width<=s.config.width-first%s.config.width && height<=s.config.height-first/s.config.width,
        "Rocket retirement rectangle exceeds the owner grid");
    std::vector<std::size_t> cells;cells.reserve(static_cast<std::size_t>(width)*height);
    for(std::size_t y=0;y<height;++y)for(std::size_t x=0;x<width;++x)cells.push_back(first+x+y*s.config.width);
    return cells;
}
bool pending_non_heat_inputs() { // input lock held
    return !pending_transfers.empty() || !pending_terrain.empty() ||
        !pending_freezes.empty() || !pending_germs.empty() || !receipts.empty() || !pipe_jobs.empty() || !pending_activity.empty() ||
        lifecycle_activity.has_value() || pending_activity_mode.has_value() || native_activity_ticket!=0 || !native_activity_touches.empty() || native_activity_wake_all.load(std::memory_order_relaxed);
}
// Retirement must still drain every input in the disappearing world. An
// unrelated heat retry stays queued, with its original target and limit.
bool retirement_ready(const Session& s,std::span<const std::size_t> cells) { // inputs held
    if(pending_non_heat_inputs() || pending_heat.size()!=paused_heat_retries)return false;
    for(const auto& h:pending_heat)
        if(std::binary_search(cells.begin(),cells.end(),rect_index(s.config,h.public_cell)))return false;
    return true;
}
void audit_retirement(Session& s) {
    auto mass=totals(*s.world);long double energy=energy_of(*s.world);
    for(const auto& held:s.precision) {
        mass[s.catalogue->species_of_native(held.native_index)]+=held.mass_kg;
        energy+=detail::precision_value(held.energy_j);
    }
    const auto& L=s.ledger;double mass_error=0;
    for(std::size_t k=0;k<mass.size();++k) {
        const auto expected=L.initial[k]+L.injected[k]-L.extracted[k]-L.sunk[k]-L.trace[k]+L.converted[k];
        const auto scale=L.initial[k]+L.injected[k]+L.extracted[k]+L.sunk[k]+L.trace[k]+L.converted_gross[k];
        if(scale>0)mass_error=std::max(mass_error,static_cast<double>(std::abs(mass[k]-expected)/scale));
        else require(mass[k]==0,"Rocket retirement created an unbooked constituent");
    }
    const auto expected=L.initial_energy+L.heat+L.energy_in-L.energy_out-L.energy_sunk-L.energy_trace;
    const auto scale=std::abs(L.initial_energy)+std::abs(L.heat)+std::abs(L.energy_in)+std::abs(L.energy_out)+std::abs(L.energy_sunk)+std::abs(L.energy_trace);
    const auto energy_error=scale>0?static_cast<double>(std::abs(energy-expected)/scale):energy==expected?0:1;
    require(mass_error<=1e-8 && energy_error<=1e-6,"Rocket retirement exceeded the owner conservation bound");
    s.status.maximum_relative_mass_error=std::max(s.status.maximum_relative_mass_error,mass_error);
    s.status.maximum_relative_energy_error=std::max(s.status.maximum_relative_energy_error,energy_error);
}
}
std::uint32_t deferred_heat_only() {
    std::lock_guard q(inputs);
    if(!paused_heat_retries || pending_heat.size()!=paused_heat_retries || pending_non_heat_inputs())return 0;
    return static_cast<std::uint32_t>(paused_heat_retries);
}
std::pair<std::uint64_t,std::uint32_t> prepare_retirement(std::uint32_t origin,std::uint32_t width,std::uint32_t height) {
    wait();std::pair<std::uint64_t,std::uint32_t> prepared{};
    solver.execute([&] {
    std::lock_guard lock(lifecycle);const ArithmeticScope arithmetic;
    require(session && session->status.state==1,"Rocket retirement requires a healthy owner");
    auto next=std::make_unique<PreparedRetirement>();next->cells=retirement_cells(*session,origin,width,height);
    {std::lock_guard q(inputs);require(retirement_ready(*session,next->cells),"Drain owner inputs and outcomes before rocket retirement");}
    std::vector<std::uint8_t> selected(owned_count);
    for(const auto i:next->cells) {
        require(retiring[i].load(std::memory_order_relaxed)==0,"Rocket cells are already retiring");selected[i]=1;
    }
    {std::lock_guard p(publication);next->before=latest;}
    next->candidate=std::make_unique<Session>(*session);auto& s=*next->candidate;s.prepared.reset();s.prepared_source.reset();
    auto world=*s.world;const auto& cat=*s.catalogue;std::array<detail::RetirementInventory,2> inventories;
    std::vector<MacFluidTransfer> edits;
    for(const auto i:next->cells) {
        const auto& m=world.state().cells[i].mixture;
        std::vector<std::size_t> species;
        for(std::size_t k=0;k<m.masses.size();++k)if(m.masses[k]>0)species.push_back(k);
        std::stable_sort(species.begin(),species.end(),[&](auto a,auto b){return m.masses[a]<m.masses[b];});
        for(const auto k:species) {edits.push_back({i,k,false,m.masses[k],0});edits.back().observe_passives=true;}
    }
    for(std::size_t first=0;first<edits.size();first+=4096) {
        auto result=external_transfers(std::move(world),std::span(edits.data()+first,std::min<std::size_t>(4096,edits.size()-first)),MacFluidTransferTopology::occupied_mixture);
        world=std::move(result.world);
        for(const auto& p:result.parcels) {
            const auto& material=cat.materials[p.species_index];inventories[material.game.gas?0:1].add(p,material.game.native_index);
            s.ledger.extracted[p.species_index]+=p.mass_kg;s.ledger.energy_out+=parcel_energy(p);s.status.extracted_kg+=p.mass_kg;
        }
    }
    const auto& materials=world.thermodynamics().reference().materials();
    for(const auto& r:s.reservoir)if(selected[r.region_cell]) {
        const auto& material=materials[r.species];auto& out=inventories[cat.materials[r.species].game.gas?0:1];
        out.masses[cat.materials[r.species].game.native_index].add(r.mass_kg);
        out.internal_energy.add(r.mass_kg*(material.energy_offset_j_per_kg+material.cv_j_per_kg_k*r.temperature_k));
        s.status.reservoir_kg-=r.mass_kg;
        // Reservoir contents were already outside the CFD ledger. Exporting
        // them must not debit that ledger a second time.
    }
    std::erase_if(s.reservoir,[&](const auto& r){return selected[r.region_cell]!=0;});
    s.status.reservoir_kg=0;for(const auto& r:s.reservoir)s.status.reservoir_kg+=r.mass_kg;
    for(const auto& held:s.precision) {
        const auto source=rect_index(s.config,held.source),anchor=rect_index(s.config,held.anchor);
        require(selected[source]==selected[anchor],"A precision parcel crosses the retiring world boundary");
        if(!selected[anchor])continue;
        const auto k=cat.species_of_native(held.native_index);const auto& material=materials[k];auto& out=inventories[0];
        require(cat.materials[k].game.gas,"Precision retirement received a non-gas parcel");
        const auto thermal=held.mass_kg*(material.energy_offset_j_per_kg+material.cv_j_per_kg_k*held.temperature_k);
        const auto gravity=detail::precision_potential(world,anchor,held.mass_kg);
        out.masses[held.native_index].add(held.mass_kg);out.internal_energy.add(thermal);out.potential.add(gravity);
        detail::add_precision_sum(out.remainder,held.energy_j);out.remainder.add(-thermal);out.remainder.add(gravity.negated());
        s.ledger.extracted[k]+=held.mass_kg;s.ledger.energy_out+=detail::precision_value(held.energy_j);s.status.extracted_kg+=held.mass_kg;
    }
    std::erase_if(s.precision,[&](const auto& p){return selected[rect_index(s.config,p.anchor)]!=0;});
    std::erase_if(s.clocks,[&](const auto& held){return selected[held.cell]!=0;});
    std::erase_if(s.wet_clocks,[&](const auto& held){return selected[held.cell]!=0;});
    if(s.germ_mode==1)world=evolve_germs(s,std::move(world),{},0);
    s.world=std::make_shared<const MacClosedWorld>(std::move(world));audit_retirement(s);
    detail::ParcelWireWriter wire;wire.raw("MARET001");wire.u64(s.status.session);wire.u64(s.status.completed_frames);
    wire.u32(origin);wire.u32(width);wire.u32(height);
    for(const auto& inventory:inventories)inventory.write(wire);
    next->wire=std::move(wire.bytes);next->after=make_publication(s,project(s,*s.world),true);
    require(retirement_sequence<UINT64_MAX,"Rocket retirement token overflow");next->token=++retirement_sequence;
    prepared={next->token,static_cast<std::uint32_t>(next->wire.size())};prepared_retirement=std::move(next);
    });
    return prepared;
}
std::uint32_t copy_retirement(std::uint64_t token,std::uint8_t* buffer,std::uint32_t capacity) {
    std::lock_guard lock(lifecycle);require(prepared_retirement && prepared_retirement->token==token,"Unknown rocket retirement token");
    const auto& wire=prepared_retirement->wire;
    if(buffer) {require(capacity>=wire.size(),"Rocket retirement buffer is too small");std::copy(wire.begin(),wire.end(),buffer);}
    return static_cast<std::uint32_t>(wire.size());
}
void commit_retirement(std::uint64_t token) {
    wait();std::scoped_lock lock(lifecycle,inputs,publication);
    require(session && session->status.state==1 && prepared_retirement && prepared_retirement->token==token,"Unknown or unhealthy rocket retirement");
    auto& plan=*prepared_retirement;
    require(latest==plan.before && retirement_ready(*session,plan.cells),"Rocket retirement preparation is stale");
    // All allocations, encoding and physical validation happened in prepare.
    // Reserve the optional diagnostic history node before changing ownership.
    if(retained_sample_frames)sample_frames.insert_or_assign(plan.after->status.completed_frames,plan.after);
    for(const auto i:plan.cells)retiring[i].store(session->world->state().grid.walls[i]?1:2,std::memory_order_relaxed);
    retiring_count.fetch_add(plan.cells.size(),std::memory_order_relaxed);
    session=std::move(plan.candidate);latest=std::move(plan.after);prepared_retirement.reset();
}
void cancel_retirement(std::uint64_t token) {
    std::lock_guard lock(lifecycle);
    if(prepared_retirement && prepared_retirement->token==token)prepared_retirement.reset();
}
void finish_retirement(std::uint32_t origin,std::uint32_t width,std::uint32_t height) {
    wait();std::lock_guard lock(lifecycle);
    require(session && session->status.state==1,"Rocket retirement requires a healthy owner");
    const auto cells=retirement_cells(*session,origin,width,height);const auto& world=*session->world;
    {std::lock_guard q(inputs);require(retirement_ready(*session,cells),"Rocket retirement cleanup still has pending work");}
    for(const auto i:cells)require(retiring[i].load(std::memory_order_relaxed)!=0 && world.state().grid.walls[i] &&
        world.state().cells[i].mixture.mass()==0,"Close every evacuated rocket cell before releasing its grid slot");
    std::vector<std::uint8_t> selected(owned_count);for(const auto i:cells)selected[i]=1;
    for(const auto& r:session->reservoir)require(!selected[r.region_cell],"A retiring world still anchors a retained reservoir");
    for(const auto& p:session->precision)require(!selected[rect_index(session->config,p.source)] && !selected[rect_index(session->config,p.anchor)],
        "A retiring world still anchors a precision parcel");
    for(const auto i:cells) {retiring[i].store(0,std::memory_order_relaxed);outside_world[i].store(1,std::memory_order_relaxed);session->space[i]=session->blocking[i]=0;}
    retiring_count.fetch_sub(cells.size(),std::memory_order_relaxed);
}

// MACOLN01 checkpoint: header, configuration and material records (exact
// bytes), reservoir, ledger, the MACCLS01 physical image and a SHA-256.
namespace {
struct Writer {
    std::vector<std::uint8_t> bytes;
    void raw(const void* p, std::size_t n) { if (n == 0) return; const auto* b = static_cast<const std::uint8_t*>(p); bytes.insert(bytes.end(), b, b + n); }
    void u8(std::uint8_t v) { raw(&v, 1); }
    void u32(std::uint32_t v) { raw(&v, 4); }
    void u64(std::uint64_t v) { raw(&v, 8); }
    void f32(float v) { raw(&v, 4); }
    void f64(double v) { raw(&v, 8); }
    void ld(long double v) { f64(static_cast<double>(v)); f64(static_cast<double>(v - static_cast<long double>(static_cast<double>(v)))); }
};
struct Reader {
    std::span<const std::uint8_t> bytes; std::size_t at = 0;
    void raw(void* p, std::size_t n) { require(n <= bytes.size() - at, "Truncated colony checkpoint"); if (n != 0) std::memcpy(p, bytes.data() + at, n); at += n; }
    std::uint8_t u8() { std::uint8_t v; raw(&v, 1); return v; }
    std::uint32_t u32() { std::uint32_t v; raw(&v, 4); return v; }
    std::uint64_t u64() { std::uint64_t v; raw(&v, 8); return v; }
    float f32() { float v; raw(&v, 4); return v; }
    double f64() { double v; raw(&v, 8); return v; }
    long double ld() { const double hi = f64(), lo = f64(); return static_cast<long double>(hi) + lo; }
};
// A legacy owner records net phase change, the total mass evaporated and
// condensed, and the largest per-species relative discrepancy seen at an audit.
// If the booked mass B is negative, the held mass H >= 0 gives |H-B| >= -B.
// Thus the original denominator was at least -B / peak. Recover only that
// provable lower bound, rounded conservatively, when the phase totals allow it.
void restore_phase_audit_scale(Ledger& ledger, std::span<const MacSaturationPair> pairs, const MAOniColonyStatus& saved) {
    ledger.converted_gross.resize(ledger.converted.size());
    std::transform(ledger.converted.begin(), ledger.converted.end(), ledger.converted_gross.begin(),
                   [](long double net) { return std::abs(net); });
    const double peak = std::nextafter(saved.maximum_relative_mass_error, std::numeric_limits<double>::infinity());
    const long double all_phase = static_cast<long double>(saved.evaporated_kg) + saved.condensed_kg;
    if (!(saved.maximum_relative_mass_error > 0 && std::isfinite(peak) && all_phase > 0 && std::isfinite(all_phase))) return;
    for (const auto& pair : pairs) {
        for (const auto k : {pair.liquid, pair.vapour}) {
            const long double booked = ledger.initial[k] + ledger.injected[k] - ledger.extracted[k]
                - ledger.sunk[k] - ledger.trace[k] + ledger.converted[k];
            if (booked >= 0) continue;
            const long double base = ledger.initial[k] + ledger.injected[k] + ledger.extracted[k] + ledger.sunk[k] + ledger.trace[k];
            const long double lower = std::nextafter(-booked / peak - base, 0.L);
            if (lower > ledger.converted_gross[k] && lower <= all_phase) ledger.converted_gross[k] = lower;
        }
    }
}
constexpr char magic[8] = {'M', 'A', 'C', 'O', 'L', 'N', '0', '1'};
// Version 10 adds world germ evolution (owner mode 1): after the version 9 job
// list, u32 mode, u64 biology frames, the culture clocks (u32 count; u32 cell
// index, u64 identity, u8 mode, u8 ticks, f32 residue each), the queued germ
// edits (u32 count; u32 public cell, u32 identity, f64 change each), the germ
// accounts (u32 count; u64 identity and six long-double pairs each: born,
// died, culled, moved, edited in, edited out) and f64 audit error. Legacy-mode
// owners keep writing version 8/9.
// Version 9 adds canonical moving payloads per durable job, only after explicit
// moving admission. Unused facilities retain exact version8 output.
// Version 8 adds durable pending pipe jobs and their full passives/token watermark.
// Version 7 adds the trace-sink ledger; version 6 the liquid-blocking cells; version 5 the inputs queued at the save; version 4 the phase-change
// conversion ledger; version 3 stored the continuing counters explicitly
// (version 2 the raw status struct).
// Version 12 uses the version-11 layout and selects conservative liquid
// boundaries. Versions <=11 retain their original owner boundary law.
// Wrapper 15 adds the fluid update interval for an opt-in sampled colony.
constexpr std::uint32_t checkpoint_version = 15;
// Wrapper 13 encloses a base wrapper (8..12) whose queue keeps callback-owned
// requests under ordinals: magic, 13, base version, request count, then the
// base layout unchanged.
constexpr std::uint32_t callback_wrapper_version = 13;
}
std::vector<std::uint8_t> checkpoint() {
    // Keep the queue and selected wrapper framing one coherent save snapshot.
    // A native frame can take its activity packet and that packet's input
    // prefix after the settle and before these locks. Its frame then waits
    // for `lifecycle`, uncommitted: the committed sequence, the pending
    // packets and the queues would disagree. Settle again until no packet is
    // between the queue and its commit. (The solver cannot be settled while
    // holding `lifecycle`: its frame takes that lock.)
    std::unique_lock<std::mutex> lock,input_snapshot;
    for(unsigned attempt=0;;++attempt) {
        solver.settle(false);
        lock=std::unique_lock(lifecycle);input_snapshot=std::unique_lock(inputs);
        if(!session || session->status.state!=1 || !(session->config.flags&MA_ONI_COLONY_GAME_ACTIVITY) ||
            accepted_activity_sequence-session->activity_sequence==pending_activity.size())break;
        input_snapshot.unlock();lock.unlock();
        require(attempt<1024,"Native activity frames kept landing during the save; fence them first");
    }
    require(session != nullptr, "No colony owner is active");
    require(session->status.state == 1, "A faulted colony owner cannot be saved");
    require(retiring_count.load(std::memory_order_relaxed)==0,"Finish native rocket grid cleanup before saving");
    const ArithmeticScope arithmetic;
    const auto& s = *session; Writer w;
    const std::uint32_t saved_version=s.fluid_tick_stride?15:(s.config.flags&MA_ONI_COLONY_GAME_ACTIVITY)?14:s.conservative_liquid_boundary?12:s.precision_used?11:s.germ_mode==1?10:moving_protocol_used?9:8;
    // Inputs queued for the next step are in flight at the save. A request
    // answering a game callback (a breath, a consumer, an emitter callback)
    // keeps its place in the queue; its session callback becomes an ordinal
    // that the adapter rebinds to the same actor after a load (wrapper 13).
    // Without such requests the base wrapper and its bytes are unchanged.
    std::vector<MAOniColonyTransfer> transfers; std::vector<MAOniColonyHeat> heat; std::vector<MAOniColonyTerrain> terrain; std::vector<Freeze> freezes;
    struct SavedJob { std::uint32_t index; std::uint64_t token; PassiveQuantities passives; std::shared_ptr<const std::vector<std::uint8_t>> moving_wire{}; };
    std::vector<SavedJob> saved_jobs; std::uint64_t saved_job_token=0;
    std::vector<MAOniColonyCallbackRecord> answered_requests;
    {
        for (const auto& [token,job] : pipe_jobs) { (void)token; require(job.last_receipt==0,"Drain committed pipe outcomes before saving"); }
        saved_job_token=accepted_job_token;
        std::vector<bool> awaiting(pending_transfers.size());
        for (const auto index : awaiting_rebind) awaiting[index]=true;
        for (std::size_t i=0;i<pending_transfers.size();++i) {
            auto t=pending_transfers[i];
            // The saved format has no exhaust flag: a queued comet exhaust
            // parcel is saved, and after a load injected, as before.
            t.kind&=~MA_ONI_COLONY_COMET_EXHAUST;
            if (const auto job=pending_job_tokens.find(i); job!=pending_job_tokens.end())
                saved_jobs.push_back({static_cast<std::uint32_t>(transfers.size()),job->second,pipe_jobs.at(job->second).passives,pipe_jobs.at(job->second).moving_wire});
            if (t.callback != -1 || (t.kind & MA_ONI_COLONY_CONSUMER) != 0 || awaiting[i]) {
                require(answered_requests.size()<INT32_MAX,"Too many callback-owned requests");
                MAOniColonyCallbackRecord record{sizeof(MAOniColonyCallbackRecord),1,t.callback,t.kind,t.public_cell,t.native_index,awaiting[i]?1U:0U,0};
                t.callback=static_cast<std::int32_t>(answered_requests.size()); answered_requests.push_back(record);
            }
            transfers.push_back(t);
        }
        require(saved_jobs.size()==pipe_jobs.size(),"Pending pipe jobs are missing from the save queue");
        heat = pending_heat; terrain = pending_terrain; freezes = pending_freezes;
    }
    w.raw(magic, 8);
    if (!answered_requests.empty()) { w.u32(callback_wrapper_version); w.u32(saved_version); w.u32(static_cast<std::uint32_t>(answered_requests.size())); }
    else w.u32(saved_version);
    w.raw(&s.config, sizeof(s.config));
    w.u32(static_cast<std::uint32_t>(s.materials.size())); w.raw(s.materials.data(), s.materials.size() * sizeof(MAOniColonyMaterial));
    w.u32(static_cast<std::uint32_t>(s.space.size())); w.raw(s.space.data(), s.space.size());
    w.u32(static_cast<std::uint32_t>(s.blocking.size())); w.raw(s.blocking.data(), s.blocking.size());
    w.u32(static_cast<std::uint32_t>(s.reservoir.size()));
    for (const auto& r : s.reservoir) { w.u64(r.region_cell); w.u64(r.species); w.f64(r.mass_kg); w.f64(r.temperature_k); }
    const auto& L = s.ledger;
    for (const auto* v : {&L.initial, &L.injected, &L.extracted, &L.sunk, &L.converted}) for (const auto x : *v) w.ld(x);
    for (const auto x : {L.initial_energy, L.heat, L.energy_in, L.energy_out, L.energy_sunk}) w.ld(x);
    for (const auto x : L.trace) w.ld(x);
    for (const auto x : {L.energy_trace, L.trace_momentum_x, L.trace_momentum_y}) w.ld(x);
    w.f64(s.status.trace_sink_kg); w.f64(s.status.trace_sink_j);
    // Counters that continue across a save; the status layout itself is not stored.
    for (const auto v : {s.status.completed_frames, s.status.substeps, s.status.rejected_attempts, s.status.committed_transfers,
                         s.status.committed_heat, s.status.opened_cells, s.status.closed_cells}) w.u64(v);
    for (const auto v : {s.status.maximum_relative_mass_error, s.status.maximum_relative_energy_error, s.status.space_sink_kg,
                         s.status.injected_kg, s.status.extracted_kg, s.status.evaporated_kg, s.status.condensed_kg}) w.f64(v);
    w.u32(static_cast<std::uint32_t>(transfers.size())); w.raw(transfers.data(), transfers.size() * sizeof(MAOniColonyTransfer));
    w.u32(static_cast<std::uint32_t>(heat.size())); w.raw(heat.data(), heat.size() * sizeof(MAOniColonyHeat));
    w.u32(static_cast<std::uint32_t>(terrain.size())); w.raw(terrain.data(), terrain.size() * sizeof(MAOniColonyTerrain));
    w.u32(static_cast<std::uint32_t>(freezes.size()));
    for (const auto& f : freezes) { w.u32(f.public_cell); w.u32(f.native_index); w.f64(f.mass_kg); }
    w.u64(saved_job_token); w.u32(static_cast<std::uint32_t>(saved_jobs.size()));
    for (const auto& job : saved_jobs) {
        w.u32(job.index); w.u64(job.token); w.u32(static_cast<std::uint32_t>(job.passives.size()));
        for (const auto& passive : job.passives) { w.u64(passive.identity); w.f64(passive.quantity); }
        if(saved_version>=9) {
            w.u32(job.moving_wire?static_cast<std::uint32_t>(job.moving_wire->size()):0);
            if(job.moving_wire)w.raw(job.moving_wire->data(),job.moving_wire->size());
        }
    }
    if (saved_version >= 10) {
        w.u32(s.germ_mode); w.u64(s.biology_frames);
        // One list in (cell, identity) order: a liquid-carried culture's clock
        // is saved under its carried identity, which follows every plain one.
        w.u32(static_cast<std::uint32_t>(s.clocks.size() + s.wet_clocks.size()));
        for (std::size_t dry = 0, wet = 0; dry < s.clocks.size() || wet < s.wet_clocks.size();) {
            const bool liquid = dry == s.clocks.size() || (wet < s.wet_clocks.size() && s.wet_clocks[wet].cell < s.clocks[dry].cell);
            const auto& held = liquid ? s.wet_clocks[wet++] : s.clocks[dry++];
            w.u32(static_cast<std::uint32_t>(held.cell)); w.u64(liquid ? held.identity | passive_liquid_carrier : held.identity);
            w.u8(held.clock.mode); w.u8(held.clock.ticks); w.f32(held.clock.residue);
        }
        w.u32(static_cast<std::uint32_t>(pending_germs.size()));
        for (const auto& g : pending_germs) { w.u32(g.public_cell); w.u32(g.germ); w.f64(g.change); }
        w.u32(static_cast<std::uint32_t>(s.accounts.size()));
        for (const auto& [identity, a] : s.accounts) {
            w.u64(identity);
            for (const auto x : {a.born, a.died, a.culled, a.moved, a.edited_in, a.edited_out}) w.ld(x);
        }
        w.f64(s.biology_error);
    }
    if(saved_version>=11) {
        const auto held=detail::encode_precision_inventory(s.precision);w.u32(static_cast<std::uint32_t>(held.size()));w.raw(held.data(),held.size());
    }
    if(saved_version>=15)w.u32(s.fluid_tick_stride);
    if(saved_version>=14) {
        require(!native_activity_capture_failed.load(std::memory_order_relaxed) && native_activity_ticket==0 && native_activity_inputs.transfers.empty() && native_activity_inputs.heat.empty() &&
            native_activity_inputs.terrain.empty() && native_activity_inputs.freezes.empty() && native_activity_inputs.germs.empty(),
            "Fence the native frame before saving activity inputs");
        w.u64(s.activity_sequence);w.u64(accepted_activity_sequence);w.u8(requested_activity_tiers?1:0);
        w.u8(pending_activity_mode?1:0);if(pending_activity_mode)w.u8(*pending_activity_mode?1:0);
        w.u32(static_cast<std::uint32_t>(s.biology_pending_s.size()));for(const auto x:s.biology_pending_s)w.f64(x);
        const auto cells=[&](const auto& values){w.u32(static_cast<std::uint32_t>(values.size()));for(const auto cell:values)w.u32(cell);};
        const auto packet=[&](const ActivityPacket& value) {
            w.u64(value.sequence);w.f64(value.seconds);cells(value.actors);cells(value.touched);
            for(const auto n:{value.cuts.transfers,value.cuts.heat,value.cuts.terrain,value.cuts.freezes,value.cuts.germs})w.u64(n);
        };
        w.u32(static_cast<std::uint32_t>(pending_activity.size()));for(const auto& value:pending_activity)packet(value);
        w.u8(lifecycle_activity?1:0);if(lifecycle_activity)packet(*lifecycle_activity);
        auto touches=native_activity_touches;
        if(native_activity_wake_all.load(std::memory_order_relaxed)) {
            touches.clear();touches.reserve(owned_count);
            for(std::size_t i=0;i<owned_count;++i)touches.push_back(static_cast<std::uint32_t>((geometry.offset_x+i%geometry.width)+(geometry.offset_y+i/geometry.width)*geometry.grid_width));
        }
        std::sort(touches.begin(),touches.end());touches.erase(std::unique(touches.begin(),touches.end()),touches.end());cells(touches);
    }
    std::vector<std::uint8_t> image;
    try { image = s.world->checkpoint(); }
    catch (const std::invalid_argument& error) {
        // Keep the rejected world untouched. Report the first bad clock
        // while the save still holds the owner lock and its exact snapshot.
        if (std::strcmp(error.what(), "Invalid saved game activity clock") != 0) throw;
        const auto clocks = s.world->game_activity();
        const auto& walls = s.world->state().grid.walls;
        const auto now = s.world->time_s();
        for (std::size_t i = 0; i < clocks.size(); ++i) {
            const auto& c = clocks[i];
            if (experimental::game_kernel::valid_activity_clock(c, now, !walls[i])) continue;
            char detail[384];
            std::snprintf(detail, sizeof detail,
                "%s at (%zu,%zu) frame %llu: time %a last %a pending %a next %a actors %d wall %u",
                error.what(), s.config.offset_x + i % s.config.width, s.config.offset_y + i / s.config.width,
                static_cast<unsigned long long>(s.status.completed_frames), now, c.last_activity_s,
                c.pending_s, c.next_remote_s, static_cast<int>(c.actors), static_cast<unsigned>(walls[i]));
            throw std::invalid_argument(detail);
        }
        throw;
    }
    w.u64(image.size()); w.raw(image.data(), image.size());
    const auto digest = hash_memory(w.bytes.data(), w.bytes.size());
    w.raw(digest.data(), digest.size());
    if(input_journal_file && input_journal_session==s.status.session) {
        std::fprintf(input_journal_file,"checkpoint %llu %s\n",static_cast<unsigned long long>(s.status.completed_frames),digest.c_str());
        std::fflush(input_journal_file);
    }
    checkpoint_callbacks_written=std::move(answered_requests);
    return std::move(w.bytes);
}
std::vector<MAOniColonyCallbackRecord> checkpoint_callbacks() {
    std::lock_guard lock(lifecycle); return checkpoint_callbacks_written;
}
void queue_replay_freezes(std::span<const ReplayFreeze> edits) {
    require(active(), "No colony owner is active");
    for (const auto& e : edits) { (void)rect_index(geometry, e.public_cell); require(std::isfinite(e.mass_kg) && e.mass_kg >= 0, "Invalid replayed freeze"); }
    std::lock_guard lock(inputs);
    for (const auto& e : edits) pending_freezes.push_back({e.public_cell, e.native_index, e.mass_kg});
}
void queue_replay_activity_native(std::uint64_t expected,std::uint64_t ticket,
    std::span<const MAOniColonyTransfer> transfers,std::span<const MAOniColonyHeat> heat,
    std::span<const MAOniColonyTerrain> terrain,std::span<const ReplayFreeze> freezes,
    std::span<const MAOniColonyGermEdit> germs,std::span<const std::uint32_t> touched) {
    std::lock_guard q(inputs);
    require(activity_owner.load(std::memory_order_acquire) && expected==activity_session && ticket>0,
        "Replay native activity needs its active session and ticket");
    require(native_activity_ticket==0 || native_activity_ticket==ticket,"Replay native activity ticket differs");
    native_activity_ticket=ticket;
    native_activity_inputs.transfers.insert(native_activity_inputs.transfers.end(),transfers.begin(),transfers.end());
    native_activity_inputs.heat.insert(native_activity_inputs.heat.end(),heat.begin(),heat.end());
    native_activity_inputs.terrain.insert(native_activity_inputs.terrain.end(),terrain.begin(),terrain.end());
    for(const auto& f:freezes)native_activity_inputs.freezes.push_back({f.public_cell,f.native_index,f.mass_kg});
    for(const auto& g:germs)native_activity_inputs.germs.push_back({g.public_cell,g.disease,g.change});
    native_activity_touches.insert(native_activity_touches.end(),touched.begin(),touched.end());
}
std::pair<std::uint32_t,std::uint64_t> callback_rebind_state() {
    std::lock_guard q(inputs); return {static_cast<std::uint32_t>(awaiting_rebind.size()),released_rebinds};
}
void rebind_callbacks(std::span<const MAOniColonyCallbackRebind> values) {
    { std::lock_guard lock(lifecycle); require(session && session->status.state==1,"Callback rebinding requires a healthy colony owner"); }
    std::lock_guard q(inputs); require(!awaiting_rebind.empty(),"No restored callback-owned request awaits rebinding");
    resolve_rebinds(values);
}
void restore(const MAOniColonyConfig& config, std::span<const MAOniColonyMaterial> materials, std::span<const std::uint8_t> image, std::uint64_t thread) {
    std::lock_guard lock(lifecycle);
    const ArithmeticScope arithmetic;
    validate(config);
#if defined(_WIN32)
    pin_worker_module();
#endif
    require(image.size() > 8 + 64, "Colony checkpoint is too small");
    const auto digest = hash_memory(image.data(), image.size() - 64);
    require(std::memcmp(digest.data(), image.data() + image.size() - 64, 64) == 0, "Colony checkpoint checksum differs");
    Reader r{image.first(image.size() - 64)};
    char head[8]; r.raw(head, 8); require(std::memcmp(head, magic, 8) == 0, "Unsupported colony checkpoint");
    const auto wrapper = r.u32();
    require((wrapper >= 6 && wrapper <= checkpoint_version) || wrapper == callback_wrapper_version, "Unsupported colony checkpoint");
    // Wrapper 13 encloses a base layout 8..12 and names its callback-owned requests.
    const auto version = wrapper == callback_wrapper_version ? r.u32() : wrapper;
    const std::uint32_t saved_requests = wrapper == callback_wrapper_version ? r.u32() : 0;
    require(wrapper != callback_wrapper_version || (version >= 8 && version <= checkpoint_version && version!=callback_wrapper_version && saved_requests > 0 &&
        saved_requests <= 1u << 20), "Invalid callback-owned request wrapper");
    MAOniColonyConfig saved{}; r.raw(&saved, sizeof(saved));
    require(std::memcmp(&saved, &config, sizeof(config)) == 0, "Colony checkpoint geometry or physics differs from the loaded game");
    require(((config.flags&MA_ONI_COLONY_GAME_ACTIVITY)!=0)==(version>=14),"Activity owner needs an integrated activity wrapper");
    const auto count = r.u32(); require(count == materials.size(), "Colony checkpoint catalogue differs from the running game");
    std::vector<MAOniColonyMaterial> stored(count); r.raw(stored.data(), count * sizeof(MAOniColonyMaterial));
    require(std::memcmp(stored.data(), materials.data(), count * sizeof(MAOniColonyMaterial)) == 0, "Colony checkpoint catalogue differs from the running game");
    auto next = std::make_unique<Session>();
    next->config = config; next->materials = std::move(stored); next->catalogue = catalogue_of(next->materials);
    next->conservative_liquid_boundary=version>=12;
    require(!next->conservative_liquid_boundary || (config.flags&MA_ONI_COLONY_GAME_KERNEL),
        "Conservative liquid boundaries need a game owner");
    const auto cells = r.u32(); require(cells == static_cast<std::size_t>(config.width) * config.height, "Colony checkpoint space mask differs");
    next->space.resize(cells); r.raw(next->space.data(), cells);
    require(r.u32() == cells, "Colony checkpoint blocking mask differs"); next->blocking.resize(cells); r.raw(next->blocking.data(), cells);
    require(!next->conservative_liquid_boundary ||
        std::all_of(next->blocking.begin(),next->blocking.end(),[](auto value){return value<=1;}),
        "Invalid saved liquid boundary mark");
    const auto entries = r.u32();
    for (std::uint32_t k = 0; k < entries; ++k) {
        ReservoirEntry e; e.region_cell = r.u64(); e.species = r.u64(); e.mass_kg = r.f64(); e.temperature_k = r.f64();
        require(e.species < next->catalogue->registry.size(), "Colony checkpoint reservoir names an unknown species"); next->reservoir.push_back(e);
    }
    const auto K = next->catalogue->registry.size(); auto& L = next->ledger;
    for (auto* v : {&L.initial, &L.injected, &L.extracted, &L.sunk, &L.converted}) { v->resize(K); for (auto& x : *v) x = r.ld(); }
    next->pairs = with_critical(*next->catalogue, mac_saturation_pairs(next->catalogue->registry, *next->catalogue->eos));
    for (auto* x : {&L.initial_energy, &L.heat, &L.energy_in, &L.energy_out, &L.energy_sunk}) *x = r.ld();
    L.trace.assign(K, 0);
    double trace_kg = 0, trace_j = 0;
    if (version >= 7) {
        for (auto& x : L.trace) x = r.ld();
        for (auto* x : {&L.energy_trace, &L.trace_momentum_x, &L.trace_momentum_y}) *x = r.ld();
        trace_kg = r.f64(); trace_j = r.f64();
    }
    MAOniColonyStatus saved_status{};
    for (auto* v : {&saved_status.completed_frames, &saved_status.substeps, &saved_status.rejected_attempts, &saved_status.committed_transfers,
                    &saved_status.committed_heat, &saved_status.opened_cells, &saved_status.closed_cells}) *v = r.u64();
    for (auto* v : {&saved_status.maximum_relative_mass_error, &saved_status.maximum_relative_energy_error, &saved_status.space_sink_kg,
                    &saved_status.injected_kg, &saved_status.extracted_kg, &saved_status.evaporated_kg, &saved_status.condensed_kg}) *v = r.f64();
    restore_phase_audit_scale(L, next->pairs, saved_status);
    const auto read_array = [&](auto& out) {
        const auto n = r.u32(); require(n <= 1u << 20, "Colony checkpoint holds too many queued inputs");
        out.resize(n); r.raw(out.data(), n * sizeof(out[0]));
    };
    std::vector<MAOniColonyTransfer> transfers; std::vector<MAOniColonyHeat> heat; std::vector<MAOniColonyTerrain> terrain; std::vector<Freeze> freezes;
    read_array(transfers); read_array(heat); read_array(terrain);
    // Callback-owned requests carry consecutive ordinals in queue order; any
    // other queued transfer is unanswered. Older wrappers never save one.
    std::vector<std::size_t> restored_requests;
    for (std::size_t i = 0; i < transfers.size(); ++i) {
        const auto& t = transfers[i];
        if (t.callback == -1 && (t.kind & MA_ONI_COLONY_CONSUMER) == 0) continue;
        require(wrapper == callback_wrapper_version && t.callback == static_cast<std::int32_t>(restored_requests.size()) &&
            ((t.kind & MA_ONI_COLONY_CONSUMER) == 0 || (t.kind & ~MA_ONI_COLONY_CONSUMER) != MA_ONI_COLONY_INJECT),
            "Invalid saved callback-owned request");
        restored_requests.push_back(i);
    }
    require(restored_requests.size() == saved_requests, "Saved callback-owned request count differs");
    freezes.resize(r.u32()); require(freezes.size() <= 1u << 20, "Colony checkpoint holds too many queued inputs");
    for (auto& f : freezes) { f.public_cell = r.u32(); f.native_index = r.u32(); f.mass_kg = r.f64(); }
    std::map<std::size_t,std::uint64_t> restored_tokens; std::map<std::uint64_t,PipeJob> restored_jobs; std::uint64_t restored_watermark=0;
    if (version>=8) {
        restored_watermark=r.u64(); const auto job_count=r.u32(); require(job_count<=transfers.size(),"Too many pending pipe jobs");
        std::size_t previous_index=0;
        for (std::uint32_t i=0;i<job_count;++i) {
            const auto index=r.u32(); const auto token=r.u64(); const auto n=r.u32();
            require(index<transfers.size() && (i==0 || index>previous_index) && token && token<=restored_watermark &&
                !restored_jobs.contains(token) && n<=65537 && n<=(r.bytes.size()-r.at)/16,"Invalid saved pipe job index/token/passives");
            previous_index=index; const auto& t=transfers[index]; (void)rect_index(config,t.public_cell);
            require(t.callback==-1 && t.disease==0 && t.disease_count==0 && t.radius<=64 &&
                std::isfinite(t.mass_kg) && t.mass_kg>=0 && std::isfinite(t.temperature_k) && t.temperature_k>=0 &&
                (t.kind==MA_ONI_COLONY_INJECT || t.kind==MA_ONI_COLONY_EXTRACT_GAS || t.kind==MA_ONI_COLONY_EXTRACT_LIQUID) &&
                (t.kind==MA_ONI_COLONY_INJECT || n==0),"Invalid saved pipe transfer");
            PipeJob job{t,{}}; job.passives.reserve(n); std::uint64_t previous=0;
            for (std::uint32_t j=0;j<n;++j) {
                const auto identity=r.u64(); const auto quantity=r.f64();
                require(identity>previous && std::isfinite(quantity) && quantity>0,"Invalid saved pipe passive quantity");
                previous=identity; job.passives.push_back({identity,quantity});
            }
            validate_passive_quantities(job.passives);
            if(version>=9) {
                const auto bytes=r.u32();require(bytes<=detail::maximum_parcel_wire_bytes && bytes<=r.bytes.size()-r.at,"Invalid saved moving payload size");
                if(bytes) {
                    const auto wire=r.bytes.subspan(r.at,bytes);const auto request=detail::decode_moving_parcels(wire);
                    for(const auto& item : request)(void)rect_index(config,item.public_cell);
                    require(t.kind==MA_ONI_COLONY_INJECT && t.mass_kg==0 && t.temperature_k==0 && t.radius==0 && job.passives.empty() &&
                        t.public_cell==request.front().public_cell && t.native_index==request.front().native_index,"Saved moving marker differs from payload");
                    job.moving_wire=std::make_shared<const std::vector<std::uint8_t>>(wire.begin(),wire.end());r.at+=bytes;
                }
            }
            restored_tokens.emplace(index,token); restored_jobs.emplace(token,std::move(job));
        }
    }
    std::vector<GermEdit> restored_germs;
    if (version >= 10) {
        next->germ_mode = r.u32(); require((next->germ_mode == 1 || (version>=11 && next->germ_mode==0)), "Unsupported saved world germ mode");
        require(next->germ_mode==0 || !disease_table.empty(), "This save evolves world germs and needs the game's disease table");
        next->biology_frames = r.u64();
        const auto clocks = r.u32(); require(clocks <= (r.bytes.size() - r.at) / 18, "Invalid saved germ clock count");
        next->clocks.reserve(clocks);
        std::pair<std::size_t, std::uint64_t> previous_key{0, 0};
        for (std::uint32_t k = 0; k < clocks; ++k) {
            const std::size_t cell = r.u32(); const auto identity = r.u64();
            biology::Clock clock; clock.mode = r.u8(); clock.ticks = r.u8(); clock.residue = r.f32();
            const std::pair key{cell, identity};
            const bool liquid = (identity & passive_carrier_mask) == passive_liquid_carrier;
            require(cell < cells && biology::disease_identity(plain_passive_identity(identity)) && (liquid || (identity & passive_carrier_mask) == 0) &&
                (k == 0 || key > previous_key) && clock.mode <= biology::expected_mode &&
                clock.ticks <= biology::maximum_ticks && std::isfinite(clock.residue) && std::abs(clock.residue) < 1 &&
                (clock.mode == biology::native_mode || clock.residue == 0), "Invalid saved germ clock");
            (liquid ? next->wet_clocks : next->clocks).push_back({cell, plain_passive_identity(identity), clock}); previous_key = key;
        }
        const auto germs = r.u32(); require(germs <= 1u << 20 && germs <= (r.bytes.size() - r.at) / 16, "Invalid saved germ edit count");
        for (std::uint32_t k = 0; k < germs; ++k) {
            GermEdit g; g.public_cell = r.u32(); g.germ = r.u32(); g.change = r.f64();
            (void)rect_index(config, g.public_cell);
            require(biology::disease_identity(g.germ) && std::isfinite(g.change) && g.change != 0, "Invalid saved germ edit");
            restored_germs.push_back(g);
        }
        const auto identities = r.u32(); require(identities <= 256, "Invalid saved germ account count");
        std::uint64_t previous_identity = 0;
        for (std::uint32_t k = 0; k < identities; ++k) {
            const auto identity = r.u64();
            require(biology::disease_identity(identity) && identity > previous_identity, "Invalid saved germ account identity");
            biology::Account a;
            for (auto* x : {&a.born, &a.died, &a.culled, &a.moved, &a.edited_in, &a.edited_out}) { *x = r.ld(); require(std::isfinite(static_cast<double>(*x)), "Invalid saved germ account"); }
            next->accounts.emplace(identity, a); previous_identity = identity;
        }
        next->biology_error = r.f64(); require(std::isfinite(next->biology_error) && next->biology_error >= 0, "Invalid saved germ audit");
    }
    if(version>=11) {
        const auto length=r.u32();require(length<=r.bytes.size()-r.at,"Truncated precision inventory");
        next->precision=detail::decode_precision_inventory(r.bytes.subspan(r.at,length));r.at+=length;next->precision_used=true;
        for(const auto& held:next->precision) {
            const auto source=rect_index(config,held.source),anchor=rect_index(config,held.anchor);
            const auto distance=std::abs(static_cast<long long>(source%config.width)-static_cast<long long>(anchor%config.width))+
                std::abs(static_cast<long long>(source/config.width)-static_cast<long long>(anchor/config.width));
            require(distance<=held.radius && next->catalogue->has_native(held.native_index) &&
                next->catalogue->materials[next->catalogue->species_of_native(held.native_index)].game.gas &&
                (config.flags&MA_ONI_COLONY_GAME_KERNEL),"Invalid precision inventory provenance");
            const auto& material=next->catalogue->eos->reference().materials()[next->catalogue->species_of_native(held.native_index)];
            require(held.temperature_k>=material.minimum_temperature_k && held.temperature_k<=material.maximum_temperature_k,
                "Invalid precision material temperature");
        }
    }
    std::deque<ActivityPacket> restored_activity;std::optional<ActivityPacket> restored_lifecycle;
    std::optional<bool> restored_mode;bool restored_requested=false;std::uint64_t restored_activity_sequence=0;
    std::vector<std::uint32_t> restored_touches;
    if(version>=15) {
        next->fluid_tick_stride=r.u32();
        require(sampled_fluid_stride(next->fluid_tick_stride),"Invalid saved fluid update interval");
    }
    if(version>=14) {
        next->activity_sequence=r.u64();restored_activity_sequence=r.u64();
        require(restored_activity_sequence>=next->activity_sequence && restored_activity_sequence<UINT64_MAX,"Invalid activity sequence watermark");
        const auto boolean=[&] {const auto value=r.u8();require(value<=1,"Invalid activity policy flag");return value!=0;};
        restored_requested=boolean();if(boolean())restored_mode=boolean();
        const auto elapsed=r.u32();require(elapsed==0 || elapsed==cells,"Invalid biology activity clock count");
        next->biology_pending_s.resize(elapsed);for(auto& x:next->biology_pending_s) {
            x=r.f64();require(std::isfinite(x) && x>=0 && x<static_cast<double>(biology::frame_seconds) && !std::signbit(x),"Invalid biology activity clock");
        }
        const auto read_cells=[&] {
            const auto n=r.u32();require(n<=cells && n<=(r.bytes.size()-r.at)/4,"Invalid activity cell count");
            std::vector<std::uint32_t> values;values.reserve(n);
            for(std::uint32_t i=0;i<n;++i){const auto cell=r.u32();(void)rect_index(config,cell);
                require(i==0 || cell>values.back(),"Activity cells must be sorted and unique");values.push_back(cell);}
            return values;
        };
        const auto packet=[&] {
            ActivityPacket value;value.claimed=false;value.sequence=r.u64();value.seconds=r.f64();value.actors=read_cells();value.touched=read_cells();
            std::size_t* cut[]{&value.cuts.transfers,&value.cuts.heat,&value.cuts.terrain,&value.cuts.freezes,&value.cuts.germs};
            const std::size_t limit[]{transfers.size(),heat.size(),terrain.size(),freezes.size(),restored_germs.size()};
            for(std::size_t i=0;i<5;++i){const auto n=r.u64();require(n<=limit[i],"Activity input cut exceeds queue");*cut[i]=static_cast<std::size_t>(n);}
            return value;
        };
        const auto packets=r.u32();require(packets<=1024 && restored_activity_sequence-next->activity_sequence==packets,"Invalid pending activity sequence count");
        InputCuts previous{};
        for(std::uint32_t i=0;i<packets;++i) {
            auto value=packet();require(value.sequence==next->activity_sequence+i+1 && std::isfinite(value.seconds) && value.seconds>0 && value.seconds<=1 &&
                value.cuts.transfers>=previous.transfers && value.cuts.heat>=previous.heat && value.cuts.terrain>=previous.terrain &&
                value.cuts.freezes>=previous.freezes && value.cuts.germs>=previous.germs,"Invalid pending activity packet");
            previous=value.cuts;restored_activity.push_back(std::move(value));
        }
        if(boolean()){restored_lifecycle=packet();require(restored_lifecycle->sequence==0 && restored_lifecycle->seconds==0 &&
            restored_lifecycle->cuts.transfers==0 && restored_lifecycle->cuts.heat==0 && restored_lifecycle->cuts.terrain==0 &&
            restored_lifecycle->cuts.freezes==0 && restored_lifecycle->cuts.germs==0,"Invalid lifecycle activity census");}
        restored_touches=read_cells();
    }
    const auto physical = r.u64(); require(physical == r.bytes.size() - r.at, "Colony checkpoint physical image length differs");
    // The restored world is exactly the saved one: the adapter checks that
    // it encodes to the saved image. A profile-12 colony saved before germs
    // had carriers therefore keeps its plain germs here, and the first germ
    // stage gives them to a phase their cell holds (evolve_germs).
    next->world = std::make_shared<const MacClosedWorld>(MacClosedWorld::from_checkpoint(next->catalogue->registry, next->catalogue->eos,
        r.bytes.subspan(r.at, static_cast<std::size_t>(physical))));
    require(((config.flags&MA_ONI_COLONY_GAME_KERNEL)!=0)==(next->world->settings().numerical_kernel==MacNumericalKernel::game),"Saved core kernel differs from saved colony flags");
    require(((config.flags&MA_ONI_COLONY_GAME_ACTIVITY)!=0)==mac_game_activity_profile(next->world->settings().game_profile),
        "Saved activity core differs from owner integration");
    if(version>=14) {
        const bool effective=restored_mode.value_or(next->world->settings().game.activity_tiers);
        require(restored_requested==effective,"Saved activity requested policy differs");
        if(effective)for(const auto& value:restored_activity)require(value.seconds==static_cast<double>(.2f),"Saved adaptive frame has an unsupported timestep");
    }
    activate(std::move(next), thread);
    // Ledger bounds and counters continue from the saved session.
    auto& st = session->status;
    st.completed_frames = saved_status.completed_frames; st.substeps = saved_status.substeps; st.rejected_attempts = saved_status.rejected_attempts;
    st.committed_transfers = saved_status.committed_transfers; st.committed_heat = saved_status.committed_heat;
    st.maximum_relative_mass_error = saved_status.maximum_relative_mass_error; st.maximum_relative_energy_error = saved_status.maximum_relative_energy_error;
    st.space_sink_kg = saved_status.space_sink_kg; st.injected_kg = saved_status.injected_kg; st.extracted_kg = saved_status.extracted_kg;
    st.opened_cells = saved_status.opened_cells; st.closed_cells = saved_status.closed_cells;
    st.evaporated_kg = saved_status.evaporated_kg; st.condensed_kg = saved_status.condensed_kg;
    st.trace_sink_kg = trace_kg; st.trace_sink_j = trace_j;
    {
        std::lock_guard q(inputs);
        pending_transfers = std::move(transfers); pending_heat = std::move(heat); paused_heat_retries=0; pending_terrain = std::move(terrain); pending_freezes = std::move(freezes);
        pending_germs = std::move(restored_germs);
        if(version>=14){pending_activity=std::move(restored_activity);lifecycle_activity=std::move(restored_lifecycle);
            pending_activity_mode=restored_mode;requested_activity_tiers=restored_requested;accepted_activity_sequence=restored_activity_sequence;
            native_activity_touches=std::move(restored_touches);}
        pending_job_tokens=std::move(restored_tokens); pipe_jobs=std::move(restored_jobs); accepted_job_token=restored_watermark;
        awaiting_rebind=std::move(restored_requests); released_rebinds=0;
        // Pending durable jobs must publish full outcomes even before the
        // managed client has finished rebuilding its port objects.
        precise_receipts_enabled=!pipe_jobs.empty();moving_protocol_used=version>=9;
        // A wall queued to open is opening, as before the save.
        for (const auto& e : pending_terrain) if (e.kind == MA_ONI_COLONY_OPEN && !(config.flags&MA_ONI_COLONY_GAME_ACTIVITY)) {
            std::uint8_t closed = 0; owned[rect_index(geometry, e.public_cell)].compare_exchange_strong(closed, 3, std::memory_order_relaxed);
        }
    }
    publish(*session);
}
}
