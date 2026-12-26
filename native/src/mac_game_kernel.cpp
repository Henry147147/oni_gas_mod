// Opt-in game kernel. Its dense owner bridge is temporary; physical stages
// operate on sparse fields and never call the reference evolution solver.
#include "mac_hypot.hpp"
#include "mac_game/tick.hpp"
#include "mac_game/regional_tick.hpp"
#include "mac_game/activity.hpp"
#include "mac_game_bridge.hpp"
#include "mixed_atmospheres/mac_kernel.hpp"
#include <cmath>
#include <numeric>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace ma::experimental {
namespace {
namespace k = game_kernel;
// Profile 12's thin-gas drag (user decision 2026-11-05): faces lighter than
// 1 g feel an implicit drag at the rate (1/10 ms)(1 g/I - 1).
constexpr double thin_gas_drag_mass_kg = 1e-3, thin_gas_drag_time_s = 1e-2;
void require(bool yes, const char *message) {
  if (!yes)
    throw std::invalid_argument(message);
}
std::vector<k::Species> table(const SpeciesRegistry &registry,
                              const FluidThermodynamics &eos, double ratio,
                              MacGameLiquidLaw law = MacGameLiquidLaw::linear) {
  std::vector<k::Species> result(registry.size());
  for (const auto &m : eos.reference().materials()) {
    const auto key = registry.index(m.id);
    auto &s = result[key];
    s.gas = m.phase == ReferencePhase::ideal_gas;
    s.positive_liquid = !s.gas && law == MacGameLiquidLaw::positive_segments;
    s.liquid_group = registry[key].liquid_phase_group;
    s.molar_mass = m.molar_mass_kg_per_mol;
    s.cv = m.cv_j_per_kg_k;
    s.offset = m.energy_offset_j_per_kg;
    s.entropy_offset = m.entropy_offset_j_per_kg_k;
    s.rho0 = m.zero_pressure_density_kg_per_m3;
    s.stiffness = m.reference_bulk_modulus_pa * ratio;
    // An ideal gas is admitted at any positive temperature: a light gas
    // expanding into vacuum can cool below the catalogue's 1 K floor along
    // its own isentrope (hydrogen's game data give it gamma 4.44). Positive
    // thermal energy still guards the reading. Liquids keep the floor. The
    // reference material, and so the saved EOS identity, is unchanged.
    s.minimum_temperature = s.gas ? 0 : m.minimum_temperature_k;
    s.maximum_temperature = m.maximum_temperature_k;
    s.conductivity = registry[key].conductivity;
  }
  return result;
}
k::Totals dense_totals(const MacTransportState &, std::size_t, double,
                       mac_kernel::Pool *pool = nullptr);
std::pair<std::size_t, std::size_t> endpoints(const MacGrid &, bool, std::size_t);
std::array<std::size_t, 2> cell_faces(const MacGrid &, std::size_t, bool);

// Fixed chunks of cells for the conversions below, on the pool if any.
constexpr std::size_t conversion_chunk = 1024;
void chunks(mac_kernel::Pool *pool, std::size_t cells,
            const std::function<void(std::size_t, std::size_t, std::size_t)> &job) {
  const auto count = (cells + conversion_chunk - 1) / conversion_chunk;
  const auto run = [&](std::size_t chunk) {
    job(chunk, chunk * conversion_chunk,
        std::min(cells, (chunk + 1) * conversion_chunk));
  };
  if (pool)
    pool->run(count, run);
  else
    for (std::size_t chunk = 0; chunk < count; ++chunk)
      run(chunk);
}
// Dense cells to sparse fields: per-chunk counts, then each chunk fills its
// own slices.
// sparse()'s lists for each cell chunk, kept by chunk serial and cell stamp:
// a chunk whose serial is unchanged, or a cell whose stamp is, holds the values
// its lists were made from (the store is sealed when they are made), so they
// are its lists again (mac_cell_store.hpp).
struct SparseChunk {
  std::uint64_t serial = 0;
  std::vector<std::uint64_t> stamps; // per cell
  std::vector<double> energy;
  std::vector<std::size_t> mass_ends, passive_ends; // per cell, local
  std::vector<std::uint32_t> species;
  std::vector<double> mass;
  std::vector<std::uint64_t> passive_species;
  std::vector<double> passive_mass;
};
struct SparseCache {
  std::vector<SparseChunk> chunks;
  k::State spare;
};
static_assert(conversion_chunk == MacChunkStore<MacMaterialCell>::chunk_size,
              "A sparse conversion chunk is one cell chunk");
// sparse() for the game advance: chunks unchanged since the last call reuse
// their lists; others are read once. The result is sparse()'s.
k::State sparse_cached(const MacTransportState &state, SparseCache &cache,
                       mac_kernel::Pool *pool) {
  const auto N = state.cells.size();
  require(state.full_momentum_x.empty() && state.full_momentum_y.empty(),
          "Game kernel requires binary64 canonical momentum");
  const auto count = (N + conversion_chunk - 1) / conversion_chunk;
  require(state.cells.chunk_count() == count, "Game cell chunks differ");
  std::vector<SparseChunk> next(count);
  if (cache.chunks.size() != count) cache.chunks.assign(count, {});
  chunks(pool, N, [&](std::size_t chunk, std::size_t first, std::size_t end) {
    const auto serial = state.cells.chunk_serial(chunk);
    auto &entry = next[chunk];
    auto &old = cache.chunks[chunk];
    if (old.serial == serial) { entry = std::move(old); return; }
    const bool cells_known = old.serial != 0 && old.stamps.size() == end - first;
    entry.serial = serial;
    entry.stamps.reserve(end - first); entry.energy.reserve(end - first);
    entry.mass_ends.reserve(end - first); entry.passive_ends.reserve(end - first);
    for (std::size_t i = first; i < end; ++i) {
      const auto stamp = state.cells.cell_stamp(i);
      entry.stamps.push_back(stamp);
      if (cells_known && old.stamps[i - first] == stamp) {
        // An unchanged cell: its lists as they were.
        const auto n = i - first;
        const auto mass_from = n ? old.mass_ends[n - 1] : 0, passive_from = n ? old.passive_ends[n - 1] : 0;
        entry.energy.push_back(old.energy[n]);
        entry.species.insert(entry.species.end(), old.species.begin() + static_cast<std::ptrdiff_t>(mass_from),
                             old.species.begin() + static_cast<std::ptrdiff_t>(old.mass_ends[n]));
        entry.mass.insert(entry.mass.end(), old.mass.begin() + static_cast<std::ptrdiff_t>(mass_from),
                          old.mass.begin() + static_cast<std::ptrdiff_t>(old.mass_ends[n]));
        entry.mass_ends.push_back(entry.mass.size());
        entry.passive_species.insert(entry.passive_species.end(), old.passive_species.begin() + static_cast<std::ptrdiff_t>(passive_from),
                                     old.passive_species.begin() + static_cast<std::ptrdiff_t>(old.passive_ends[n]));
        entry.passive_mass.insert(entry.passive_mass.end(), old.passive_mass.begin() + static_cast<std::ptrdiff_t>(passive_from),
                                  old.passive_mass.begin() + static_cast<std::ptrdiff_t>(old.passive_ends[n]));
        entry.passive_ends.push_back(entry.passive_mass.size());
        continue;
      }
      const auto &cell = state.cells[i];
      require(cell.energy_remainder_j.is_zero(),
              "Game kernel requires binary64 primary energy");
      entry.energy.push_back(cell.mixture.energy);
      if (!cell.mixture.masses.implicit_zero()) {
        std::uint32_t key = 0;
        for (const double mass : static_cast<const std::vector<double> &>(cell.mixture.masses)) {
          if (mass > 0) { entry.species.push_back(key); entry.mass.push_back(mass); }
          ++key;
        }
      }
      entry.mass_ends.push_back(entry.mass.size());
      for (const auto &q : cell.passive_quantities) {
        entry.passive_species.push_back(q.identity);
        entry.passive_mass.push_back(q.quantity);
      }
      entry.passive_ends.push_back(entry.passive_mass.size());
    }
  });
  // From here on a write to any of these chunks gives it a new serial.
  state.cells.seal();
  std::vector<std::size_t> mass_start(count + 1), passive_start(count + 1);
  for (std::size_t chunk = 0; chunk < count; ++chunk) {
    mass_start[chunk + 1] = mass_start[chunk] + next[chunk].mass.size();
    passive_start[chunk + 1] = passive_start[chunk] + next[chunk].passive_mass.size();
  }
  // Refill the previous step's storage. Every element, including both
  // offset sentinels, is overwritten before use. Drop it on a size change.
  k::State result;
  if (cache.spare.energy.size() == N) result = std::move(cache.spare);
  result.energy.resize(N);
  result.jx = state.momentum_x;
  result.jy = state.momentum_y;
  result.masses.offsets.resize(N + 1);
  result.masses.species.resize(mass_start.back());
  result.masses.mass.resize(mass_start.back());
  result.passives.offsets.resize(N + 1);
  result.passives.species.resize(passive_start.back());
  result.passives.mass.resize(passive_start.back());
  result.masses.offsets[0] = result.passives.offsets[0] = 0;
  chunks(pool, N, [&](std::size_t chunk, std::size_t first, std::size_t end) {
    const auto &entry = next[chunk];
    std::copy(entry.energy.begin(), entry.energy.end(), result.energy.begin() + static_cast<std::ptrdiff_t>(first));
    std::copy(entry.species.begin(), entry.species.end(), result.masses.species.begin() + static_cast<std::ptrdiff_t>(mass_start[chunk]));
    std::copy(entry.mass.begin(), entry.mass.end(), result.masses.mass.begin() + static_cast<std::ptrdiff_t>(mass_start[chunk]));
    std::copy(entry.passive_species.begin(), entry.passive_species.end(), result.passives.species.begin() + static_cast<std::ptrdiff_t>(passive_start[chunk]));
    std::copy(entry.passive_mass.begin(), entry.passive_mass.end(), result.passives.mass.begin() + static_cast<std::ptrdiff_t>(passive_start[chunk]));
    for (std::size_t i = first; i < end; ++i) {
      result.masses.offsets[i + 1] = mass_start[chunk] + entry.mass_ends[i - first];
      result.passives.offsets[i + 1] = passive_start[chunk] + entry.passive_ends[i - first];
    }
  });
  cache.chunks = std::move(next);
  return result;
}
k::State sparse(const MacTransportState &state, mac_kernel::Pool *pool = nullptr) {
  const auto N = state.cells.size();
  k::State result;
  result.energy.resize(N);
  result.jx = state.momentum_x;
  result.jy = state.momentum_y;
  const auto count = (N + conversion_chunk - 1) / conversion_chunk;
  std::vector<std::size_t> mass_start(count + 1), passive_start(count + 1);
  const auto masses_of = [](const MacMaterialCell &cell) -> const std::vector<double> * {
    // Shared zero storage holds no constituent.
    return cell.mixture.masses.implicit_zero()
               ? nullptr
               : &static_cast<const std::vector<double> &>(cell.mixture.masses);
  };
  chunks(pool, N, [&](std::size_t chunk, std::size_t first, std::size_t end) {
    std::size_t masses = 0, passives = 0;
    for (std::size_t i = first; i < end; ++i) {
      const auto &cell = state.cells[i];
      require(cell.energy_remainder_j.is_zero(),
              "Game kernel requires binary64 primary energy");
      if (const auto *values = masses_of(cell))
        for (const double mass : *values)
          masses += mass > 0;
      passives += cell.passive_quantities.size();
    }
    mass_start[chunk + 1] = masses;
    passive_start[chunk + 1] = passives;
  });
  require(state.full_momentum_x.empty() && state.full_momentum_y.empty(),
          "Game kernel requires binary64 canonical momentum");
  for (std::size_t chunk = 0; chunk < count; ++chunk) {
    mass_start[chunk + 1] += mass_start[chunk];
    passive_start[chunk + 1] += passive_start[chunk];
  }
  result.masses.offsets.resize(N + 1);
  result.masses.species.resize(mass_start.back());
  result.masses.mass.resize(mass_start.back());
  result.passives.offsets.resize(N + 1);
  result.passives.species.resize(passive_start.back());
  result.passives.mass.resize(passive_start.back());
  result.masses.offsets[0] = result.passives.offsets[0] = 0;
  chunks(pool, N, [&](std::size_t chunk, std::size_t first, std::size_t end) {
    auto mass_at = mass_start[chunk], passive_at = passive_start[chunk];
    for (std::size_t i = first; i < end; ++i) {
      const auto &cell = state.cells[i];
      result.energy[i] = cell.mixture.energy;
      if (const auto *values = masses_of(cell)) {
        std::uint32_t key = 0;
        for (const double mass : *values) {
          if (mass > 0) {
            result.masses.species[mass_at] = key;
            result.masses.mass[mass_at] = mass;
            ++mass_at;
          }
          ++key;
        }
      }
      result.masses.offsets[i + 1] = mass_at;
      for (const auto &q : cell.passive_quantities) {
        result.passives.species[passive_at] = q.identity;
        result.passives.mass[passive_at] = q.quantity;
        ++passive_at;
      }
      result.passives.offsets[i + 1] = passive_at;
    }
  });
  return result;
}
// Whether dense()'s rebuild of cell i from `state` would give back `cell` bit
// for bit and in the same form: its energy; its masses (the shared zeros when
// the state lists none for it, otherwise `species` entries holding the listed
// masses and +0 elsewhere); no energy remainder; and its passives as listed.
bool same_rebuilt_cell(const MacMaterialCell &cell, const k::State &state,
                       std::size_t i, std::size_t species) {
  // Structured bindings also refuse a future unhandled cell field.
  const auto &[mixture, passives, remainder] = cell;
  const auto &[masses, energy] = mixture;
  const auto bits = [](double x) { return std::bit_cast<std::uint64_t>(x); };
  if (bits(energy) != bits(state.energy[i]) || bits(remainder.projected) != 0 ||
      bits(remainder.full.mantissa()) != 0 || !(remainder.full.exponent() == MacExponent{}))
    return false;
  if (masses.size() != species)
    return false;
  const auto from = state.masses.offsets[i], to = state.masses.offsets[i + 1];
  if (from == to) {
    if (!masses.implicit_zero())
      return false;
  } else {
    if (masses.implicit_zero())
      return false;
    const std::vector<double> &values = masses;
    auto at = from;
    for (std::size_t key = 0; key < species; ++key) {
      double expected = 0;
      if (at < to && state.masses.species[at] == key)
        expected = state.masses.mass[at++];
      if (bits(values[key]) != bits(expected))
        return false;
    }
    if (at != to)
      return false;
  }
  const bool listed = !state.passives.mass.empty();
  const auto first = listed ? state.passives.offsets[i] : 0, last = listed ? state.passives.offsets[i + 1] : 0;
  if (passives.size() != last - first)
    return false;
  for (auto a = first; a < last; ++a) {
    const auto &q = passives[a - first];
    if (q.identity != state.passives.species[a] || bits(q.quantity) != bits(state.passives.mass[a]))
      return false;
  }
  return true;
}
// Sparse fields back to dense cells. The full rebuild runs serially: on the
// pool, the cells' allocations in worker arenas made 12-thread frames about
// 3% slower. A partial rebuild (`rebuilt`) builds each cell chunk that holds
// rebuilt cells in one piece and may run a chunk a worker.
// Takes `state`'s face momenta (its other fields are only read).
MacTransportState dense(const MacTransportState &source, k::State &state,
                        std::size_t species,
                        const std::vector<k::Eos> &readings,
                        mac_kernel::Pool *pool = nullptr,
                        std::span<const std::uint8_t> rebuilt = {}) {
  MacTransportState result;
  result.grid = source.grid;
  result.momentum_x = std::move(state.jx);
  result.momentum_y = std::move(state.jy);
  result.occupied_volumes_m3.resize(state.energy.size());
  if (!rebuilt.empty() && source.cells.size() == state.energy.size()) {
    // Cells the interval did not rebuild keep their source values: share
    // the source's cell chunks and rewrite only the rebuilt cells (their
    // chunks alone are copied). Values are those of the full rebuild below.
    result.cells = source.cells;
    const auto &before = std::as_const(source).cells;
    // One job a cell chunk: a chunk with rebuilt cells is built directly
    // (MacChunkStore::rewrite_chunk), the others stay shared. A rebuilt cell
    // whose rebuild would give back the cell it was, bit for bit and in the
    // same form, is kept as it was (with its stamp), and a chunk all of whose
    // rebuilt cells are kept stays shared (with its serial): about half the
    // stepped cells of a large colony come out of an interval unchanged.
    chunks(pool, state.energy.size(), [&](std::size_t chunk, std::size_t first, std::size_t end) {
      std::array<std::uint8_t, conversion_chunk> fresh{};
      bool any = false;
      for (std::size_t i = first; i < end; ++i) {
        if (rebuilt[i]) {
          if (!same_rebuilt_cell(before[i], state, i, species)) { fresh[i - first] = 1; any = true; }
          result.occupied_volumes_m3[i] = readings[i].mass == 0 ? 0
                                          : readings[i].nR > 0
                                              ? result.grid.volume_m3()
                                              : readings[i].liquid_volume;
        } else
          result.occupied_volumes_m3[i] = source.occupied_volumes_m3.empty()
              ? (!source.grid.walls[i] && before[i].mixture.mass() > 0 ? source.grid.volume_m3() : 0)
              : source.occupied_volumes_m3[i];
      }
      if (!any)
        return;
      result.cells.rewrite_chunk(
          chunk, [&](std::size_t i) { return fresh[i - first] != 0; },
          [&](std::size_t i) {
            MacMaterialCell cell{MixtureInventory(species), {}, {}};
            cell.mixture.energy = state.energy[i];
            // The masses the full rebuild writes, held frozen so that later
            // copies of this cell's chunk share them; a cell with no
            // constituent keeps the shared zeros, as there.
            if (state.masses.offsets[i] < state.masses.offsets[i + 1]) {
              std::vector<double> masses(species, 0.0);
              for (std::size_t a = state.masses.offsets[i];
                   a < state.masses.offsets[i + 1]; ++a)
                masses[state.masses.species[a]] = state.masses.mass[a];
              cell.mixture.masses = MassStorage::frozen(std::move(masses));
            }
            if (!state.passives.mass.empty())
              for (std::size_t a = state.passives.offsets[i];
                   a < state.passives.offsets[i + 1]; ++a)
                cell.passive_quantities.push_back(
                    {state.passives.species[a], state.passives.mass[a]});
            return cell;
          });
    });
    return result;
  }
  result.cells.resize(state.energy.size());
  chunks(pool, state.energy.size(), [&](std::size_t, std::size_t first, std::size_t end) {
    for (std::size_t i = first; i < end; ++i) {
      auto &cell = result.cells[i];
      if (!rebuilt.empty() && !rebuilt[i]) {
        // Structured bindings also refuse a future unhandled cell field.
        const auto& [mixture, passives, remainder] = source.cells[i];
        const auto& [masses, energy] = mixture;
        cell.mixture.masses = masses.immutable_snapshot_copy();
        cell.mixture.energy = energy;
        cell.passive_quantities = passives;
        cell.energy_remainder_j = remainder;
        result.occupied_volumes_m3[i] = source.occupied_volumes_m3.empty()
            ? (!source.grid.walls[i] && cell.mixture.mass() > 0 ? source.grid.volume_m3() : 0)
            : source.occupied_volumes_m3[i];
        continue;
      }
      cell.mixture = MixtureInventory(species);
      cell.mixture.energy = state.energy[i];
      for (std::size_t a = state.masses.offsets[i];
           a < state.masses.offsets[i + 1]; ++a)
        cell.mixture.masses[state.masses.species[a]] = state.masses.mass[a];
      if (!state.passives.mass.empty())
        for (std::size_t a = state.passives.offsets[i];
             a < state.passives.offsets[i + 1]; ++a)
          cell.passive_quantities.push_back(
              {state.passives.species[a], state.passives.mass[a]});
      result.occupied_volumes_m3[i] = readings[i].mass == 0 ? 0
                                      : readings[i].nR > 0
                                          ? result.grid.volume_m3()
                                          : readings[i].liquid_volume;
    }
  });
  return result;
}
void fill_trace(MacTraceSinkReport &out, const std::vector<double> &species,
                double internal, double kinetic, double potential, double x,
                double y,
                const std::vector<std::pair<std::uint64_t, double>> &passives) {
  out.mass_kg.resize(species.size());
  for (std::size_t key = 0; key < species.size(); ++key)
    out.mass_kg[key] = MacScaled::from_double(species[key]);
  out.internal_energy_j = MacEnergy::from_double(internal);
  out.kinetic_energy_j = MacEnergy::from_double(kinetic);
  out.potential_energy_j = MacEnergy::from_double(potential);
  out.momentum_x = MacScaled::from_double(x);
  out.momentum_y = MacScaled::from_double(y);
  for (const auto &[id, value] : passives)
    if (value != 0)
      out.passives.push_back({id, value});
}
bool same_settings(const MacGameSettings &a, const MacGameSettings &b) {
  if (a.liquid_law != b.liquid_law ||
      a.pressure_maximum_iterations != b.pressure_maximum_iterations ||
      a.heat_maximum_iterations != b.heat_maximum_iterations ||
      a.liquid_stiffness_ratio != b.liquid_stiffness_ratio ||
      a.flow_parts != b.flow_parts ||
      a.pressure_relative_tolerance != b.pressure_relative_tolerance ||
      a.gas_heat_mixing != b.gas_heat_mixing ||
      a.sharpen_liquid_interfaces != b.sharpen_liquid_interfaces ||
      a.interface_detail_fraction != b.interface_detail_fraction ||
      a.phase_relaxation_time_s != b.phase_relaxation_time_s ||
      a.phase_rule != b.phase_rule ||
      a.activity_tiers != b.activity_tiers || a.activity_hold_s != b.activity_hold_s ||
      a.activity_pause_s != b.activity_pause_s ||
      a.saturation_pairs.size() != b.saturation_pairs.size())
    return false;
  for (std::size_t i = 0; i < a.saturation_pairs.size(); ++i) {
    const auto &x = a.saturation_pairs[i];
    const auto &y = b.saturation_pairs[i];
    if (x.liquid != y.liquid || x.vapour != y.vapour ||
        x.critical_temperature_k != y.critical_temperature_k)
      return false;
  }
  return true;
}
} // namespace
void MacGameSettings::validate() const {
  require((liquid_law == MacGameLiquidLaw::linear ||
               liquid_law == MacGameLiquidLaw::positive_segments) &&
              pressure_maximum_iterations > 0 && pressure_maximum_iterations <= 65536 &&
              heat_maximum_iterations > 0 && heat_maximum_iterations <= 65536 &&
              std::isfinite(liquid_stiffness_ratio) && liquid_stiffness_ratio > 0 &&
              liquid_stiffness_ratio <= 1 && flow_parts > 0 &&
              flow_parts <= 16 && std::isfinite(pressure_relative_tolerance) &&
              pressure_relative_tolerance > 0 &&
              pressure_relative_tolerance <= .01 &&
              std::isfinite(gas_heat_mixing) && gas_heat_mixing >= 0 &&
              gas_heat_mixing <= 64 &&
              std::isfinite(interface_detail_fraction) &&
              interface_detail_fraction >= 0 && interface_detail_fraction < 1 &&
              std::isfinite(phase_relaxation_time_s) &&
              phase_relaxation_time_s > 0 && phase_relaxation_time_s <= 1000 &&
              (phase_rule == MacPhaseRule::equilibrium ||
               phase_rule == MacPhaseRule::boil_only) &&
              std::isfinite(activity_hold_s) && activity_hold_s > 0 &&
              std::isfinite(activity_pause_s) && activity_pause_s >= activity_hold_s &&
              saturation_pairs.size() <= 65536,
          "Invalid saved game-kernel options");
  for (const auto &pair : saturation_pairs)
    require(pair.liquid != pair.vapour &&
                std::isfinite(pair.critical_temperature_k) &&
                pair.critical_temperature_k > 0,
            "Invalid saved game saturation pair");
}
ReferenceEquilibriumState
MacGameKernelAccess::reading(const MacClosedWorld &world,
                             const MacMaterialCell &cell) {
  ReferenceEquilibriumState out;
  reading_into(world, cell, out, false);
  return out;
}
void MacGameKernelAccess::reading_into(const MacClosedWorld &world,
                                       const MacMaterialCell &cell,
                                       ReferenceEquilibriumState &out,
                                       bool presentation) {
  struct Cache {
    std::shared_ptr<const FluidThermodynamics> eos;
    SpeciesRegistry registry;
    double ratio = 0;
    MacGameLiquidLaw law = MacGameLiquidLaw::linear;
    std::vector<k::Species> species;
    std::vector<std::size_t> profile_keys;
    bool profile_order = false;
  };
  thread_local Cache cache;
  // Registry copies share immutable definitions until a writer detaches.
  // Retain the list to keep its identity valid across worlds and reads.
  if (cache.eos != world.thermodynamics_ ||
      cache.ratio != world.settings_.game.liquid_stiffness_ratio ||
      cache.law != world.settings_.game.liquid_law ||
      &cache.registry.all() != &world.registry_.all()) {
    Cache next;
    next.registry = world.registry_;
    next.eos = world.thermodynamics_;
    next.ratio = world.settings_.game.liquid_stiffness_ratio;
    next.law = world.settings_.game.liquid_law;
    next.species = table(world.registry_, *next.eos, next.ratio, next.law);
    next.profile_keys.reserve(next.eos->reference().materials().size());
    next.profile_order = next.eos->reference().materials().size() == next.species.size();
    for (const auto &m : next.eos->reference().materials()) {
      const auto key = world.registry_.index(m.id);
      next.profile_order = next.profile_order && key == next.profile_keys.size();
      next.profile_keys.push_back(key);
    }
    cache = std::move(next);
  }
  const auto &species = cache.species;
  // Presentation skips specific energies, so an absent species contributes
  // only +0 partial volume. Keep every nonzero mass in registry order, even
  // invalid entries (the evaluator rejects them). Larger mixtures, reordered
  // profiles and full readings retain the dense path.
  const std::vector<double> &masses = cell.mixture.masses;
  std::array<std::size_t, 16> present;
  std::size_t count = 0;
  bool sparse = presentation && cache.profile_order && masses.size() == species.size();
  if (sparse)
    for (std::size_t k = 0; k < masses.size(); ++k) {
      if (masses[k] == 0) continue;
      if (count == present.size()) { sparse = false; break; }
      present[count++] = k;
    }
  const auto e = sparse
      ? k::evaluate_selected(species, count, [&](auto i) { return present[i]; },
                             [&](auto i) { return masses[present[i]]; },
                             cell.mixture.energy, world.state().grid.volume_m3())
      : k::evaluate(species, masses, cell.mixture.energy, world.state().grid.volume_m3());
  // Start from a default state, keeping out's vector storage.
  auto partial = std::move(out.partial_volumes_m3);
  auto specific = std::move(out.specific_internal_energies_j_per_kg);
  out = ReferenceEquilibriumState{};
  out.partial_volumes_m3 = std::move(partial);
  out.specific_internal_energies_j_per_kg = std::move(specific);
  out.temperature_k = e.temperature;
  out.mechanical_pressure_pa = e.pressure;
  out.gas_pressure_pa = e.nR > 0 ? e.pressure : 0;
  out.gas_volume_m3 = e.gas_volume;
  out.liquid_volume_m3 = e.liquid_volume;
  out.vacuum_volume_m3 =
      e.nR > 0 ? 0
               : std::max(0., world.state().grid.volume_m3() - e.liquid_volume);
  out.reference_energy_j = e.offset;
  out.thermal_energy_j = e.capacity * e.temperature;
  out.elastic_energy_j = e.elastic_energy;
  out.intrinsic_heat_capacity_j_per_k =
      out.equilibrium_heat_capacity_at_cell_volume_j_per_k = e.capacity;
  out.has_gas = e.nR > 0;
  out.has_vacuum = out.vacuum_volume_m3 > 0;
  out.partial_volumes_m3.assign(species.size(), 0.);
  if (presentation) out.specific_internal_energies_j_per_kg.clear();
  else out.specific_internal_energies_j_per_kg.assign(species.size(), 0.);
  const std::span<const std::size_t> keys = sparse
      ? std::span<const std::size_t>(present.data(), count)
      : std::span<const std::size_t>(cache.profile_keys);
  for (std::size_t i = 0; i < keys.size(); ++i) {
    const auto key = keys[i], profile = sparse ? key : i;
    const auto &s = species[key];
    const auto mass = masses[key];
    out.partial_volumes_m3[profile] =
        mass == 0 ? 0
        : s.gas   ? mass * k::R / s.molar_mass * e.temperature / e.pressure
                  : mass / s.rho0 * k::liquid_volume_fraction(s,e.pressure);
    if (!presentation)
      out.specific_internal_energies_j_per_kg[profile] =
          s.offset + s.cv * e.temperature +
          (s.gas ? 0 : k::liquid_specific_elastic(s,e.pressure));
  }
  if (!presentation) out.entropy_j_per_k = k::entropy(species, cell.mixture.masses, e);
}
void MacClosedWorld::cell_presentation(std::size_t cell, ReferenceEquilibriumState &out) const {
  if (settings_.numerical_kernel == MacNumericalKernel::game)
    MacGameKernelAccess::reading_into(*this, state().cells.at(cell), out, true);
  else
    out = thermodynamics_->evaluate(state().cells.at(cell).mixture, mac_material_volume(state(), cell));
}
ReferenceEquilibriumState MacClosedWorld::cell_reading(std::size_t cell) const {
  if (settings_.numerical_kernel == MacNumericalKernel::game)
    return MacGameKernelAccess::reading(*this, state().cells.at(cell));
  return thermodynamics_->evaluate(state().cells.at(cell).mixture,
                                   mac_material_volume(state(), cell));
}
void MacGameKernelAccess::initialize(const SpeciesRegistry &registry,
                                     const FluidThermodynamics &eos,
                                     MacTransportState &state,
                                     std::span<const double> temperatures,
                                     const MacClosedSettings &settings) {
  require(temperatures.size() == state.cells.size(),
          "Game import temperature shape differs");
  const auto species =
      table(registry, eos, settings.game.liquid_stiffness_ratio, settings.game.liquid_law);
  state.occupied_volumes_m3.assign(state.cells.size(), 0);
  for (std::size_t i = 0; i < state.cells.size(); ++i) {
    auto &cell = state.cells[i];
    if (state.grid.walls[i] || cell.mixture.mass() == 0) {
      require(cell.mixture.mass() == 0, "Game wall contains material");
      cell.mixture.energy = 0;
      cell.energy_remainder_j = {};
      continue;
    }
    const double T = temperatures[i];
    require(std::isfinite(T) && T > 0, "Invalid game import temperature");
    double capacity = 0, offset = 0, nR = 0, volume = 0, compliance = 0;
    for (std::size_t key = 0; key < species.size(); ++key) {
      const double mass = cell.mixture.masses[key];
      if (mass == 0)
        continue;
      const auto &s = species[key];
      capacity += mass * s.cv;
      offset += mass * s.offset;
      if (s.gas)
        nR += mass * k::R / s.molar_mass;
      else {
        const double nominal = mass / s.rho0;
        volume += nominal;
        compliance += nominal / s.stiffness;
      }
    }
    double pressure = 0;
    if (nR > 0) {
      const double b = state.grid.volume_m3() - volume, c = nR * T;
      if (compliance == 0)
        pressure = c / state.grid.volume_m3();
      else {
        const double d =
            ma::rounded_hypot(b, 2 * std::sqrt(compliance) * std::sqrt(c));
        pressure = b >= 0 ? 2 * c / (b + d) : (d - b) / (2 * compliance);
      }
    } else if (volume > state.grid.volume_m3())
      pressure = (volume - state.grid.volume_m3()) / compliance;
    double elastic=.5*compliance*pressure*pressure;
    bool extended=false;
    for(std::size_t key=0;key<species.size();++key)if(cell.mixture.masses[key]>0&&!species[key].gas&&species[key].positive_liquid)extended=extended||pressure>=.5*species[key].stiffness;
    if(extended){
      const auto each=[&](auto emit){for(std::size_t key=0;key<species.size();++key)if(cell.mixture.masses[key]>0&&!species[key].gas)emit(cell.mixture.masses[key]/species[key].rho0,species[key].stiffness);};
      const auto root=k::positive_liquid::pressure(state.grid.volume_m3(),0,0,nR*T,true,pressure,each);
      pressure=root.pressure;elastic=.5*root.coefficients.c*pressure*pressure+root.coefficients.d;
    }
    cell.mixture.energy=offset+capacity*T+elastic;
    cell.energy_remainder_j = {};
    const auto e = k::evaluate(species, cell.mixture.masses,
                               cell.mixture.energy, state.grid.volume_m3());
    state.occupied_volumes_m3[i] =
        e.nR > 0 ? state.grid.volume_m3() : e.liquid_volume;
  }
}
MacClosedWorld MacClosedWorld::game_colony(
    SpeciesRegistry registry, std::shared_ptr<const FluidThermodynamics> eos,
    MacTransportState state, std::span<const double> temperatures,
    MacClosedSettings settings) {
  require(settings.numerical_kernel == MacNumericalKernel::game &&
              eos != nullptr,
          "Game import requires its explicit saved kernel");
  MacGameKernelAccess::initialize(registry, *eos, state, temperatures,
                                  settings);
  return MacClosedWorld(std::move(registry), std::move(eos), std::move(state),
                        std::move(settings));
}
MacFaceInertias MacGameKernelAccess::inertias(const SpeciesRegistry &registry,
                                              const MacTransportState &state) {
  mac_kernel::Grid grid(state.grid);
  require(state.cells.size() == grid.N && state.momentum_x.size() == grid.NX &&
              state.momentum_y.size() == grid.NY,
          "Game primary shape differs from grid");
  std::vector<double> mass(grid.N);
  for (std::size_t i = 0; i < grid.N; ++i) {
    const auto &cell = state.cells[i];
    cell.mixture.validate(registry);
    validate_passive_quantities(cell.passive_quantities);
    mass[i] = cell.mixture.mass();
    if (grid.wall[i] || mass[i] == 0)
      require(mass[i] == 0 && cell.mixture.energy == 0 &&
                  cell.passive_quantities.empty(),
              "Game solid/vacuum contains fluid energy/passives");
  }
  const auto value = [&](auto i) {
    return i == mac_kernel::none ? 0 : mass[i];
  };
  MacFaceInertias out;
  out.x.resize(grid.NX);
  out.y.resize(grid.NY);
  for (std::size_t f = 0; f < grid.NX; ++f)
    out.x[f] = .5 * (value(grid.xl[f]) + value(grid.xr[f]));
  for (std::size_t f = 0; f < grid.NY; ++f)
    out.y[f] = .5 * (value(grid.yl[f]) + value(grid.yr[f]));
  return out;
}
void MacGameKernelAccess::validate(const MacClosedWorld &world,
                                   MacTransportState &state) {
  require(!state.grid.periodic_x && !state.grid.periodic_y,
          "Game kernel requires impermeable nonperiodic boundaries");
  const auto species = table(world.registry_, *world.thermodynamics_,
                             world.settings_.game.liquid_stiffness_ratio, world.settings_.game.liquid_law);
  for (const auto &pair : world.settings_.game.saturation_pairs)
    require(pair.liquid < species.size() && pair.vapour < species.size() &&
                !species[pair.liquid].gas && species[pair.vapour].gas,
            "Game saturation pair disagrees with registry");
  (void)sparse(state);
  state.occupied_volumes_m3.assign(state.cells.size(), 0);
  for (std::size_t i = 0; i < state.cells.size(); ++i)
    if (!state.grid.walls[i]) {
      const auto e =
          k::evaluate(species, state.cells[i].mixture.masses,
                      state.cells[i].mixture.energy, state.grid.volume_m3());
      state.occupied_volumes_m3[i] = e.mass == 0 ? 0
                                     : e.nR > 0  ? state.grid.volume_m3()
                                                 : e.liquid_volume;
      if (e.mass == 0)
        require(state.cells[i].passive_quantities.empty(),
                "Game vacuum contains passives");
    }
}
MacClosedAdvance MacGameKernelAccess::advance(const MacClosedWorld &source,
                                              double seconds,
                                              std::size_t budget) {
  return advance_guarded(source, seconds, budget, {});
}
MacClosedAdvance MacGameKernelAccess::advance_guarded(
    const MacClosedWorld &source, double seconds, std::size_t budget,
    std::span<const std::uint8_t> liquid_blocked, MacGameFlowFrame frame) {
  require_mac_energy_environment();
  source.settings_.validate();
  require(liquid_blocked.empty() ||
              liquid_blocked.size() == source.state().cells.size(),
          "Owner liquid boundary shape differs");
  require(std::all_of(liquid_blocked.begin(), liquid_blocked.end(),
                      [](std::uint8_t v) { return v <= 1; }),
          "Invalid owner liquid boundary mark");
  require(std::isfinite(seconds) && seconds > 0 && seconds <= 10 &&
              budget > 0 && budget <= 65536,
          "Invalid game interval/budget");
  struct Cache {
    std::shared_ptr<const FluidThermodynamics> eos;
    MacGrid grid;
    MacGameSettings settings;
    unsigned threads = 0;
    bool conduction = true, closure = false, trace_heat = false, bounded = false, sized = false, carried = false, layered = false, convective = false, thin = false;
    std::unique_ptr<k::Tick> tick;
    std::unique_ptr<k::RegionalTick> regional;
    std::shared_ptr<k::RegionalExecutionHistory> regional_execution;
    SparseCache sparse;
    // The readings an activity advance writes for the cells it steps (see
    // `last` below), kept between advances: a fresh grid of default readings
    // cost about 2 ms a frame on a 256,000-cell map, and no entry is read
    // unless this advance wrote it.
    std::vector<k::Eos> readings;
  };
  thread_local Cache cache;
  // The saved clocks' checks (fixed blocks) and the clock steps (one region
  // a job) on the pool: the same verdicts and values.
  const auto activity_blocks = [](std::size_t blocks, const std::function<void(std::size_t)> &job) {
    mac_kernel::pool_for(mac_kernel_default_options().threads).run(blocks, job);
  };
  if (frame == MacGameFlowFrame::held) {
    // Actors, game inputs, and the remote-region clocks continue each tick.
    // The clock advances even when this interval transports no material.
    const auto& grid = source.state().grid;
    require(mac_game_activity_profile(source.settings_.game_profile), "Held fluid frame needs colony activity");
    k::validate_activity_in_blocks(activity_blocks, source.game_activity(), grid.walls.size(), source.time_s_, grid.walls);
    k::validate_activity_interval(seconds, source.settings_.maximum_timestep_s, budget);
    const auto& regions = k::cached_activity_regions(grid);
    auto clocks = k::copied_clocks(activity_blocks, source.game_activity());
    std::optional<k::Levelling> levelling;
    if (source.settings_.game_profile == MacGameProfile::game_kernel_thin_drag && source.settings_.game.activity_tiers)
      levelling.emplace(source.state(), source.registry_, *source.thermodynamics_, regions.cells.size());
    for (double elapsed = 0; elapsed < seconds;) {
      const double dt = std::min(seconds - elapsed, source.settings_.maximum_timestep_s);
      (void)k::activity_step_in(activity_blocks, grid, regions, clocks, source.settings_.game, source.time_s_ + elapsed, dt,
                            levelling ? &*levelling : nullptr);
      elapsed += dt;
    }
    MacClosedAdvance held{MacClosedWorld(MacClosedWorld::Derived{}, source, source.state_snapshot_), {}};
    held.world.game_totals_ = source.game_totals_;
    held.world.game_activity_ = k::shared_clocks(std::move(clocks));
    if (!source.game_totals_) {
      // A germ or terrain edit can invalidate the opening audit. Recount
      // once so both the closing ledger and the next transfer see this state.
      auto *pool = cache.regional ? &cache.regional->worker_pool() : nullptr;
      held.world.game_totals_ = std::make_shared<const k::Totals>(dense_totals(
          source.state(), source.registry_.size(), source.settings_.gravity_m_per_s2, pool));
    }
    held.world.time_s_ = source.time_s_ + seconds;
    require(held.world.time_s_ > source.time_s_ && std::isfinite(held.world.time_s_), "Game clock cannot advance");
    held.report.game_converted_mass_kg.assign(source.registry_.size(), 0.);
    last_stages() = {};
    if (k::region_samples::enabled().load(std::memory_order_relaxed)) k::region_samples::last().clear();
    return held;
  }
  const auto &cfg = source.settings_.game;
  const auto options = mac_kernel_default_options();
  const unsigned threads = options.threads;
  // Profile 8 is profile 7 with momentum-carrying sharpening and layering
  // and a 1 mg floor on the net swept-volume bound.
  const bool activity = mac_game_activity_profile(source.settings_.game_profile);
  // Profile 10 adds the layered vertical remap to profile 9.
  // Profile 11 adds the convective adjustment; profile 12 the thin-gas drag
  // (faces lighter than 1 g, 10 ms; user decision 2026-11-05).
  const bool thin = source.settings_.game_profile == MacGameProfile::game_kernel_thin_drag;
  const bool convective = thin || source.settings_.game_profile == MacGameProfile::game_kernel_convective;
  const bool layered = convective || source.settings_.game_profile == MacGameProfile::game_kernel_layered_remap;
  const bool carried = activity || source.settings_.game_profile == MacGameProfile::game_kernel_carried_momentum;
  const bool sized = carried || source.settings_.game_profile == MacGameProfile::game_kernel_sized_intervals;
  const bool bounded = sized || source.settings_.game_profile == MacGameProfile::game_kernel_bounded_pressure;
  const bool trace_heat = bounded ||
      source.settings_.game_profile == MacGameProfile::game_kernel_trace_heat;
  const bool closure =
      trace_heat ||
      source.settings_.game_profile == MacGameProfile::game_kernel_free_surface;
  const bool settings_changed = cache.eos != source.thermodynamics_ ||
      cache.threads != threads || cache.closure != closure ||
      cache.trace_heat != trace_heat || cache.bounded != bounded || cache.sized != sized ||
      cache.carried != carried || cache.layered != layered || cache.convective != convective ||
      cache.thin != thin || cache.conduction != source.settings_.thermal_conduction ||
      !same_settings(cache.settings, cfg);
  if ((bounded ? !cache.regional : !cache.tick) || settings_changed ||
      !k::same_grid(cache.grid, source.state().grid)) {
    const auto species = table(source.registry_, *source.thermodynamics_,
                               cfg.liquid_stiffness_ratio, cfg.liquid_law);
    std::vector<k::PhasePair> pairs;
    for (const auto &p : cfg.saturation_pairs)
      pairs.push_back({p.liquid, p.vapour, p.critical_temperature_k,
                       cfg.phase_rule == MacPhaseRule::boil_only});
    if(bounded) {
      if(!cache.regional_execution || cache.eos!=source.thermodynamics_ || cache.threads!=threads)
        cache.regional_execution=std::make_shared<k::RegionalExecutionHistory>();
      auto next=std::make_unique<k::RegionalTick>(source.state().grid,species,pairs,threads,cfg,source.settings_.thermal_conduction,sized,
                                                       carried,carried?1e-6:0.,cache.regional_execution,layered,convective,
                                                       thin?thin_gas_drag_mass_kg:0.,thin?thin_gas_drag_time_s:0.,thin);
      if (cache.regional && !settings_changed) next->reuse_workspaces(*cache.regional);
      cache.regional=std::move(next);
      cache.tick.reset();
    } else {
    cache.tick = std::make_unique<k::Tick>(
        source.state().grid, species, pairs, threads, cfg.flow_parts,
        cfg.gas_heat_mixing, cfg.sharpen_liquid_interfaces,
        cfg.interface_detail_fraction, cfg.pressure_relative_tolerance, 0,
        false, 0, 2, cfg.phase_relaxation_time_s,
        source.settings_.thermal_conduction, cfg.pressure_maximum_iterations,
        cfg.heat_maximum_iterations, closure, trace_heat, bounded);
    cache.regional.reset();
    }
    cache.eos = source.thermodynamics_;
    cache.grid = source.state().grid;
    cache.settings = cfg;
    cache.threads = threads;
    cache.conduction = source.settings_.thermal_conduction;
    cache.closure = closure;
    cache.trace_heat = trace_heat;
    cache.bounded = bounded;
    cache.sized = sized;
    cache.carried = carried;
    cache.layered = layered;
    cache.convective = convective;
    cache.thin = thin;
  }
  MacClosedAdvance result{source, {}};
  if (k::region_samples::enabled().load(std::memory_order_relaxed))
    k::region_samples::last().clear();
  if (cache.regional) {
    const auto &requested = sinks();
    const bool on = requested.speed > 0 && requested.cells.size() == source.state().cells.size();
    cache.regional->set_sinks(on ? std::span<const std::uint8_t>(requested.cells) : std::span<const std::uint8_t>{}, on ? requested.speed : 0);
  }
  // Face forces (docs/face-forces.md) of this thread's request.
  std::vector<k::CellFaceForce> driven;
  for (const auto &force : face_forces())
    driven.push_back({force.cell, force.dx, force.dy, force.stall_pressure_pa, force.free_speed_m_per_s});
  // The single-region tick's forces by request index.
  std::vector<std::size_t> driven_index;
  if (cache.regional)
    cache.regional->set_face_forces(driven);
  else {
    std::vector<k::FaceForce> local;
    const auto &grid = source.state().grid;
    for (std::size_t n = 0; n < driven.size(); ++n) {
      bool x = true; std::size_t fx = 0, fy = 0; double sign = 1;
      if (!k::resolve_face_force(grid, driven[n], x, fx, fy, sign)) continue;
      local.push_back({x ? grid.x_face(fx, fy) : grid.y_face(fx, fy), x, sign, driven[n].stall_pa, driven[n].free_speed});
      driven_index.push_back(n);
    }
    cache.tick->set_face_forces(std::move(local));
  }
  std::vector<k::DoubleDouble> driven_work(driven.size());
  result.report.game_threads_used = bounded?cache.regional->threads_used():cache.tick->threads_used();
  auto& execution_pool=bounded?cache.regional->worker_pool():cache.tick->worker_pool();
  auto &stages = result.report.game_stages;
  const auto since = [](std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  };
  auto stamp = std::chrono::steady_clock::now();
  auto state = sparse_cached(source.state(), cache.sparse, &execution_pool);
  stages.sparse_ms = since(stamp);
  double elapsed = 0;
  MacEnergySum energy_residual, energy_bound;
  // With activity and bounded regions (`into` below) the readings live in
  // the cache: dense() reads only the evolved cells' entries, and every
  // evolved cell's entry is written by this advance (a due cell is a cell of
  // a stepped region), so what other entries hold from earlier advances is
  // never read.
  std::vector<k::Eos> fresh_readings;
  auto &last = bounded && activity ? cache.readings : fresh_readings;
  k::Totals last_totals;
  std::vector<MacGameActivityCell> activity_state;
  std::vector<std::uint8_t> evolved;
  const k::ActivityRegions* activity_regions=nullptr;
  // Profile 12: levelling is read from the source state, as the owner's
  // game_activity_steps query reads it (MAC_GAME_KERNEL.md, "Levelling keeps a
  // region remote").
  std::optional<k::Levelling> levelling;
  if(activity) {
    evolved.resize(source.state().cells.size());
    k::validate_activity_in_blocks(activity_blocks,source.game_activity(),source.state().cells.size(),source.time_s_,source.state().grid.walls);
    k::validate_activity_interval(seconds,source.settings_.maximum_timestep_s,budget);
    activity_state=k::copied_clocks(activity_blocks,source.game_activity());
    activity_regions=&k::cached_activity_regions(source.state().grid);
    if(thin && cfg.activity_tiers)
      levelling.emplace(source.state(),source.registry_,*source.thermodynamics_,activity_regions->cells.size());
  }
  result.report.game_converted_mass_kg.assign(source.registry_.size(), 0);
  std::size_t activity_intervals=0;
  while (elapsed < seconds) {
    if(activity && ++activity_intervals>budget)
      throw std::invalid_argument("Game activity interval exceeds its scheduling budget");
    require(result.report.attempts < budget,
            "Game interval exceeds its tick budget");
    const double dt =
        std::min(source.settings_.maximum_timestep_s, seconds - elapsed);
    auto due=activity?k::activity_step_in(activity_blocks,source.state().grid,*activity_regions,
        activity_state,cfg,source.time_s_+elapsed,dt,levelling?&*levelling:nullptr):std::vector<double>{};
    if (frame == MacGameFlowFrame::sampled) {
      // A remote room's normal one-second deadline can fall between all of
      // the sampled ticks. Give every still-awake room this tick's dt once.
      // Paused rooms stay paused. Elapsed time on held ticks is never repaid.
      for (std::size_t i = 0; i < due.size(); ++i)
        if (due[i] > 0 || activity_state[i].next_remote_s > 0) due[i] = dt;
    }
    if(activity)for(std::size_t i=0;i<due.size();++i)if(due[i]>0)evolved[i]=1;
    stamp = std::chrono::steady_clock::now();
    // With activity the regional tick takes the interval's state and writes
    // the stepped cells' readings into `last` itself: the same values as
    // copying its whole-grid readings at the due cells (a due cell is a cell
    // of a stepped region; the first interval's other readings are default).
    const bool into = bounded && activity;
    if (into && last.size() != source.state().cells.size()) last.assign(source.state().cells.size(), k::Eos{});
    auto next = into?
        cache.regional->advance_into(std::move(state),last,dt,source.settings_.gravity_m_per_s2,
                               source.settings_.trace_sink_threshold_kg,liquid_blocked,budget-result.report.attempts,due,
                               elapsed > 0,thin?source.settings_.maximum_timestep_s:0):
      bounded?
        cache.regional->advance(state,dt,source.settings_.gravity_m_per_s2,
                               source.settings_.trace_sink_threshold_kg,liquid_blocked,budget-result.report.attempts,due,
                               thin?source.settings_.maximum_timestep_s:0):
        cache.tick->advance(state, dt, source.settings_.gravity_m_per_s2,
                            source.settings_.trace_sink_threshold_kg,
                            liquid_blocked, bounded ? budget-result.report.attempts : 65536);
    stages.tick_ms += since(stamp);
    stages.flow_ms += next.flow_ms;
    stages.eos_ms += next.eos_ms;
    stages.pressure_ms += next.pressure_ms;
    stages.transport_ms += next.transport_ms;
    stages.layering_ms += next.layering_ms;
    stages.interface_ms += next.interface_ms;
    stages.heat_ms += next.heat_ms;
    stages.phase_ms += next.phase_ms;
    stages.entropy_ms += next.entropy_ms;
    stages.audit_ms += next.trace_audit_ms;
    stages.pressure_iterations += next.pressure_iterations;
    stages.pressure_corrections += next.pressure_corrections;
    stages.pressure_geometric += next.pressure_geometric;
    stages.pressure_direct += next.pressure_direct;
    stages.pressure_attempts += next.pressure_attempts;
    stages.pressure_refinements += next.pressure_refinements;
    stages.refused_trial_ms += next.refused_trial_ms;
    stages.regional_setup_ms += next.regional_setup_ms; stages.regional_capture_ms += next.regional_capture_ms;
    stages.regional_run_ms += next.regional_run_ms; stages.regional_merge_ms += next.regional_merge_ms;
    stages.regional_rebuild_ms += next.regional_rebuild_ms;
    state = std::move(next.state);
    if(into) {}
    else if(activity && !last.empty()) {
      for(std::size_t i=0;i<due.size();++i)if(due[i]>0)last[i]=next.eos[i];
    } else last = std::move(next.eos);
    last_totals = std::move(next.totals);
    MacTraceSinkReport sink;
    fill_trace(sink, next.sink_species, next.sink_internal, next.sink_kinetic,
               next.sink_potential, next.sink_px, next.sink_py,
               next.sink_passive_quantities);
    sink.constituents = next.trace_constituents;
    sink.cells = next.trace_cells;
    result.report.trace_sink.merge(sink);
    for (std::size_t key = 0; key < next.conversion_species.size(); ++key)
      result.report.game_converted_mass_kg[key] += next.conversion_species[key];
    result.report.evaporated_kg += next.evaporated;
    result.report.condensed_kg += next.condensed;
    result.report.entropy_change_j_per_k += next.entropy_change;
    result.report.wall_impulse_x += next.wall_px;
    result.report.wall_impulse_y += next.wall_py;
    result.report.body_impulse_y += next.body_py;
    for (std::size_t n = 0; n < next.force_work.size(); ++n)
      driven_work[cache.regional ? n : driven_index[n]].add(next.force_work[n]);
    energy_residual.add(next.energy_residual.hi);
    energy_residual.add(next.energy_residual.lo);
    energy_bound.add(1e-12 * next.energy_operands.value());
    result.report.attempts += bounded ? cache.regional->pressure_attempt_depth() : 1;
    result.report.rejected_attempts += bounded ? cache.regional->pressure_refinement_depth() : 0;
    result.report.substeps += bounded ? next.flow_substeps : cfg.flow_parts;
    if(!activity || std::any_of(due.begin(),due.end(),[](double value){return value>0;}))
      ++result.report.phase_change_stages;
    elapsed += dt;
  }
  stamp = std::chrono::steady_clock::now();
  result.world = source.derived(
      // With activity only the evolved cells are rebuilt, one cell chunk a
      // job (the full rebuild stays serial: see dense).
      dense(source.state(), state, source.registry_.size(), last,
            evolved.empty() ? nullptr : &execution_pool, evolved));
  // dense() took the momenta and materialized all owner cells.
  cache.sparse.spare = std::move(state);
  stages.dense_ms = since(stamp);
  last_stages() = stages;
  result.world.game_totals_ =
      std::make_shared<const k::Totals>(std::move(last_totals));
  result.world.time_s_ = source.time_s_ + seconds;
  if(activity)result.world.game_activity_=k::shared_clocks(std::move(activity_state));
  require(std::isfinite(result.world.time_s_) &&
              result.world.time_s_ > source.time_s_,
          "Game clock cannot advance");
  k::DoubleDouble driven_total;
  for (const auto &work : driven_work) {
    result.report.game_face_force_work_j.push_back(work.value());
    driven_total.add(result.report.game_face_force_work_j.back());
  }
  result.report.game_face_force_work_total_j = driven_total.value();
  result.report.energy_residual_wide_j = energy_residual.value();
  result.report.energy_bound_wide_j = energy_bound.value();
  result.report.energy_residual_j =
      result.report.energy_residual_wide_j.project().value;
  result.report.energy_bound_j = result.report.energy_bound_wide_j.project().value;
  result.report.full_wall_impulse_x =
      MacScaled::from_double(result.report.wall_impulse_x);
  result.report.full_wall_impulse_y =
      MacScaled::from_double(result.report.wall_impulse_y);
  result.report.full_body_impulse_y =
      MacScaled::from_double(result.report.body_impulse_y);
  return result;
}
std::optional<MacGameAuditTotals> MacClosedWorld::game_audit_totals() const {
  if (!game_totals_)
    return std::nullopt;
  const auto value = [](const k::DoubleDouble &sum) {
    return static_cast<long double>(sum.hi) + sum.lo;
  };
  MacGameAuditTotals out;
  for (const auto &sum : game_totals_->species)
    out.species_kg.push_back(value(sum));
  out.energy_j = value(game_totals_->energy);
  return out;
}
MacTraceSink MacClosedWorld::with_trace_sink_in_cells(std::span<const std::size_t> cells) const {
  require(settings_.numerical_kernel == MacNumericalKernel::game,
          "Selected trace removal requires the game kernel");
  if (cells.empty()) return {*this, {}};
  std::vector<std::uint8_t> eligible(state().cells.size());
  std::size_t previous = 0;
  for (std::size_t k = 0; k < cells.size(); ++k) {
    const auto cell = cells[k];
    require(cell < eligible.size() && (k == 0 || cell > previous),
            "Selected trace cells must be sorted, unique and in range");
    eligible[cell] = 1; previous = cell;
  }
  return MacGameKernelAccess::trace(*this, eligible);
}
namespace {
// The game kernel's trace sink (MacGameKernelAccess::trace): trace.hpp's
// trace_sink with dense() of its traced cells, worked on those cells, their
// faces and the cells holding passives alone. Every value, sum, check and
// booking order is theirs: a cell without a trace keeps its masses (so its
// kept mass is its mass, bit for bit, and its passives share back exactly what
// they held), and only a face of a traced cell can change its inertia. Until
// 1.13.1 the whole grid was converted to sparse fields, given a kernel grid
// and copied twice, 6 ms a frame that removes anything on a 256,000-cell map.
// Returns false, changing nothing, when no eligible cell holds a trace.
// Otherwise every check has passed when `target()` is called; it gives the
// state to write (a copy of the world's, or the world's own when no other
// world shares it), whose cells, momenta and volumes are then the source's.
bool sink_traced_cells(const MacClosedWorld &world, std::span<const std::uint8_t> eligible,
                       const std::function<MacTransportState &()> &target,
                       MacTraceSinkReport &report) {
  const double threshold = world.settings().trace_sink_threshold_kg;
  if (threshold == 0)
    return false;
  const auto &source = world.state();
  const auto N = source.cells.size();
  auto &pool = mac_kernel::pool_for(mac_kernel_default_options().threads);
  const auto chunk_count = (N + conversion_chunk - 1) / conversion_chunk;
  // Per chunk, in cell order: the traced cells; then, when there are any, the
  // cells holding passives and whether a cell keeps an energy remainder
  // (sparse() refuses it).
  std::vector<std::vector<std::size_t>> traced_in(chunk_count), passive_in(chunk_count);
  std::vector<std::uint8_t> remainder(chunk_count);
  const auto eligible_cell = [&](std::size_t i) { return eligible.empty() || eligible[i] != 0; };
  chunks(&pool, N, [&](std::size_t chunk, std::size_t first, std::size_t end) {
    for (std::size_t i = first; i < end; ++i) {
      if (!eligible_cell(i)) continue;
      const auto &c = source.cells[i];
      if (!c.mixture.masses.implicit_zero())
        for (double m : c.mixture.masses)
          if (m > 0 && m < threshold) { traced_in[chunk].push_back(i); break; }
    }
  });
  std::vector<std::size_t> traced;
  for (const auto &list : traced_in) traced.insert(traced.end(), list.begin(), list.end());
  if (traced.empty())
    return false;
  chunks(&pool, N, [&](std::size_t chunk, std::size_t first, std::size_t end) {
    for (std::size_t i = first; i < end; ++i) {
      const auto &c = source.cells[i];
      if (!c.energy_remainder_j.is_zero()) remainder[chunk] = 1;
      if (!c.passive_quantities.empty()) passive_in[chunk].push_back(i);
    }
  });
  require(std::find(remainder.begin(), remainder.end(), std::uint8_t{1}) == remainder.end(),
          "Game kernel requires binary64 primary energy");
  require(source.full_momentum_x.empty() && source.full_momentum_y.empty(),
          "Game kernel requires binary64 canonical momentum");
  const auto species = table(world.registry(), world.thermodynamics(),
                             world.settings().game.liquid_stiffness_ratio, world.settings().game.liquid_law);
  const auto &grid = source.grid;
  const double volume = grid.volume_m3(), gravity = world.settings().gravity_m_per_s2;
  // A cell's mass before and after (trace_sink's old_mass and new_mass): its
  // positive entries in species order, and of them those it keeps.
  const auto masses_of = [&](std::size_t i) -> const std::vector<double> * {
    const auto &masses = source.cells[i].mixture.masses;
    return masses.implicit_zero() ? nullptr : &static_cast<const std::vector<double> &>(masses);
  };
  const auto untraced_mass = [&](std::size_t i) {
    double mass = 0;
    if (const auto *values = masses_of(i))
      for (const double m : *values)
        if (m > 0) mass += m;
    return mass;
  };
  // The traced cells' results, by position in `traced`.
  struct Traced { double old_mass = 0, new_mass = 0, energy = 0; std::size_t kept = 0, kept_end = 0, passive = 0, passive_end = 0; };
  std::vector<Traced> cells(traced.size());
  std::vector<std::uint32_t> kept_species; std::vector<double> kept_mass;
  std::vector<std::uint64_t> passive_species; std::vector<double> passive_mass;
  std::vector<k::DoubleDouble> sunk(species.size());
  k::DoubleDouble internal, potential, kinetic, jx, jy, entropy;
  std::size_t constituents = 0;
  // A traced cell's positive entries, for the entropy readings below.
  std::vector<std::uint32_t> all_species; std::vector<double> all_mass;
  for (std::size_t n = 0; n < traced.size(); ++n) {
    const auto i = traced[n];
    auto &t = cells[n];
    t.kept = kept_mass.size();
    all_species.clear(); all_mass.clear();
    double cv0 = 0, cv1 = 0, off0 = 0, off1 = 0;
    if (const auto *values = masses_of(i)) {
      std::uint32_t key = 0;
      for (const double m : *values) {
        if (m > 0) {
          all_species.push_back(key); all_mass.push_back(m);
          t.old_mass += m;
          const auto &s = species[key];
          cv0 += m * s.cv;
          off0 += m * s.offset;
          if (m < threshold) {
            sunk[key].add(m);
            ++constituents;
          } else {
            t.new_mass += m;
            cv1 += m * s.cv;
            off1 += m * s.offset;
            kept_species.push_back(key); kept_mass.push_back(m);
          }
        }
        ++key;
      }
    }
    t.kept_end = kept_mass.size();
    const double energy = source.cells[i].mixture.energy;
    t.energy = t.new_mass == 0 ? 0 : off1 + (energy - off0) * (cv1 / cv0);
    internal.add(energy);
    internal.add(-t.energy);
    entropy.add(k::entropy_selected(
        species, all_mass.size(), [&](std::size_t a) { return all_species[a]; }, [&](std::size_t a) { return all_mass[a]; },
        k::evaluate_selected(species, all_mass.size(), [&](std::size_t a) { return all_species[a]; },
                             [&](std::size_t a) { return all_mass[a]; }, energy, volume)));
    {
      const auto first = t.kept, count = t.kept_end - t.kept;
      const auto key = [&](std::size_t a) { return kept_species[first + a]; };
      const auto mass = [&](std::size_t a) { return kept_mass[first + a]; };
      entropy.add(-k::entropy_selected(species, count, key, mass,
                                       k::evaluate_selected(species, count, key, mass, t.energy, volume)));
    }
    const double factor = gravity * (static_cast<double>(i / grid.width) + .5) * grid.spacing_m;
    potential.add(t.old_mass * factor);
    potential.add(-t.new_mass * factor);
  }
  // Where a cell is in `traced`, if it is.
  const auto traced_at = [&](std::size_t i) -> Traced * {
    const auto at = std::lower_bound(traced.begin(), traced.end(), i);
    return at != traced.end() && *at == i ? &cells[static_cast<std::size_t>(at - traced.begin())] : nullptr;
  };
  // Passives: every cell holding any, in cell order, as trace_sink shares
  // them (a cell without a trace gets back exactly what it held).
  std::vector<std::pair<std::uint64_t, double>> passives_out;
  bool any_passive = false;
  for (const auto &list : passive_in) any_passive = any_passive || !list.empty();
  if (any_passive) {
    std::map<std::uint64_t, k::DoubleDouble> passive_sink;
    for (const auto &list : passive_in)
      for (const auto i : list) {
        auto *t = traced_at(i);
        const double old_mass = t ? t->old_mass : untraced_mass(i);
        const double new_mass = t ? t->new_mass : old_mass;
        if (t) t->passive = passive_mass.size();
        for (const auto &q : source.cells[i].passive_quantities) {
          if (!(old_mass > 0))
            throw std::runtime_error("Private trace passive without material");
          const double share = new_mass == 0 ? 0 : q.quantity * (new_mass / old_mass);
          if (t && share > 0) { passive_species.push_back(q.identity); passive_mass.push_back(share); }
          passive_sink[q.identity].add(q.quantity);
          passive_sink[q.identity].add(-share);
        }
        if (t) t->passive_end = passive_mass.size();
      }
    for (const auto &[identity, value] : passive_sink)
      if (value.value() != 0)
        passives_out.emplace_back(identity, value.value());
  }
  // Faces: a face's J follows its inertia where an endpoint lost a trace,
  // every x face in face order, then every y face.
  const auto mass_before = [&](std::size_t i) {
    if (i == std::numeric_limits<std::size_t>::max()) return 0.;
    const auto *t = traced_at(i);
    return t ? t->old_mass : untraced_mass(i);
  };
  const auto mass_after = [&](std::size_t i) {
    if (i == std::numeric_limits<std::size_t>::max()) return 0.;
    const auto *t = traced_at(i);
    return t ? t->new_mass : untraced_mass(i);
  };
  // The moved faces' new J, x faces first.
  std::vector<std::pair<std::size_t, double>> moved_x, moved_y;
  for (const bool x : {true, false}) {
    std::vector<std::size_t> face_list;
    face_list.reserve(2 * traced.size());
    for (const auto i : traced) {
      const auto [a, b] = cell_faces(grid, i, x);
      face_list.push_back(a); face_list.push_back(b);
    }
    std::sort(face_list.begin(), face_list.end());
    face_list.erase(std::unique(face_list.begin(), face_list.end()), face_list.end());
    const auto &old = x ? source.momentum_x : source.momentum_y;
    auto &next = x ? moved_x : moved_y;
    auto &carried = x ? jx : jy;
    std::vector<std::pair<std::size_t, std::pair<double, double>>> moved;
    for (const auto f : face_list) {
      if (old[f] == 0) continue;
      const auto [l, r] = endpoints(grid, x, f);
      const double I0 = .5 * (mass_before(l) + mass_before(r)), I1 = .5 * (mass_after(l) + mass_after(r));
      if (I0 != I1) moved.push_back({f, {I0, I1}});
    }
    for (const auto &[f, inertia] : moved) {
      const auto [I0, I1] = inertia;
      if (!(I0 > 0))
        throw std::runtime_error("Private trace J without inertia");
      const double j = I1 == 0 ? 0 : old[f] * (I1 / I0);
      next.push_back({f, j});
      carried.add(old[f]);
      carried.add(-j);
      kinetic.add(.5 * old[f] * (old[f] / I0));
      if (j != 0)
        kinetic.add(-.5 * j * (j / I1));
    }
  }
  // The traced cells' occupied volumes, from their readings.
  std::vector<double> occupied(traced.size());
  for (std::size_t n = 0; n < traced.size(); ++n) {
    const auto i = traced[n]; const auto &t = cells[n];
    k::Eos eos{};
    if (!grid.walls[i])
      eos = k::evaluate_selected(
          species, t.kept_end - t.kept, [&](std::size_t a) { return kept_species[t.kept + a]; },
          [&](std::size_t a) { return kept_mass[t.kept + a]; }, t.energy, volume);
    occupied[n] = eos.mass == 0 ? 0 : eos.nR > 0 ? volume : eos.liquid_volume;
  }
  // The traced cells rebuilt (dense()'s partial rebuild, one chunk at a time)
  // with their readings' occupied volumes; every other cell as it was.
  auto &result = target();
  for (const auto &[f, j] : moved_x) result.momentum_x[f] = j;
  for (const auto &[f, j] : moved_y) result.momentum_y[f] = j;
  if (result.occupied_volumes_m3.empty()) {
    result.occupied_volumes_m3.resize(N);
    const auto &before = std::as_const(result).cells;
    for (std::size_t i = 0; i < N; ++i)
      result.occupied_volumes_m3[i] = !grid.walls[i] && before[i].mixture.mass() > 0 ? volume : 0;
  }
  for (std::size_t n = 0; n < traced.size(); ++n) result.occupied_volumes_m3[traced[n]] = occupied[n];
  const auto registry_size = world.registry().size();
  std::vector<std::uint8_t> rebuilt(N);
  for (const auto i : traced) rebuilt[i] = 1;
  for (std::size_t first = 0; first < traced.size();) {
    const auto chunk = traced[first] / conversion_chunk;
    std::size_t end = first;
    while (end < traced.size() && traced[end] / conversion_chunk == chunk) ++end;
    result.cells.rewrite_chunk(
        chunk, [&](std::size_t i) { return rebuilt[i] != 0; },
        [&](std::size_t i) {
          const auto &t = *traced_at(i);
          MacMaterialCell cell{MixtureInventory(registry_size), {}, {}};
          cell.mixture.energy = t.energy;
          // The masses dense() writes, held frozen; a cell with no
          // constituent keeps the shared zeros, as there.
          if (t.kept < t.kept_end) {
            std::vector<double> masses(registry_size, 0.0);
            for (std::size_t a = t.kept; a < t.kept_end; ++a)
              masses[kept_species[a]] = kept_mass[a];
            cell.mixture.masses = MassStorage::frozen(std::move(masses));
          }
          for (std::size_t a = t.passive; a < t.passive_end; ++a)
            cell.passive_quantities.push_back({passive_species[a], passive_mass[a]});
          return cell;
        });
    first = end;
  }
  std::vector<double> sunk_mass(species.size());
  for (std::size_t key = 0; key < species.size(); ++key)
    sunk_mass[key] = sunk[key].value();
  fill_trace(report, sunk_mass, internal.value(), kinetic.value(), potential.value(),
             jx.value(), jy.value(), passives_out);
  report.constituents = constituents;
  report.cells = traced.size();
  return true;
}
} // namespace
MacTraceSink MacGameKernelAccess::trace(const MacClosedWorld &world,
                                       std::span<const std::uint8_t> eligible) {
  require(eligible.empty() || eligible.size() == world.state().cells.size(),
          "Trace activity coverage differs");
  MacTraceSink out{world, {}};
  std::optional<MacTransportState> copy;
  const auto copied = [&]() -> MacTransportState & {
    const auto &source = world.state();
    copy.emplace();
    copy->grid = source.grid;
    copy->cells = source.cells;
    copy->momentum_x = source.momentum_x;
    copy->momentum_y = source.momentum_y;
    copy->occupied_volumes_m3 = source.occupied_volumes_m3;
    return *copy;
  };
  if (sink_traced_cells(world, eligible, copied, out.report))
    out.world = world.derived(std::move(*copy));
  return out;
}
MacTraceSink MacGameKernelAccess::trace(MacClosedWorld &&world,
                                       std::span<const std::uint8_t> eligible) {
  if (world.state_snapshot_.use_count() != 1)
    return trace(std::as_const(world), eligible);
  require(eligible.empty() || eligible.size() == world.state().cells.size(),
          "Trace activity coverage differs");
  // No other world shares this state: the sink writes it in place (after
  // every check, so a refused sink leaves it as it was).
  MacTraceSinkReport report;
  auto &state = const_cast<MacTransportState &>(*world.state_snapshot_);
  if (!sink_traced_cells(world, eligible, [&]() -> MacTransportState & { return state; }, report))
    return {std::move(world), {}};
  MacClosedWorld result(MacClosedWorld::Derived{}, world, world.state_snapshot_);
  world.state_snapshot_.reset(); // the result now owns the state
  return {std::move(result), std::move(report)};
}
namespace {
std::pair<std::size_t, std::size_t> endpoints(const MacGrid &g, bool x,
                                              std::size_t f) {
  constexpr auto none = std::numeric_limits<std::size_t>::max();
  const auto col = f % (x ? g.x_width() : g.width),
             row = f / (x ? g.x_width() : g.width);
  std::size_t l = none, r = none;
  if (x) {
    if (col > 0)
      l = col - 1 + row * g.width;
    if (col < g.width)
      r = col + row * g.width;
  } else {
    if (row > 0)
      l = col + (row - 1) * g.width;
    if (row < g.height)
      r = col + row * g.width;
  }
  if (l != none && g.walls[l])
    l = none;
  if (r != none && g.walls[r])
    r = none;
  return {l, r};
}
double cell_mass(const MacTransportState &s, std::size_t i) {
  return i == std::numeric_limits<std::size_t>::max()
             ? 0
             : s.cells[i].mixture.mass();
}
double inertia(const MacTransportState &s, bool x, std::size_t f) {
  const auto [l, r] = endpoints(s.grid, x, f);
  return .5 * (cell_mass(s, l) + cell_mass(s, r));
}
std::array<std::size_t, 2> cell_faces(const MacGrid &g, std::size_t i, bool x) {
  const auto col = i % g.width, row = i / g.width;
  return x ? std::array<std::size_t, 2>{g.x_face(col, row),
                                        g.x_face(col + 1, row)}
           : std::array<std::size_t, 2>{g.y_face(col, row),
                                        g.y_face(col, row + 1)};
}
k::Eos transfer_reading(const MacClosedWorld &source,
                        const std::vector<k::Species> &species,
                        const MacMaterialCell &cell, double volume) {
  const auto e = k::evaluate(species, cell.mixture.masses, cell.mixture.energy,
                           volume);
  // The full reading also validates extended elastic branches of absent
  // liquids. Preserve those uncommon rejections without constructing its
  // unused arrays and entropy in the ordinary, low-strain transfer path.
  if (std::any_of(species.begin(), species.end(), [&](const auto &s) {
        return !s.gas && s.positive_liquid && e.pressure >= .5 * s.stiffness;
      }))
    (void)MacGameKernelAccess::reading(source, cell);
  return e;
}
void occupied(const MacClosedWorld &source, MacTransportState &state,
              std::span<const std::size_t> touched,
              const std::vector<k::Species> *species = nullptr) {
  if (state.occupied_volumes_m3.empty()) {
    state.occupied_volumes_m3.resize(state.cells.size());
    for (std::size_t i = 0; i < state.cells.size(); ++i)
      if (!state.grid.walls[i] && state.cells[i].mixture.mass() > 0)
        state.occupied_volumes_m3[i] = state.grid.volume_m3();
  }
  for (const auto i : touched) {
    if (state.grid.walls[i] || state.cells[i].mixture.mass() == 0) {
      require(state.cells[i].mixture.energy == 0 &&
                  state.cells[i].passive_quantities.empty(),
              "Game empty cell retains U/passives");
      state.occupied_volumes_m3[i] = 0;
      continue;
    }
    if (species) {
      // Transfer batches already hold the same material table. The occupied
      // volume needs only the EOS, without presentation arrays or entropy.
      const auto &cell = state.cells[i];
      const auto e = transfer_reading(source, *species, cell,
                                      state.grid.volume_m3());
      state.occupied_volumes_m3[i] =
          e.nR > 0 ? state.grid.volume_m3() : e.liquid_volume;
    } else {
      const auto e = MacGameKernelAccess::reading(source, state.cells[i]);
      state.occupied_volumes_m3[i] =
          e.has_gas ? state.grid.volume_m3() : e.liquid_volume_m3;
    }
  }
}
// The tick's audit totals of a state (RegionAudit::capture), read from the
// dense cells: the same additions in the same fixed row blocks, merged in
// block order, without converting the state or building a kernel grid.
k::Totals dense_totals(const MacTransportState &state, std::size_t count,
                       double gravity, mac_kernel::Pool *pool) {
  const auto &grid = state.grid;
  constexpr auto none = std::numeric_limits<std::size_t>::max();
  // A cell's mass: its positive entries summed in species order from +0.
  const auto cell_mass = [&](std::size_t i) {
    double total = 0;
    const auto &cell = state.cells[i];
    if (!cell.mixture.masses.implicit_zero())
      for (const double m : static_cast<const std::vector<double> &>(cell.mixture.masses))
        if (m > 0)
          total += m;
    return total;
  };
  // Without vertical periodicity a block's faces join only its own rows and
  // the row below its first, so each block reads those cells' masses itself
  // (in the same pass as its sums) rather than from a grid-wide first pass.
  const bool local_masses = !grid.periodic_y;
  std::vector<double> mass(local_masses ? 0 : state.cells.size());
  if (!local_masses)
    chunks(pool, state.cells.size(), [&](std::size_t, std::size_t begin, std::size_t end) {
      for (std::size_t i = begin; i < end; ++i)
        mass[i] = cell_mass(i);
    });
  const auto rows = mac_kernel::Grid::block_rows(grid.width);
  const auto merge = [](k::DoubleDouble &into, const k::DoubleDouble &part) {
    into.add(part.hi);
    into.add(part.lo);
  };
  k::Totals result;
  result.species.resize(count);
  const auto blocks = (grid.height + rows - 1) / rows;
  const auto accumulate = [&](std::size_t block, k::Totals &sum) {
    const auto y0 = block * rows;
    const auto y1 = std::min(grid.height, y0 + rows);
    sum.species.resize(count);
    // The masses this block reads: rows y0 - 1 (if any) to y1 - 1.
    const auto mass_first = (y0 > 0 ? y0 - 1 : 0) * grid.width;
    std::vector<double> local;
    if (local_masses) {
      local.resize(y1 * grid.width - mass_first);
      for (std::size_t i = mass_first; i < y1 * grid.width; ++i)
        local[i - mass_first] = cell_mass(i);
    }
    const auto mass_at = [&](std::size_t i) { return local_masses ? local[i - mass_first] : mass[i]; };
    for (std::size_t i = y0 * grid.width; i < y1 * grid.width; ++i) {
      const auto &cell = state.cells[i];
      if (!cell.mixture.masses.implicit_zero()) {
        const std::vector<double> &masses = cell.mixture.masses;
        for (std::size_t key = 0; key < masses.size(); ++key)
          if (masses[key] > 0)
            sum.species[key].add(masses[key]);
      }
      const double potential = mass_at(i) * gravity *
                               (static_cast<double>(i / grid.width) + .5) *
                               grid.spacing_m;
      sum.energy.add(cell.mixture.energy);
      sum.energy.add(potential);
      sum.energy_operands.add(std::abs(cell.mixture.energy));
      sum.energy_operands.add(std::abs(potential));
      // By plain identity: a transfer's parcels do not name carriers.
      for (const auto &q : cell.passive_quantities)
        sum.passives[plain_passive_identity(q.identity)].add(q.quantity);
    }
    // The block's x faces, then its y faces (the last block also takes the
    // top boundary row).
    const auto faces = [&](bool x, std::size_t first, std::size_t end) {
      const auto &j = x ? state.momentum_x : state.momentum_y;
      for (std::size_t f = first; f < end; ++f)
        if (j[f] != 0) {
          const auto [l, r] = endpoints(grid, x, f);
          const double inertia =
              .5 * ((l == none ? 0 : mass_at(l)) + (r == none ? 0 : mass_at(r)));
          if (!(inertia > 0))
            throw std::runtime_error("Private totals J without inertia");
          const double kinetic = .5 * j[f] * (j[f] / inertia);
          sum.energy.add(kinetic);
          sum.energy_operands.add(kinetic);
          (x ? sum.jx : sum.jy).add(j[f]);
          (x ? sum.jx_operands : sum.jy_operands).add(std::abs(j[f]));
        }
    };
    faces(true, y0 * grid.x_width(), y1 * grid.x_width());
    faces(false, y0 * grid.width,
          (y1 == grid.height ? grid.y_height() : y1) * grid.width);
  };
  const auto combine = [&](const k::Totals &sum) {
    for (std::size_t key = 0; key < count; ++key)
      merge(result.species[key], sum.species[key]);
    for (auto [into, part] :
         {std::pair{&result.energy, &sum.energy}, std::pair{&result.jx, &sum.jx},
          std::pair{&result.jy, &sum.jy},
          std::pair{&result.energy_operands, &sum.energy_operands},
          std::pair{&result.jx_operands, &sum.jx_operands},
          std::pair{&result.jy_operands, &sum.jy_operands}})
      merge(*into, *part);
    for (const auto &[key, value] : sum.passives)
      merge(result.passives[key], value);
  };
  if (pool) {
    std::vector<k::Totals> partial(blocks);
    pool->run(blocks, [&](std::size_t block) { accumulate(block, partial[block]); });
    for (const auto& sum : partial) combine(sum);
  } else {
    for (std::size_t block = 0; block < blocks; ++block) {
      k::Totals sum;
      accumulate(block, sum);
      combine(sum);
    }
  }
  return result;
}
// The audit totals of a world: kept by the operation that produced it, or
// summed now.
std::shared_ptr<const k::Totals> totals_of(const MacClosedWorld &world,
                                           const k::Totals *kept) {
  if (kept)
    return {std::shared_ptr<const k::Totals>{}, kept};
  // On the pool: the sums are those of the fixed row blocks, combined in
  // block order, so the totals are the serial pass's. (A world the trace
  // sink rewrote keeps no totals; in a colony that sinks traces every frame
  // the next transfer batch then summed 250,000 cells on the owner thread.)
  return std::make_shared<const k::Totals>(dense_totals(
      world.state(), world.registry().size(), world.settings().gravity_m_per_s2,
      &mac_kernel::pool_for(mac_kernel_default_options().threads)));
}
// A change of the audit sums.
struct TotalsChange {
  std::vector<k::DoubleDouble> species;
  k::DoubleDouble energy, energy_operands, jx, jy, jx_operands, jy_operands;
  std::map<std::uint64_t, k::DoubleDouble> passives;
};
// The original cells, face momenta and occupied volumes of an edit, each
// recorded before its first change: they audit the change and undo an edit
// made in place.
class EditJournal {
  std::vector<std::pair<std::size_t, MacMaterialCell>> cells_;
  std::unordered_map<std::size_t, std::size_t> cell_index_;
  // Cells whose energy alone changed and that hold no other record.
  std::vector<std::pair<std::size_t, double>> energies_;
  std::map<std::pair<bool, std::size_t>, double> faces_;
  std::vector<std::pair<std::size_t, double>> volumes_;
  std::unordered_set<std::size_t> volume_seen_;
  std::optional<bool> volumes_empty_;

public:
  void cell(const MacTransportState &state, std::size_t i) {
    if (cell_index_.emplace(i, cells_.size()).second)
      cells_.emplace_back(i, state.cells[i]);
  }
  void face(const MacTransportState &state, bool x, std::size_t f) {
    faces_.try_emplace({x, f}, (x ? state.momentum_x : state.momentum_y)[f]);
  }
  bool recorded(std::size_t i) const { return cell_index_.contains(i); }
  // An energy-only change of a cell with no full record; it never gets one.
  void energy(const MacTransportState &state, std::size_t i) {
    energies_.emplace_back(i, std::as_const(state).cells[i].mixture.energy);
  }
  void volumes(const MacTransportState &state,
               std::span<const std::size_t> touched) {
    if (!volumes_empty_)
      volumes_empty_ = state.occupied_volumes_m3.empty();
    if (*volumes_empty_)
      return;
    for (const auto i : touched)
      if (volume_seen_.insert(i).second)
        volumes_.emplace_back(i, state.occupied_volumes_m3[i]);
  }
  // A value before the edit: recorded, or never changed.
  const MacMaterialCell &before(const MacTransportState &state,
                                std::size_t i) const {
    const auto at = cell_index_.find(i);
    return at == cell_index_.end() ? state.cells[i] : cells_[at->second].second;
  }
  double before(const MacTransportState &state, bool x, std::size_t f) const {
    const auto at = faces_.find({x, f});
    return at == faces_.end() ? (x ? state.momentum_x : state.momentum_y)[f]
                              : at->second;
  }
  // Restores every recorded value without allocating: a recorded cell is
  // swapped back (a cell whose chunk was never made writable was never
  // written), so the restore cannot fail on the way.
  void undo(MacTransportState &state) {
    for (auto at = energies_.rbegin(); at != energies_.rend(); ++at)
      if (state.cells.writable(at->first))
        state.cells[at->first].mixture.energy = at->second;
    for (auto &[i, cell] : cells_)
      if (state.cells.writable(i))
        std::swap(state.cells[i], cell);
    for (const auto &[face, j] : faces_)
      (face.first ? state.momentum_x : state.momentum_y)[face.second] = j;
    if (volumes_empty_ && *volumes_empty_)
      state.occupied_volumes_m3.clear();
    else
      for (const auto &[i, v] : volumes_)
        state.occupied_volumes_m3[i] = v;
  }
};
// The change of the audit sums over the cells and faces an edit touched,
// from the journal's originals to `after`; every other cell and face is
// unchanged.
TotalsChange totals_change(const EditJournal &journal,
                           const MacTransportState &after, std::size_t count,
                           double gravity, std::vector<std::size_t> cells,
                           std::vector<std::pair<bool, std::size_t>> faces) {
  const auto &grid = after.grid;
  constexpr auto none = std::numeric_limits<std::size_t>::max();
  std::sort(cells.begin(), cells.end());
  cells.erase(std::unique(cells.begin(), cells.end()), cells.end());
  std::sort(faces.begin(), faces.end(), [](const auto &a, const auto &b) {
    return a.first != b.first ? a.first : a.second < b.second;
  });
  faces.erase(std::unique(faces.begin(), faces.end()), faces.end());
  TotalsChange change;
  change.species.resize(count);
  const auto mass_of = [](const MacMaterialCell &cell) {
    double total = 0;
    if (!cell.mixture.masses.implicit_zero())
      for (const double m : static_cast<const std::vector<double> &>(cell.mixture.masses))
        if (m > 0)
          total += m;
    return total;
  };
  const auto cell_of = [&](bool original, std::size_t i) -> const MacMaterialCell & {
    return original ? journal.before(after, i) : after.cells[i];
  };
  for (const auto i : cells)
    for (const auto &[original, sign] : {std::pair{true, -1.}, std::pair{false, 1.}}) {
      const auto &cell = cell_of(original, i);
      if (!cell.mixture.masses.implicit_zero()) {
        const std::vector<double> &masses = cell.mixture.masses;
        for (std::size_t key = 0; key < masses.size(); ++key)
          if (masses[key] > 0)
            change.species[key].add(sign * masses[key]);
      }
      const double potential = mass_of(cell) * gravity *
                               (static_cast<double>(i / grid.width) + .5) *
                               grid.spacing_m;
      change.energy.add(sign * cell.mixture.energy);
      change.energy.add(sign * potential);
      change.energy_operands.add(sign * std::abs(cell.mixture.energy));
      change.energy_operands.add(sign * std::abs(potential));
      for (const auto &q : cell.passive_quantities)
        change.passives[plain_passive_identity(q.identity)].add(sign * q.quantity);
    }
  for (const auto &[x, f] : faces)
    for (const auto &[original, sign] : {std::pair{true, -1.}, std::pair{false, 1.}}) {
      const double j = original ? journal.before(after, x, f)
                                : (x ? after.momentum_x : after.momentum_y)[f];
      if (j == 0)
        continue;
      const auto [l, r] = endpoints(grid, x, f);
      const double inertia = .5 * ((l == none ? 0 : mass_of(cell_of(original, l))) +
                                   (r == none ? 0 : mass_of(cell_of(original, r))));
      if (!(inertia > 0))
        throw std::runtime_error("Private totals J without inertia");
      const double kinetic = .5 * j * (j / inertia);
      change.energy.add(sign * kinetic);
      change.energy_operands.add(sign * kinetic);
      (x ? change.jx : change.jy).add(sign * j);
      (x ? change.jx_operands : change.jy_operands).add(sign * std::abs(j));
    }
  return change;
}
k::DoubleDouble plus(const k::DoubleDouble &a, const k::DoubleDouble &b) {
  auto sum = a;
  sum.add(b.hi);
  sum.add(b.lo);
  return sum;
}
// `before` plus the change: the audit totals of the edited state.
k::Totals changed_totals(const k::Totals &before, const TotalsChange &change) {
  k::Totals after;
  after.species.resize(before.species.size());
  for (std::size_t key = 0; key < after.species.size(); ++key)
    after.species[key] = plus(before.species[key], change.species[key]);
  after.energy = plus(before.energy, change.energy);
  after.energy_operands = plus(before.energy_operands, change.energy_operands);
  after.jx = plus(before.jx, change.jx);
  after.jy = plus(before.jy, change.jy);
  after.jx_operands = plus(before.jx_operands, change.jx_operands);
  after.jy_operands = plus(before.jy_operands, change.jy_operands);
  after.passives = before.passives;
  for (const auto &[id, value] : change.passives)
    after.passives[id] = plus(after.passives[id], value);
  return after;
}
// Every species, U+K+G, J and passive changes by exactly the booked parcels.
// The residual is the touched cells' and faces' change minus the parcels;
// the bound keeps its whole-world operands, before and after.
void audit_transfers(const k::Totals &old, const k::Totals &now,
                     const TotalsChange &change,
                     std::span<const MacFluidParcel> parcels) {
  const auto balance = [](const k::DoubleDouble &delta,
                          const k::DoubleDouble &a, const k::DoubleDouble &b) {
    k::Balance result;
    result.residual.add(-delta.hi);
    result.residual.add(-delta.lo);
    for (const double v : {a.hi, a.lo, b.hi, b.lo})
      result.operands.add(std::abs(v));
    return result;
  };
  std::vector<k::Balance> masses(old.species.size());
  for (std::size_t key = 0; key < masses.size(); ++key)
    masses[key] = balance(change.species[key], old.species[key], now.species[key]);
  k::Balance energy, x = balance(change.jx, old.jx, now.jx),
                     y = balance(change.jy, old.jy, now.jy);
  energy.residual.add(-change.energy.hi);
  energy.residual.add(-change.energy.lo);
  // The whole-world sums name a carried passive by its carrier after a flow
  // step (the state's identities) and plainly after an edit, and the audit
  // is per plain identity, as its parcels are. Read under the wrong name, a
  // germ's world total was missing from its bound, which then rested on the
  // transferred amount alone: a cell holding 5e4 of a germ on its gas and
  // 1e-20 of it on a trace droplet failed when part of the droplet was
  // drawn, on the eleventh digit of 3e-22 germs (2026-11-14; it stopped a
  // Spaced Out! colony).
  const auto plain = [](const std::map<std::uint64_t, k::DoubleDouble> &sums) {
    std::map<std::uint64_t, k::DoubleDouble> out;
    for (const auto &[id, value] : sums) {
      auto &sum = out[plain_passive_identity(id)];
      sum.add(value.hi);
      sum.add(value.lo);
    }
    return out;
  };
  const auto old_passives = plain(old.passives), now_passives = plain(now.passives);
  std::map<std::uint64_t, k::Balance> passives;
  for (const auto &[id, q] : now_passives) {
    const auto o = old_passives.find(id);
    const auto d = change.passives.find(id);
    passives[id] = balance(d == change.passives.end() ? k::DoubleDouble{} : d->second,
                           o == old_passives.end() ? k::DoubleDouble{} : o->second, q);
  }
  for (const auto &parcel : parcels) {
    const double sign = parcel.injected ? 1 : -1;
    masses[parcel.species_index].add(sign * parcel.mass_kg);
    energy.add(sign * parcel.internal_energy_j);
    energy.add(sign * parcel.flow_work_j);
    energy.add(sign * parcel.potential_energy.project().value);
    energy.add(sign * parcel.resolved_kinetic_energy.project().value);
    x.add(sign * parcel.momentum_x.project().value);
    y.add(sign * parcel.momentum_y.project().value);
    for (const auto &q : parcel.passives)
      passives[plain_passive_identity(q.identity)].add(sign * q.quantity);
  }
  energy.operands = {};
  energy.operands.add(old.energy_operands.value());
  energy.operands.add(now.energy_operands.value());
  x.operands.add(old.jx_operands.value());
  x.operands.add(now.jx_operands.value());
  y.operands.add(old.jy_operands.value());
  y.operands.add(now.jy_operands.value());
  require(energy.closed() && x.closed() && y.closed(),
          "Game transfer U+K+G/J audit failed");
  for (const auto &m : masses)
    require(m.closed(), "Game transfer species audit failed");
  for (const auto &[id, q] : passives) {
    (void)id;
    require(q.closed(), "Game transfer passive audit failed");
  }
}
} // namespace
namespace {
// The cells a heat batch changes, each with its energy before each of its
// edits, in edit order. Heat changes only U, so these audit the batch and
// undo it (an edit made in place) without copying whole cells.
struct HeatJournal {
  std::vector<std::pair<std::size_t, double>> energies;
  // Restores every changed energy, the latest edit first, so each cell ends
  // with its energy before the batch (a cell whose chunk was never made
  // writable was never written).
  void undo(MacTransportState &state) const {
    for (auto at = energies.rbegin(); at != energies.rend(); ++at)
      if (state.cells.writable(at->first))
        state.cells[at->first].mixture.energy = at->second;
  }
};
void require_heat_edit(const MacTransportState &next, const MacCellHeat &edit) {
  require(edit.cell_index < next.cells.size() &&
              !next.grid.walls[edit.cell_index] &&
              std::isfinite(edit.joules) &&
              std::isfinite(edit.maximum_temperature_k) &&
              edit.maximum_temperature_k > 0,
          "Invalid game heat edit");
}
// One heat edit on `next`, its cell's energy recorded first; returns the
// cell, changed.
MacMaterialCell &apply_heat_edit(MacTransportState &next, const MacCellHeat &edit,
                                 HeatJournal &journal) {
  require_heat_edit(next, edit);
  journal.energies.emplace_back(edit.cell_index,
                                std::as_const(next).cells[edit.cell_index].mixture.energy);
  auto &cell = next.cells[edit.cell_index];
  const double old = cell.mixture.energy;
  cell.mixture.energy += edit.joules;
  require(edit.joules == 0 || cell.mixture.energy != old,
          "Game heat change is unrepresentable");
  return cell;
}
// Heat edits on `next`, the state of `source` or its copy, each cell's
// energy recorded in the journal before it changes. Each edit is judged on
// its cell's reading just after it, and the first edit (in order) that
// fails throws what it threw when the edits ran one by one; the journal
// then holds every change made.
void apply_heat(const MacClosedWorld &source, MacTransportState &next,
                std::span<const MacCellHeat> edits, HeatJournal &journal) {
  auto &failure = MacGameKernelAccess::heat_failure();
  failure = std::numeric_limits<std::size_t>::max();
  require(!edits.empty() && edits.size() <= 4096, "Invalid game heat batch");
  journal.energies.reserve(edits.size());
  // Building the table pays off on batches; keep one-off/refused-edit
  // retries on the original cached reading path.
  if (edits.size() < 32) {
    for (std::size_t q = 0; q < edits.size(); ++q) {
      const auto &edit = edits[q];
      failure = q;
      const auto &cell = apply_heat_edit(next, edit, journal);
      const double temperature = MacGameKernelAccess::reading(source, cell).temperature_k;
      require(edit.joules <= 0 || temperature <= edit.maximum_temperature_k,
              "Game heat exceeds reserved temperature limit");
    }
    failure = std::numeric_limits<std::size_t>::max();
    return;
  }
  // A batch: every edit first, each one's cell energy noted, up to the
  // first edit that is invalid or unrepresentable; then the readings, on
  // the pool (a reading depends only on its cell's masses, which heat leaves
  // alone, and that energy); then each edit's verdict in order.
  std::vector<double> after;
  after.reserve(edits.size());
  std::exception_ptr stopped;
  try {
    for (const auto &edit : edits)
      after.push_back(apply_heat_edit(next, edit, journal).mixture.energy);
  } catch (...) {
    stopped = std::current_exception();
  }
  // The edits that completed (one that throws adds no energy here).
  const auto applied = after.size();
  const auto species = table(source.registry(), source.thermodynamics(),
                             source.settings().game.liquid_stiffness_ratio,
                             source.settings().game.liquid_law);
  const double volume = next.grid.volume_m3();
  const auto &cells = std::as_const(next).cells;
  std::vector<double> temperature(applied);
  std::vector<std::uint8_t> full(applied);
  std::vector<std::exception_ptr> failed(applied);
  constexpr std::size_t block = 128;
  const auto blocks = (applied + block - 1) / block;
  mac_kernel::pool_for(mac_kernel_default_options().threads).run(blocks, [&](std::size_t b) {
    for (std::size_t q = b * block, end = std::min(applied, q + block); q < end; ++q) {
      try {
        // transfer_reading's evaluation, at this edit's energy.
        const auto e = k::evaluate(species, cells[edits[q].cell_index].mixture.masses, after[q], volume);
        temperature[q] = e.temperature;
        full[q] = std::any_of(species.begin(), species.end(), [&](const auto &x) {
          return !x.gas && x.positive_liquid && e.pressure >= .5 * x.stiffness;
        });
      } catch (...) {
        failed[q] = std::current_exception();
      }
    }
  });
  for (std::size_t q = 0; q < applied; ++q) {
    failure = q;
    if (failed[q])
      std::rethrow_exception(failed[q]);
    if (full[q]) {
      // transfer_reading's full check, on the cell as this edit left it.
      MacMaterialCell at = cells[edits[q].cell_index];
      at.mixture.energy = after[q];
      (void)MacGameKernelAccess::reading(source, at);
    }
    require(edits[q].joules <= 0 || temperature[q] <= edits[q].maximum_temperature_k,
            "Game heat exceeds reserved temperature limit");
  }
  failure = applied;
  if (stopped)
    std::rethrow_exception(stopped);
  failure = std::numeric_limits<std::size_t>::max();
}
// A world's audit totals after a heat edit, when it had them: totals_change
// over the changed cells, from their energies before the batch. Only U
// changes, so a cell's masses, potential and passives are the same before
// and after; each species' pair of opposite additions (from +0) returns its
// change to +0 exactly, as in totals_change, so those additions are left out.
std::shared_ptr<const k::Totals>
heated_totals(const k::Totals *kept, const HeatJournal &journal,
              const MacTransportState &next, std::size_t count, double gravity) {
  if (!kept)
    return {};
  // Each changed cell once, ascending, with its first record (its energy
  // before the batch).
  std::vector<std::pair<std::size_t, std::size_t>> order(journal.energies.size());
  for (std::size_t r = 0; r < order.size(); ++r)
    order[r] = {journal.energies[r].first, r};
  std::sort(order.begin(), order.end());
  const auto &grid = next.grid;
  std::vector<std::pair<std::size_t, std::size_t>> unique;
  unique.reserve(order.size());
  for (std::size_t n = 0; n < order.size(); ++n)
    if (n == 0 || order[n - 1].first != order[n].first)
      unique.push_back(order[n]);
  // Each cell's potential, on the pool (each reads the cell's whole mass
  // list); the sums below then run in cell order.
  std::vector<double> potentials(unique.size());
  constexpr std::size_t block = 256;
  mac_kernel::pool_for(mac_kernel_default_options().threads).run((unique.size() + block - 1) / block, [&](std::size_t b) {
    for (std::size_t u = b * block, end = std::min(unique.size(), u + block); u < end; ++u) {
      const auto i = unique[u].first;
      const auto &cell = std::as_const(next).cells[i];
      double total = 0;
      if (!cell.mixture.masses.implicit_zero())
        for (const double m : static_cast<const std::vector<double> &>(cell.mixture.masses))
          if (m > 0)
            total += m;
      potentials[u] = total * gravity *
                      (static_cast<double>(i / grid.width) + .5) *
                      grid.spacing_m;
    }
  });
  TotalsChange change;
  change.species.resize(count);
  for (std::size_t u = 0; u < unique.size(); ++u) {
    const auto i = unique[u].first;
    const auto &cell = std::as_const(next).cells[i];
    const double potential = potentials[u];
    for (const auto &[energy, sign] :
         {std::pair{journal.energies[unique[u].second].second, -1.},
          std::pair{cell.mixture.energy, 1.}}) {
      change.energy.add(sign * energy);
      change.energy.add(sign * potential);
      change.energy_operands.add(sign * std::abs(energy));
      change.energy_operands.add(sign * std::abs(potential));
      for (const auto &q : cell.passive_quantities)
        change.passives[plain_passive_identity(q.identity)].add(sign * q.quantity);
    }
  }
  return std::make_shared<const k::Totals>(changed_totals(*kept, change));
}
// The canonical void-phase volumes of a world's state (MacClosedWorld's
// derived constructor): none unless an occupied cell is partly filled.
void canonical_volumes(MacTransportState &state) {
  bool partial = false;
  // Read-only: a const view keeps shared cell chunks shared.
  const auto &cells = std::as_const(state).cells;
  const auto n = state.occupied_volumes_m3.size();
  const double full = state.grid.volume_m3();
  const auto partly = [&](std::size_t i) {
    return state.occupied_volumes_m3[i] < full && cells[i].mixture.mass() > 0;
  };
  // Only whether any occupied cell is partly filled matters, not which, so
  // the search may start anywhere: it starts at the last cell it found, which
  // a run of single edits (the owner's one-by-one transfer path) usually
  // leaves partly filled, instead of rescanning the grid from cell 0.
  thread_local std::size_t hint = 0;
  const std::size_t start = hint < n ? hint : 0;
  for (std::size_t k = 0; k < n && !partial; ++k) {
    const auto i = start + k < n ? start + k : start + k - n;
    if (partly(i)) {
      partial = true;
      hint = i;
    }
  }
  if (!partial)
    state.occupied_volumes_m3.clear();
}
struct TransferWork {
  std::vector<MacFluidParcel> parcels;
  std::vector<std::size_t> cells;
  std::vector<std::pair<bool, std::size_t>> faces;
  // The exact energy change, and the change of the energy operands, of the
  // cells only compensation changed (outside `cells`).
  k::DoubleDouble energy, energy_operands;
};
// Flow work per kg of a gas edit crossing a boundary (MacFlowWork): an
// injection's (R/M) T; for an extraction, the work of the cell's remaining
// contents expanding isentropically into the drawn gas's volume. Their gas
// moles n and heat capacity C (liquids included) cool by T (1 - f)^(nR/C),
// f being the drawn share of the gas moles: about (R/M) T per kg for a
// small draw, never their whole thermal energy, nothing when no gas remains,
// and never below twice the temperature floor of a liquid that stays.
template <class Masses>
double flow_work(const std::vector<k::Species> &species, const Masses &masses,
                 std::size_t key, bool inject, double mass, double temperature) {
  const auto &material = species[key];
  if (inject)
    return k::R / material.molar_mass * temperature;
  double moles = 0, capacity = 0, floor = 0;
  for (std::size_t q = 0; q < species.size(); ++q) {
    const double held = masses[q];
    if (!(held > 0))
      continue;
    const double stays = held - (q == key ? mass : 0);
    capacity += stays * species[q].cv;
    if (stays > 0)
      floor = std::max(floor, species[q].minimum_temperature);
    if (species[q].gas)
      moles += held / species[q].molar_mass;
  }
  const double drawn = mass / material.molar_mass;
  if (!(mass > 0) || !(moles > drawn) || !(capacity > 0))
    return 0;
  const double exponent = (moles - drawn) * k::R / capacity;
  // The share of their temperature the remaining contents give up.
  // Never their whole thermal energy: a draw that leaves less than rounding
  // resolves (1e-30 of the moles) would otherwise cool what stays to 0 K
  // exactly, which no reading admits.
  double cooled = std::min(-std::expm1(exponent * std::log1p(-drawn / moles)), 1 - 0x1p-20);
  // Gas alone is admitted at any positive temperature, but a liquid keeps its
  // catalogue floor: drawing most of a light gas from a cell that holds a
  // droplet would otherwise take the cell out of its EOS domain (hydrogen's
  // game data give it gamma 4.44; 88 % drawn leaves 0.4 K). What stays is not
  // cooled below twice the highest floor of its materials, the margin the
  // compensation's weights use.
  if (floor > 0) {
    const double kept = 2 * floor / temperature;
    cooled = kept < 1 ? std::min(cooled, 1 - kept) : 0;
  }
  return capacity * temperature * cooled / mass;
}
// A compensated edit's flow work (positive), its cell and parcel.
struct Compensation {
  std::size_t cell;
  double joules;
  bool inject;
  std::size_t parcel;
  double reference = 0; // a draw: the temperature its parcel left at (0: not known)
};
// The most cells a room spans, and the largest share of its cells' thermal
// energy one batch may take from it (MAC_GAME_KERNEL.md, "Source energy"). A
// room of only freshly injected gas gives up 1 - 1/gamma of it, 0.63 for the
// catalogue's hydrogen; the bound keeps every cell above its lowest
// temperature.
constexpr std::size_t compensation_cells = 1024;
constexpr double compensation_fraction = .75;
// A draw's work returns only as far as the temperature its parcel left at,
// with this relative margin (above any liquid's elastic share of its thermal
// energy at ordinary pressures, so an exact return is never cut).
constexpr double return_margin = 1e-3;
// The largest relative warming one batch's returned draw work gives a room.
constexpr double compensation_gain = .25;
// What an extraction leaves below this share of its cell's mass, or with
// less than this share of the energies its difference is taken from, takes
// its energy from the edit's temperature instead.
constexpr double trace_remainder = 1e-9;
// Compensated flow work goes the other way across each source's room: the
// open cells joined to the source cell by gas through open faces, nearest
// first, at most compensation_cells, not already in an earlier source's room
// of this batch (a source inside one joins it). Each gas-only cell takes a
// share in proportion to its thermal energy above twice its species' lowest
// temperature, so a room's gas warms or cools by one relative amount; cells
// holding liquid take none, so their EOS is never re-read here. What a room
// cannot take goes back to the source's own cell when that cell took no
// share (a wet room: its cell ends as with internal energy); what a room
// would give up beyond compensation_fraction stays with its parcels as flow
// work, as for enthalpy.
//
// A draw's work returns only as far as its reference temperature, the one
// its parcel left at. The work is what the cell's remaining contents gave
// up, but a batch that draws a mixture draws its gases in turn: the first
// draw's work was also taken from gas a later edit removed (colder, with
// less energy). And shares go by thermal energy, so a deeply cooled source
// takes almost none of its own work while a trace beside it takes it all.
// Returned in full, the work heated what a base opened to space had left
// (a mist droplet: 333 J on 0.2 ug of water, 1.3e9 K; a trace of hydrogen
// beside the drawn cell: 9e29 K), outside the EOS domain. So, for draws
// that name their reference: a room warms by at most compensation_gain of
// its thermal energy in one batch; a cell already hotter than twice the
// reference takes no share; what the room did not take tops the draw's own
// cell up to its reference; and the rest stays with the parcels as flow
// work, as for enthalpy.
void compensate(MacTransportState &next, const std::vector<k::Species> &species,
                std::span<const Compensation> sources, TransferWork &work,
                EditJournal &journal) {
  constexpr auto none = std::numeric_limits<std::size_t>::max();
  const auto &grid = next.grid;
  const auto &cells = std::as_const(next).cells;
  const auto n = cells.size();
  // Room membership by stamp: one value per room, increasing across batches.
  thread_local std::vector<std::uint32_t> stamp;
  thread_local std::uint32_t generation = 0;
  if (stamp.size() != n || generation >= std::numeric_limits<std::uint32_t>::max() - sources.size() - 1) {
    stamp.assign(n, 0);
    generation = 0;
  }
  const std::uint32_t first = generation + 1;
  struct Room {
    std::vector<std::size_t> cells, members;
    std::vector<double> weights, capacities;
    double joules = 0, total = 0; // net joules: positive adds to the room
  };
  std::vector<Room> rooms;
  // Whether a cell holds gas, and its weight: its thermal energy above twice
  // its species' lowest temperature, zero when it holds liquid. One pass.
  const auto inspect = [&](std::size_t i, double &weight, double &heat) {
    weight = heat = 0;
    const auto &mixture = cells[i].mixture;
    if (grid.walls[i] || mixture.masses.implicit_zero())
      return false;
    const std::vector<double> &masses = mixture.masses;
    bool gas = false, liquid = false;
    double thermal = mixture.energy, capacity = 0, floor = 0;
    for (std::size_t q = 0; q < masses.size(); ++q) {
      const double held = masses[q];
      if (!(held > 0))
        continue;
      (species[q].gas ? gas : liquid) = true;
      thermal -= held * species[q].offset;
      capacity += held * species[q].cv;
      floor = std::max(floor, species[q].minimum_temperature);
    }
    const double w = thermal - 2 * capacity * floor;
    if (!liquid && w > 0 && std::isfinite(w))
      weight = w;
    heat = capacity;
    return gas;
  };
  const auto closed = [&](bool x, std::size_t f) {
    const auto &c = x ? grid.closed_x : grid.closed_y;
    return !c.empty() && c[f];
  };
  const auto add = [](Room &room, std::size_t i, double weight, double heat) {
    room.cells.push_back(i);
    room.weights.push_back(weight);
    room.capacities.push_back(heat);
    room.total += weight;
  };
  for (std::size_t q = 0; q < sources.size(); ++q) {
    const auto &c = sources[q];
    const double signed_joules = c.inject ? -c.joules : c.joules;
    if (stamp[c.cell] >= first && stamp[c.cell] < first + rooms.size()) {
      auto &room = rooms[stamp[c.cell] - first];
      room.members.push_back(q);
      room.joules += signed_joules;
      continue;
    }
    const auto id = static_cast<std::uint32_t>(first + rooms.size());
    auto &room = rooms.emplace_back();
    room.members.push_back(q);
    room.joules = signed_joules;
    stamp[c.cell] = id;
    double weight = 0, heat = 0;
    if (!inspect(c.cell, weight, heat))
      continue;
    add(room, c.cell, weight, heat);
    for (std::size_t at = 0; at < room.cells.size() &&
                             room.cells.size() < compensation_cells;
         ++at) {
      const auto i = room.cells[at];
      for (bool x : {true, false})
        for (const auto f : cell_faces(grid, i, x)) {
          if (closed(x, f) || room.cells.size() >= compensation_cells)
            continue;
          const auto [l, r] = endpoints(grid, x, f);
          const auto j = l == i ? r : l;
          if (j == none || j == i || stamp[j] >= first)
            continue;
          // Claimed either way: a cell without gas is looked at once.
          stamp[j] = id;
          if (inspect(j, weight, heat))
            add(room, j, weight, heat);
        }
    }
  }
  generation = static_cast<std::uint32_t>(first + rooms.size());
  // A cell's energy change: a cell an edit changed keeps its full record and
  // is audited with the edits' cells; any other changes only its energy,
  // which is recorded (again for each change) and booked exactly here.
  const auto shift = [&](std::size_t i, double delta) {
    const bool alone = !journal.recorded(i);
    if (alone)
      journal.energy(next, i);
    auto &energy = next.cells[i].mixture.energy;
    const double before = energy;
    energy += delta;
    require(std::isfinite(energy), "Game flow-work compensation is unrepresentable");
    if (alone) {
      work.energy.add(energy);
      work.energy.add(-before);
      work.energy_operands.add(std::abs(energy));
      work.energy_operands.add(-std::abs(before));
    } else
      work.cells.push_back(i); // a zero edit records its cell unaudited
  };
  // The thermal energy of a cell's contents above their offsets.
  const auto thermal = [&](std::size_t i) {
    const auto &mixture = cells[i].mixture;
    if (grid.walls[i] || mixture.masses.implicit_zero())
      return 0.;
    const std::vector<double> &masses = mixture.masses;
    double value = mixture.energy;
    for (std::size_t q = 0; q < masses.size(); ++q)
      if (masses[q] > 0)
        value -= masses[q] * species[q].offset;
    return value;
  };
  // A cell's heat capacity, and the thermal energy that puts its contents at
  // a draw's reference temperature (its liquids' elastic energy left out).
  const auto capacity = [&](std::size_t i) {
    const auto &mixture = cells[i].mixture;
    if (grid.walls[i] || mixture.masses.implicit_zero())
      return 0.;
    const std::vector<double> &masses = mixture.masses;
    double value = 0;
    for (std::size_t q = 0; q < masses.size(); ++q)
      if (masses[q] > 0)
        value += masses[q] * species[q].cv;
    return value;
  };
  const auto at_reference = [&](const Compensation &c) {
    return capacity(c.cell) * c.reference * (1 + return_margin);
  };
  for (auto &room : rooms) {
    const auto &weights = room.weights;
    const double total = room.total;
    double scale = 0, unplaced = std::abs(room.joules);
    // A returning room whose draws all name their reference temperature:
    // the hottest of them, else 0 (not bounded).
    double reference = 0;
    if (room.joules > 0)
      for (const auto q : room.members) {
        const auto &c = sources[q];
        if (c.inject)
          continue;
        if (!(c.reference > 0)) {
          reference = 0;
          break;
        }
        reference = std::max(reference, c.reference);
      }
    std::vector<std::uint8_t> skipped; // cells already hotter than twice the reference
    double sharing = total;
    if (reference > 0 && total > 0) {
      for (std::size_t at = 0; at < room.cells.size(); ++at)
        if (weights[at] > 2 * reference * room.capacities[at]) {
          if (skipped.empty())
            skipped.assign(room.cells.size(), 0);
          skipped[at] = 1;
        }
      if (!skipped.empty()) {
        sharing = 0;
        for (std::size_t at = 0; at < room.cells.size(); ++at)
          if (!skipped[at])
            sharing += weights[at];
      }
    }
    if (sharing > 0 && room.joules > 0) {
      scale = room.joules / sharing;
      unplaced = 0;
      if (reference > 0 && scale > compensation_gain) {
        scale = compensation_gain;
        unplaced = room.joules - compensation_gain * sharing;
      }
    } else if (total > 0 && room.joules < 0) {
      const double fraction = -room.joules / total;
      scale = -std::min(fraction, compensation_fraction);
      unplaced = fraction > compensation_fraction
                     ? -room.joules - compensation_fraction * total
                     : 0;
    }
    if (scale != 0)
      for (std::size_t at = 0; at < room.cells.size(); ++at)
        if (weights[at] > 0 && (skipped.empty() || !skipped[at]))
          shift(room.cells[at], scale * weights[at]);
    if (unplaced > 0) {
      // What the room could not take. A source whose cell took no share
      // (it holds liquid, or its room has no gas-only cell) takes its own
      // work back, so its cell ends as with internal energy; an injection's
      // cell gives up at most half its thermal energy that way. Otherwise
      // (a room that would give up more than compensation_fraction) the
      // work stays where its edit booked it: on its parcel, or for a
      // frame's return in the world.
      const bool inject = room.joules < 0;
      double gross = 0;
      for (const auto q : room.members)
        if (sources[q].inject == inject)
          gross += sources[q].joules;
      for (const auto q : room.members) {
        const auto &c = sources[q];
        if (c.inject != inject || !(gross > 0))
          continue;
        const double share = unplaced * (c.joules / gross);
        bool weighted = false;
        if (scale != 0)
          for (std::size_t at = 0; at < room.cells.size() && !weighted; ++at)
            weighted = room.cells[at] == c.cell && weights[at] > 0;
        const auto &held = cells[c.cell].mixture;
        // A draw with a reference tops its own cell up to it, whatever
        // share the cell already took (its thermal energy is read now).
        const bool bounded = !inject && c.reference > 0;
        const bool own = (bounded || !weighted) && !grid.walls[c.cell] && held.mass() > 0 &&
                         (!inject || share < .5 * thermal(c.cell));
        double back = own ? share : 0;
        if (own && bounded)
          back = std::clamp(at_reference(c) - thermal(c.cell), 0., share);
        if (back > 0)
          shift(c.cell, inject ? -back : back);
        if (share > back && c.parcel < work.parcels.size())
          work.parcels[c.parcel].flow_work_j += share - back;
      }
    }
  }
  // Gas-only cells keep their full occupied volume: only their energy changed.
}
// Transfers on `next`, the state of `source` or its copy, each cell, face and
// occupied volume recorded in the journal before it changes.
TransferWork apply_transfers(const MacClosedWorld &source,
                             MacTransportState &next,
                             std::span<const MacFluidTransfer> edits,
                             MacFluidTransferTopology topology,
                             const std::vector<k::Species> &species,
                             EditJournal &journal,
                             bool until_refused = false) {
  require(!edits.empty() && edits.size() <= 4096,
          "Invalid game transfer batch");
  require(topology == MacFluidTransferTopology::single_phase ||
              topology == MacFluidTransferTopology::occupied_mixture,
          "Invalid game transfer topology");
  TransferWork work;
  work.parcels.reserve(edits.size());
  std::vector<std::size_t> touched;
  std::vector<Compensation> compensations;
  const bool phase_passives = source.settings().game_profile ==
                       MacGameProfile::game_kernel_thin_drag;
  const auto reading = [&](const MacMaterialCell &cell) {
    return transfer_reading(source, species, cell, next.grid.volume_m3());
  };
  for (const auto &edit : edits) {
    touched.clear();
    require(edit.cell_index < next.cells.size() &&
                !next.grid.walls[edit.cell_index] &&
                edit.species_index < species.size() &&
                std::isfinite(edit.mass_kg) && edit.mass_kg >= 0 &&
                std::isfinite(edit.temperature_k) &&
                (!edit.inject || edit.temperature_k > 0),
            "Invalid game transfer request");
    journal.cell(next, edit.cell_index);
    auto &cell = next.cells[edit.cell_index];
    const auto &material = species[edit.species_index];
    validate_passive_quantities(edit.passives);
    require(edit.inject || edit.passives.empty(),
            "Game extraction cannot inject passives");
    if (topology == MacFluidTransferTopology::single_phase)
      for (std::size_t key = 0; key < species.size(); ++key)
        require(
            cell.mixture.masses[key] == 0 ||
                (material.gas ? species[key].gas : key == edit.species_index),
            "Game point-transfer phase mismatch");
    const auto before = reading(cell);
    MacFluidParcel p{};
    p.cell_index = edit.cell_index;
    p.species_index = edit.species_index;
    p.injected = edit.inject;
    p.temperature_k = edit.inject ? edit.temperature_k : before.temperature;
    // A parcel and its observations name plain identities on every profile.
    const auto observed = [&] {
      return phase_passives ? plain_passive_quantities(cell.passive_quantities)
                     : cell.passive_quantities;
    };
    if (edit.observe_passives)
      p.passives_before = observed();
    if (edit.mass_kg == 0 ||
        (!edit.inject && cell.mixture.masses[edit.species_index] == 0)) {
      if (edit.observe_passives)
        p.passives_after = observed();
      work.parcels.push_back(std::move(p));
      continue;
    }
    const double old_species = cell.mixture.masses[edit.species_index],
                 old_mass = cell.mixture.mass();
    double old_gas = 0, old_liquid = 0;
    if (!edit.inject && !cell.passive_quantities.empty())
      for (std::size_t key = 0; key < species.size(); ++key)
        (species[key].gas ? old_gas : old_liquid) += cell.mixture.masses[key];
    const double requested =
        edit.inject ? edit.mass_kg : std::min(edit.mass_kg, old_species);
    double new_species =
        edit.inject ? old_species + requested : old_species - requested;
    // An injection never gives the cell more than its source gave: when the
    // sum rounds up (its exact two-sum error is negative), the cell keeps the
    // representable value below it and the source keeps the sub-ulp rest (a
    // pipe port retains it exactly). An extraction's loss is always exact.
    if (edit.inject && std::isfinite(new_species)) {
      const double back = new_species - old_species;
      const double error =
          (old_species - (new_species - back)) + (requested - back);
      if (error < 0)
        new_species = std::nextafter(new_species, old_species);
    }
    // The caller asked to stop here rather than fail: nothing of this edit
    // has changed the state (its cell is only recorded in the journal).
    if (until_refused && edit.inject && std::isfinite(new_species) &&
        new_species == old_species)
      break;
    require(std::isfinite(new_species) && new_species >= 0 &&
                new_species != old_species,
            "Game transfer mass is unrepresentable");
    p.mass_kg =
        edit.inject ? new_species - old_species : old_species - new_species;
    // This edit changes only its own cell's mass. Its four incident
    // faces see the same neighbour masses before and after it, including
    // when the returned work changes a neighbour's energy.
    struct FaceMass { std::size_t l, r; double left, right; };
    std::array<FaceMass, 4> adjacent;
    std::array<double, 4> old_inertia{}, old_j{}, old_k{};
    unsigned slot = 0;
    for (bool x : {true, false})
      for (const auto f : cell_faces(next.grid, edit.cell_index, x)) {
        const auto [l, r] = endpoints(next.grid, x, f);
        const auto left = l == edit.cell_index ? old_mass : cell_mass(next, l);
        const auto right = r == edit.cell_index ? old_mass : cell_mass(next, r);
        adjacent[slot] = {l, r, left, right};
        const double I = .5 * (left + right),
                     J = (x ? next.momentum_x : next.momentum_y)[f];
        require(I > 0 || J == 0, "Game transfer J has no inertia");
        old_inertia[slot] = I;
        old_j[slot] = J;
        old_k[slot] = J == 0 ? 0 : .5 * J * (J / I);
        ++slot;
      }
    double flow = material.gas && edit.flow_work != MacFlowWork::none
                      ? flow_work(species, cell.mixture.masses, edit.species_index,
                                  edit.inject, p.mass_kg, p.temperature_k)
                      : 0;
    cell.mixture.masses[edit.species_index] = new_species;
    const double new_mass = cell.mixture.mass();
    if (new_mass == 0)
      flow = 0; // an emptied cell gives up all of its energy either way
    const double old_u = cell.mixture.energy;
    const double specific =
        material.offset + material.cv * p.temperature_k + flow +
        (material.gas ? 0
                      : k::liquid_specific_elastic(material,before.pressure));
    cell.mixture.energy =
        new_mass == 0
            ? 0
            : old_u + (edit.inject ? 1 : -1) * p.mass_kg * specific;
    // What an extraction leaves can hold less thermal energy than the
    // rounding of that difference, and then read any temperature, or none:
    // a trace (under trace_remainder of the cell's mass: a space-exposed
    // cell's last 6.5e-70 kg of hydrogen read 5.6e20 K), or gas a deep
    // draw cooled along its isentrope (6e-8 of a hydrogen cell keeps 2e-20
    // of its thermal energy). Either stopped the owner. Such a remainder
    // takes its energy from the temperature the edit read, less the flow
    // work it gave, instead of from the difference.
    if (!edit.inject && new_mass > 0) {
      double offsets = 0, capacity = 0;
      bool liquid = false;
      for (std::size_t q = 0; q < species.size(); ++q) {
        const double held = cell.mixture.masses[q];
        if (!(held > 0))
          continue;
        offsets += held * species[q].offset;
        capacity += held * species[q].cv;
        liquid = liquid || !species[q].gas;
      }
      const double thermal = capacity * p.temperature_k - p.mass_kg * flow;
      if (new_mass < trace_remainder * old_mass ||
          (!liquid && thermal < trace_remainder * (std::abs(old_u) + std::abs(p.mass_kg * specific))))
        cell.mixture.energy = offsets + thermal;
    }
    p.internal_energy_j =
        edit.inject ? cell.mixture.energy - old_u : old_u - cell.mixture.energy;
    require(std::isfinite(cell.mixture.energy),
            "Game transfer energy is unrepresentable");
    if (flow != 0) {
      // The parcel keeps its internal energy; the flow work is booked apart
      // (enthalpy) or returned across the room after the batch (compensated).
      const double pushed = p.mass_kg * flow;
      p.internal_energy_j -= pushed;
      if (edit.flow_work == MacFlowWork::enthalpy)
        p.flow_work_j = pushed;
      else // this edit's parcel is pushed last in the loop
        compensations.push_back({edit.cell_index, pushed, edit.inject,
                                 work.parcels.size(), p.temperature_k});
    }
    if (edit.inject) {
      // Profile 12: injected passives arrive with the injected material, so
      // its phase carries them, whatever carrier they had where they came from.
      PassiveQuantities arriving;
      if (phase_passives && !edit.passives.empty())
        arriving = carried_passive_quantities(
            edit.passives,
            material.gas ? passive_gas_carrier : passive_liquid_carrier);
      for (const auto &q : phase_passives ? std::span<const PassiveQuantity>(arriving)
                                   : std::span<const PassiveQuantity>(edit.passives)) {
        auto at = std::lower_bound(
            cell.passive_quantities.begin(), cell.passive_quantities.end(),
            q.identity, [](const auto &a, auto id) { return a.identity < id; });
        const double held =
            at == cell.passive_quantities.end() || at->identity != q.identity
                ? 0
                : at->quantity;
        const double actual = held + q.quantity;
        require(std::isfinite(actual), "Game passive injection overflow");
        if (actual == held)
          continue;
        if (held == 0)
          cell.passive_quantities.insert(at, {q.identity, actual});
        else
          at->quantity = actual;
        p.passives.push_back({plain_passive_identity(q.identity), actual - held});
      }
    } else if (new_mass == 0) {
      p.passives = phase_passives ? plain_passive_quantities(cell.passive_quantities)
                           : std::move(cell.passive_quantities);
      cell.passive_quantities.clear();
    } else {
      // A plain passive leaves with the mass share. A carried one leaves
      // with its carrier's share: none when another phase is drawn, unless
      // the cell held no carrier of its kind.
      const double old_phase = material.gas ? old_gas : old_liquid;
      for (auto &q : cell.passive_quantities) {
        double share = p.mass_kg / old_mass;
        if (q.identity & passive_carrier_mask) {
          const bool with_gas = q.identity & passive_gas_carrier
                                    ? old_gas > 0
                                    : !(old_liquid > 0);
          share = with_gas != material.gas ? 0 : p.mass_kg / old_phase;
        }
        const double kept = share >= 1 ? 0 : q.quantity * (1 - share);
        const double moved = q.quantity - kept;
        if (moved > 0) {
          p.passives.push_back({q.identity, moved});
          q.quantity = kept;
        }
      }
      std::erase_if(cell.passive_quantities,
                    [](const auto &q) { return q.quantity == 0; });
      if (phase_passives)
        p.passives = plain_passive_quantities(p.passives);
    }
    k::DoubleDouble carried_k, carried_x, carried_y;
    slot = 0;
    touched.push_back(edit.cell_index);
    for (bool x : {true, false})
      for (const auto f : cell_faces(next.grid, edit.cell_index, x)) {
        journal.face(next, x, f);
        auto &J = (x ? next.momentum_x : next.momentum_y)[f];
        const auto &[l, r, left, right] = adjacent[slot];
        const double ml = l == edit.cell_index ? new_mass : left,
                     mr = r == edit.cell_index ? new_mass : right;
        const double sum = ml + mr;
        const double I = .5 * sum;
        double outgoing = 0;
        if (!edit.inject && old_inertia[slot] > 0) {
          J = I == 0 ? 0 : old_j[slot] * (I / old_inertia[slot]);
          outgoing = old_k[slot] * (.5 * p.mass_kg / old_inertia[slot]);
          carried_k.add(outgoing);
          (x ? carried_x : carried_y).add(old_j[slot] - J);
        }
        const double K = J == 0 ? 0 : .5 * J * (J / I);
        const double heat = old_k[slot] - outgoing - K;
        if (heat != 0) {
          require(sum > 0, "Game transfer work has no carrier");
          for (const auto &[i, mass] : {std::pair{l, ml}, std::pair{r, mr}})
            if (mass > 0) {
              journal.cell(next, i);
              next.cells[i].mixture.energy += heat * (mass / sum);
              // occupied() reads the finished cell after all four faces.
              // The edited cell is already first in this list.
              if (i != edit.cell_index) touched.push_back(i);
            }
        }
        ++slot;
      }
    p.resolved_kinetic_energy = MacEnergy::from_double(carried_k.value());
    p.momentum_x = MacScaled::from_double(carried_x.value());
    p.momentum_y = MacScaled::from_double(carried_y.value());
    p.potential_energy =
        MacEnergy::from_double(p.mass_kg)
            .multiplied(source.settings().gravity_m_per_s2)
            .multiplied(
                (static_cast<double>(edit.cell_index / next.grid.width) + .5) *
                next.grid.spacing_m);
    if (edit.observe_passives)
      p.passives_after = observed();
    journal.volumes(next, touched);
    occupied(source, next, touched, &species);
    work.cells.insert(work.cells.end(), touched.begin(), touched.end());
    for (bool x : {true, false})
      for (const auto f : cell_faces(next.grid, edit.cell_index, x))
        work.faces.emplace_back(x, f);
    work.parcels.push_back(std::move(p));
  }
  if (!compensations.empty())
    compensate(next, species, compensations, work, journal);
  return work;
}
// The audited result world of a transfer edit.
std::shared_ptr<const k::Totals>
transferred_totals(const MacClosedWorld &source, const k::Totals &old_totals,
                   const EditJournal &journal, const MacTransportState &next,
                   TransferWork &work) {
  auto change = totals_change(journal, next, source.registry().size(),
                              source.settings().gravity_m_per_s2,
                              std::move(work.cells), std::move(work.faces));
  for (const auto [into, part] : {std::pair{&change.energy, &work.energy},
                                  std::pair{&change.energy_operands, &work.energy_operands}}) {
    into->add(part->hi);
    into->add(part->lo);
  }
  auto now = std::make_shared<const k::Totals>(changed_totals(old_totals, change));
  audit_transfers(old_totals, *now, change, work.parcels);
  return now;
}
} // namespace
namespace {
// A frame's flow work returns (with_flow_return) as compensations without
// parcels.
std::vector<Compensation> returns_of(std::span<const MacFlowReturn> sources, std::size_t cells) {
  require(sources.size() <= (std::size_t{1} << 24), "Too many game flow work returns");
  std::vector<Compensation> out;
  out.reserve(sources.size());
  for (const auto &r : sources) {
    require(r.cell_index < cells && std::isfinite(r.joules) && r.joules >= 0 &&
                std::isfinite(r.temperature_k) && r.temperature_k >= 0,
            "Invalid game flow work return");
    if (r.joules > 0)
      out.push_back({r.cell_index, r.joules, r.injected, std::numeric_limits<std::size_t>::max(), r.temperature_k});
  }
  return out;
}
// The audit totals after a return: only U changed, by the booked amount.
std::shared_ptr<const k::Totals> returned_totals(const k::Totals *kept, const TransferWork &work) {
  if (!kept)
    return {};
  TotalsChange change;
  change.species.resize(kept->species.size());
  for (const auto [into, part] : {std::pair{&change.energy, &work.energy},
                                  std::pair{&change.energy_operands, &work.energy_operands}}) {
    into->add(part->hi);
    into->add(part->lo);
  }
  return std::make_shared<const k::Totals>(changed_totals(*kept, change));
}
long double applied_of(const TransferWork &work) {
  return static_cast<long double>(work.energy.hi) + static_cast<long double>(work.energy.lo);
}
} // namespace
MacClosedWorld MacGameKernelAccess::flow_return(const MacClosedWorld &source,
                                                std::span<const MacFlowReturn> sources,
                                                long double *applied) {
  const auto list = returns_of(sources, source.state().cells.size());
  if (applied)
    *applied = 0;
  if (list.empty())
    return source;
  const auto species = table(source.registry_, *source.thermodynamics_,
                             source.settings_.game.liquid_stiffness_ratio, source.settings_.game.liquid_law);
  auto next = source.state();
  EditJournal journal;
  TransferWork work;
  compensate(next, species, list, work, journal);
  auto now = returned_totals(source.game_totals_.get(), work);
  if (applied)
    *applied = applied_of(work);
  auto result = source.derived(std::move(next));
  result.game_totals_ = std::move(now);
  return result;
}
MacClosedWorld MacGameKernelAccess::flow_return(MacClosedWorld &&source,
                                                std::span<const MacFlowReturn> sources,
                                                long double *applied) {
  if (source.state_snapshot_.use_count() != 1)
    return flow_return(std::as_const(source), sources, applied);
  const auto list = returns_of(sources, source.state().cells.size());
  if (applied)
    *applied = 0;
  if (list.empty())
    return std::move(source);
  const auto species = table(source.registry_, *source.thermodynamics_,
                             source.settings_.game.liquid_stiffness_ratio, source.settings_.game.liquid_law);
  // No other world shares this state: edit it in place, undoing on failure.
  auto &next = const_cast<MacTransportState &>(*source.state_snapshot_);
  EditJournal journal;
  try {
    TransferWork work;
    compensate(next, species, list, work, journal);
    auto now = returned_totals(source.game_totals_.get(), work);
    MacClosedWorld result(MacClosedWorld::Derived{}, source, source.state_snapshot_);
    canonical_volumes(next);
    source.state_snapshot_.reset(); // the result now owns the state
    result.game_totals_ = std::move(now);
    if (applied)
      *applied = applied_of(work);
    return result;
  } catch (...) {
    journal.undo(next);
    throw;
  }
}
bool MacGameKernelAccess::detach_heat_state(MacClosedWorld &source, std::span<const std::uint8_t> owned_chunks) {
  if (source.settings_.numerical_kernel != MacNumericalKernel::game ||
      source.state_snapshot_.use_count() == 1)
    return false;
  // Complete the copy before assigning its pointer: failure leaves every
  // source field and the immutable Session/Published state untouched.
  // This must be mutable storage, matching replace_state(), since the
  // unique heat path subsequently edits it through the existing journal.
  auto detached = std::make_shared<MacTransportState>(*source.state_snapshot_);
  // The chunks' copies are made on the pool (each holds the values the
  // serial copy would).
  detached->cells.own_chunks(owned_chunks, [](std::size_t count, const std::function<void(std::size_t)> &job) {
    mac_kernel::pool_for(mac_kernel_default_options().threads).run(count, job);
  });
  source.state_snapshot_ = std::move(detached);
  return true;
}
MacClosedWorld MacGameKernelAccess::heat(const MacClosedWorld &source,
                                         std::span<const MacCellHeat> edits) {
  auto next = source.state();
  HeatJournal journal;
  apply_heat(source, next, edits, journal);
  auto now = heated_totals(source.game_totals_.get(), journal, next,
                           source.registry_.size(),
                           source.settings_.gravity_m_per_s2);
  auto result = source.derived(std::move(next));
  result.game_totals_ = std::move(now);
  return result;
}
MacClosedWorld MacGameKernelAccess::heat(MacClosedWorld &&source,
                                         std::span<const MacCellHeat> edits) {
  if (source.state_snapshot_.use_count() != 1)
    return heat(std::as_const(source), edits);
  // No other world shares this state: edit it in place, undoing on failure.
  auto &next = const_cast<MacTransportState &>(*source.state_snapshot_);
  HeatJournal journal;
  try {
    apply_heat(source, next, edits, journal);
    auto now = heated_totals(source.game_totals_.get(), journal, next,
                             source.registry_.size(),
                             source.settings_.gravity_m_per_s2);
    MacClosedWorld result(MacClosedWorld::Derived{}, source,
                          source.state_snapshot_);
    canonical_volumes(next);
    source.state_snapshot_.reset(); // the result now owns the state
    result.game_totals_ = std::move(now);
    return result;
  } catch (...) {
    journal.undo(next);
    throw;
  }
}
MacFluidTransferResult
MacGameKernelAccess::transfers(const MacClosedWorld &source,
                               std::span<const MacFluidTransfer> edits,
                               MacFluidTransferTopology topology,
                               bool until_refused) {
  const auto species = table(source.registry_, *source.thermodynamics_,
                             source.settings_.game.liquid_stiffness_ratio, source.settings_.game.liquid_law);
  const auto old_totals = totals_of(source, source.game_totals_.get());
  auto next = source.state();
  EditJournal journal;
  auto work = apply_transfers(source, next, edits, topology, species, journal,
                              until_refused);
  auto now = transferred_totals(source, *old_totals, journal,
                                next, work);
  MacFluidTransferResult result{source.derived(std::move(next)),
                                std::move(work.parcels), 0, {}};
  result.world.game_totals_ = std::move(now);
  return result;
}
MacFluidTransferResult
MacGameKernelAccess::transfers(MacClosedWorld &&source,
                               std::span<const MacFluidTransfer> edits,
                               MacFluidTransferTopology topology,
                               bool until_refused) {
  if (source.state_snapshot_.use_count() != 1)
    return transfers(std::as_const(source), edits, topology, until_refused);
  // No other world shares this state: edit it in place, undoing on failure.
  const auto species = table(source.registry_, *source.thermodynamics_,
                             source.settings_.game.liquid_stiffness_ratio, source.settings_.game.liquid_law);
  // The opening sum must precede mutation when a prior edit or load left
  // no cache; summing this shared state afterwards would book the delta twice.
  const auto old_totals = totals_of(source, source.game_totals_.get());
  auto &next = const_cast<MacTransportState &>(*source.state_snapshot_);
  EditJournal journal;
  try {
    auto work = apply_transfers(source, next, edits, topology, species, journal,
                                until_refused);
    auto now = transferred_totals(source, *old_totals, journal,
                                  next, work);
    MacFluidTransferResult result{
        MacClosedWorld(MacClosedWorld::Derived{}, source, source.state_snapshot_),
        std::move(work.parcels), 0, {}};
    canonical_volumes(next);
    source.state_snapshot_.reset(); // the result now owns the state
    result.world.game_totals_ = std::move(now);
    return result;
  } catch (...) {
    journal.undo(next);
    throw;
  }
}
MacClosedWorld MacGameKernelAccess::terrain(const MacClosedWorld &source,
                                            std::span<const std::size_t> cells,
                                            bool open) {
  if (cells.empty())
    return source;
  auto next = source.state();
  std::vector<std::size_t> touched;
  for (auto i : cells) {
    require(i < next.cells.size(), "Game terrain cell outside grid");
    if (open) {
      if (!next.grid.walls[i])
        continue;
      require(next.cells[i].mixture.mass() == 0 &&
                  next.cells[i].mixture.energy == 0,
              "Game opening contains wall material");
      next.grid.walls[i] = 0;
      touched.push_back(i);
      continue;
    }
    if (next.grid.walls[i])
      continue;
    require(next.cells[i].mixture.mass() == 0 &&
                next.cells[i].mixture.energy == 0 &&
                next.cells[i].passive_quantities.empty(),
            "Game closing cell must first be displaced");
    for (bool x : {true, false})
      for (auto f : cell_faces(next.grid, i, x)) {
        auto &J = (x ? next.momentum_x : next.momentum_y)[f];
        if (J == 0)
          continue;
        const double I = inertia(next, x, f);
        require(I > 0, "Game terrain J without inertia");
        const double heat = .5 * J * (J / I);
        const auto [l, r] = endpoints(next.grid, x, f);
        const auto other = l == i ? r : l;
        require(other != std::numeric_limits<std::size_t>::max() &&
                    next.cells[other].mixture.mass() > 0,
                "Game wall impact has no carrier");
        next.cells[other].mixture.energy += heat;
        J = 0;
        touched.push_back(other);
      }
    next.grid.walls[i] = 1;
    touched.push_back(i);
  }
  occupied(source, next, touched);
  return source.derived(std::move(next));
}
MacClosedWorld MacGameKernelAccess::faces(const MacClosedWorld &source,
                                          std::vector<std::uint8_t> x,
                                          std::vector<std::uint8_t> y) {
  const auto &current = source.state();
  const auto settled = [](const auto &mask, const auto &momentum) {
    for (std::size_t f = 0; f < mask.size(); ++f)
      if (mask[f] && momentum[f] != 0)
        return false;
    return true;
  };
  if (x == current.grid.closed_x && y == current.grid.closed_y &&
      settled(x, current.momentum_x) && settled(y, current.momentum_y)) {
    if (source.revision_ == std::numeric_limits<std::uint64_t>::max())
      throw std::overflow_error("MAC closed revision overflow");
    auto result = source;
    ++result.revision_;
    return result;
  }
  auto next = source.state();
  require((x.empty() || x.size() == next.momentum_x.size()) &&
              (y.empty() || y.size() == next.momentum_y.size()),
          "Game closed-face shape differs");
  std::vector<std::size_t> touched;
  for (bool axis : {true, false}) {
    const auto &mask = axis ? x : y;
    auto &j = axis ? next.momentum_x : next.momentum_y;
    for (std::size_t f = 0; f < mask.size(); ++f) {
      require(mask[f] <= 1, "Invalid game face mask");
      if (!mask[f] || j[f] == 0)
        continue;
      const double I = inertia(next, axis, f);
      require(I > 0, "Game fixed face J has no inertia");
      const double heat = .5 * j[f] * (j[f] / I);
      const auto [l, r] = endpoints(next.grid, axis, f);
      const double sum = cell_mass(next, l) + cell_mass(next, r);
      for (auto i : {l, r})
        if (i != std::numeric_limits<std::size_t>::max() &&
            next.cells[i].mixture.mass() > 0) {
          next.cells[i].mixture.energy +=
              heat * (next.cells[i].mixture.mass() / sum);
          touched.push_back(i);
        }
      j[f] = 0;
    }
  }
  next.grid.closed_x = std::move(x);
  next.grid.closed_y = std::move(y);
  occupied(source, next, touched);
  return source.derived(std::move(next));
}
} // namespace ma::experimental
